#include "js_runtime_internal.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tilefinch/platform.h"
#include "tilefinch/wasm_runtime.h"
#include "tilefinch_test_faults.h"

#if defined(TILEFINCH_HAVE_WAMR) || defined(TILEFINCH_HAVE_WAMR_COMPONENT)
#include <wasm_export.h>
uint32_t tilefinch_wasm_export_function_index(
    wasm_module_t module, const char *name);
uint32_t tilefinch_wasm_imported_start_function_index(wasm_module_t module);
#endif

#if !defined(TILEFINCH_HAVE_WAMR_COMPONENT)
void js_wasm_component_configure(const char *program_directory)
{
    (void)program_directory;
}
#endif

#if defined(TILEFINCH_HAVE_WAMR_COMPONENT)
#include "tilefinch/wasm_component.h"
#include <pspkernel.h>

static TilefinchWasmComponentApi wasm_component_api;
static char wasm_component_path[256];
static SceUID wasm_component_module = -1;

void js_wasm_component_configure(const char *program_directory)
{
    wasm_component_path[0] = '\0';
    if (program_directory == NULL || program_directory[0] == '\0') return;
    int length = snprintf(wasm_component_path, sizeof(wasm_component_path),
                          "%s/tilefinch-wasm.prx", program_directory);
    if (length <= 0 || (size_t)length >= sizeof(wasm_component_path))
        wasm_component_path[0] = '\0';
}

static bool wasm_component_api_complete(const TilefinchWasmComponentApi *api)
{
    return api != NULL
        && api->runtime_full_init != NULL
        && api->runtime_destroy != NULL
        && api->runtime_set_log_level != NULL
        && api->runtime_load != NULL
        && api->runtime_load_ex != NULL
        && api->runtime_unload != NULL
        && api->runtime_instantiate_ex != NULL
        && api->runtime_deinstantiate != NULL
        && api->runtime_create_exec_env != NULL
        && api->runtime_destroy_exec_env != NULL
        && api->runtime_set_instruction_count_limit != NULL
        && api->runtime_get_import_count != NULL
        && api->runtime_get_import_type != NULL
        && api->runtime_get_export_count != NULL
        && api->runtime_get_export_type != NULL
        && api->module_get_export_function_index != NULL
        && api->module_get_imported_start_function_index != NULL
        && api->runtime_register_natives_raw != NULL
        && api->runtime_unregister_natives != NULL
        && api->runtime_lookup_function != NULL
        && api->runtime_lookup_memory != NULL
        && api->runtime_get_export_global_inst != NULL
        && api->func_get_param_count != NULL
        && api->func_get_result_count != NULL
        && api->func_get_param_types != NULL
        && api->func_get_result_types != NULL
        && api->runtime_call_wasm_a != NULL
        && api->runtime_get_exception != NULL
        && api->runtime_set_exception != NULL
        && api->runtime_get_function_attachment != NULL
        && api->func_type_get_param_count != NULL
        && api->func_type_get_result_count != NULL
        && api->func_type_get_param_valkind != NULL
        && api->func_type_get_result_valkind != NULL
        && api->memory_get_base_address != NULL
        && api->memory_get_bytes_per_page != NULL
        && api->memory_get_cur_page_count != NULL
        && api->memory_get_max_page_count != NULL
        && api->memory_enlarge != NULL
        && api->runtime_resolve_symbols != NULL
        && api->runtime_is_underlying_binary_freeable != NULL
        && api->runtime_get_module_inst != NULL;
}

static bool wasm_component_load(void)
{
    if (wasm_component_api.magic == TILEFINCH_WASM_COMPONENT_MAGIC
        && wasm_component_api.abi_version == TILEFINCH_WASM_COMPONENT_ABI_VERSION
        && wasm_component_api.struct_size >= sizeof(wasm_component_api)
        && wasm_component_api_complete(&wasm_component_api)) return true;
    if (wasm_component_path[0] == '\0') return false;
    SceUID module = sceKernelLoadModule(wasm_component_path, 0, NULL);
    if (module < 0) return false;
    memset(&wasm_component_api, 0, sizeof(wasm_component_api));
    TilefinchWasmComponentStart start = {
        .magic = TILEFINCH_WASM_COMPONENT_MAGIC,
        .abi_version = TILEFINCH_WASM_COMPONENT_ABI_VERSION,
        .struct_size = sizeof(start),
        .api = &wasm_component_api
    };
    int status = -1;
    int started = sceKernelStartModule(
        module, sizeof(start), &start, &status, NULL);
    if (started < 0 || status != 0
        || wasm_component_api.magic != TILEFINCH_WASM_COMPONENT_MAGIC
        || wasm_component_api.abi_version != TILEFINCH_WASM_COMPONENT_ABI_VERSION
        || wasm_component_api.struct_size < sizeof(wasm_component_api)
        || !wasm_component_api_complete(&wasm_component_api)) {
        if (started >= 0 && status == 0) {
            int stop_status = 0;
            (void)sceKernelStopModule(module, 0, NULL, &stop_status, NULL);
        }
        (void)sceKernelUnloadModule(module);
        memset(&wasm_component_api, 0, sizeof(wasm_component_api));
        return false;
    }
    wasm_component_module = module;
    return true;
}

#define wasm_runtime_full_init(...) wasm_component_api.runtime_full_init(__VA_ARGS__)
#define wasm_runtime_destroy(...) wasm_component_api.runtime_destroy(__VA_ARGS__)
#define wasm_runtime_set_log_level(...) wasm_component_api.runtime_set_log_level(__VA_ARGS__)
#define wasm_runtime_load(...) wasm_component_api.runtime_load(__VA_ARGS__)
#define wasm_runtime_load_ex(...) wasm_component_api.runtime_load_ex(__VA_ARGS__)
#define wasm_runtime_unload(...) wasm_component_api.runtime_unload(__VA_ARGS__)
#define wasm_runtime_get_module_inst(...) wasm_component_api.runtime_get_module_inst(__VA_ARGS__)
#define wasm_runtime_resolve_symbols(...) wasm_component_api.runtime_resolve_symbols(__VA_ARGS__)
#define wasm_runtime_is_underlying_binary_freeable(...) wasm_component_api.runtime_is_underlying_binary_freeable(__VA_ARGS__)
#define wasm_runtime_instantiate_ex(...) wasm_component_api.runtime_instantiate_ex(__VA_ARGS__)
#define wasm_runtime_deinstantiate(...) wasm_component_api.runtime_deinstantiate(__VA_ARGS__)
#define wasm_runtime_create_exec_env(...) wasm_component_api.runtime_create_exec_env(__VA_ARGS__)
#define wasm_runtime_destroy_exec_env(...) wasm_component_api.runtime_destroy_exec_env(__VA_ARGS__)
#define wasm_runtime_set_instruction_count_limit(...) wasm_component_api.runtime_set_instruction_count_limit(__VA_ARGS__)
#define wasm_runtime_get_import_count(...) wasm_component_api.runtime_get_import_count(__VA_ARGS__)
#define wasm_runtime_get_import_type(...) wasm_component_api.runtime_get_import_type(__VA_ARGS__)
#define wasm_runtime_get_export_count(...) wasm_component_api.runtime_get_export_count(__VA_ARGS__)
#define wasm_runtime_get_export_type(...) wasm_component_api.runtime_get_export_type(__VA_ARGS__)
#define tilefinch_wasm_export_function_index(...) \
    wasm_component_api.module_get_export_function_index(__VA_ARGS__)
#define tilefinch_wasm_imported_start_function_index(...) \
    wasm_component_api.module_get_imported_start_function_index(__VA_ARGS__)
#define wasm_runtime_register_natives_raw(...) wasm_component_api.runtime_register_natives_raw(__VA_ARGS__)
#define wasm_runtime_unregister_natives(...) wasm_component_api.runtime_unregister_natives(__VA_ARGS__)
#define wasm_runtime_lookup_function(...) wasm_component_api.runtime_lookup_function(__VA_ARGS__)
#define wasm_runtime_lookup_memory(...) wasm_component_api.runtime_lookup_memory(__VA_ARGS__)
#define wasm_runtime_get_export_global_inst(...) \
    wasm_component_api.runtime_get_export_global_inst(__VA_ARGS__)
#define wasm_func_get_param_count(...) wasm_component_api.func_get_param_count(__VA_ARGS__)
#define wasm_func_get_result_count(...) wasm_component_api.func_get_result_count(__VA_ARGS__)
#define wasm_func_get_param_types(...) wasm_component_api.func_get_param_types(__VA_ARGS__)
#define wasm_func_get_result_types(...) wasm_component_api.func_get_result_types(__VA_ARGS__)
#define wasm_runtime_call_wasm_a(...) wasm_component_api.runtime_call_wasm_a(__VA_ARGS__)
#define wasm_runtime_get_exception(...) wasm_component_api.runtime_get_exception(__VA_ARGS__)
#define wasm_runtime_set_exception(...) wasm_component_api.runtime_set_exception(__VA_ARGS__)
#define wasm_runtime_get_function_attachment(...) wasm_component_api.runtime_get_function_attachment(__VA_ARGS__)
#define wasm_func_type_get_param_count(...) wasm_component_api.func_type_get_param_count(__VA_ARGS__)
#define wasm_func_type_get_result_count(...) wasm_component_api.func_type_get_result_count(__VA_ARGS__)
#define wasm_func_type_get_param_valkind(...) wasm_component_api.func_type_get_param_valkind(__VA_ARGS__)
#define wasm_func_type_get_result_valkind(...) wasm_component_api.func_type_get_result_valkind(__VA_ARGS__)
#define wasm_memory_get_base_address(...) wasm_component_api.memory_get_base_address(__VA_ARGS__)
#define wasm_memory_get_bytes_per_page(...) wasm_component_api.memory_get_bytes_per_page(__VA_ARGS__)
#define wasm_memory_get_cur_page_count(...) wasm_component_api.memory_get_cur_page_count(__VA_ARGS__)
#define wasm_memory_get_max_page_count(...) wasm_component_api.memory_get_max_page_count(__VA_ARGS__)
#define wasm_memory_enlarge(...) wasm_component_api.memory_enlarge(__VA_ARGS__)
#endif

JSValue js_wasm_detach_buffer(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "ArrayBuffer expected");
    size_t length = 0;
    if (JS_GetArrayBuffer(context, &length, argv[0]) == NULL) {
        JSValue exception = JS_GetException(context);
        JS_FreeValue(context, exception);
        return JS_ThrowTypeError(context, "ArrayBuffer expected");
    }
    if (js_wasm_buffer_aliases_memory(context, argv[0]))
        return JS_ThrowTypeError(
            context, "cannot detach WebAssembly memory buffer");
    JS_DetachArrayBuffer(context, argv[0]);
    return JS_UNDEFINED;
}

#define TILEFINCH_WASM_MODULE_BYTES (512u * 1024u)
/* The most the interpreter may hold at once: its own structures and linear
   memory. The PSP's os_mmap allocates through the runtime; host builds route
   linear memory through the same allocator and hold this per context. */
#define TILEFINCH_WASM_RUNTIME_BYTES (4u * 1024u * 1024u)
#define TILEFINCH_WASM_STACK_BYTES (64u * 1024u)
#define TILEFINCH_WASM_MAX_MEMORY_PAGES 16u
#define TILEFINCH_WASM_MAX_EXPORTS 64u
#define TILEFINCH_WASM_MAX_ARGUMENTS 16u
#define TILEFINCH_WASM_MAX_RESULTS 4u
#define TILEFINCH_WASM_MAX_IMPORTS 32u
#define TILEFINCH_WASM_MAX_IMPORT_NAME_BYTES 4096u
#define TILEFINCH_WASM_MAX_CUSTOM_SECTIONS 32u
#define TILEFINCH_WASM_MAX_CALL_DEPTH 64u
/* Native WebAssembly executes outside QuickJS's interrupt handler.  This is
   therefore the browser-thread responsiveness boundary, not merely a memory
   quota.  Fifty million interpreter dispatches is still an explicit per-call
   ceiling, while admitting fixed-width-SIMD feature/throughput probes whose
   vector loops legitimately exceed the original ten-million boundary. */
#define TILEFINCH_WASM_INSTRUCTION_LIMIT 50000000

#if defined(TILEFINCH_HAVE_WAMR) || defined(TILEFINCH_HAVE_WAMR_COMPONENT)

typedef struct TilefinchWasmInstance TilefinchWasmInstance;

typedef struct {
    TilefinchWasmInstance *owner;
    JSValue function;
    NativeSymbol symbol;
    const char *module_name;
    wasm_valkind_t parameter_types[TILEFINCH_WASM_MAX_ARGUMENTS];
    wasm_valkind_t result_type;
    uint8_t parameter_count;
    uint8_t result_count;
    bool registered;
    char signature[TILEFINCH_WASM_MAX_ARGUMENTS + 4u];
} TilefinchWasmImport;

/* One function export, resolved once at instantiation. Export calls index
   this table instead of looking the function up by name and re-reading its
   signature on every call. The name points into the loaded module's export
   table, which outlives every export function (they retain the instance). */
typedef struct {
    wasm_function_inst_t function;
    const char *name;
    uint8_t parameter_count;
    uint8_t result_count;
    wasm_valkind_t parameter_types[TILEFINCH_WASM_MAX_ARGUMENTS];
    wasm_valkind_t result_types[TILEFINCH_WASM_MAX_RESULTS];
} TilefinchWasmExport;

struct TilefinchWasmInstance {
    Budget *budget;
    uint8_t *module_bytes;
    size_t module_length;
    wasm_module_t module;
    wasm_module_inst_t instance;
    wasm_exec_env_t execution;
    wasm_memory_inst_t exported_memory;
    JSValue memory_buffer;
    JSValue memory_object;
    JSValue pending_import_exception;
    TilefinchWasmImport *imports;
    char *import_names;
    uint32_t import_count;
    TilefinchWasmExport *exports;
    uint32_t export_count;
    /* memory.buffer aliases WAMR's linear memory directly; no copy exists.
       The cached base/extent detect growth (which moves the memory) at every
       wasm<->JavaScript transition, where the stale buffer is detached and a
       fresh alias published. alias_buffers counts aliasing ArrayBuffers that
       JavaScript may still reference; while any exist after the instance
       object dies, the native instance is kept as a zombie so the memory they
       alias stays mapped until the last one is freed or detached. */
    uint8_t *memory_base;
    size_t memory_bytes;
    size_t alias_buffers;
    uint8_t empty_memory_sentinel;
    bool memory_needs_refresh;
    bool zombie;
    /* Every native instance, live or zombie, sits on the runtime's list
       from instantiation until its native release, so a buffer can be
       recognised as an alias of some instance's memory (see
       js_wasm_buffer_aliases_memory). */
    bool listed;
    TilefinchWasmInstance *previous_native;
    TilefinchWasmInstance *next_native;
    bool counted_live;
    bool owns_runtime_operation;
    Budget *previous_runtime_budget;
    /* The finite interpreter ceiling bounds a single call; the host realm's
       existing watchdog bounds aggregate task time across calls/instances. */
    JSContext *active_context;
    uint32_t call_depth;
    /* Recently used exported globals. WAMR resolves an export by comparing
       names across the export table; a game reading a global per frame
       hits these instead. Global storage lives as long as the instance. */
    struct {
        char name[48];
        wasm_global_inst_t global;
    } global_cache[4];
    uint8_t global_cache_count;
    uint8_t global_cache_next;
};

typedef struct {
    const char *module_name;
    const char *name;
    uint8_t kind;
} TilefinchWasmDescriptor;

typedef struct {
    Budget *budget;
    uint8_t *bytes;
    size_t length;
    /* Import and export descriptors captured from the validating load, so
       Module.imports/exports reflect without loading the module again.
       Imports come first, then exports. Left unset when the module exceeds
       the descriptor limits; reflection then takes the loading path, which
       reports the limit. */
    TilefinchWasmDescriptor *descriptors;
    char *descriptor_names;
    uint32_t import_count;
    uint32_t export_count;
    bool descriptors_ready;
} TilefinchWasmModule;

#ifdef TILEFINCH_HOST_VIEWS
typedef struct {
    Budget *budget;
    size_t bytes;
} WasmBudgetLedger;

typedef union {
    struct {
        Budget *budget;
        size_t usable;
    } meta;
    max_align_t alignment;
} WasmBudgetHeader;
#endif

typedef struct {
    Budget *budget;
    /* Bytes the interpreter's allocator holds (see wasm_runtime_malloc_budget). */
    size_t bytes;
#ifdef TILEFINCH_HOST_VIEWS
    /* The budget of the innermost wasm_runtime_push_budget scope (an export
       call, a memory grow, an instance release), or NULL. When the last
       operation leaves, budget returns to it (see wasm_runtime_leave). */
    Budget *pushed_budget;
    WasmBudgetLedger *ledgers;
    size_t ledger_count;
    size_t ledger_capacity;
#endif
    size_t live_instances;
    size_t active_operations;
    TilefinchWasmInstance *native_instances;
    size_t native_instance_count;
    bool initialized;
} TilefinchWasmRuntime;

/* memory.buffer aliases WAMR's linear memory (Budget-charged by WAMR itself)
   through an external ArrayBuffer; nothing is copied into the realm heap.
   Growth relocates the memory, so every wasm<->JavaScript transition
   refreshes the alias (see wasm_memory_refresh), and an instance whose
   object died while views still alias its memory is kept as a zombie
   until the last alias is freed (see wasm_memory_alias_free). */
static TilefinchWasmRuntime wasm_runtime_state;
static JSClassID wasm_instance_class_id;
static JSClassID wasm_module_class_id;

static bool wasm_read_u32_leb(
    const uint8_t *bytes, size_t length, size_t *cursor, uint32_t *value)
{
    if (bytes == NULL || cursor == NULL || value == NULL) return false;
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 35; shift += 7) {
        if (*cursor >= length) return false;
        uint8_t byte = bytes[(*cursor)++];
        if (shift == 28 && (byte & 0xf0u) != 0) return false;
        result |= (uint32_t) (byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0) {
            *value = result;
            return true;
        }
    }
    return false;
}

static const char *wasm_external_kind_name(wasm_import_export_kind_t kind)
{
    switch (kind) {
    case WASM_IMPORT_EXPORT_KIND_FUNC: return "function";
    case WASM_IMPORT_EXPORT_KIND_TABLE: return "table";
    case WASM_IMPORT_EXPORT_KIND_MEMORY: return "memory";
    case WASM_IMPORT_EXPORT_KIND_GLOBAL: return "global";
    default: return NULL;
    }
}

/* Compilation and reflection validate module structure without linking its
   imports. Linking belongs to Instance construction; otherwise a valid
   `new WebAssembly.Module(bytes)` would incorrectly require an import object.

   WAMR's contract is that a module's byte buffer is writable and referenced
   until unload, so every load works on a private Budget copy; the copy is
   neither shared between instances nor borrowed from a JavaScript
   ArrayBuffer. wasm_binary_freeable asks the loader to clone what it would
   otherwise reference (data segments, names), so an instantiated module can
   release its copy instead of holding up to TILEFINCH_WASM_MODULE_BYTES
   for its whole lifetime (see js_wasm_instantiate). */
static wasm_module_t wasm_load_for_inspection(
    uint8_t *bytes, size_t length, char *error, size_t error_capacity)
{
    LoadArgs arguments;
    memset(&arguments, 0, sizeof(arguments));
    arguments.no_resolve = true;
    arguments.wasm_binary_freeable = true;
    return wasm_runtime_load_ex(
        bytes, (uint32_t) length, &arguments,
        error, (uint32_t) error_capacity);
}

static char wasm_signature_kind(wasm_valkind_t kind)
{
    switch (kind) {
    case WASM_I32: return 'i';
    case WASM_I64: return 'I';
    case WASM_F32: return 'f';
    case WASM_F64: return 'F';
    default: return '\0';
    }
}

static void wasm_import_fail(
    TilefinchWasmImport *imported, wasm_exec_env_t execution,
    JSValue exception, const char *message)
{
    if (imported == NULL || imported->owner == NULL) return;
    TilefinchWasmInstance *owner = imported->owner;
    JSContext *context = owner->active_context;
    if (context != NULL) {
        if (!JS_IsUndefined(owner->pending_import_exception))
            JS_FreeValue(context, owner->pending_import_exception);
        owner->pending_import_exception = exception;
    }
    wasm_module_inst_t module_inst = owner->instance != NULL
        ? owner->instance
        : (execution != NULL ? wasm_runtime_get_module_inst(execution) : NULL);
    if (module_inst != NULL)
        wasm_runtime_set_exception(module_inst, message);
}

static bool wasm_task_checkpoint(JSContext *context)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
#ifdef TILEFINCH_TEST_FAULTS
    {
        TilefinchTestFaults *faults = tilefinch_test_faults();
        if (faults->wasm_task_checkpoints != 0
            && --faults->wasm_task_checkpoints == 0
            && bridge != NULL && bridge->host != NULL)
            bridge->host->watchdog.deadline_ms = 0;
    }
#endif
    if (bridge != NULL && bridge->host != NULL
        && !bridge->host->watchdog.interrupted
        && js_rt_runtime_native_checkpoint(bridge->host)) return true;
    JS_ThrowInternalError(context, "WebAssembly task deadline exceeded");
    JS_SetUncatchableException(context, true);
    return false;
}

static bool wasm_memory_refresh(
    JSContext *context, TilefinchWasmInstance *instance, bool force);

static void wasm_import_raw_callback(
    wasm_exec_env_t execution, uint64_t *raw_arguments)
{
    TilefinchWasmImport *imported = wasm_runtime_get_function_attachment(
        execution);
    if (imported == NULL || imported->owner == NULL
        || imported->owner->active_context == NULL
        || raw_arguments == NULL) return;
    JSContext *context = imported->owner->active_context;
    /* Every import callback is a point where a wasm->JS->wasm trampoline
       could earn another instruction allowance. Trap the whole task once
       the outermost export call's deadline has passed. */
    if (!wasm_task_checkpoint(context)) {
        wasm_import_fail(imported, execution, JS_GetException(context),
                         "WebAssembly task deadline exceeded");
        return;
    }
    /* The wasm frame calling this import may have grown its memory; refresh
       the alias so the callback observes the live memory, never a detached
       or stale buffer. */
    if (!wasm_memory_refresh(context, imported->owner, false)) {
        JS_FreeValue(context, JS_GetException(context));
        wasm_module_inst_t module_inst = imported->owner->instance != NULL
            ? imported->owner->instance
            : wasm_runtime_get_module_inst(execution);
        if (module_inst != NULL)
            wasm_runtime_set_exception(
                module_inst,
                "WebAssembly memory growth exceeds Tilefinch limits");
        return;
    }
    JSValue arguments[TILEFINCH_WASM_MAX_ARGUMENTS];
    memset(arguments, 0, sizeof(arguments));
    uint64_t *raw_at = raw_arguments;
    for (uint32_t i = 0; i < imported->parameter_count; i++, raw_at++) {
        switch (imported->parameter_types[i]) {
        case WASM_I32: {
            int32_t value = 0;
            memcpy(&value, raw_at, sizeof(value));
            arguments[i] = JS_NewInt32(context, value);
            break;
        }
        case WASM_I64: {
            int64_t value = 0;
            memcpy(&value, raw_at, sizeof(value));
            arguments[i] = JS_NewBigInt64(context, value);
            break;
        }
        case WASM_F32: {
            float value = 0;
            memcpy(&value, raw_at, sizeof(value));
            arguments[i] = JS_NewFloat64(context, value);
            break;
        }
        case WASM_F64: {
            double value = 0;
            memcpy(&value, raw_at, sizeof(value));
            arguments[i] = JS_NewFloat64(context, value);
            break;
        }
        default:
            for (uint32_t j = 0; j < i; j++)
                JS_FreeValue(context, arguments[j]);
            JS_ThrowTypeError(context, "unsupported import type");
            wasm_import_fail(
                imported, execution, JS_GetException(context),
                "unsupported JavaScript import type");
            return;
        }
        if (JS_IsException(arguments[i])) {
            for (uint32_t j = 0; j < i; j++)
                JS_FreeValue(context, arguments[j]);
            wasm_import_fail(
                imported, execution, JS_GetException(context),
                "WebAssembly import argument failed");
            return;
        }
    }
    JSValue result = JS_Call(
        context, imported->function, JS_UNDEFINED,
        imported->parameter_count, arguments);
    for (uint32_t i = 0; i < imported->parameter_count; i++)
        JS_FreeValue(context, arguments[i]);
    if (JS_IsException(result)) {
        wasm_import_fail(
            imported, execution, JS_GetException(context),
            "JavaScript WebAssembly import threw");
        return;
    }
    if (!wasm_task_checkpoint(context)) {
        JS_FreeValue(context, result);
        wasm_import_fail(imported, execution, JS_GetException(context),
                         "WebAssembly task deadline exceeded");
        return;
    }
    if (imported->result_count != 0) {
        int failed = 0;
        switch (imported->result_type) {
        case WASM_I32: {
            int32_t value = 0;
            failed = JS_ToInt32(context, &value, result);
            if (failed >= 0)
                memcpy(raw_arguments, &value, sizeof(value));
            break;
        }
        case WASM_I64: {
            int64_t value = 0;
            failed = JS_ToBigInt64(context, &value, result);
            if (failed >= 0)
                memcpy(raw_arguments, &value, sizeof(value));
            break;
        }
        case WASM_F32: {
            double value = 0;
            failed = JS_ToFloat64(context, &value, result);
            if (failed >= 0) {
                float narrowed = (float) value;
                memcpy(raw_arguments, &narrowed, sizeof(narrowed));
            }
            break;
        }
        case WASM_F64: {
            double value = 0;
            failed = JS_ToFloat64(context, &value, result);
            if (failed >= 0)
                memcpy(raw_arguments, &value, sizeof(value));
            break;
        }
        default:
            failed = -1;
            JS_ThrowTypeError(context, "unsupported WebAssembly import result");
            break;
        }
        if (failed < 0) {
            JS_FreeValue(context, result);
            wasm_import_fail(
                imported, execution, JS_GetException(context),
                "invalid JavaScript WebAssembly import result");
            return;
        }
    }
    JS_FreeValue(context, result);
}

static bool wasm_trace_enabled(void)
{
    return tilefinch_trace_wasm();
}

/* The interpreter allocates from the Budget's JavaScript category as it
   needs to, up to TILEFINCH_WASM_RUNTIME_BYTES in all. A fixed pool of that
   size took 4 MiB from the page for a module of a few hundred bytes. */
static void wasm_runtime_count(size_t released, size_t taken)
{
    wasm_runtime_state.bytes += taken - released;
#ifdef TILEFINCH_TEST_FAULTS
    TilefinchTestFaults *faults = tilefinch_test_faults();
    if (wasm_runtime_state.bytes > faults->wasm_runtime_bytes_peak)
        faults->wasm_runtime_bytes_peak = wasm_runtime_state.bytes;
#endif
}

#ifdef TILEFINCH_HOST_VIEWS
typedef struct {
    Budget *budget;
    Budget *pushed_budget;
} WasmBudgetScope;

static WasmBudgetScope wasm_runtime_push_budget(Budget *budget)
{
    WasmBudgetScope previous = {
        wasm_runtime_state.budget, wasm_runtime_state.pushed_budget
    };
    wasm_runtime_state.budget = budget;
    wasm_runtime_state.pushed_budget = budget;
    return previous;
}

static void wasm_runtime_pop_budget(WasmBudgetScope previous)
{
    wasm_runtime_state.budget = previous.budget;
    wasm_runtime_state.pushed_budget = previous.pushed_budget;
}

static WasmBudgetLedger *wasm_budget_ledger_find(Budget *budget, bool create)
{
    for (size_t i = 0; i < wasm_runtime_state.ledger_count; i++) {
        if (wasm_runtime_state.ledgers[i].budget == budget)
            return &wasm_runtime_state.ledgers[i];
    }
    if (!create) return NULL;
    for (size_t i = 0; i < wasm_runtime_state.ledger_count; i++) {
        if (wasm_runtime_state.ledgers[i].bytes == 0) {
            wasm_runtime_state.ledgers[i].budget = budget;
            return &wasm_runtime_state.ledgers[i];
        }
    }
    if (wasm_runtime_state.ledger_count == wasm_runtime_state.ledger_capacity) {
        size_t next = wasm_runtime_state.ledger_capacity == 0
            ? 4u : wasm_runtime_state.ledger_capacity * 2u;
        if (next > SIZE_MAX / sizeof(*wasm_runtime_state.ledgers)) return NULL;
        WasmBudgetLedger *grown = realloc(
            wasm_runtime_state.ledgers,
            next * sizeof(*wasm_runtime_state.ledgers));
        if (grown == NULL) return NULL;
        wasm_runtime_state.ledgers = grown;
        wasm_runtime_state.ledger_capacity = next;
    }
    WasmBudgetLedger *entry =
        &wasm_runtime_state.ledgers[wasm_runtime_state.ledger_count++];
    entry->budget = budget;
    entry->bytes = 0;
    return entry;
}

static void *wasm_runtime_malloc_budget(unsigned int size)
{
    if ((size_t) size > SIZE_MAX - sizeof(WasmBudgetHeader)) return NULL;
    size_t total = sizeof(WasmBudgetHeader) + (size_t) size;
    Budget *owner = wasm_runtime_state.budget;
    if (owner == NULL) {
        WasmBudgetHeader *header = malloc(total);
        if (header == NULL) return NULL;
        header->meta.budget = NULL;
        header->meta.usable = total;
        return header + 1;
    }
    WasmBudgetLedger *ledger = wasm_budget_ledger_find(owner, true);
    if (ledger == NULL || ledger->bytes >= TILEFINCH_WASM_RUNTIME_BYTES
        || total > TILEFINCH_WASM_RUNTIME_BYTES - ledger->bytes)
        return NULL;
    WasmBudgetHeader *header = budget_malloc_category(
        owner, BUDGET_CATEGORY_JAVASCRIPT, total);
    if (header == NULL) return NULL;
    size_t usable = budget_usable_size(header);
    if (usable > TILEFINCH_WASM_RUNTIME_BYTES - ledger->bytes) {
        budget_free(owner, header);
        return NULL;
    }
    header->meta.budget = owner;
    header->meta.usable = usable;
    ledger->bytes += usable;
    wasm_runtime_count(0, usable);
    return header + 1;
}

static void wasm_runtime_free_budget(void *memory)
{
    if (memory == NULL) return;
    WasmBudgetHeader *header = ((WasmBudgetHeader *) memory) - 1;
    Budget *owner = header->meta.budget;
    size_t usable = header->meta.usable;
    if (owner == NULL) {
        free(header);
        return;
    }
    WasmBudgetLedger *ledger = wasm_budget_ledger_find(owner, false);
    if (ledger != NULL) {
        ledger->bytes = ledger->bytes >= usable ? ledger->bytes - usable : 0;
    }
    wasm_runtime_count(usable, 0);
    budget_free(owner, header);
}

static void *wasm_runtime_realloc_budget(void *memory, unsigned int size)
{
    if (size == 0) {
        wasm_runtime_free_budget(memory);
        return NULL;
    }
    if (memory == NULL) return wasm_runtime_malloc_budget(size);
    if ((size_t) size > SIZE_MAX - sizeof(WasmBudgetHeader)) return NULL;
    size_t total = sizeof(WasmBudgetHeader) + (size_t) size;
    WasmBudgetHeader *header = ((WasmBudgetHeader *) memory) - 1;
    Budget *owner = header->meta.budget;
    if (owner == NULL) {
        WasmBudgetHeader *moved = realloc(header, total);
        if (moved == NULL) return NULL;
        moved->meta.budget = NULL;
        moved->meta.usable = total;
        return moved + 1;
    }
    size_t held = header->meta.usable;
    WasmBudgetLedger *ledger = wasm_budget_ledger_find(owner, true);
    if (ledger == NULL) return NULL;
    size_t base = ledger->bytes >= held ? ledger->bytes - held : 0;
    if (base >= TILEFINCH_WASM_RUNTIME_BYTES
        || total > TILEFINCH_WASM_RUNTIME_BYTES - base)
        return NULL;
    WasmBudgetHeader *moved = budget_realloc_category(
        owner, BUDGET_CATEGORY_JAVASCRIPT, header, total);
    if (moved == NULL) return NULL;
    size_t usable = budget_usable_size(moved);
    moved->meta.budget = owner;
    moved->meta.usable = usable;
    ledger->bytes = base + usable;
    wasm_runtime_count(held, usable);
    return moved + 1;
}
#else
typedef Budget *WasmBudgetScope;

static WasmBudgetScope wasm_runtime_push_budget(Budget *budget)
{
    (void) budget;
    return NULL;
}

static void wasm_runtime_pop_budget(WasmBudgetScope previous)
{
    (void) previous;
}

static void *wasm_runtime_malloc_budget(unsigned int size)
{
    if (wasm_runtime_state.bytes >= TILEFINCH_WASM_RUNTIME_BYTES
        || size > TILEFINCH_WASM_RUNTIME_BYTES - wasm_runtime_state.bytes)
        return NULL;
    void *memory = budget_malloc_category(
        wasm_runtime_state.budget, BUDGET_CATEGORY_JAVASCRIPT, size);
    if (memory == NULL) return NULL;
    size_t usable = budget_usable_size(memory);
    if (usable > TILEFINCH_WASM_RUNTIME_BYTES - wasm_runtime_state.bytes) {
        budget_free(wasm_runtime_state.budget, memory);
        return NULL;
    }
    wasm_runtime_count(0, usable);
    return memory;
}

static void wasm_runtime_free_budget(void *memory)
{
    if (memory == NULL) return;
    wasm_runtime_count(budget_usable_size(memory), 0);
    budget_free(wasm_runtime_state.budget, memory);
}

static void *wasm_runtime_realloc_budget(void *memory, unsigned int size)
{
    if (size == 0) {
        wasm_runtime_free_budget(memory);
        return NULL;
    }
    size_t held = memory != NULL ? budget_usable_size(memory) : 0;
    size_t base = wasm_runtime_state.bytes >= held
        ? wasm_runtime_state.bytes - held : 0;
    if (base >= TILEFINCH_WASM_RUNTIME_BYTES
        || size > TILEFINCH_WASM_RUNTIME_BYTES - base)
        return NULL;
    void *moved = budget_realloc_category(
        wasm_runtime_state.budget, BUDGET_CATEGORY_JAVASCRIPT, memory, size);
    if (moved != NULL) wasm_runtime_count(held, budget_usable_size(moved));
    return moved;
}
#endif

#ifdef TILEFINCH_WAMR_ALLOC_WITH_USAGE
static void *wasm_runtime_malloc_budget_usage(
    mem_alloc_usage_t usage, unsigned int size)
{
    void *memory = wasm_runtime_malloc_budget(size);
    if (memory != NULL && usage == Alloc_For_LinearMemory && size != 0)
        memset(memory, 0, (size_t) size);
    return memory;
}

static void *wasm_runtime_realloc_budget_usage(
    mem_alloc_usage_t usage, bool full_size_mmaped,
    void *memory, unsigned int size)
{
    (void) full_size_mmaped;
    size_t previous = 0;
    if (memory != NULL && usage == Alloc_For_LinearMemory) {
#ifdef TILEFINCH_HOST_VIEWS
        WasmBudgetHeader *header = ((WasmBudgetHeader *) memory) - 1;
        previous = header->meta.usable > sizeof(WasmBudgetHeader)
            ? header->meta.usable - sizeof(WasmBudgetHeader) : 0;
#else
        previous = budget_usable_size(memory);
#endif
    }
    void *moved = wasm_runtime_realloc_budget(memory, size);
    if (moved != NULL && usage == Alloc_For_LinearMemory
        && (size_t) size > previous) {
        memset((uint8_t *) moved + previous, 0, (size_t) size - previous);
    }
    return moved;
}

static void wasm_runtime_free_budget_usage(
    mem_alloc_usage_t usage, void *memory)
{
    (void) usage;
    wasm_runtime_free_budget(memory);
}
#endif

static void wasm_runtime_release_if_idle(void)
{
    if (!wasm_runtime_state.initialized
        || wasm_runtime_state.live_instances != 0
        || wasm_runtime_state.active_operations != 0) return;
#ifdef TILEFINCH_HOST_VIEWS
    wasm_runtime_state.budget = NULL;
#endif
    wasm_runtime_destroy();
#ifdef TILEFINCH_HOST_VIEWS
    free(wasm_runtime_state.ledgers);
#endif
    memset(&wasm_runtime_state, 0, sizeof(wasm_runtime_state));
}

static bool wasm_runtime_enter(Budget *budget, Budget **previous_budget_out)
{
    if (previous_budget_out != NULL) *previous_budget_out = NULL;
    if (budget == NULL) return false;
#if defined(TILEFINCH_HAVE_WAMR_COMPONENT)
    if (!wasm_component_load()) return false;
#endif
#ifndef TILEFINCH_HOST_VIEWS
    if (wasm_runtime_state.initialized
        && wasm_runtime_state.budget != budget) {
        /* The runtime was kept warm for another realm's Budget. Hand it
           over only once nothing of that realm remains live. */
        wasm_runtime_release_if_idle();
        if (wasm_runtime_state.initialized) return false;
    }
#endif
    if (!wasm_runtime_state.initialized) {
        RuntimeInitArgs arguments;
        memset(&arguments, 0, sizeof(arguments));
        arguments.mem_alloc_type = Alloc_With_Allocator;
#ifdef TILEFINCH_WAMR_ALLOC_WITH_USAGE
        arguments.mem_alloc_option.allocator.malloc_func =
            (void *) (uintptr_t) wasm_runtime_malloc_budget_usage;
        arguments.mem_alloc_option.allocator.realloc_func =
            (void *) (uintptr_t) wasm_runtime_realloc_budget_usage;
        arguments.mem_alloc_option.allocator.free_func =
            (void *) (uintptr_t) wasm_runtime_free_budget_usage;
#else
        arguments.mem_alloc_option.allocator.malloc_func =
            (void *) (uintptr_t) wasm_runtime_malloc_budget;
        arguments.mem_alloc_option.allocator.realloc_func =
            (void *) (uintptr_t) wasm_runtime_realloc_budget;
        arguments.mem_alloc_option.allocator.free_func =
            (void *) (uintptr_t) wasm_runtime_free_budget;
#endif
        arguments.running_mode = Mode_Interp;
#ifdef TILEFINCH_HOST_VIEWS
        /* Process-global runtime tables live outside any single context's
           Budget so sibling contexts can start and destroy in any order;
           every module, instance, exec env and linear memory charges its
           owning context's Budget. */
        wasm_runtime_state.budget = NULL;
#else
        wasm_runtime_state.budget = budget;
#endif
        if (!wasm_runtime_full_init(&arguments)) {
#ifdef TILEFINCH_HOST_VIEWS
            free(wasm_runtime_state.ledgers);
#endif
            memset(&wasm_runtime_state, 0, sizeof(wasm_runtime_state));
            return false;
        }
        wasm_runtime_set_log_level(WASM_LOG_LEVEL_ERROR);
        wasm_runtime_state.initialized = true;
    }
    if (wasm_runtime_state.active_operations == SIZE_MAX) {
        wasm_runtime_release_if_idle();
        return false;
    }
#ifdef TILEFINCH_HOST_VIEWS
    if (previous_budget_out != NULL)
        *previous_budget_out = wasm_runtime_state.budget;
    wasm_runtime_state.budget = budget;
#endif
    wasm_runtime_state.active_operations++;
    return true;
}

/* Operations and instance finalizers do not release an idle runtime
   themselves: a validate/compile/instantiate sequence within one task would
   otherwise initialize the runtime once per step. The realm releases it at
   task boundaries and teardown (js_wasm_release_idle_runtime). */
static void wasm_runtime_leave(Budget *previous_budget)
{
    if (wasm_runtime_state.active_operations != 0)
        wasm_runtime_state.active_operations--;
#ifdef TILEFINCH_HOST_VIEWS
    /* Restore the enclosing operation's budget (or the enclosing export
       call's pushed budget when the outermost operation exits) so nested
       cross-context validate/compile/instantiate never leave a stale
       Budget pointer active. */
    wasm_runtime_state.budget = wasm_runtime_state.active_operations == 0
        ? wasm_runtime_state.pushed_budget
        : previous_budget;
#else
    (void) previous_budget;
#endif
}

void js_wasm_release_idle_runtime(void)
{
    wasm_runtime_release_if_idle();
}

/* Release the native half of an instance: the WAMR instance (and with it the
   linear memory), its module, exec env, and the struct itself. Runs either
   from wasm_instance_destroy or, for a zombie, from the last aliasing
   buffer's free hook. */
static void wasm_instance_release_native(TilefinchWasmInstance *instance)
{
    if (instance->listed) {
        if (instance->previous_native != NULL)
            instance->previous_native->next_native = instance->next_native;
        else
            wasm_runtime_state.native_instances = instance->next_native;
        if (instance->next_native != NULL)
            instance->next_native->previous_native =
                instance->previous_native;
        if (wasm_runtime_state.native_instance_count != 0)
            wasm_runtime_state.native_instance_count--;
        instance->listed = false;
    }
    WasmBudgetScope previous_budget = wasm_runtime_push_budget(instance->budget);
    if (instance->execution != NULL)
        wasm_runtime_destroy_exec_env(instance->execution);
    if (instance->instance != NULL)
        wasm_runtime_deinstantiate(instance->instance);
    if (instance->module != NULL)
        wasm_runtime_unload(instance->module);
    wasm_runtime_pop_budget(previous_budget);
    budget_free(instance->budget, instance->module_bytes);
    Budget *budget = instance->budget;
    bool counted_live = instance->counted_live;
    bool owns_runtime_operation = instance->owns_runtime_operation;
    Budget *previous_runtime_budget = instance->previous_runtime_budget;
    budget_free(budget, instance);
    if (counted_live && wasm_runtime_state.live_instances != 0)
        wasm_runtime_state.live_instances--;
    if (owns_runtime_operation)
        wasm_runtime_leave(previous_runtime_budget);
}

static void wasm_instance_destroy(
    JSRuntime *runtime, TilefinchWasmInstance *instance)
{
    if (instance == NULL) return;
    if (runtime != NULL)
        JS_FreeValueRT(runtime, instance->memory_buffer);
    instance->memory_buffer = JS_UNDEFINED;
    if (runtime != NULL)
        JS_FreeValueRT(runtime, instance->memory_object);
    instance->memory_object = JS_UNDEFINED;
    if (runtime != NULL)
        JS_FreeValueRT(runtime, instance->pending_import_exception);
    instance->pending_import_exception = JS_UNDEFINED;
    for (uint32_t i = 0; i < instance->import_count; i++) {
        TilefinchWasmImport *imported = &instance->imports[i];
        if (imported->registered) {
            (void) wasm_runtime_unregister_natives(
                imported->module_name,
                &imported->symbol);
        }
        if (runtime != NULL)
            JS_FreeValueRT(runtime, imported->function);
    }
    budget_free(instance->budget, instance->imports);
    budget_free(instance->budget, instance->import_names);
    instance->imports = NULL;
    instance->import_names = NULL;
    instance->import_count = 0;
    budget_free(instance->budget, instance->exports);
    instance->exports = NULL;
    instance->export_count = 0;
    if (instance->alias_buffers != 0) {
        /* JavaScript still holds a view over the linear memory. No export
           can be reached any more (they retained this object), so only the
           memory must survive: keep the native instance until the last
           aliasing buffer is freed or detached. */
        instance->zombie = true;
        return;
    }
    wasm_instance_release_native(instance);
}

/* Free hook of every ArrayBuffer aliasing linear memory. QuickJS calls it
   when the buffer is garbage collected or detached; a zombie instance is
   released once no alias remains. */
static void wasm_memory_alias_free(JSRuntime *runtime, void *opaque, void *ptr)
{
    (void) runtime;
    /* Reject an empty/stale backing pointer before inspecting its owner.
       Keep this defensive even though detach retires the cleanup hook. */
    if (ptr == NULL) return;
    TilefinchWasmInstance *instance = opaque;
    if (instance == NULL) return;
    if (instance->alias_buffers != 0) instance->alias_buffers--;
    if (instance->zombie && instance->alias_buffers == 0)
        wasm_instance_release_native(instance);
}

/* Whether value is an attached ArrayBuffer over the linear memory of a live
   or zombie instance. Only the bridge creates such buffers, always over the
   instance's current base (or its empty sentinel), and detaches the old one
   before publishing a successor, so a data-pointer match identifies one. */
bool js_wasm_buffer_aliases_memory(JSContext *context, JSValueConst value)
{
    if (!JS_IsObject(value) || wasm_runtime_state.native_instance_count == 0)
        return false;
    size_t length = 0;
    uint8_t *data = JS_GetArrayBuffer(context, &length, value);
    if (data == NULL) {
        /* Not an ArrayBuffer, detached, or empty: none of them is an
           attached alias. Drop the class error the probe raised. */
        JSValue exception = JS_GetException(context);
        JS_FreeValue(context, exception);
        return false;
    }
    size_t remaining = wasm_runtime_state.native_instance_count;
    for (const TilefinchWasmInstance *at = wasm_runtime_state.native_instances;
         at != NULL && remaining != 0; at = at->next_native, remaining--) {
        if (at->alias_buffers == 0) continue;
        if (data == &at->empty_memory_sentinel
            || (at->memory_base != NULL && data == at->memory_base))
            return true;
    }
    return false;
}

/* ArrayBuffer.prototype.transfer and transferToFixedLength, guarded. A
   WebAssembly.Memory buffer has a detach key, so script cannot transfer it
   (TypeError). The engine's transfer would otherwise move the alias into a
   new ArrayBuffer the bridge does not know, which no refresh can detach:
   once growth moves the memory (it does on the PSP), that buffer reads and
   writes freed native heap. Anything else goes to the realm's own
   intrinsic, held as function data. */
static JSValue wasm_guarded_buffer_transfer(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv, int magic, JSValue *function_data)
{
    (void) magic;
    if (js_wasm_buffer_aliases_memory(context, this_value)) {
        return JS_ThrowTypeError(
            context, "a WebAssembly.Memory buffer cannot be transferred");
    }
    return JS_Call(context, function_data[0], this_value, argc, argv);
}

bool js_wasm_guard_buffer_transfer(JSContext *realm)
{
    static const char *const names[] = {
        "transfer", "transferToFixedLength"
    };
    /* The realm's intrinsic prototype, reached from a fresh buffer rather
       than through its global, which a frame's parent may already have
       written to. */
    JSValue probe = JS_NewArrayBufferCopy(realm, NULL, 0);
    if (JS_IsException(probe)) return false;
    JSValue prototype = JS_GetPrototype(realm, probe);
    JS_FreeValue(realm, probe);
    if (JS_IsException(prototype)) return false;
    bool ok = JS_IsObject(prototype);
    for (size_t i = 0; ok && i < sizeof(names) / sizeof(names[0]); i++) {
        JSValue original = JS_GetPropertyStr(realm, prototype, names[i]);
        if (JS_IsException(original)) { ok = false; break; }
        if (!JS_IsFunction(realm, original)) {
            JS_FreeValue(realm, original);
            continue;
        }
        JSValue guarded = JS_NewCFunctionData(
            realm, wasm_guarded_buffer_transfer, 0, (int) i, 1, &original);
        JS_FreeValue(realm, original);
        ok = !JS_IsException(guarded)
            && js_rt_define_prop_flags(
                   realm, guarded, "name", JS_NewString(realm, names[i]),
                   JS_PROP_CONFIGURABLE | JS_PROP_THROW) > 0
            && js_rt_define_prop_flags(
                   realm, prototype, names[i], JS_DupValue(realm, guarded),
                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE
                       | JS_PROP_THROW) > 0;
        JS_FreeValue(realm, guarded);
    }
    JS_FreeValue(realm, prototype);
    return ok;
}

#ifdef TILEFINCH_TEST_FAULTS
/* Host-only probe of the static free hook; it holds no state. Fault
   switches live in tilefinch_test_faults(). */
bool js_wasm_test_alias_release_accounting(void)
{
    TilefinchWasmInstance owner;
    memset(&owner, 0, sizeof(owner));
    owner.alias_buffers = 2;
    wasm_memory_alias_free(NULL, &owner, &owner.empty_memory_sentinel);
    wasm_memory_alias_free(NULL, &owner, NULL);
    return owner.alias_buffers == 1;
}
#endif

static void wasm_instance_finalizer(JSRuntime *runtime, JSValue value)
{
    TilefinchWasmInstance *instance =
        JS_GetOpaque(value, wasm_instance_class_id);
    wasm_instance_destroy(runtime, instance);
}

static void wasm_instance_mark(
    JSRuntime *runtime, JSValueConst value, JS_MarkFunc *mark)
{
    TilefinchWasmInstance *instance =
        JS_GetOpaque(value, wasm_instance_class_id);
    if (instance != NULL)
        JS_MarkValue(runtime, instance->memory_buffer, mark);
    if (instance != NULL)
        JS_MarkValue(runtime, instance->memory_object, mark);
    if (instance != NULL)
        JS_MarkValue(runtime, instance->pending_import_exception, mark);
    if (instance != NULL) {
        for (uint32_t i = 0; i < instance->import_count; i++)
            JS_MarkValue(runtime, instance->imports[i].function, mark);
    }
}

static const JSClassDef wasm_instance_class = {
    .class_name = "WebAssembly.Instance",
    .finalizer = wasm_instance_finalizer,
    .gc_mark = wasm_instance_mark
};

static void wasm_module_finalizer(JSRuntime *runtime, JSValue value)
{
    (void) runtime;
    TilefinchWasmModule *module = JS_GetOpaque(value, wasm_module_class_id);
    if (module == NULL) return;
    budget_free(module->budget, module->descriptors);
    budget_free(module->budget, module->descriptor_names);
    budget_free(module->budget, module->bytes);
    budget_free(module->budget, module);
}

static const JSClassDef wasm_module_class = {
    .class_name = "WebAssembly.Module",
    .finalizer = wasm_module_finalizer
};

bool js_wasm_runtime_init(JSRuntime *runtime)
{
    if (runtime == NULL) return false;
    if (wasm_instance_class_id == 0) {
        JS_NewClassID(&wasm_instance_class_id);
    }
    if (wasm_module_class_id == 0) {
        JS_NewClassID(&wasm_module_class_id);
    }
    return wasm_instance_class_id != 0 && wasm_module_class_id != 0
        && JS_NewClass(runtime, wasm_instance_class_id,
                       &wasm_instance_class) >= 0
        && JS_NewClass(runtime, wasm_module_class_id,
                       &wasm_module_class) >= 0;
}

static bool wasm_buffer_source(
    JSContext *context, JSValueConst value,
    const uint8_t **bytes, size_t *length, JSValue *owner)
{
    *bytes = JS_GetArrayBuffer(context, length, value);
    *owner = JS_UNDEFINED;
    if (*bytes != NULL) return true;
    JSValue exception = JS_GetException(context);
    JS_FreeValue(context, exception);
    size_t offset = 0;
    size_t view_length = 0;
    size_t element_bytes = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(
        context, value, &offset, &view_length, &element_bytes);
    (void) element_bytes;
    if (JS_IsException(buffer)) return false;
    size_t buffer_length = 0;
    uint8_t *buffer_bytes = JS_GetArrayBuffer(
        context, &buffer_length, buffer);
    if (buffer_bytes == NULL || offset > buffer_length
        || view_length > buffer_length - offset) {
        JS_FreeValue(context, buffer);
        return false;
    }
    *bytes = buffer_bytes + offset;
    *length = view_length;
    *owner = buffer;
    return true;
}

JSValue js_wasm_snapshot_source(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "WebAssembly source is required");
    const uint8_t *source = NULL;
    size_t source_length = 0;
    JSValue source_owner = JS_UNDEFINED;
    if (!wasm_buffer_source(
            context, argv[0], &source, &source_length, &source_owner)) {
        return JS_ThrowTypeError(
            context, "WebAssembly source must be an ArrayBuffer or view");
    }
    if (source_length > TILEFINCH_WASM_MODULE_BYTES) {
        JS_FreeValue(context, source_owner);
        return JS_ThrowRangeError(
            context, "WebAssembly module exceeds Tilefinch limits");
    }
    JSValue snapshot = JS_NewArrayBufferCopy(
        context, source, source_length);
    JS_FreeValue(context, source_owner);
    return snapshot;
}

static JSValue wasm_throw_runtime(
    JSContext *context, const char *prefix, const char *detail)
{
    return JS_ThrowInternalError(
        context, "%s%s%s", prefix,
        detail != NULL && detail[0] != '\0' ? ": " : "",
        detail == NULL ? "" : detail);
}

static JSValue wasm_throw_tagged(
    JSContext *context, const char *prefix, const char *detail,
    const char *marker)
{
    char message[256];
    snprintf(
        message, sizeof(message), "%s%s%s", prefix,
        detail != NULL && detail[0] != '\0' ? ": " : "",
        detail == NULL ? "" : detail);
    JSValue error = JS_NewError(context);
    if (JS_IsException(error)) return JS_EXCEPTION;
    if (js_rt_define_field(
            context, error, "message", JS_NewString(context, message)) < 0
        || JS_DefinePropertyValueStr(
               context, error, marker,
               JS_NewBool(context, true), 0) < 0) {
        JS_FreeValue(context, error);
        return JS_EXCEPTION;
    }
    return JS_Throw(context, error);
}

static JSValue wasm_throw_execution_runtime(
    JSContext *context, const char *prefix, const char *detail)
{
    return wasm_throw_tagged(
        context, prefix, detail, "__tilefinchWasmRuntimeTrap");
}

static JSValue wasm_throw_link(
    JSContext *context, const char *prefix, const char *detail)
{
    return wasm_throw_tagged(
        context, prefix, detail, "__tilefinchWasmLinkError");
}

static bool wasm_memory_extent(
    wasm_memory_inst_t memory, size_t *bytes)
{
    if (memory == NULL || bytes == NULL) return false;
    uint64_t pages = wasm_memory_get_cur_page_count(memory);
    uint64_t page_bytes = wasm_memory_get_bytes_per_page(memory);
    if (page_bytes == 0 || pages > TILEFINCH_WASM_MAX_MEMORY_PAGES
        || pages > SIZE_MAX / page_bytes
        || pages * page_bytes
               > (uint64_t) TILEFINCH_WASM_MAX_MEMORY_PAGES * 65536u) {
        return false;
    }
    *bytes = (size_t) (pages * page_bytes);
    return true;
}

/* memory.buffer is an ArrayBuffer that aliases WAMR's linear memory: no copy
   is made in either direction, so JavaScript stores are visible to the next
   wasm instruction and wasm stores are visible to JavaScript immediately,
   including inside import callbacks. Growth moves the memory; every
   wasm<->JavaScript transition therefore refreshes the alias, detaching the
   stale buffer (its views become empty, as the specification requires after
   grow) and publishing a fresh one on the memory object. */
static JSValue wasm_memory_alias_buffer(
    JSContext *context, TilefinchWasmInstance *instance,
    uint8_t *base, size_t bytes)
{
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->refuse_next_wasm_alias) {
        tilefinch_test_faults()->refuse_next_wasm_alias = false;
        return JS_ThrowOutOfMemory(context);
    }
#endif
    if ((base == NULL && bytes != 0) || instance->alias_buffers == SIZE_MAX)
        return JS_ThrowInternalError(context, "WebAssembly memory aliases");
    JSValue buffer = JS_NewArrayBuffer(
        context, base != NULL ? base : &instance->empty_memory_sentinel,
        bytes, wasm_memory_alias_free, instance, false);
    if (JS_IsException(buffer)) return buffer;
    instance->alias_buffers++;
    instance->memory_base = base;
    instance->memory_bytes = bytes;
    instance->memory_needs_refresh = false;
    return buffer;
}

static bool wasm_memory_refresh(
    JSContext *context, TilefinchWasmInstance *instance, bool force)
{
    if (instance->exported_memory == NULL) return true;
    size_t native_bytes = 0;
    if (!wasm_memory_extent(instance->exported_memory, &native_bytes)) {
        if (!JS_IsUndefined(instance->memory_buffer))
            JS_DetachArrayBuffer(context, instance->memory_buffer);
        instance->memory_needs_refresh = true;
        JS_ThrowRangeError(
            context, "WebAssembly memory growth exceeds Tilefinch limits");
        return false;
    }
    uint8_t *base = wasm_memory_get_base_address(instance->exported_memory);
    if (JS_IsUndefined(instance->memory_buffer)) {
        instance->memory_base = base;
        instance->memory_bytes = native_bytes;
        return true;
    }
    /* memory.grow() always publishes a new buffer, even when the memory did
       not move; wasm-initiated growth is detected by the moved base/extent. */
    if (!force && !instance->memory_needs_refresh
        && base == instance->memory_base
        && native_bytes == instance->memory_bytes)
        return true;
    /* Native growth has already invalidated the old address. Detachment
       cannot depend on successfully allocating its replacement. */
    JS_DetachArrayBuffer(context, instance->memory_buffer);
    instance->memory_needs_refresh = true;
    JSValue replacement = wasm_memory_alias_buffer(
        context, instance, base, native_bytes);
    if (JS_IsException(replacement)) return false;
    JS_FreeValue(context, instance->memory_buffer);
    instance->memory_buffer = JS_DupValue(context, replacement);
    if (!JS_IsUndefined(instance->memory_object)
        && js_rt_define_field(
               context, instance->memory_object, "buffer",
               JS_DupValue(context, replacement)) < 0) {
        instance->memory_needs_refresh = true;
        JS_FreeValue(context, replacement);
        return false;
    }
    JS_FreeValue(context, replacement);
    return true;
}

static JSValue js_wasm_call_export(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv, int magic, JSValue *function_data)
{
    (void) this_value;
    (void) magic;
    TilefinchWasmInstance *instance = JS_GetOpaque2(
        context, function_data[0], wasm_instance_class_id);
    if (instance == NULL) return JS_EXCEPTION;
    int32_t export_index = -1;
    if (JS_ToInt32(context, &export_index, function_data[1]) < 0)
        return JS_EXCEPTION;
    if (instance->exports == NULL || export_index < 0
        || (uint32_t) export_index >= instance->export_count
        || instance->exports[export_index].function == NULL) {
        return wasm_throw_execution_runtime(
            context, "missing WebAssembly export", NULL);
    }
    const TilefinchWasmExport *exported = &instance->exports[export_index];
    wasm_function_inst_t function = exported->function;
    bool trace = wasm_trace_enabled();
    uint64_t trace_started_us = trace
        ? tilefinch_platform_monotonic_time_us() : 0;
    if (trace) {
        fprintf(stderr, "tilefinch-wasm: call export=%s argc=%d\n",
                exported->name, argc);
    }
    if (!wasm_task_checkpoint(context)) return JS_EXCEPTION;
    /* No copy in either direction: the alias only needs to follow a memory
       that wasm grew (and therefore moved) since the last transition. */
    if (!wasm_memory_refresh(context, instance, false))
        return JS_EXCEPTION;

    uint32_t parameter_count = exported->parameter_count;
    uint32_t result_count = exported->result_count;
    const wasm_valkind_t *parameter_types = exported->parameter_types;
    const wasm_valkind_t *result_types = exported->result_types;
    wasm_val_t arguments[TILEFINCH_WASM_MAX_ARGUMENTS];
    wasm_val_t results[TILEFINCH_WASM_MAX_RESULTS];
    memset(arguments, 0, sizeof(arguments));
    memset(results, 0, sizeof(results));
    for (uint32_t i = 0; i < parameter_count; i++) {
        JSValueConst input = i < (uint32_t) argc ? argv[i] : JS_UNDEFINED;
        arguments[i].kind = parameter_types[i];
        if (parameter_types[i] == WASM_I32) {
            if (JS_ToInt32(context, &arguments[i].of.i32, input) < 0)
                return JS_EXCEPTION;
        } else if (parameter_types[i] == WASM_I64) {
            if (JS_ToBigInt64(context, &arguments[i].of.i64, input) < 0)
                return JS_EXCEPTION;
        } else if (parameter_types[i] == WASM_F32) {
            double number = 0;
            if (JS_ToFloat64(context, &number, input) < 0)
                return JS_EXCEPTION;
            arguments[i].of.f32 = (float) number;
        } else if (parameter_types[i] == WASM_F64) {
            if (JS_ToFloat64(context, &arguments[i].of.f64, input) < 0)
                return JS_EXCEPTION;
        } else {
            return JS_ThrowTypeError(
                context, "unsupported WebAssembly argument type");
        }
    }
    for (uint32_t i = 0; i < result_count; i++)
        results[i].kind = result_types[i];
    if (!wasm_task_checkpoint(context)) return JS_EXCEPTION;
    /* WAMR stores a trap on the instance. It is state for the just-finished
       invocation, not a permanent poison bit for every later export call. */
    wasm_runtime_set_exception(instance->instance, NULL);
    if (instance->call_depth == 0) {
        wasm_runtime_set_instruction_count_limit(
            instance->execution, TILEFINCH_WASM_INSTRUCTION_LIMIT);
    }
    if (instance->call_depth >= TILEFINCH_WASM_MAX_CALL_DEPTH)
        return wasm_throw_execution_runtime(
            context, "WebAssembly re-entrancy limit", NULL);
    JSContext *previous_context = instance->active_context;
    WasmBudgetScope previous_budget = wasm_runtime_push_budget(instance->budget);
    instance->active_context = context;
    instance->call_depth++;
    bool called = wasm_runtime_call_wasm_a(
            instance->execution, function, result_count, results,
            parameter_count, arguments);
    instance->call_depth--;
    instance->active_context = previous_context;
    wasm_runtime_pop_budget(previous_budget);
    if (trace) {
        fprintf(stderr,
                "tilefinch-wasm: return export=%s called=%u elapsed-us=%llu\n",
                exported->name, called ? 1u : 0u,
                (unsigned long long)
                    (tilefinch_platform_monotonic_time_us()
                     - trace_started_us));
    }
    if (!wasm_memory_refresh(context, instance, false)) {
        JS_FreeValue(context, instance->pending_import_exception);
        instance->pending_import_exception = JS_UNDEFINED;
        wasm_runtime_set_exception(instance->instance, NULL);
        return JS_EXCEPTION;
    }
    if (!wasm_task_checkpoint(context)) {
        JS_FreeValue(context, instance->pending_import_exception);
        instance->pending_import_exception = JS_UNDEFINED;
        wasm_runtime_set_exception(instance->instance, NULL);
        return JS_EXCEPTION;
    }
    if (!called) {
        if (!JS_IsUndefined(instance->pending_import_exception)) {
            JSValue exception = instance->pending_import_exception;
            instance->pending_import_exception = JS_UNDEFINED;
            wasm_runtime_set_exception(instance->instance, NULL);
            return JS_Throw(context, exception);
        }
        const char *exception = wasm_runtime_get_exception(instance->instance);
        JSValue error = wasm_throw_execution_runtime(
            context, "WebAssembly execution failed", exception);
        wasm_runtime_set_exception(instance->instance, NULL);
        return error;
    }
    wasm_runtime_set_exception(instance->instance, NULL);
    if (result_count == 0) return JS_UNDEFINED;
    JSValue converted[TILEFINCH_WASM_MAX_RESULTS];
    for (uint32_t i = 0; i < result_count; i++) {
        if (results[i].kind == WASM_I32)
            converted[i] = JS_NewInt32(context, results[i].of.i32);
        else if (results[i].kind == WASM_I64)
            converted[i] = JS_NewBigInt64(context, results[i].of.i64);
        else if (results[i].kind == WASM_F32)
            converted[i] = JS_NewFloat64(context, results[i].of.f32);
        else if (results[i].kind == WASM_F64)
            converted[i] = JS_NewFloat64(context, results[i].of.f64);
        else {
            for (uint32_t j = 0; j < i; j++)
                JS_FreeValue(context, converted[j]);
            return JS_ThrowTypeError(
                context, "unsupported WebAssembly result type");
        }
        if (JS_IsException(converted[i])) {
            for (uint32_t j = 0; j < i; j++)
                JS_FreeValue(context, converted[j]);
            return JS_EXCEPTION;
        }
    }
    if (result_count == 1) return converted[0];
    JSValue array = JS_NewArray(context);
    if (JS_IsException(array)) {
        for (uint32_t i = 0; i < result_count; i++)
            JS_FreeValue(context, converted[i]);
        return JS_EXCEPTION;
    }
    for (uint32_t i = 0; i < result_count; i++) {
        if (js_rt_define_index(context, array, i, converted[i]) < 0) {
            for (uint32_t j = i + 1; j < result_count; j++)
                JS_FreeValue(context, converted[j]);
            JS_FreeValue(context, array);
            return JS_EXCEPTION;
        }
    }
    return array;
}

static JSValue wasm_memory_export(
    JSContext *context, TilefinchWasmInstance *instance,
    JSValueConst instance_object, const char *name)
{
    wasm_memory_inst_t memory = wasm_runtime_lookup_memory(
        instance->instance, name);
    if (memory == NULL) return JS_UNDEFINED;
    if (instance->exported_memory == memory
        && !JS_IsUndefined(instance->memory_object)) {
        return JS_DupValue(context, instance->memory_object);
    }
    size_t bytes = 0;
    if (!wasm_memory_extent(memory, &bytes))
        return JS_ThrowRangeError(context, "WebAssembly memory is too large");
    if (instance->exported_memory != NULL
        && instance->exported_memory != memory) {
        return JS_ThrowRangeError(
            context, "multiple WebAssembly memories are not supported");
    }
    JSValue memory_object = JS_NewObject(context);
    JSValue buffer = JS_IsUndefined(instance->memory_buffer)
        ? wasm_memory_alias_buffer(
              context, instance, wasm_memory_get_base_address(memory), bytes)
        : JS_DupValue(context, instance->memory_buffer);
    JSValue retained = instance->exported_memory == NULL
        ? JS_DupValue(context, buffer) : JS_UNDEFINED;
    if (JS_IsException(memory_object) || JS_IsException(buffer)) {
        JS_FreeValue(context, memory_object);
        JS_FreeValue(context, buffer);
        JS_FreeValue(context, retained);
        return JS_EXCEPTION;
    }
    if (js_rt_define_field(context, memory_object, "buffer", buffer) < 0) {
        JS_FreeValue(context, retained);
        JS_FreeValue(context, memory_object);
        return JS_EXCEPTION;
    }
    if (instance->exported_memory == NULL) {
        instance->exported_memory = memory;
        instance->memory_bytes = bytes;
        instance->memory_buffer = retained;
        instance->memory_object = JS_DupValue(context, memory_object);
    }
    if (JS_DefinePropertyValueStr(
            context, memory_object, "__tilefinchWasmMemory",
            JS_NewBool(context, true), 0) < 0) {
        JS_FreeValue(context, memory_object);
        return JS_EXCEPTION;
    }
    if (JS_DefinePropertyValueStr(
            context, memory_object, "__tilefinchWasmInstance",
            JS_DupValue(context, instance_object), 0) < 0) {
        JS_FreeValue(context, memory_object);
        return JS_EXCEPTION;
    }
    return memory_object;
}

static const char *wasm_global_type_name(wasm_valkind_t kind)
{
    switch (kind) {
    case WASM_I32: return "i32";
    case WASM_I64: return "i64";
    case WASM_F32: return "f32";
    case WASM_F64: return "f64";
    default: return NULL;
    }
}

/* An exported global, from the instance's small cache when recently used:
   WAMR resolves exports by comparing names across the export table, and a
   game may read a global every frame. Global storage lives as long as the
   instance, so a cached entry stays valid. */
static bool wasm_instance_export_global(TilefinchWasmInstance *instance,
                                        const char *name,
                                        wasm_global_inst_t *global)
{
    enum { CACHE_SLOTS = sizeof(instance->global_cache)
                         / sizeof(instance->global_cache[0]) };
    size_t length = strlen(name);
    for (uint8_t at = 0; at < instance->global_cache_count; at++) {
        if (strcmp(instance->global_cache[at].name, name) == 0) {
            *global = instance->global_cache[at].global;
            return true;
        }
    }
    if (!wasm_runtime_get_export_global_inst(
            instance->instance, name, global)) return false;
    if (length < sizeof(instance->global_cache[0].name)
        && global->global_data != NULL) {
        uint8_t slot = instance->global_cache_count < CACHE_SLOTS
            ? instance->global_cache_count++
            : (uint8_t) (instance->global_cache_next++ % CACHE_SLOTS);
        memcpy(instance->global_cache[slot].name, name, length + 1u);
        instance->global_cache[slot].global = *global;
    }
    return true;
}

static JSValue wasm_global_export(
    JSContext *context, TilefinchWasmInstance *instance,
    JSValueConst instance_object, const char *name)
{
    wasm_global_inst_t global;
    memset(&global, 0, sizeof(global));
    if (!wasm_runtime_get_export_global_inst(
            instance->instance, name, &global)) return JS_UNDEFINED;
    const char *type = wasm_global_type_name(global.kind);
    if (type == NULL || global.global_data == NULL) {
        return JS_ThrowTypeError(
            context, "unsupported WebAssembly global type");
    }
    JSValue object = JS_NewObject(context);
    if (JS_IsException(object)) return JS_EXCEPTION;
    bool okay = js_rt_define_prop_flags(
            context, object, "__tilefinchWasmGlobal",
            JS_NewBool(context, true), 0) >= 0
        && js_rt_define_prop_flags(
            context, object, "__tilefinchWasmInstance",
            JS_DupValue(context, instance_object), 0) >= 0
        && js_rt_define_prop_flags(
            context, object, "__tilefinchWasmName",
            JS_NewString(context, name), 0) >= 0
        && js_rt_define_prop_flags(
            context, object, "__tilefinchWasmType",
            JS_NewString(context, type), 0) >= 0
        && js_rt_define_prop_flags(
            context, object, "__tilefinchWasmMutable",
            JS_NewBool(context, global.is_mutable), 0) >= 0;
    if (!okay) {
        JS_FreeValue(context, object);
        return JS_EXCEPTION;
    }
    return object;
}

JSValue js_wasm_global_get(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2)
        return JS_ThrowTypeError(context, "WebAssembly.Global expected");
    const char *name = JS_ToCString(context, argv[1]);
    if (name == NULL) return JS_EXCEPTION;
    TilefinchWasmInstance *instance = JS_GetOpaque2(
        context, argv[0], wasm_instance_class_id);
    if (instance == NULL) {
        JS_FreeCString(context, name);
        return JS_EXCEPTION;
    }
    wasm_global_inst_t global;
    memset(&global, 0, sizeof(global));
    bool found = wasm_instance_export_global(instance, name, &global);
    JS_FreeCString(context, name);
    if (!found || global.global_data == NULL)
        return JS_ThrowTypeError(context, "WebAssembly.Global expected");
    if (global.kind == WASM_I32) {
        int32_t value = 0;
        memcpy(&value, global.global_data, sizeof(value));
        return JS_NewInt32(context, value);
    }
    if (global.kind == WASM_I64) {
        int64_t value = 0;
        memcpy(&value, global.global_data, sizeof(value));
        return JS_NewBigInt64(context, value);
    }
    if (global.kind == WASM_F32) {
        float value = 0;
        memcpy(&value, global.global_data, sizeof(value));
        return JS_NewFloat64(context, value);
    }
    if (global.kind == WASM_F64) {
        double value = 0;
        memcpy(&value, global.global_data, sizeof(value));
        return JS_NewFloat64(context, value);
    }
    return JS_ThrowTypeError(context, "unsupported WebAssembly global type");
}

JSValue js_wasm_global_set(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 3)
        return JS_ThrowTypeError(context, "WebAssembly.Global expected");
    const char *name = JS_ToCString(context, argv[1]);
    if (name == NULL) return JS_EXCEPTION;
    TilefinchWasmInstance *instance = JS_GetOpaque2(
        context, argv[0], wasm_instance_class_id);
    if (instance == NULL) {
        JS_FreeCString(context, name);
        return JS_EXCEPTION;
    }
    wasm_global_inst_t before;
    memset(&before, 0, sizeof(before));
    if (!wasm_instance_export_global(instance, name, &before)
        || before.global_data == NULL) {
        JS_FreeCString(context, name);
        return JS_ThrowTypeError(context, "WebAssembly.Global expected");
    }
    if (!before.is_mutable) {
        JS_FreeCString(context, name);
        return JS_ThrowTypeError(context, "WebAssembly.Global is immutable");
    }
    wasm_val_t value;
    memset(&value, 0, sizeof(value));
    value.kind = before.kind;
    int converted = -1;
    if (before.kind == WASM_I32)
        converted = JS_ToInt32(context, &value.of.i32, argv[2]);
    else if (before.kind == WASM_I64)
        converted = JS_ToBigInt64(context, &value.of.i64, argv[2]);
    else if (before.kind == WASM_F32) {
        double number = 0;
        converted = JS_ToFloat64(context, &number, argv[2]);
        value.of.f32 = (float) number;
    } else if (before.kind == WASM_F64)
        converted = JS_ToFloat64(context, &value.of.f64, argv[2]);
    else {
        JS_FreeCString(context, name);
        return JS_ThrowTypeError(
            context, "unsupported WebAssembly global type");
    }
    if (converted < 0) {
        JS_FreeCString(context, name);
        return JS_EXCEPTION;
    }

    /* Numeric coercion above can run author code. Re-resolve the opaque
       instance and its exported global only after that code has returned. */
    instance = JS_GetOpaque2(context, argv[0], wasm_instance_class_id);
    wasm_global_inst_t after;
    memset(&after, 0, sizeof(after));
    if (instance == NULL
        || !wasm_instance_export_global(instance, name, &after)
        || after.global_data == NULL || !after.is_mutable
        || after.kind != value.kind) {
        JS_FreeCString(context, name);
        if (instance == NULL) return JS_EXCEPTION;
        return JS_ThrowTypeError(context, "WebAssembly.Global is unavailable");
    }
    JS_FreeCString(context, name);
    switch (value.kind) {
    case WASM_I32:
        memcpy(after.global_data, &value.of.i32, sizeof(value.of.i32));
        break;
    case WASM_I64:
        memcpy(after.global_data, &value.of.i64, sizeof(value.of.i64));
        break;
    case WASM_F32:
        memcpy(after.global_data, &value.of.f32, sizeof(value.of.f32));
        break;
    case WASM_F64:
        memcpy(after.global_data, &value.of.f64, sizeof(value.of.f64));
        break;
    default:
        return JS_ThrowTypeError(
            context, "unsupported WebAssembly global type");
    }
    return JS_UNDEFINED;
}

JSValue js_wasm_memory_grow(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2)
        return JS_ThrowTypeError(context, "WebAssembly.Memory expected");
    TilefinchWasmInstance *instance = JS_GetOpaque2(
        context, argv[0], wasm_instance_class_id);
    if (instance == NULL) return JS_EXCEPTION;
    if (instance->exported_memory == NULL)
        return JS_ThrowTypeError(context, "WebAssembly.Memory expected");
    uint32_t delta = 0;
    if (JS_ToUint32(context, &delta, argv[1]) < 0) return JS_EXCEPTION;
    size_t old_bytes = 0;
    if (!wasm_memory_extent(instance->exported_memory, &old_bytes))
        return JS_ThrowRangeError(context, "WebAssembly memory is too large");
    uint32_t old_pages = (uint32_t) (old_bytes / 65536u);
    if (wasm_trace_enabled()) {
        fprintf(stderr,
                "tilefinch-wasm: memory grow current=%lu max=%llu delta=%lu\n",
                (unsigned long) old_pages,
                (unsigned long long) wasm_memory_get_max_page_count(
                    instance->exported_memory),
                (unsigned long) delta);
    }
    if (delta > TILEFINCH_WASM_MAX_MEMORY_PAGES - old_pages)
        return JS_ThrowRangeError(context, "WebAssembly memory limit exceeded");
    if (delta != 0) {
        WasmBudgetScope previous_budget =
            wasm_runtime_push_budget(instance->budget);
        bool enlarged = wasm_memory_enlarge(instance->exported_memory, delta);
        wasm_runtime_pop_budget(previous_budget);
        if (!enlarged) {
            const char *detail = wasm_runtime_get_exception(instance->instance);
            return JS_ThrowRangeError(
                context, "WebAssembly memory grow failed%s%s",
                detail != NULL && detail[0] != '\0' ? ": " : "",
                detail == NULL ? "" : detail);
        }
    }
    if (!wasm_memory_refresh(context, instance, true))
        return JS_EXCEPTION;
    return JS_NewUint32(context, old_pages);
}

JSValue js_wasm_available(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    if (wasm_trace_enabled())
        fprintf(stderr, "tilefinch-wasm: namespace requested\n");
#if defined(TILEFINCH_HAVE_WAMR_COMPONENT)
    if (!wasm_component_load()) return JS_NewBool(context, false);
#endif
    return JS_NewBool(context, true);
}

/* WAMR may retain or rewrite portions of the input while loading it.  Always
   validate a private Budget-owned copy, then discard it before returning to
   author code.  This also makes ArrayBuffer mutation during later module use
   irrelevant and keeps the validation allocation explicitly bounded. */
/* Capture the module's import/export descriptors from an inspection load.
   Returns false only on allocation failure; a module beyond the descriptor
   limits leaves the cache unset so reflection reports the limit. */
static bool wasm_module_cache_descriptors(
    TilefinchWasmModule *module, wasm_module_t loaded)
{
    int32_t import_count = wasm_runtime_get_import_count(loaded);
    int32_t export_count = wasm_runtime_get_export_count(loaded);
    if (import_count < 0 || export_count < 0
        || import_count > (int32_t) TILEFINCH_WASM_MAX_IMPORTS
        || export_count > (int32_t) TILEFINCH_WASM_MAX_EXPORTS) return true;
    size_t total = (size_t) import_count + (size_t) export_count;
    size_t name_bytes = 1u;
    for (int32_t i = 0; i < import_count; i++) {
        wasm_import_t imported;
        memset(&imported, 0, sizeof(imported));
        wasm_runtime_get_import_type(loaded, i, &imported);
        if (imported.module_name == NULL || imported.name == NULL) return true;
        name_bytes += strlen(imported.module_name) + 1u
            + strlen(imported.name) + 1u;
    }
    for (int32_t i = 0; i < export_count; i++) {
        wasm_export_t exported;
        memset(&exported, 0, sizeof(exported));
        wasm_runtime_get_export_type(loaded, i, &exported);
        if (exported.name == NULL) return true;
        name_bytes += strlen(exported.name) + 1u;
    }
    if (name_bytes > 2u * TILEFINCH_WASM_MAX_IMPORT_NAME_BYTES) return true;
    TilefinchWasmDescriptor *descriptors = total == 0 ? NULL
        : budget_calloc_category(
              module->budget, BUDGET_CATEGORY_JAVASCRIPT, total,
              sizeof(*descriptors));
    char *names = budget_malloc_category(
        module->budget, BUDGET_CATEGORY_JAVASCRIPT, name_bytes);
    if ((total != 0 && descriptors == NULL) || names == NULL) {
        budget_free(module->budget, descriptors);
        budget_free(module->budget, names);
        return false;
    }
    char *at = names;
    for (int32_t i = 0; i < import_count; i++) {
        wasm_import_t imported;
        memset(&imported, 0, sizeof(imported));
        wasm_runtime_get_import_type(loaded, i, &imported);
        size_t module_length = strlen(imported.module_name) + 1u;
        size_t length = strlen(imported.name) + 1u;
        memcpy(at, imported.module_name, module_length);
        descriptors[i].module_name = at;
        at += module_length;
        memcpy(at, imported.name, length);
        descriptors[i].name = at;
        at += length;
        descriptors[i].kind = (uint8_t) imported.kind;
    }
    for (int32_t i = 0; i < export_count; i++) {
        wasm_export_t exported;
        memset(&exported, 0, sizeof(exported));
        wasm_runtime_get_export_type(loaded, i, &exported);
        size_t length = strlen(exported.name) + 1u;
        memcpy(at, exported.name, length);
        descriptors[import_count + i].name = at;
        at += length;
        descriptors[import_count + i].kind = (uint8_t) exported.kind;
    }
    module->descriptors = descriptors;
    module->descriptor_names = names;
    module->import_count = (uint32_t) import_count;
    module->export_count = (uint32_t) export_count;
    module->descriptors_ready = true;
    return true;
}

/* Validate a BufferSource. With `cache` set, the validating load also
   records the module's descriptors for later reflection. */
static int wasm_validate_source(
    JSContext *context, JSValueConst source_value, bool oversize_is_error,
    const uint8_t **source_out, size_t *source_length_out,
    JSValue *source_owner_out, char *error, size_t error_capacity,
    TilefinchWasmModule *cache)
{
    const uint8_t *source = NULL;
    size_t source_length = 0;
    JSValue source_owner = JS_UNDEFINED;
    if (!wasm_buffer_source(
            context, source_value, &source, &source_length, &source_owner)) {
        JS_ThrowTypeError(
            context, "WebAssembly source must be an ArrayBuffer or view");
        return -1;
    }
    if (source_length > TILEFINCH_WASM_MODULE_BYTES) {
        JS_FreeValue(context, source_owner);
        if (oversize_is_error) {
            JS_ThrowRangeError(
                context, "WebAssembly module exceeds Tilefinch limits");
            return -1;
        }
        return 0;
    }

    /* No author-code coercion occurs after this point, so resolving the realm
       bridge here cannot be invalidated by a hostile getter. */
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->budget == NULL) {
        JS_FreeValue(context, source_owner);
        JS_ThrowInternalError(context, "WebAssembly runtime is detached");
        return -1;
    }
    Budget *previous_runtime_budget = NULL;
    if (!wasm_runtime_enter(bridge->budget, &previous_runtime_budget)) {
        JS_FreeValue(context, source_owner);
        JS_ThrowOutOfMemory(context);
        return -1;
    }
    uint8_t *validation_copy = budget_malloc_category(
        bridge->budget, BUDGET_CATEGORY_JAVASCRIPT, source_length);
    if (validation_copy == NULL) {
        JS_FreeValue(context, source_owner);
        wasm_runtime_leave(previous_runtime_budget);
        JS_ThrowOutOfMemory(context);
        return -1;
    }
    memcpy(validation_copy, source, source_length);
    wasm_module_t candidate = wasm_load_for_inspection(
        validation_copy, source_length, error, error_capacity);
    bool valid = candidate != NULL;
    bool cached = candidate == NULL || cache == NULL
        || wasm_module_cache_descriptors(cache, candidate);
    if (candidate != NULL) wasm_runtime_unload(candidate);
    budget_free(bridge->budget, validation_copy);
    wasm_runtime_leave(previous_runtime_budget);
    if (!cached) {
        JS_FreeValue(context, source_owner);
        JS_ThrowOutOfMemory(context);
        return -1;
    }
    if (!valid) {
        JS_FreeValue(context, source_owner);
        return 0;
    }
    *source_out = source;
    *source_length_out = source_length;
    *source_owner_out = source_owner;
    return 1;
}

JSValue js_wasm_compile(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "WebAssembly source is required");
    const uint8_t *source = NULL;
    size_t source_length = 0;
    JSValue source_owner = JS_UNDEFINED;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->budget == NULL)
        return JS_ThrowInternalError(context, "WebAssembly runtime is detached");
    if (bridge->document != NULL
        && !tilefinch_security_gate_eval_allowed(
               &bridge->document->content_security_policy,
               TILEFINCH_SECURITY_EVAL_WASM, bridge->dynamic_code_allowed)) {
        return wasm_throw_runtime(
            context, "WebAssembly compile failed",
            "Content Security Policy blocks WebAssembly compilation");
    }
    TilefinchWasmModule *module = budget_calloc_category(
        bridge->budget, BUDGET_CATEGORY_JAVASCRIPT, 1u, sizeof(*module));
    if (module == NULL) return JS_ThrowOutOfMemory(context);
    module->budget = bridge->budget;
    char error[192] = {0};
    int valid = wasm_validate_source(
        context, argv[0], true, &source, &source_length, &source_owner,
        error, sizeof(error), module);
    if (valid <= 0) {
        budget_free(module->budget, module->descriptors);
        budget_free(module->budget, module->descriptor_names);
        budget_free(module->budget, module);
        if (valid < 0) return JS_EXCEPTION;
        return wasm_throw_runtime(context, "WebAssembly compile failed", error);
    }
    module->bytes = budget_malloc_category(
        bridge->budget, BUDGET_CATEGORY_JAVASCRIPT, source_length);
    if (module->bytes == NULL) {
        budget_free(module->budget, module->descriptors);
        budget_free(module->budget, module->descriptor_names);
        budget_free(module->budget, module);
        JS_FreeValue(context, source_owner);
        return JS_ThrowOutOfMemory(context);
    }
    module->length = source_length;
    memcpy(module->bytes, source, source_length);
    JS_FreeValue(context, source_owner);

    JSValue handle = JS_NewObjectClass(context, wasm_module_class_id);
    if (JS_IsException(handle)) {
        budget_free(module->budget, module->descriptors);
        budget_free(module->budget, module->descriptor_names);
        budget_free(module->budget, module->bytes);
        budget_free(module->budget, module);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(handle, module);
    return handle;
}

JSValue js_wasm_validate(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "WebAssembly source is required");
    const uint8_t *source = NULL;
    size_t source_length = 0;
    JSValue source_owner = JS_UNDEFINED;
    char error[192] = {0};
    int valid = wasm_validate_source(
        context, argv[0], false, &source, &source_length, &source_owner,
        error, sizeof(error), NULL);
    if (valid < 0) return JS_EXCEPTION;
    if (valid > 0) JS_FreeValue(context, source_owner);
    return JS_NewBool(context, valid > 0);
}

/* One Module.imports()/exports() descriptor; module_name NULL for exports. */
static JSValue wasm_descriptor_object(
    JSContext *context, const char *module_name, const char *name,
    const char *kind_name)
{
    if (name == NULL || kind_name == NULL)
        return JS_ThrowInternalError(context, "invalid WebAssembly descriptor");
    JSValue descriptor = JS_NewObject(context);
    if (JS_IsException(descriptor)) return JS_EXCEPTION;
    bool ready = (module_name == NULL
            || js_rt_define_field(
                   context, descriptor, "module",
                   JS_NewString(context, module_name)) >= 0)
        && js_rt_define_field(
               context, descriptor, "name", JS_NewString(context, name)) >= 0
        && js_rt_define_field(
               context, descriptor, "kind",
               JS_NewString(context, kind_name)) >= 0;
    if (!ready) {
        JS_FreeValue(context, descriptor);
        return JS_EXCEPTION;
    }
    return descriptor;
}

static JSValue wasm_module_custom_sections(
    JSContext *context, const TilefinchWasmModule *module,
    const char *requested, size_t requested_length)
{
    JSValue result = JS_NewArray(context);
    if (JS_IsException(result)) return JS_EXCEPTION;
    const uint8_t *bytes = module->bytes;
    size_t length = module->length;
    size_t cursor = 8u;
    uint32_t match_count = 0;
    unsigned section_count = 0;
    while (cursor < length && section_count++ < 128u) {
        uint8_t id = bytes[cursor++];
        uint32_t section_length = 0;
        if (!wasm_read_u32_leb(bytes, length, &cursor, &section_length)
            || section_length > length - cursor) {
            JS_FreeValue(context, result);
            return JS_ThrowInternalError(
                context, "invalid compiled WebAssembly module");
        }
        size_t section_end = cursor + section_length;
        if (id == 0) {
            uint32_t name_length = 0;
            if (!wasm_read_u32_leb(
                    bytes, section_end, &cursor, &name_length)
                || name_length > section_end - cursor) {
                JS_FreeValue(context, result);
                return JS_ThrowInternalError(
                    context, "invalid WebAssembly custom section");
            }
            bool matches = name_length == requested_length
                && memcmp(bytes + cursor, requested, requested_length) == 0;
            cursor += name_length;
            if (matches) {
                if (match_count >= TILEFINCH_WASM_MAX_CUSTOM_SECTIONS) {
                    JS_FreeValue(context, result);
                    return JS_ThrowRangeError(
                        context, "too many WebAssembly custom sections");
                }
                JSValue copy = JS_NewArrayBufferCopy(
                    context, bytes + cursor, section_end - cursor);
                if (JS_IsException(copy)) {
                    JS_FreeValue(context, result);
                    return JS_EXCEPTION;
                }
                if (js_rt_define_index(
                        context, result, match_count++, copy) < 0) {
                    /* js_rt_define_index consumes copy on failure. */
                    JS_FreeValue(context, result);
                    return JS_EXCEPTION;
                }
            }
        }
        cursor = section_end;
    }
    if (cursor != length) {
        JS_FreeValue(context, result);
        return JS_ThrowRangeError(
            context, "WebAssembly section count exceeds Tilefinch limits");
    }
    return result;
}

JSValue js_wasm_module_info(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2)
        return JS_ThrowTypeError(context, "WebAssembly.Module expected");
    int32_t mode = -1;
    if (JS_ToInt32(context, &mode, argv[1]) < 0) return JS_EXCEPTION;
    const char *custom_name = NULL;
    size_t custom_name_length = 0;
    if (mode == 2) {
        if (argc < 3)
            return JS_ThrowTypeError(context, "custom section name required");
        custom_name = JS_ToCStringLen(
            context, &custom_name_length, argv[2]);
        if (custom_name == NULL) return JS_EXCEPTION;
    }
    TilefinchWasmModule *module = JS_GetOpaque2(
        context, argv[0], wasm_module_class_id);
    if (module == NULL) {
        JS_FreeCString(context, custom_name);
        return JS_EXCEPTION;
    }
    if (mode == 2) {
        JSValue result = wasm_module_custom_sections(
            context, module, custom_name, custom_name_length);
        JS_FreeCString(context, custom_name);
        return result;
    }
    if (mode != 0 && mode != 1)
        return JS_ThrowRangeError(context, "invalid WebAssembly module query");
    if (module->descriptors_ready) {
        uint32_t first = mode == 0 ? 0u : module->import_count;
        uint32_t count = mode == 0 ? module->import_count
                                   : module->export_count;
        JSValue result = JS_NewArray(context);
        for (uint32_t i = 0; i < count && !JS_IsException(result); i++) {
            const TilefinchWasmDescriptor *descriptor =
                &module->descriptors[first + i];
            JSValue descriptor_object = wasm_descriptor_object(
                context, mode == 0 ? descriptor->module_name : NULL,
                descriptor->name,
                wasm_external_kind_name(
                    (wasm_import_export_kind_t) descriptor->kind));
            if (JS_IsException(descriptor_object)
                || js_rt_define_index(
                       context, result, i, descriptor_object) < 0) {
                JS_FreeValue(context, result);
                result = JS_EXCEPTION;
            }
        }
        return result;
    }
    Budget *previous_runtime_budget = NULL;
    if (!wasm_runtime_enter(module->budget, &previous_runtime_budget))
        return JS_ThrowOutOfMemory(context);
    uint8_t *copy = budget_malloc_category(
        module->budget, BUDGET_CATEGORY_JAVASCRIPT, module->length);
    if (copy == NULL) {
        wasm_runtime_leave(previous_runtime_budget);
        return JS_ThrowOutOfMemory(context);
    }
    memcpy(copy, module->bytes, module->length);
    char error[192] = {0};
    wasm_module_t inspected = wasm_load_for_inspection(
        copy, module->length, error, sizeof(error));
    if (inspected == NULL) {
        budget_free(module->budget, copy);
        wasm_runtime_leave(previous_runtime_budget);
        return wasm_throw_runtime(
            context, "WebAssembly module inspection failed", error);
    }
    int32_t count = mode == 0
        ? wasm_runtime_get_import_count(inspected)
        : wasm_runtime_get_export_count(inspected);
    if (count < 0 || count > (int32_t) TILEFINCH_WASM_MAX_EXPORTS) {
        wasm_runtime_unload(inspected);
        budget_free(module->budget, copy);
        wasm_runtime_leave(previous_runtime_budget);
        return JS_ThrowRangeError(
            context, "WebAssembly descriptor count exceeds Tilefinch limits");
    }
    JSValue result = JS_NewArray(context);
    for (int32_t i = 0; i < count && !JS_IsException(result); i++) {
        const char *module_name = NULL;
        const char *name = NULL;
        wasm_import_export_kind_t kind;
        if (mode == 0) {
            wasm_import_t imported;
            memset(&imported, 0, sizeof(imported));
            wasm_runtime_get_import_type(inspected, i, &imported);
            module_name = imported.module_name;
            name = imported.name;
            kind = imported.kind;
        } else {
            wasm_export_t exported;
            memset(&exported, 0, sizeof(exported));
            wasm_runtime_get_export_type(inspected, i, &exported);
            name = exported.name;
            kind = exported.kind;
        }
        JSValue descriptor = wasm_descriptor_object(
            context, mode == 0 ? module_name : NULL, name,
            wasm_external_kind_name(kind));
        if (JS_IsException(descriptor)) {
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
            break;
        }
        /* js_rt_define_index consumes descriptor on both success and
           failure, so the error path must not free it again. */
        if (js_rt_define_index(
                context, result, (uint32_t) i, descriptor) < 0) {
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
            break;
        }
    }
    wasm_runtime_unload(inspected);
    budget_free(module->budget, copy);
    wasm_runtime_leave(previous_runtime_budget);
    return result;
}

static bool wasm_prepare_function_imports(
    JSContext *context, TilefinchWasmInstance *instance,
    wasm_module_t inspected, JSValueConst import_object)
{
    int32_t import_count = wasm_runtime_get_import_count(inspected);
    if (import_count < 0) {
        wasm_throw_link(context, "could not inspect WebAssembly imports", NULL);
        return false;
    }
    if (import_count == 0) return true;
    if (import_count > (int32_t) TILEFINCH_WASM_MAX_IMPORTS) {
        JS_ThrowRangeError(context, "WebAssembly import count exceeds Tilefinch limits");
        return false;
    }
    size_t name_bytes = 0;
    for (int32_t i = 0; i < import_count; i++) {
        wasm_import_t imported;
        memset(&imported, 0, sizeof(imported));
        wasm_runtime_get_import_type(inspected, i, &imported);
        if (imported.kind != WASM_IMPORT_EXPORT_KIND_FUNC
            || imported.module_name == NULL || imported.name == NULL) {
            wasm_throw_link(
                context,
                "only JavaScript function imports are supported by Tilefinch",
                NULL);
            return false;
        }
        size_t module_length = strlen(imported.module_name) + 1u;
        size_t name_length = strlen(imported.name) + 1u;
        if (module_length > TILEFINCH_WASM_MAX_IMPORT_NAME_BYTES - name_bytes
            || name_length > TILEFINCH_WASM_MAX_IMPORT_NAME_BYTES
                               - name_bytes - module_length) {
            JS_ThrowRangeError(
                context, "WebAssembly import names exceed Tilefinch limits");
            return false;
        }
        name_bytes += module_length + name_length;
    }
    instance->imports = budget_calloc_category(
        instance->budget, BUDGET_CATEGORY_JAVASCRIPT,
        (size_t) import_count, sizeof(*instance->imports));
    instance->import_names = budget_malloc_category(
        instance->budget, BUDGET_CATEGORY_JAVASCRIPT, name_bytes);
    if (instance->imports == NULL || instance->import_names == NULL) {
        JS_ThrowOutOfMemory(context);
        return false;
    }
    instance->import_count = (uint32_t) import_count;
    char *name_at = instance->import_names;
    for (int32_t i = 0; i < import_count; i++) {
        TilefinchWasmImport *target = &instance->imports[i];
        target->function = JS_UNDEFINED;
        wasm_import_t imported;
        memset(&imported, 0, sizeof(imported));
        wasm_runtime_get_import_type(inspected, i, &imported);
        size_t module_length = strlen(imported.module_name) + 1u;
        size_t name_length = strlen(imported.name) + 1u;
        memcpy(name_at, imported.module_name, module_length);
        target->module_name = name_at;
        name_at += module_length;
        memcpy(name_at, imported.name, name_length);
        target->symbol.symbol = name_at;
        name_at += name_length;
        target->owner = instance;
        target->symbol.func_ptr = (void *) (uintptr_t) wasm_import_raw_callback;
        target->symbol.attachment = target;

        uint32_t parameter_count = wasm_func_type_get_param_count(
            imported.u.func_type);
        uint32_t result_count = wasm_func_type_get_result_count(
            imported.u.func_type);
        if (parameter_count > TILEFINCH_WASM_MAX_ARGUMENTS
            || result_count > 1u) {
            JS_ThrowRangeError(
                context, "WebAssembly import signature exceeds Tilefinch limits");
            return false;
        }
        target->parameter_count = (uint8_t) parameter_count;
        target->result_count = (uint8_t) result_count;
        size_t signature_at = 0;
        target->signature[signature_at++] = '(';
        for (uint32_t p = 0; p < parameter_count; p++) {
            wasm_valkind_t kind = wasm_func_type_get_param_valkind(
                imported.u.func_type, p);
            char encoded = wasm_signature_kind(kind);
            if (encoded == '\0') {
                JS_ThrowTypeError(
                    context, "unsupported WebAssembly import parameter type");
                return false;
            }
            target->parameter_types[p] = kind;
            target->signature[signature_at++] = encoded;
        }
        target->signature[signature_at++] = ')';
        if (result_count != 0) {
            target->result_type = wasm_func_type_get_result_valkind(
                imported.u.func_type, 0);
            char encoded = wasm_signature_kind(target->result_type);
            if (encoded == '\0') {
                JS_ThrowTypeError(
                    context, "unsupported WebAssembly import result type");
                return false;
            }
            target->signature[signature_at++] = encoded;
        }
        target->signature[signature_at] = '\0';
        target->symbol.signature = target->signature;

        JSValue namespace_object = JS_GetPropertyStr(
            context, import_object, target->module_name);
        if (JS_IsException(namespace_object)) return false;
        if (!JS_IsObject(namespace_object)) {
            JS_FreeValue(context, namespace_object);
            wasm_throw_link(
                context, "missing WebAssembly import namespace",
                target->module_name);
            return false;
        }
        target->function = JS_GetPropertyStr(
            context, namespace_object, target->symbol.symbol);
        JS_FreeValue(context, namespace_object);
        if (JS_IsException(target->function)) return false;
        if (!JS_IsFunction(context, target->function)) {
            wasm_throw_link(
                context, "WebAssembly function import is not callable",
                target->symbol.symbol);
            return false;
        }
    }
    for (uint32_t i = 0; i < instance->import_count; i++) {
        TilefinchWasmImport *imported = &instance->imports[i];
        if (!wasm_runtime_register_natives_raw(
                imported->module_name, &imported->symbol, 1u)) {
            wasm_throw_link(
                context, "could not bind WebAssembly function import",
                imported->symbol.symbol);
            return false;
        }
        imported->registered = true;
    }
    return true;
}

JSValue js_wasm_instantiate(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "WebAssembly source is required");
    const uint8_t *source = NULL;
    size_t source_length = 0;
    JSValue source_owner = JS_UNDEFINED;
    TilefinchWasmModule *compiled = JS_GetOpaque(
        argv[0], wasm_module_class_id);
    if (compiled != NULL) {
        source = compiled->bytes;
        source_length = compiled->length;
    } else if (!wasm_buffer_source(
                   context, argv[0], &source, &source_length, &source_owner)) {
        return JS_ThrowTypeError(
            context, "WebAssembly source must be a Module or BufferSource");
    }
    if (source_length == 0 || source_length > TILEFINCH_WASM_MODULE_BYTES) {
        JS_FreeValue(context, source_owner);
        return JS_ThrowRangeError(
            context, "WebAssembly module exceeds Tilefinch limits");
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->budget == NULL) {
        JS_FreeValue(context, source_owner);
        return JS_ThrowInternalError(context, "WebAssembly runtime is detached");
    }
    if (bridge->document != NULL
        && !tilefinch_security_gate_eval_allowed(
               &bridge->document->content_security_policy,
               TILEFINCH_SECURITY_EVAL_WASM, bridge->dynamic_code_allowed)) {
        JS_FreeValue(context, source_owner);
        return wasm_throw_runtime(
            context, "WebAssembly compile failed",
            "Content Security Policy blocks WebAssembly instantiation");
    }
    Budget *previous_runtime_budget = NULL;
    if (!wasm_runtime_enter(bridge->budget, &previous_runtime_budget)) {
        JS_FreeValue(context, source_owner);
        return JS_ThrowOutOfMemory(context);
    }

    TilefinchWasmInstance *instance = budget_calloc_category(
        bridge->budget, BUDGET_CATEGORY_JAVASCRIPT, 1u, sizeof(*instance));
    if (instance != NULL) {
        instance->module_bytes = budget_malloc_category(
            bridge->budget, BUDGET_CATEGORY_JAVASCRIPT, source_length);
    }
    if (instance == NULL || instance->module_bytes == NULL) {
        if (instance != NULL) budget_free(bridge->budget, instance);
        JS_FreeValue(context, source_owner);
        wasm_runtime_leave(previous_runtime_budget);
        return JS_ThrowOutOfMemory(context);
    }
    instance->budget = bridge->budget;
    instance->next_native = wasm_runtime_state.native_instances;
    if (instance->next_native != NULL)
        instance->next_native->previous_native = instance;
    wasm_runtime_state.native_instances = instance;
    wasm_runtime_state.native_instance_count++;
    instance->listed = true;
    instance->memory_buffer = JS_UNDEFINED;
    instance->memory_object = JS_UNDEFINED;
    instance->pending_import_exception = JS_UNDEFINED;
    instance->owns_runtime_operation = true;
    instance->previous_runtime_budget = previous_runtime_budget;
    instance->module_length = source_length;
    memcpy(instance->module_bytes, source, source_length);
    JS_FreeValue(context, source_owner);

    /* One load per instantiation: the module is loaded unlinked, its
       imports are bound from the import object, and the same module is then
       linked in place instead of being loaded a second time. */
    char error[192] = {0};
    instance->module = wasm_load_for_inspection(
        instance->module_bytes, source_length, error, sizeof(error));
    if (instance->module == NULL) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return wasm_throw_link(context, "WebAssembly link failed", error);
    }
    JSValueConst import_object = argc >= 2 ? argv[1] : JS_UNDEFINED;
    if (!wasm_prepare_function_imports(
            context, instance, instance->module, import_object)) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return JS_EXCEPTION;
    }
    if (!wasm_runtime_resolve_symbols(instance->module)) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return wasm_throw_link(
            context, "WebAssembly link failed", "unresolved import");
    }
    uint32_t imported_start =
        tilefinch_wasm_imported_start_function_index(instance->module);
    /* WAMR copies the resolved function pointer, signature, and attachment
       into the loaded module. Remove the process-global registration now so
       another standards-compliant instance may bind the same import name to
       a different JavaScript function. The instance-owned symbol storage
       remains live until its module is unloaded. */
    for (uint32_t i = 0; i < instance->import_count; i++) {
        TilefinchWasmImport *imported = &instance->imports[i];
        if (imported->registered
            && !wasm_runtime_unregister_natives(
                   imported->module_name, &imported->symbol)) {
            wasm_instance_destroy(JS_GetRuntime(context), instance);
            return wasm_throw_link(
                context, "could not finalize WebAssembly import binding",
                imported->symbol.symbol);
        }
        imported->registered = false;
    }
    InstantiationArgs instantiate = {
        .default_stack_size = TILEFINCH_WASM_STACK_BYTES,
        .host_managed_heap_size = 0,
        .max_memory_pages = TILEFINCH_WASM_MAX_MEMORY_PAGES
    };
    if (!wasm_task_checkpoint(context)) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return JS_EXCEPTION;
    }
    JSContext *previous_context = instance->active_context;
    instance->active_context = context;
    WasmBudgetScope instantiate_budget =
        wasm_runtime_push_budget(instance->budget);
    instance->instance = wasm_runtime_instantiate_ex(
        instance->module, &instantiate, error, sizeof(error));
    wasm_runtime_pop_budget(instantiate_budget);
    instance->active_context = previous_context;
    if (instance->instance == NULL) {
        /* An import invoked by the start function may have thrown. Surface
           that author exception rather than a LinkError built from WAMR's
           summary of it. */
        JSValue pending = instance->pending_import_exception;
        instance->pending_import_exception = JS_UNDEFINED;
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        if (!JS_IsUndefined(pending)) return JS_Throw(context, pending);
        return wasm_throw_link(
            context, "WebAssembly instantiation failed", error);
    }
    if (!wasm_task_checkpoint(context)) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return JS_EXCEPTION;
    }
    /* The fast interpreter pre-decoded every function body and the loader
       cloned the data segments and names, so the binary copy is dead weight
       now. Release it; the interpreter confirms it holds no reference. */
    if (wasm_runtime_is_underlying_binary_freeable(instance->module)) {
        budget_free(instance->budget, instance->module_bytes);
        instance->module_bytes = NULL;
    }
    if (imported_start != UINT32_MAX) {
        JSValue started = JS_Call(
            context, instance->imports[imported_start].function,
            JS_UNDEFINED, 0, NULL);
        if (JS_IsException(started)) {
            wasm_instance_destroy(JS_GetRuntime(context), instance);
            return JS_EXCEPTION;
        }
        JS_FreeValue(context, started);
        if (!wasm_task_checkpoint(context)) {
            wasm_instance_destroy(JS_GetRuntime(context), instance);
            return JS_EXCEPTION;
        }
    }
    WasmBudgetScope exec_budget = wasm_runtime_push_budget(instance->budget);
    instance->execution = wasm_runtime_create_exec_env(
        instance->instance, TILEFINCH_WASM_STACK_BYTES);
    wasm_runtime_pop_budget(exec_budget);
    if (instance->execution == NULL) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return JS_ThrowOutOfMemory(context);
    }

    int32_t export_count = wasm_runtime_get_export_count(instance->module);
    if (export_count < 0
        || export_count > (int32_t) TILEFINCH_WASM_MAX_EXPORTS) {
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return JS_ThrowRangeError(
            context, "WebAssembly export count exceeds Tilefinch limits");
    }
    if (export_count > 0) {
        instance->exports = budget_calloc_category(
            bridge->budget, BUDGET_CATEGORY_JAVASCRIPT,
            (size_t) export_count, sizeof(*instance->exports));
        if (instance->exports == NULL) {
            wasm_instance_destroy(JS_GetRuntime(context), instance);
            return JS_ThrowOutOfMemory(context);
        }
        instance->export_count = (uint32_t) export_count;
    }
    JSValue instance_object = JS_NewObjectClass(
        context, wasm_instance_class_id);
    JSValue exports = JS_NewObject(context);
    if (JS_IsException(instance_object) || JS_IsException(exports)) {
        JS_FreeValue(context, instance_object);
        JS_FreeValue(context, exports);
        wasm_instance_destroy(JS_GetRuntime(context), instance);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(instance_object, instance);
    wasm_runtime_state.live_instances++;
    instance->counted_live = true;

    for (int32_t i = 0; i < export_count; i++) {
        wasm_export_t exported;
        memset(&exported, 0, sizeof(exported));
        wasm_runtime_get_export_type(instance->module, i, &exported);
        if (exported.name == NULL || exported.name[0] == '\0') continue;
        JSValue value = JS_UNDEFINED;
        if (exported.kind == WASM_IMPORT_EXPORT_KIND_FUNC) {
            wasm_function_inst_t function = wasm_runtime_lookup_function(
                instance->instance, exported.name);
            if (function == NULL) {
                value = wasm_throw_link(
                    context, "missing WebAssembly function export",
                    exported.name);
            } else {
                uint32_t parameter_count = wasm_func_get_param_count(
                    function, instance->instance);
                uint32_t result_count = wasm_func_get_result_count(
                    function, instance->instance);
                if (parameter_count > TILEFINCH_WASM_MAX_ARGUMENTS
                    || result_count > TILEFINCH_WASM_MAX_RESULTS) {
                    value = JS_ThrowRangeError(
                        context,
                        "WebAssembly function signature exceeds Tilefinch limits");
                } else {
                    TilefinchWasmExport *record = &instance->exports[i];
                    record->function = function;
                    record->name = exported.name;
                    record->parameter_count = (uint8_t) parameter_count;
                    record->result_count = (uint8_t) result_count;
                    wasm_func_get_param_types(
                        function, instance->instance,
                        record->parameter_types);
                    wasm_func_get_result_types(
                        function, instance->instance, record->result_types);
                }
                JSValue data[2] = {
                    JS_DupValue(context, instance_object),
                    JS_NewInt32(context, i)
                };
                if (JS_IsUndefined(value) && JS_IsException(data[1]))
                    value = JS_EXCEPTION;
                if (JS_IsUndefined(value) && !JS_IsException(data[1])) {
                    value = JS_NewCFunctionData(
                        context, js_wasm_call_export,
                        (int) parameter_count, 0, 2, data);
                    uint32_t function_index =
                        tilefinch_wasm_export_function_index(
                            instance->module, exported.name);
                    if (!JS_IsException(value)
                        && function_index != UINT32_MAX) {
                        if (JS_DefinePropertyValueStr(
                                context, value, "__tilefinchWasmIndex",
                                JS_NewUint32(context, function_index), 0) < 0) {
                            JS_FreeValue(context, value);
                            value = JS_EXCEPTION;
                        }
                    }
                }
                JS_FreeValue(context, data[0]);
                JS_FreeValue(context, data[1]);
            }
        } else if (exported.kind == WASM_IMPORT_EXPORT_KIND_MEMORY) {
            value = wasm_memory_export(
                context, instance, instance_object, exported.name);
        } else if (exported.kind == WASM_IMPORT_EXPORT_KIND_GLOBAL) {
            value = wasm_global_export(
                context, instance, instance_object, exported.name);
        } else if (exported.kind == WASM_IMPORT_EXPORT_KIND_TABLE) {
            value = wasm_throw_link(
                context,
                "native WebAssembly table exports are unsupported by Tilefinch",
                exported.name);
        }
        if (JS_IsException(value)) {
            instance->owns_runtime_operation = false;
            wasm_runtime_leave(previous_runtime_budget);
            JS_FreeValue(context, exports);
            JS_FreeValue(context, instance_object);
            return JS_EXCEPTION;
        }
        if (!JS_IsUndefined(value)
            && js_rt_define_field(
                   context, exports, exported.name, value) < 0) {
            /* js_rt_define_field consumes value even when it fails. */
            instance->owns_runtime_operation = false;
            wasm_runtime_leave(previous_runtime_budget);
            JS_FreeValue(context, exports);
            JS_FreeValue(context, instance_object);
            return JS_EXCEPTION;
        }
    }
    if (js_rt_define_field(context, instance_object, "exports", exports) < 0) {
        instance->owns_runtime_operation = false;
        wasm_runtime_leave(previous_runtime_budget);
        JS_FreeValue(context, instance_object);
        return JS_EXCEPTION;
    }
    instance->owns_runtime_operation = false;
    wasm_runtime_leave(previous_runtime_budget);
    return instance_object;
}

#else

void js_wasm_release_idle_runtime(void)
{
}

bool js_wasm_buffer_aliases_memory(JSContext *context, JSValueConst value)
{
    (void) context;
    (void) value;
    return false;
}

bool js_wasm_guard_buffer_transfer(JSContext *realm)
{
    return realm != NULL;
}

bool js_wasm_runtime_init(JSRuntime *runtime)
{
    return runtime != NULL;
}

JSValue js_wasm_available(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_NewBool(context, false);
}

JSValue js_wasm_compile(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

JSValue js_wasm_validate(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_NewBool(context, false);
}

JSValue js_wasm_instantiate(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

JSValue js_wasm_module_info(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

JSValue js_wasm_memory_grow(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

JSValue js_wasm_global_get(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

JSValue js_wasm_global_set(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

JSValue js_wasm_snapshot_source(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    return JS_ThrowInternalError(
        context, "WebAssembly component is unavailable");
}

#endif

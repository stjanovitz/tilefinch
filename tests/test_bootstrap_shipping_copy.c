/* The two copies of the embedded bootstrap (src/bootstrap/README.md).

   This file is compiled with the generated bootstrap files twice, outside
   tilefinch_core: once as host and validation builds compile them, and
   once with TILEFINCH_BOOTSTRAP_SHIPPING_COPY, as the shipping PSP build
   does. The shipping copy must not name the test probes anywhere (atom
   table, bytecode or embedded source), nor any other test-only state
   (src/bootstrap/shipping_forbidden_names.def), and the full copy still
   must name each. Both copies name the read-only shader counts the game
   profile documents (docs/WEBGL.md). In
   both, every module's record matches its embedded source, every module
   restores under the copy's own atom table, and the modules whose atoms are
   pinned restore without copying any function code into the heap. */
#include "../src/js_runtime_internal.h"

#include <quickjs.h>
#include <brotli/decode.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "check failed at %s:%d: %s\n",                     \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

#ifdef TILEFINCH_BOOTSTRAP_TEST_PROBES
#define EXPECT_PROBES 1
#define COPY_NAME "full"
#else
#define EXPECT_PROBES 0
#define COPY_NAME "shipping"
#endif

typedef struct {
    const char *symbol;
    const char *source;
    size_t source_length;
    const BrowserBootstrapBytecode *bytecode;
    const uint8_t *decoded_bytecode;
    uint8_t *owned_bytecode;
} Module;

#define BOOTSTRAP_SOURCE(source_symbol, file_name, source_name,              \
                         bytecode_symbol)                                   \
    {#source_symbol, source_symbol, 0, &bytecode_symbol, NULL, NULL},
#define BOOTSTRAP_DIAGNOSTIC(source_symbol, file_name, source_name)           \
    {#source_symbol, source_symbol, 0, NULL, NULL, NULL},
static Module modules[] = {
#include "../src/bootstrap/sources.def"
};
#undef BOOTSTRAP_DIAGNOSTIC
#undef BOOTSTRAP_SOURCE

#define BOOTSTRAP_SOURCE(source_symbol, file_name, source_name,              \
                         bytecode_symbol)
#define BOOTSTRAP_DIAGNOSTIC(source_symbol, file_name, source_name)
#define BOOTSTRAP_PINNED_ATOMS(source_symbol) #source_symbol,
static const char *const pinned[] = {
#include "../src/bootstrap/sources.def"
};
#undef BOOTSTRAP_DIAGNOSTIC
#undef BOOTSTRAP_SOURCE

#define MODULE_COUNT (sizeof(modules) / sizeof(modules[0]))

/* "testprobes" in any case: the flag and every module's alias of it. */
static int names_probes(const void *data, size_t length)
{
    static const char needle[] = "testprobes";
    const unsigned char *bytes = data;
    for (size_t i = 0; i + sizeof(needle) - 1 <= length; i++) {
        size_t k = 0;
        while (k < sizeof(needle) - 1) {
            unsigned char c = bytes[i + k];
            if (c >= 'A' && c <= 'Z') c = (unsigned char) (c - 'A' + 'a');
            if (c != (unsigned char) needle[k]) break;
            k++;
        }
        if (k == sizeof(needle) - 1) return 1;
    }
    return 0;
}

static const char *const forbidden[] = {
#define SHIPPING_FORBIDDEN_NAME(name, module) name,
#include "../src/bootstrap/shipping_forbidden_names.def"
#undef SHIPPING_FORBIDDEN_NAME
};
#define FORBIDDEN_COUNT (sizeof(forbidden) / sizeof(forbidden[0]))

/* Names every copy keeps: the global and its two shader counts
   (tests/test_bootstrap_shipping_realm.c checks they are read-only). */
static const char *const kept[] = {
    "__tilefinchWebGLDiagnostics", "shaderRefusals", "shaderWarnings"
};
#define KEPT_COUNT (sizeof(kept) / sizeof(kept[0]))

static int identifier_byte(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || (c >= '0' && c <= '9') || c == '_' || c == '$' || c >= 0x80;
}

/* `name` as a whole identifier: in source text, or as an atom (bytecode,
   atom table), whose bytes the serialization keeps as written. */
static int names_identifier(const void *data, size_t length, const char *name)
{
    const unsigned char *bytes = data;
    size_t name_length = strlen(name);
    for (size_t i = 0; i + name_length <= length; i++) {
        if (memcmp(bytes + i, name, name_length) == 0
            && (i == 0 || !identifier_byte(bytes[i - 1]))
            && (i + name_length == length
                || !identifier_byte(bytes[i + name_length])))
            return 1;
    }
    return 0;
}

/* The generator's record of the embedded source (FNV-1a, 64 bits). */
static uint64_t source_hash(const char *source, size_t length)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < length; i++) {
        hash ^= (unsigned char) source[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static int is_pinned(const char *symbol)
{
    for (size_t i = 0; i < sizeof(pinned) / sizeof(pinned[0]); i++)
        if (strcmp(pinned[i], symbol) == 0) return 1;
    return 0;
}

/* `name` in the atom table, an embedded source or a module's bytecode. */
static int copy_names(const char *name)
{
    int named = names_identifier(browser_bootstrap_atom_table,
                                 browser_bootstrap_atom_table_length, name);
    for (size_t i = 0; !named && i < MODULE_COUNT; i++) {
        named = names_identifier(modules[i].source, modules[i].source_length,
                                 name)
            || (modules[i].bytecode != NULL
                && names_identifier(modules[i].decoded_bytecode,
                                    modules[i].bytecode->bytecode_length,
                                    name));
    }
    return named;
}

static void release_decoded_modules(void)
{
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        free(modules[i].owned_bytecode);
        modules[i].owned_bytecode = NULL;
        modules[i].decoded_bytecode = NULL;
    }
}

int main(void)
{
    /* The length symbols, in manifest order. */
    {
        size_t i = 0;
#define BOOTSTRAP_SOURCE(source_symbol, file_name, source_name,              \
                         bytecode_symbol)                                   \
        modules[i++].source_length = source_symbol##_length;
#define BOOTSTRAP_DIAGNOSTIC(source_symbol, file_name, source_name)           \
        modules[i++].source_length = source_symbol##_length;
#include "../src/bootstrap/sources.def"
#undef BOOTSTRAP_DIAGNOSTIC
#undef BOOTSTRAP_SOURCE
        CHECK(i == MODULE_COUNT);
    }

    for (size_t i = 0; i < MODULE_COUNT; i++) {
        const BrowserBootstrapBytecode *bc = modules[i].bytecode;
        if (bc == NULL) continue;
        CHECK(bc->stored_length > 0 && bc->stored_length <= bc->bytecode_length);
        if (bc->stored_length == bc->bytecode_length) {
            modules[i].decoded_bytecode = bc->data;
        } else {
            CHECK(!is_pinned(modules[i].symbol));
            uint8_t *decoded = malloc(bc->bytecode_length);
            CHECK(decoded != NULL);
            size_t decoded_length = bc->bytecode_length;
            BrotliDecoderResult status = BrotliDecoderDecompress(
                bc->stored_length, bc->data, &decoded_length, decoded);
            CHECK(status == BROTLI_DECODER_RESULT_SUCCESS
                  && decoded_length == bc->bytecode_length);
            modules[i].owned_bytecode = decoded;
            modules[i].decoded_bytecode = decoded;
        }
    }

    int probes_named = names_probes(browser_bootstrap_atom_table,
                                    browser_bootstrap_atom_table_length);
    /* Each test-only name: the shipping copy names none, the full copy
       every one (the list is not stale). */
    for (size_t n = 0; n < FORBIDDEN_COUNT; n++) {
        int named = copy_names(forbidden[n]);
        if (named != EXPECT_PROBES) {
            fprintf(stderr, "the %s copy %s %s\n", COPY_NAME,
                    named ? "names" : "does not name", forbidden[n]);
            release_decoded_modules();
            return 1;
        }
    }
    for (size_t n = 0; n < KEPT_COUNT; n++) {
        if (!copy_names(kept[n])) {
            fprintf(stderr, "the %s copy does not name %s\n", COPY_NAME,
                    kept[n]);
            release_decoded_modules();
            return 1;
        }
    }
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        const Module *module = &modules[i];
        int source_names = names_probes(module->source, module->source_length);
        int bytecode_names = module->bytecode != NULL
            && names_probes(module->decoded_bytecode,
                            module->bytecode->bytecode_length);
        if (!EXPECT_PROBES && (source_names || bytecode_names)) {
            fprintf(stderr, "%s: the shipping copy names the test probes\n",
                    module->symbol);
            return 1;
        }
        probes_named |= source_names | bytecode_names;
        if (module->bytecode != NULL) {
            CHECK(module->bytecode->source_length == module->source_length);
            CHECK(module->bytecode->source_hash
                  == source_hash(module->source, module->source_length));
        }
    }
    CHECK(probes_named == EXPECT_PROBES);

    JSRuntime *runtime = JS_NewRuntime();
    CHECK(runtime != NULL);
    CHECK(JS_PinAtomTable(runtime, browser_bootstrap_atom_table,
                          browser_bootstrap_atom_table_length) == 0);
    CHECK(JS_GetPinnedAtomCount(runtime) == browser_bootstrap_atom_count);
    JSContext *context = JS_NewContext(runtime);
    CHECK(context != NULL);
    size_t restored = 0, in_place = 0;
    for (size_t i = 0; i < MODULE_COUNT; i++) {
        const Module *module = &modules[i];
        if (module->bytecode == NULL) continue;
        JSMemoryUsage before, after;
        JS_ComputeMemoryUsage(runtime, &before);
        JSValue function = JS_UNDEFINED;
        CHECK(module->bytecode->stored_length > 0
              && module->bytecode->stored_length
                     <= module->bytecode->bytecode_length);
        if (module->bytecode->stored_length
            == module->bytecode->bytecode_length) {
            function = JS_ReadObject(
                context, module->bytecode->data,
                module->bytecode->bytecode_length,
                JS_READ_OBJ_BYTECODE | JS_READ_OBJ_ROM_DATA);
        } else {
            CHECK(!is_pinned(module->symbol));
            uint8_t *decoded = malloc(module->bytecode->bytecode_length);
            CHECK(decoded != NULL);
            size_t decoded_length = module->bytecode->bytecode_length;
            BrotliDecoderResult status = BrotliDecoderDecompress(
                module->bytecode->stored_length, module->bytecode->data,
                &decoded_length, decoded);
            CHECK(status == BROTLI_DECODER_RESULT_SUCCESS
                  && decoded_length == module->bytecode->bytecode_length);
            function = JS_ReadObject(
                context, decoded, decoded_length, JS_READ_OBJ_BYTECODE);
            free(decoded);
        }
        if (JS_IsException(function)) {
            JSValue error = JS_GetException(context);
            const char *message = JS_ToCString(context, error);
            fprintf(stderr, "%s: %s\n", module->symbol,
                    message != NULL ? message : "restore failed");
            if (message != NULL) JS_FreeCString(context, message);
            JS_FreeValue(context, error);
            return 1;
        }
        JS_ComputeMemoryUsage(runtime, &after);
        restored++;
        if (is_pinned(module->symbol)) {
            if (after.js_func_code_size != before.js_func_code_size) {
                fprintf(stderr, "%s: copied %lld bytes of code\n",
                        module->symbol,
                        (long long) (after.js_func_code_size
                                     - before.js_func_code_size));
                return 1;
            }
            in_place++;
        }
        JS_FreeValue(context, function);
    }
    CHECK(in_place == sizeof(pinned) / sizeof(pinned[0]));
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    release_decoded_modules();
    printf("bootstrap %s copy: %zu modules restored, %zu pinned in place, "
           "test probes %s, %zu test-only names %s, %zu kept names named\n",
           COPY_NAME, restored, in_place, probes_named ? "named" : "absent",
           FORBIDDEN_COUNT, EXPECT_PROBES ? "named" : "absent", KEPT_COUNT);
    return 0;
}

/* The shipping-copy twin: host builds only.

   The shipping PSP build embeds the bootstrap without its test-probe
   regions (src/bootstrap/README.md), and a host build embeds the authored
   program. This file compiles the generated files a second time, as the
   shipping build compiles them, under other names
   (TILEFINCH_BOOTSTRAP_SYMBOL), so that a host test can boot a realm from
   the copy the PSP ships (ScriptRuntimeOptions.shipping_bootstrap_copy;
   tests/test_bootstrap_shipping_realm.c). */
#if defined(__PSP__)
#error "the shipping-copy twin is a host-test seam; a PSP build embeds one copy"
#endif

#define TILEFINCH_BOOTSTRAP_SHIPPING_COPY 1
#define TILEFINCH_BOOTSTRAP_SYMBOL(name) name##_shipping_twin

#include "generated/js_bootstrap.c"
#include "generated/js_bootstrap_bytecode.c"

typedef struct {
    const char *source;
    const BrowserBootstrapBytecode *bytecode;
    const char *twin_source;
    const size_t *twin_length;
    const BrowserBootstrapBytecode *twin_bytecode;
} ShippingTwinModule;

#define BOOTSTRAP_SOURCE(source_symbol, file_name, source_name,              \
                         bytecode_symbol)                                   \
    {source_symbol, &bytecode_symbol, source_symbol##_shipping_twin,        \
     &source_symbol##_length_shipping_twin,                                 \
     &bytecode_symbol##_shipping_twin},
#define BOOTSTRAP_DIAGNOSTIC(source_symbol, file_name, source_name)           \
    {source_symbol, NULL, source_symbol##_shipping_twin,                    \
     &source_symbol##_length_shipping_twin, NULL},
static const ShippingTwinModule shipping_twin_modules[] = {
#include "bootstrap/sources.def"
};
#undef BOOTSTRAP_DIAGNOSTIC
#undef BOOTSTRAP_SOURCE

bool js_rt_bootstrap_shipping_twin(const char **source, size_t *length,
                                   const BrowserBootstrapBytecode **bytecode)
{
    const BrowserBootstrapBytecode *full =
        bytecode != NULL ? *bytecode : NULL;
    const char *full_source = source != NULL ? *source : NULL;
    for (size_t i = 0; i < sizeof(shipping_twin_modules)
                               / sizeof(shipping_twin_modules[0]);
         i++) {
        const ShippingTwinModule *module = &shipping_twin_modules[i];
        bool match = full != NULL
            ? module->bytecode == full
            : full_source != NULL && module->source == full_source;
        if (!match) continue;
        if (source != NULL) *source = module->twin_source;
        if (length != NULL) *length = *module->twin_length;
        if (bytecode != NULL && module->twin_bytecode != NULL)
            *bytecode = module->twin_bytecode;
        return true;
    }
    return false;
}

const unsigned char *js_rt_bootstrap_shipping_twin_atoms(size_t *length)
{
    *length = browser_bootstrap_atom_table_length_shipping_twin;
    return browser_bootstrap_atom_table_shipping_twin;
}

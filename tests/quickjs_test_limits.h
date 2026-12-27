#ifndef TILEFINCH_TEST_QUICKJS_LIMITS_H
#define TILEFINCH_TEST_QUICKJS_LIMITS_H

#include <stddef.h>

#define MIB (1024u * 1024u)

/* Match the browser's instrumented-host C-stack guard. ASan inflates native
   parser frames; this does not change any heap or virtual-string ceiling. */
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

#endif

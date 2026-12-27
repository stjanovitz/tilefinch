#ifndef TILEFINCH_TEST_QUICKJS_REALM_FIXTURE_H
#define TILEFINCH_TEST_QUICKJS_REALM_FIXTURE_H

#include <stdbool.h>
#include <string.h>

#include "tilefinch/budget.h"
#include "tilefinch/budget_quickjs.h"
#include "quickjs_test_limits.h"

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

/* Everything the realm allocated must be returned, including the closure
   shapes the context keeps. */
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

#endif

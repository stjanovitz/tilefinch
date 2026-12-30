#ifndef TILEFINCH_STYLE_BUDGET_CATEGORY_H
#define TILEFINCH_STYLE_BUDGET_CATEGORY_H

/* Charge a style translation unit's allocations to BUDGET_CATEGORY_STYLE.
   Include this first in each style subsystem .c file, never from a header:
   a shared header that redefines the allocators re-categorizes the memory
   of every file that borrows one style helper. The fetch and render owners
   do the same from the header private to their own units. */

#include "tilefinch/budget.h"

#undef budget_malloc
#undef budget_calloc
#undef budget_realloc
#undef budget_alloc_array
#undef budget_realloc_array
#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_STYLE, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_STYLE, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_STYLE, (p), (s))
#define budget_alloc_array(b, n, s) budget_alloc_array_category((b), BUDGET_CATEGORY_STYLE, (n), (s))
#define budget_realloc_array(b, p, n, s) budget_realloc_array_category((b), BUDGET_CATEGORY_STYLE, (p), (n), (s))

#endif

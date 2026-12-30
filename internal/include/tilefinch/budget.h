#ifndef TILEFINCH_BUDGET_H
#define TILEFINCH_BUDGET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Validation builds assert the ledger's single-owner rule instead of only
   describing it. Defined PUBLIC on tilefinch_core so every translation unit
   agrees on the Budget layout. */
#if defined(TILEFINCH_OWNER_CHECKS) && !defined(__PSP__)
#include <pthread.h>
#endif

typedef enum {
    BUDGET_CATEGORY_UNCATEGORIZED = 0,
    BUDGET_CATEGORY_DOM,
    BUDGET_CATEGORY_JAVASCRIPT,
    BUDGET_CATEGORY_STYLE,
    BUDGET_CATEGORY_RESOURCE,
    BUDGET_CATEGORY_LAYOUT,
    BUDGET_CATEGORY_RENDER,
    BUDGET_CATEGORY_SESSION,
    BUDGET_CATEGORY_NAVIGATION,
    BUDGET_CATEGORY_COUNT
} BudgetCategory;

typedef enum {
    BUDGET_PRESSURE_JAVASCRIPT = 0,
    BUDGET_PRESSURE_STYLESHEET,
    BUDGET_PRESSURE_IMAGE,
    BUDGET_PRESSURE_TILE,
    BUDGET_PRESSURE_CACHE,
    BUDGET_PRESSURE_HISTORY,
    BUDGET_PRESSURE_SPECULATION,
    BUDGET_PRESSURE_COUNT
} BudgetPressureReason;

typedef struct {
    size_t decisions;
    size_t avoided_bytes;
    size_t saved_bytes;
} BudgetPressureStats;

typedef struct {
    size_t current;
    size_t peak;
    size_t active_allocations;
    size_t allocation_count;
    size_t free_count;
    size_t phase_peak;
    char high_water_phase[24];
} BudgetCategoryStats;

/* Stored in otherwise-unused allocation-header bytes so transaction
   isolation has no per-allocation footprint cost on the PSP. */
typedef uint32_t BudgetAllocationOwner;

#define BUDGET_ALLOCATION_OWNER_NONE UINT32_C(0)
#define BUDGET_OWNER_TRACK_SLOTS 32u

typedef struct {
    BudgetAllocationOwner owner;
    uint32_t active_allocations;
    uint64_t min_sequence;
} BudgetOwnerTrack;

typedef struct {
    size_t limit;
    size_t current;
    size_t peak;
    size_t allocation_count;
    size_t free_count;
    size_t failure_count;
    size_t injected_failure_count;
    /* Nonzero means the empty-ledger recovery found accounting drift. Keep
       this historical so reconciliation cannot hide a repaired invariant. */
    size_t accounting_repair_count;
    size_t failure_injection_countdown;
    bool failure_injection_enabled;
    void *allocation_head;
    uint64_t next_sequence;
    BudgetAllocationOwner active_allocation_owner;
    BudgetAllocationOwner next_allocation_owner;
    BudgetOwnerTrack owner_tracks[BUDGET_OWNER_TRACK_SLOTS];
    size_t untracked_owner_allocations;
    BudgetAllocationOwner untracked_high_water_owner;
    uint8_t last_owner_slot;
    BudgetCategoryStats categories[BUDGET_CATEGORY_COUNT];
    size_t global_peak_categories[BUDGET_CATEGORY_COUNT];
    BudgetPressureStats pressure[BUDGET_PRESSURE_COUNT];
    size_t pressure_decisions;
    size_t pressure_avoided_bytes;
    size_t pressure_saved_bytes;
    size_t external_reserved;
    size_t external_reserved_peak;
    /* See budget_set_reclaim_hook(). */
    size_t (*reclaim_hook)(void *opaque, size_t needed_bytes);
    void *reclaim_opaque;
    bool reclaim_active;
    /* Set by budget_make_room_between_builds() for its hook call. */
    bool reclaim_between_builds;
    size_t reclaim_calls;
    size_t reclaimed_bytes;
#ifdef TILEFINCH_LIBRARY
    void *arena;
    void *(*resize)(void *, void *, size_t);
#endif
#if defined(TILEFINCH_OWNER_CHECKS)
    /* The first thread to mutate the ledger owns it. */
#if defined(__PSP__)
    int owner_thread;  /* SceUID */
#else
    pthread_t owner_thread;
#endif
    bool owner_thread_bound;
#endif
} Budget;

/* The Budget intrusive list is deliberately unlocked: only its owning
   thread may allocate, free, reserve or roll back. Worker threads use a
   BudgetConcurrentPool. With TILEFINCH_OWNER_CHECKS a mutation from any
   other thread is reported and counted; on the host it also aborts unless
   made non-fatal, while the PSP keeps running so the exit report can publish
   the count. Without it these are no-ops and cost nothing. */
#if defined(TILEFINCH_OWNER_CHECKS)
/* Deliberate handoff: the calling thread becomes the owner. */
void budget_adopt_current_thread(Budget *budget);
unsigned long budget_owner_violations(void);
void budget_owner_checks_set_fatal(bool fatal);
#else
static inline void budget_adopt_current_thread(Budget *budget)
{
    (void) budget;
}
static inline unsigned long budget_owner_violations(void) { return 0; }
static inline void budget_owner_checks_set_fatal(bool fatal) { (void) fatal; }
#endif

/* A logical charge for memory whose physical storage lives outside the
   Budget heap (for example inline facade tables or a separately synchronized
   transport pool). It participates in the ordinary intrusive ledger and
   category reconciliation without allocating a dummy payload. */
typedef struct {
    Budget *budget;
    void *token;
} BudgetReservation;

/*
 * A bounded allocator for foreign libraries which may invoke allocation
 * callbacks from worker threads.  Its state is intentionally opaque: the
 * parent Budget receives one conservative reservation on the owning thread,
 * while individual worker-thread allocations are tracked behind a small
 * independent lock.  This keeps the Budget intrusive list single-threaded
 * and avoids putting a lock on every DOM/style/layout allocation.
 *
 * Both BudgetReservation and BudgetConcurrentPool must be zero-initialized
 * before first use. The owner must stop and join every foreign worker before
 * destroy. Destroy fails closed while any pool allocation remains live and
 * leaves the parent reservation in place so a lifecycle error cannot
 * disappear from teardown accounting.
 */
#define BUDGET_CONCURRENT_POOL_STORAGE_SIZE 192
typedef union {
    max_align_t alignment;
    unsigned char bytes[BUDGET_CONCURRENT_POOL_STORAGE_SIZE];
} BudgetConcurrentPool;

typedef struct {
    size_t limit;
    size_t current;
    size_t peak;
    size_t active_allocations;
    size_t allocation_count;
    size_t free_count;
    size_t failure_count;
} BudgetConcurrentPoolMetrics;

void budget_init(Budget *budget, size_t limit);
/* Optional-memory reclaim. Before refusing an allocation, reallocation or
   reservation for lack of room, the Budget calls `hook` (on its owning
   thread) with the shortfall, then retries once. The hook may free Budget
   allocations that hold only optional, rebuildable data (caches) and returns
   the bytes it released; it must not allocate and is never re-entered.
   Injected failures do not call it. This lets an accelerator cache use room
   the page is not using without ever being the reason an allocation fails.
   A NULL hook removes it. */
typedef size_t (*BudgetReclaimHook)(void *opaque, size_t needed_bytes);
void budget_set_reclaim_hook(Budget *budget, BudgetReclaimHook hook,
                             void *opaque);
/* True when at least `free_bytes` are unused, first asking the reclaim hook
   (once) to release optional cache memory if they are not. */
bool budget_make_room(Budget *budget, size_t free_bytes);
/* budget_make_room() from a point where no layout build is borrowing a
   cache (reclaim_between_builds is set for the hook): the hook may then
   also release caches a build holds while it runs. */
bool budget_make_room_between_builds(Budget *budget, size_t free_bytes);
void budget_inject_failure_after(Budget *budget, size_t successful_attempts);
void budget_clear_failure_injection(Budget *budget);
/* Lexbor's allocator table is process-global. Install refuses to replace an
   owner with live Lexbor allocations; uninstall likewise requires the
   supplied current owner to have no live Lexbor allocations. */
bool budget_install_lexbor(Budget *budget);
bool budget_uninstall_lexbor(Budget *budget);
bool budget_lexbor_is_installed(const Budget *budget);
void *budget_malloc_category(Budget *budget, BudgetCategory category,
                             size_t size);
/* Allocate a payload on a 64-byte boundary with no allocator metadata in
   either adjacent payload cache line. This is the only Budget allocation
   form suitable for buffers shared with the PSP Media Engine or DMAC. The
   usable size remains the requested size; the ledger also charges alignment
   and end padding so cache maintenance may safely round the range to 64. */
void *budget_malloc_cacheline_category(Budget *budget,
                                       BudgetCategory category,
                                       size_t size);
void *budget_calloc_category(Budget *budget, BudgetCategory category,
                             size_t count, size_t size);
void *budget_realloc_category(Budget *budget, BudgetCategory category,
                              void *ptr, size_t size);
void *budget_malloc(Budget *budget, size_t size);
void *budget_calloc(Budget *budget, size_t count, size_t size);
void *budget_realloc(Budget *budget, void *ptr, size_t size);
void budget_free(Budget *budget, void *ptr);

/* Overflow-checked array and scaled-buffer allocation helpers. Return NULL
   before touching the allocator when count * element_size (+ extra) overflows
   size_t (critical on 32-bit PSP builds). */
static inline bool budget_checked_mul_size(size_t a, size_t b, size_t *out)
{
#if defined(__GNUC__) || defined(__clang__)
    size_t product = 0;
    if (__builtin_mul_overflow(a, b, &product)) return false;
    *out = product;
    return true;
#else
    if (a != 0 && b > SIZE_MAX / a) return false;
    *out = a * b;
    return true;
#endif
}

static inline void *budget_alloc_array_category(
    Budget *budget, BudgetCategory category, size_t count, size_t element_size)
{
    size_t total = 0;
    if (!budget_checked_mul_size(count, element_size, &total)) return NULL;
    return budget_malloc_category(budget, category, total);
}

static inline void *budget_alloc_array(
    Budget *budget, size_t count, size_t element_size)
{
    size_t total = 0;
    if (!budget_checked_mul_size(count, element_size, &total)) return NULL;
    return budget_malloc(budget, total);
}

static inline void *budget_realloc_array_category(
    Budget *budget, BudgetCategory category, void *ptr,
    size_t count, size_t element_size)
{
    size_t total = 0;
    if (!budget_checked_mul_size(count, element_size, &total)) return NULL;
    return budget_realloc_category(budget, category, ptr, total);
}

static inline void *budget_realloc_array(
    Budget *budget, void *ptr, size_t count, size_t element_size)
{
    size_t total = 0;
    if (!budget_checked_mul_size(count, element_size, &total)) return NULL;
    return budget_realloc(budget, ptr, total);
}

static inline void *budget_alloc_mul_add(
    Budget *budget, size_t count, size_t element_size, size_t extra)
{
    size_t total = 0;
    if (!budget_checked_mul_size(count, element_size, &total)
        || total > SIZE_MAX - extra) {
        return NULL;
    }
    return budget_malloc(budget, total + extra);
}

static inline void *budget_alloc_bytes_mul3_category(
    Budget *budget, BudgetCategory category, size_t a, size_t b, size_t c)
{
    size_t ab = 0, total = 0;
    if (!budget_checked_mul_size(a, b, &ab)
        || !budget_checked_mul_size(ab, c, &total)) {
        return NULL;
    }
    return budget_malloc_category(budget, category, total);
}
size_t budget_usable_size(const void *ptr);
/* Charge for an ordinary allocation of this payload, including its header. */
size_t budget_malloc_charge(size_t size);
bool budget_owns(const Budget *budget, const void *ptr);
size_t budget_remaining(const Budget *budget);
bool budget_pressure_required(const Budget *budget, size_t working_bytes,
                              size_t reserve_bytes);
const char *budget_pressure_reason_name(BudgetPressureReason reason);
void budget_record_pressure(Budget *budget, BudgetPressureReason reason,
                            size_t avoided_bytes, size_t saved_bytes);
void budget_report_pressure(const Budget *budget, FILE *stream);
/* Print every active allocation of a category at or above minimum_size
   (diagnostic; size, 24-bit owner tag, and allocation sequence). */
void budget_report_active(const Budget *budget, BudgetCategory category,
                          size_t minimum_size, FILE *stream);

size_t budget_active_allocations(const Budget *budget,
                                 size_t *largest_payload);
uint64_t budget_checkpoint(const Budget *budget);
void budget_rollback(Budget *budget, uint64_t checkpoint);
void budget_rollback_category(Budget *budget, uint64_t checkpoint,
                              BudgetCategory category);
/* Allocation owners isolate overlapping transactions which share a category.
   Enter/leave calls are nestable; newly allocated blocks inherit the active
   owner, while realloc preserves the original block's owner. */
bool budget_allocation_owner_create(Budget *budget,
                                    BudgetAllocationOwner *owner);
BudgetAllocationOwner budget_allocation_owner_enter(
    Budget *budget, BudgetAllocationOwner owner);
void budget_allocation_owner_leave(Budget *budget,
                                    BudgetAllocationOwner previous_owner);
void budget_rollback_owner_category(Budget *budget,
                                    BudgetAllocationOwner owner,
                                    BudgetCategory category);
/* Live owned charges (including headers), excluding external storage.
   Only visits allocations newer than checkpoint, like budget_rollback. */
size_t budget_owner_category_bytes_since(const Budget *budget,
                                         BudgetAllocationOwner owner,
                                         BudgetCategory category,
                                         uint64_t checkpoint);
const char *budget_category_name(BudgetCategory category);
bool budget_categories_reconcile(const Budget *budget);
void budget_mark_phase(Budget *budget, const char *phase);
void budget_report(Budget *budget, const char *phase, FILE *stream);
void budget_report_categories(Budget *budget, const char *phase,
                              FILE *stream);
void budget_dump_active(const Budget *budget, FILE *stream,
                        size_t maximum_entries);

/* Memory-study diagnostics (host builds and PSP validation builds only;
   a shipping PSP image defines none of these, so a call there fails to
   link). See docs/engineering/VALIDATION_RECORDS.md, "Memory make-up". */
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
#define TILEFINCH_MEMORY_DIAGNOSTICS 1
#endif
/* The Budget charge (header included) of a live Budget allocation and its
   category, or 0 when `ptr` is NULL or not a Budget payload. */
size_t budget_allocation_charge(const void *ptr, BudgetCategory *category);
/* Called on the owning thread, from inside the allocation that raised
   `budget`'s global peak, each time the peak has risen by at least `step`
   bytes since the previous call. It must not allocate from `budget`. One
   observer per process; NULL removes it. */
typedef void (*BudgetPeakObserver)(void *opaque, const Budget *budget);
void budget_set_peak_observer(const Budget *budget, BudgetPeakObserver fn,
                              void *opaque, size_t step);

bool budget_reservation_acquire(BudgetReservation *reservation,
                                Budget *budget, BudgetCategory category,
                                size_t bytes);
void budget_reservation_release(BudgetReservation *reservation);

bool budget_concurrent_pool_init(BudgetConcurrentPool *pool, Budget *budget,
                                 BudgetCategory category, size_t limit);
void *budget_concurrent_pool_malloc(BudgetConcurrentPool *pool, size_t size);
void *budget_concurrent_pool_calloc(BudgetConcurrentPool *pool,
                                    size_t count, size_t size);
void *budget_concurrent_pool_realloc(BudgetConcurrentPool *pool, void *ptr,
                                     size_t size);
void budget_concurrent_pool_free(BudgetConcurrentPool *pool, void *ptr);
size_t budget_concurrent_pool_usable_size(
    const BudgetConcurrentPool *pool, const void *ptr);
bool budget_concurrent_pool_metrics(const BudgetConcurrentPool *pool,
                                    BudgetConcurrentPoolMetrics *metrics);
bool budget_concurrent_pool_destroy(BudgetConcurrentPool *pool);
#ifndef __PSP__
/* Owner-thread only. Each of two cooperative owners pays the entire
   pool ceiling. The last owner must use destroy, not leave. */
bool budget_concurrent_pool_join(BudgetConcurrentPool *pool, Budget *budget);
bool budget_concurrent_pool_leave(BudgetConcurrentPool *pool, Budget *budget);
#endif

/* Opt-in host fault-campaign probe. Keep callsite capture outside the
   shipping allocator and off the PSP: ordinary builds pay no branch, field,
   or text cost. A probe records only actual injected refusals, not normal
   capacity refusals or NULL returned by realloc(ptr, 0). */
#if defined(TILEFINCH_BUDGET_CALLSITE_TRACE) && !defined(__PSP__) \
    && !defined(TILEFINCH_BUDGET_IMPLEMENTATION)
static inline void budget_trace_injected_callsite(const Budget *budget,
    size_t before, const char *file, unsigned line)
{
    if (budget != NULL && budget->injected_failure_count != before)
        fprintf(stderr, "budget-refused-site %s:%u\n", file, line);
}

static inline void *budget_malloc_category_at(Budget *budget,
    BudgetCategory category, size_t size, const char *file, unsigned line)
{
    size_t before = budget != NULL ? budget->injected_failure_count : 0;
    void *result = budget_malloc_category(budget, category, size);
    budget_trace_injected_callsite(budget, before, file, line);
    return result;
}

static inline void *budget_calloc_category_at(Budget *budget,
    BudgetCategory category, size_t count, size_t size,
    const char *file, unsigned line)
{
    size_t before = budget != NULL ? budget->injected_failure_count : 0;
    void *result = budget_calloc_category(budget, category, count, size);
    budget_trace_injected_callsite(budget, before, file, line);
    return result;
}

static inline void *budget_realloc_category_at(Budget *budget,
    BudgetCategory category, void *ptr, size_t size,
    const char *file, unsigned line)
{
    size_t before = budget != NULL ? budget->injected_failure_count : 0;
    void *result = budget_realloc_category(budget, category, ptr, size);
    budget_trace_injected_callsite(budget, before, file, line);
    return result;
}

static inline void *budget_malloc_at(Budget *budget, size_t size,
    const char *file, unsigned line)
{
    size_t before = budget != NULL ? budget->injected_failure_count : 0;
    void *result = budget_malloc(budget, size);
    budget_trace_injected_callsite(budget, before, file, line);
    return result;
}

static inline void *budget_calloc_at(Budget *budget, size_t count,
    size_t size, const char *file, unsigned line)
{
    size_t before = budget != NULL ? budget->injected_failure_count : 0;
    void *result = budget_calloc(budget, count, size);
    budget_trace_injected_callsite(budget, before, file, line);
    return result;
}

static inline void *budget_realloc_at(Budget *budget, void *ptr,
    size_t size, const char *file, unsigned line)
{
    size_t before = budget != NULL ? budget->injected_failure_count : 0;
    void *result = budget_realloc(budget, ptr, size);
    budget_trace_injected_callsite(budget, before, file, line);
    return result;
}

#define budget_malloc_category(b, c, s) \
    budget_malloc_category_at((b), (c), (s), __FILE__, __LINE__)
#define budget_calloc_category(b, c, n, s) \
    budget_calloc_category_at((b), (c), (n), (s), __FILE__, __LINE__)
#define budget_realloc_category(b, c, p, s) \
    budget_realloc_category_at((b), (c), (p), (s), __FILE__, __LINE__)
#define budget_malloc(b, s) \
    budget_malloc_at((b), (s), __FILE__, __LINE__)
#define budget_calloc(b, n, s) \
    budget_calloc_at((b), (n), (s), __FILE__, __LINE__)
#define budget_realloc(b, p, s) \
    budget_realloc_at((b), (p), (s), __FILE__, __LINE__)
#endif
#endif

/* The node-handle table: slots, generations and the pointer index, wrapper
   leases and their sweep, slot retirement and exhaustion-time reclamation;
   with js_event_state.inc, event-state retention; and the lifetime of
   detached subtrees (deferred discards, owned-tree teardown, native pins).
   Part of the DOM bridge owner (src/js_dom/js_dom_private.h). */

#include "js_dom/js_dom_private.h"

static int64_t bridge_node_handle(const DomBridge *bridge, size_t slot)
{
    if (bridge == NULL || slot >= bridge->node_count
        || bridge->nodes[slot] == NULL
        || bridge->node_generations[slot] == 0
        || bridge->node_generations[slot]
               >= DOM_BRIDGE_NODE_GENERATION_MAX) return 0;
    return (int64_t) (((uint32_t) bridge->node_generations[slot]
                       << DOM_BRIDGE_NODE_INDEX_BITS)
                      | (uint32_t) (slot + 1));
}

static size_t bridge_node_index_home(const DomBridge *bridge,
                                     const lxb_dom_node_t *node)
{
    uintptr_t key = (uintptr_t) node;
    uint32_t mixed = (uint32_t) (key >> 3);
#if UINTPTR_MAX > UINT32_MAX
    mixed ^= (uint32_t) (key >> 35);
#endif
    mixed *= UINT32_C(2654435761);
    /* The hash's high bits scaled to the index (which need not be a power
       of two): a multiply and a shift. */
    return (size_t) (((uint64_t) mixed * bridge->node_index_capacity) >> 32);
}

static size_t bridge_node_index_next(const DomBridge *bridge, size_t at)
{
    return at + 1u == bridge->node_index_capacity ? 0 : at + 1u;
}

/* The slot holding `node`, or SIZE_MAX. Compares pointers only: a slot may
   hold a pointer whose node has since been destroyed. */
size_t js_dom_bridge_node_index_find(const DomBridge *bridge,
                                     const lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL || bridge->node_index == NULL)
        return SIZE_MAX;
    size_t at = bridge_node_index_home(bridge, node);
    for (size_t probes = 0; probes < bridge->node_index_capacity;
         probes++) {
        uint16_t entry = bridge->node_index[at];
        if (entry == 0u) return SIZE_MAX;
        if (bridge->nodes[entry - 1u] == node) return entry - 1u;
        at = bridge_node_index_next(bridge, at);
    }
    return SIZE_MAX;
}

static void bridge_node_index_insert(DomBridge *bridge, size_t slot)
{
    size_t at = bridge_node_index_home(bridge, bridge->nodes[slot]);
    while (bridge->node_index[at] != 0u)
        at = bridge_node_index_next(bridge, at);
    bridge->node_index[at] = (uint16_t) (slot + 1u);
}

/* Remove `slot` while bridge->nodes[slot] still holds its pointer. Linear
   probing with backward-shift deletion keeps every run unbroken. */
static void bridge_node_index_remove(DomBridge *bridge, size_t slot)
{
    size_t hole = bridge_node_index_home(bridge, bridge->nodes[slot]);
    for (size_t probes = 0;; probes++) {
        if (probes == bridge->node_index_capacity
            || bridge->node_index[hole] == 0u) return;
        if (bridge->node_index[hole] == (uint16_t) (slot + 1u)) break;
        hole = bridge_node_index_next(bridge, hole);
    }
    for (size_t at = bridge_node_index_next(bridge, hole);
         bridge->node_index[at] != 0u;
         at = bridge_node_index_next(bridge, at)) {
        size_t home = bridge_node_index_home(
            bridge, bridge->nodes[bridge->node_index[at] - 1u]);
        /* The entry may fill the hole unless its home lies cyclically in
           (hole, at]. */
        bool stays = hole <= at ? home > hole && home <= at
                                : home > hole || home <= at;
        if (stays) continue;
        bridge->node_index[hole] = bridge->node_index[at];
        hole = at;
    }
    bridge->node_index[hole] = 0u;
}

/* Two entries per slot keep the load factor at or below one half. */
static size_t bridge_node_index_capacity_for(size_t capacity)
{
    return 2u * capacity;
}

/* The slot arrays' one block (bridge_node_table_resize carves it). */
static size_t bridge_node_table_block_bytes(size_t capacity)
{
    return capacity * (sizeof(lxb_dom_node_t *) + sizeof(uintptr_t))
        + capacity * sizeof(uint32_t)
        + capacity / 32u * 3u * sizeof(uint32_t)
        + capacity * sizeof(uint16_t) + capacity;
}

/* The bytes the table keeps beyond its current size once it holds
   `capacity` slots: the larger block and pointer index, and the lazily
   allocated wrapper references and owner tags. (The move itself briefly
   holds both blocks; the Budget admits that like any allocation.) */
static size_t bridge_node_table_growth_bytes(const DomBridge *bridge,
                                             size_t capacity)
{
    if (capacity <= bridge->node_capacity) return 0;
    size_t added = capacity - bridge->node_capacity;
    size_t bytes = bridge_node_table_block_bytes(capacity)
        - bridge_node_table_block_bytes(bridge->node_capacity)
        + (bridge_node_index_capacity_for(capacity)
           - bridge->node_index_capacity) * sizeof(uint16_t);
    if (bridge->wrapper_refs != NULL) bytes += added * sizeof(void *);
    if (bridge->node_owner_tags != NULL) bytes += added;
    return bytes;
}

/* Moves the slot table to `capacity` slots (a multiple of 32, at least the
   current one). Every array, including the lazily allocated wrapper
   references and owner tags, is resized before anything is published: a
   refusal leaves the table exactly as it was (an array already enlarged
   only carries unused, initialized tail entries). Slot numbers, and so
   handles, are unchanged; only the pointer index is rebuilt. */
static bool bridge_node_table_resize(DomBridge *bridge, size_t capacity)
{
    if (bridge == NULL || bridge->budget == NULL || capacity == 0
        || capacity % 32u != 0 || capacity > DOM_BRIDGE_NODE_LIMIT_MAX
        || capacity < bridge->node_capacity) return false;
    if (capacity == bridge->node_capacity) return true;
    size_t index_capacity = bridge_node_index_capacity_for(capacity);
    unsigned char *block = budget_calloc(
        bridge->budget, 1, bridge_node_table_block_bytes(capacity));
    if (block == NULL) return false;
    uint16_t *index = budget_calloc(
        bridge->budget, index_capacity, sizeof(uint16_t));
    if (index == NULL) {
        budget_free(bridge->budget, block);
        return false;
    }
    if (bridge->wrapper_refs != NULL) {
        void **refs = budget_realloc(
            bridge->budget, bridge->wrapper_refs,
            capacity * sizeof(void *));
        if (refs == NULL) {
            budget_free(bridge->budget, index);
            budget_free(bridge->budget, block);
            return false;
        }
        for (size_t at = bridge->node_capacity; at < capacity; at++)
            refs[at] = NULL;
        bridge->wrapper_refs = refs;
    }
    if (bridge->node_owner_tags != NULL) {
        unsigned char *tags = budget_realloc(
            bridge->budget, bridge->node_owner_tags, capacity);
        if (tags == NULL) {
            budget_free(bridge->budget, index);
            budget_free(bridge->budget, block);
            return false;
        }
        memset(tags + bridge->node_capacity, 0,
               capacity - bridge->node_capacity);
        bridge->node_owner_tags = tags;
    }
    /* Widest first, so every array is aligned (capacity is a multiple of
       32). */
    lxb_dom_node_t **nodes = (lxb_dom_node_t **) (void *) block;
    uintptr_t *owners = (uintptr_t *) (void *) (nodes + capacity);
    uint32_t *leases = (uint32_t *) (void *) (owners + capacity);
    uint32_t *reusable = leases + capacity;
    uint32_t *held = reusable + capacity / 32u;
    uint32_t *kept = held + capacity / 32u;
    uint16_t *generations = (uint16_t *) (void *) (kept + capacity / 32u);
    unsigned char *flags = (unsigned char *) (generations + capacity);
    size_t old = bridge->node_capacity;
    if (old != 0) {
        memcpy(nodes, bridge->nodes, old * sizeof(*nodes));
        memcpy(owners, bridge->node_owner_document_identities,
               old * sizeof(*owners));
        memcpy(generations, bridge->node_generations,
               old * sizeof(*generations));
        memcpy(leases, bridge->node_wrapper_leases, old * sizeof(*leases));
        memcpy(reusable, bridge->node_reusable_bits,
               old / 32u * sizeof(*reusable));
        memcpy(kept, bridge->node_handle_kept_bits,
               old / 32u * sizeof(*kept));
        memcpy(flags, bridge->node_retention_flags, old);
    }
    /* The arrays share one block whose base is `nodes`. */
    budget_free(bridge->budget, bridge->nodes);
    budget_free(bridge->budget, bridge->node_index);
    bridge->nodes = nodes;
    bridge->node_owner_document_identities = owners;
    bridge->node_generations = generations;
    bridge->node_wrapper_leases = leases;
    bridge->node_reusable_bits = reusable;
    bridge->node_wrapper_held_bits = held;
    bridge->node_handle_kept_bits = kept;
    bridge->node_retention_flags = flags;
    bridge->node_index = index;
    bridge->node_index_capacity = index_capacity;
    bridge->node_capacity = capacity;
    for (size_t slot = 0; slot < bridge->node_count; slot++)
        if (bridge->nodes[slot] != NULL)
            bridge_node_index_insert(bridge, slot);
    return true;
}

bool js_rt_bridge_node_table_init(DomBridge *bridge, size_t limit,
                                  size_t initial)
{
    if (bridge == NULL || bridge->nodes != NULL) return false;
    if (limit == 0) limit = DOM_BRIDGE_NODE_LIMIT;
    if (limit > DOM_BRIDGE_NODE_LIMIT_MAX) limit = DOM_BRIDGE_NODE_LIMIT_MAX;
    limit -= limit % 32u;
    if (limit == 0) return false;
    bridge->node_capacity_limit = limit;
    initial -= initial % 32u;
    if (initial < 32u) initial = 32u;
    return bridge_node_table_resize(bridge, initial < limit ? initial : limit);
}

void js_rt_bridge_node_table_free(DomBridge *bridge)
{
    if (bridge == NULL) return;
    budget_free(bridge->budget, bridge->mutations);
    bridge->mutations = NULL;
    bridge->mutations_unrecorded = false;
    budget_free(bridge->budget, bridge->nodes);
    budget_free(bridge->budget, bridge->node_index);
    budget_free(bridge->budget, bridge->whole_document_written);
    bridge->whole_document_written = NULL;
    bridge->whole_document_written_length = 0;
    bridge->whole_document_writer = NULL;
    /* Teardown frees the document, deferred subtrees with it. */
    budget_free(bridge->budget, bridge->deferred_discards);
    bridge->deferred_discards = NULL;
    bridge->deferred_discard_count = 0;
    bridge->deferred_discard_capacity = 0;
    bridge->nodes = NULL;
    bridge->node_owner_document_identities = NULL;
    bridge->node_generations = NULL;
    bridge->node_wrapper_leases = NULL;
    bridge->node_reusable_bits = NULL;
    bridge->node_wrapper_held_bits = NULL;
    bridge->node_handle_kept_bits = NULL;
    bridge->node_retention_flags = NULL;
    bridge->node_index = NULL;
    bridge->node_index_capacity = 0;
    bridge->node_capacity = 0;
    bridge->node_count = 0;
    bridge->node_reusable_low_word = 0;
    /* The registry names handles of the table just freed. */
    budget_free(bridge->budget, bridge->shadow_root_handles);
    bridge->shadow_root_handles = NULL;
    bridge->shadow_root_count = 0;
    bridge->shadow_root_capacity = 0;
    bridge->shadow_detached_version = 0;
}

/* The capacity one growth step reaches: double up to
   DOM_BRIDGE_NODE_BUDGET_CAPACITY, then DOM_BRIDGE_NODE_GROWTH_STEP more
   slots, never past the policy's ceiling. A step past the Budget capacity
   allocates little at a time, so it fits the memory a nearly full page
   still has. */
static size_t bridge_node_table_next_capacity(const DomBridge *bridge)
{
    size_t capacity = bridge->node_capacity;
    if (capacity < DOM_BRIDGE_NODE_BUDGET_CAPACITY) {
        capacity *= 2u;
        if (capacity > DOM_BRIDGE_NODE_BUDGET_CAPACITY)
            capacity = DOM_BRIDGE_NODE_BUDGET_CAPACITY;
    } else {
        capacity += DOM_BRIDGE_NODE_GROWTH_STEP;
    }
    return capacity > bridge->node_capacity_limit
        ? bridge->node_capacity_limit : capacity;
}

/* Whether the step to `capacity` may allocate: up to the Budget capacity
   whenever the Budget allows; past it only while the page keeps the
   presentation reserve free beside the step (script_admission.h), as a
   shadow root or a script must. `make_room` lets optional caches give way
   first. */
static bool bridge_node_table_growth_admitted(const DomBridge *bridge,
                                              size_t capacity, bool make_room)
{
    if (capacity <= DOM_BRIDGE_NODE_BUDGET_CAPACITY || bridge->budget == NULL)
        return true;
    return script_admission_affordable_bytes(bridge->budget, 0, make_room)
        >= bridge_node_table_growth_bytes(bridge, capacity);
}

bool js_rt_bridge_node_table_can_grow(const DomBridge *bridge)
{
    if (bridge == NULL || bridge->node_capacity >= bridge->node_capacity_limit)
        return false;
    return bridge_node_table_growth_admitted(
        bridge, bridge_node_table_next_capacity(bridge), false);
}

/* One growth step when every slot is live, up to the policy's ceiling. A
   refusal (of the memory admission or of the Budget) leaves the table full
   and registration reports exhaustion as before. */
static bool bridge_node_table_grow(DomBridge *bridge)
{
    if (bridge == NULL || bridge->node_capacity >= bridge->node_capacity_limit)
        return false;
    size_t capacity = bridge_node_table_next_capacity(bridge);
    if (!bridge_node_table_growth_admitted(bridge, capacity, true)) {
        if (bridge->result != NULL
            && bridge->result->dom_handle_growth_refusals != SIZE_MAX)
            bridge->result->dom_handle_growth_refusals++;
        return false;
    }
#if defined(TILEFINCH_FRAME_LITE)
    uint64_t growth_started = tilefinch_platform_monotonic_time_us();
#endif
    bool grown = bridge_node_table_resize(bridge, capacity);
#if defined(TILEFINCH_FRAME_LITE)
    if (grown) {
        uint64_t spent = tilefinch_platform_monotonic_time_us()
            - growth_started;
        tilefinch_frame_lite_counters.handle_growths++;
        tilefinch_frame_lite_counters.handle_growth_us += spent;
        if (spent > tilefinch_frame_lite_counters.handle_growth_max_us)
            tilefinch_frame_lite_counters.handle_growth_max_us = spent;
    }
#endif
    if (!grown) {
        if (bridge->result != NULL
            && bridge->result->dom_handle_growth_refusals != SIZE_MAX)
            bridge->result->dom_handle_growth_refusals++;
        return false;
    }
    if (bridge->result != NULL) {
        bridge->result->dom_handle_slot_capacity = bridge->node_capacity;
        if (bridge->result->dom_handle_growths != SIZE_MAX)
            bridge->result->dom_handle_growths++;
    }
    return true;
}

static void bridge_node_set_reusable(DomBridge *bridge, size_t slot,
                                     bool reusable)
{
    uint32_t bit = UINT32_C(1) << (slot % 32u);
    if (reusable) {
        bridge->node_reusable_bits[slot / 32u] |= bit;
        if (slot / 32u < bridge->node_reusable_low_word)
            bridge->node_reusable_low_word = slot / 32u;
    } else {
        bridge->node_reusable_bits[slot / 32u] &= ~bit;
    }
}

static void bridge_keep_node_slot(DomBridge *bridge, size_t slot)
{
    bridge->node_handle_kept_bits[slot / 32u] |= UINT32_C(1) << (slot % 32u);
}

static bool bridge_node_slot_kept(const DomBridge *bridge, size_t slot)
{
    return (bridge->node_handle_kept_bits[slot / 32u]
            & (UINT32_C(1) << (slot % 32u))) != 0u;
}

void js_rt_bridge_keep_node_handle(DomBridge *bridge, int64_t handle)
{
    size_t slot = 0;
    if (js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        bridge_keep_node_slot(bridge, slot);
}

/* The lowest NULL slot whose generation can still advance, or SIZE_MAX.
   The search starts at node_reusable_low_word, below which every word is
   clear, so registering into a table with no free slot (every new node
   while a page builds) reads no words instead of all of them. */
static size_t bridge_first_reusable_slot(DomBridge *bridge)
{
    size_t words = (bridge->node_count + 31u) / 32u;
    size_t word = bridge->node_reusable_low_word;
    for (; word < words; word++) {
        uint32_t bits = bridge->node_reusable_bits[word];
        if (bits != 0u) break;
    }
    if (bridge->result != NULL)
        bridge->result->dom_handle_slot_search_words +=
            word - bridge->node_reusable_low_word;
    bridge->node_reusable_low_word = word;
    return word < words
        ? word * 32u + (size_t) __builtin_ctz(bridge->node_reusable_bits[word])
        : SIZE_MAX;
}

static void bridge_notify_node_state_retired(DomBridge *bridge,
                                             int64_t handle, bool wrapper_only)
{
    if (bridge == NULL || bridge->host == NULL
        || bridge->host->context == NULL || handle <= 0) return;
    JSContext *context = bridge->host->context;
    if (JS_IsFunction(
            context, js_rt_bridge_trusted_hook(
                bridge, SCRIPT_HOST_RETIRE_NATIVE_NODE_STATE))) {
        JSValue arguments[2] = {JS_NewInt64(context, handle),
                               JS_NewBool(context, wrapper_only)};
        JSValue result = JS_Call(
            context,
            js_rt_bridge_trusted_hook(
                bridge, SCRIPT_HOST_RETIRE_NATIVE_NODE_STATE),
            JS_UNDEFINED, 2, arguments);
        JS_FreeValue(context, arguments[0]);
        if (JS_IsException(result)) {
            JSValue exception = JS_GetException(context);
            JS_FreeValue(context, exception);
        }
        JS_FreeValue(context, result);
    }
}

/* The tables that hold one entry per admitted root share its hard bound
   (DOM_BRIDGE_SHADOW_ROOT_LIMIT). */
_Static_assert(DOCUMENT_ADOPTION_ROOT_LIMIT == DOM_BRIDGE_SHADOW_ROOT_LIMIT
               && STYLE_SHADOW_SCOPE_LIMIT == DOM_BRIDGE_SHADOW_ROOT_LIMIT,
               "shadow-root tables must share the bridge's bound");

JSValue js_dom_register_shadow_root(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    size_t slot = 0;
    if (bridge == NULL || argc < 1) return JS_FALSE;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        || bridge->nodes[slot]->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return JS_FALSE;
    }
    bool reclaim = argc > 1 && JS_ToBool(context, argv[1]) > 0;
    size_t write = 0;
retry:
    write = 0;
    for (size_t read = 0; read < bridge->shadow_root_count; read++) {
        size_t existing_slot = 0;
        uint32_t existing = bridge->shadow_root_handles[read];
        if (!js_rt_bridge_node_slot_for_handle(
                bridge, (int64_t) existing, &existing_slot)) continue;
        if (existing == (uint32_t) handle) return JS_TRUE;
        bridge->shadow_root_handles[write++] = existing;
    }
    bridge->shadow_root_count = write;
    /* Memory-based admission (DOM_BRIDGE_SHADOW_ROOT_COST_BYTES): the
       root and its content must fit beside the presentation reserve, as
       a script must. Optional caches give way first. */
    bool admitted = write < DOM_BRIDGE_SHADOW_ROOT_LIMIT
        && (write < DOM_BRIDGE_SHADOW_ROOT_BASE || bridge->budget == NULL
            || script_admission_affordable_bytes(bridge->budget, 0, true)
                   >= DOM_BRIDGE_SHADOW_ROOT_COST_BYTES);
    if (admitted && write == bridge->shadow_root_capacity) {
        size_t capacity = bridge->shadow_root_capacity == 0 ? 64u
            : bridge->shadow_root_capacity * 2u;
        if (capacity > DOM_BRIDGE_SHADOW_ROOT_LIMIT)
            capacity = DOM_BRIDGE_SHADOW_ROOT_LIMIT;
        uint32_t *grown = budget_realloc(bridge->budget,
                                         bridge->shadow_root_handles,
                                         capacity * sizeof(*grown));
        if (grown == NULL) {
            admitted = false;
        } else {
            bridge->shadow_root_handles = grown;
            bridge->shadow_root_capacity = capacity;
        }
    }
    if (!admitted) {
        if (reclaim) {
            reclaim = false;
            /* The bootstrap has released only disconnected cache ownership.
               Reuse the handle-table sweep and its unproductive-GC backoff;
               author-held roots and connected wrappers remain live. */
            js_dom_bridge_reclaim_node_slots(bridge, bridge->nodes[slot], true);
            /* Reclamation runs the retirement hook: resolve again. */
            if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
                || bridge->nodes[slot]->type != LXB_DOM_NODE_TYPE_ELEMENT)
                return JS_FALSE;
            goto retry;
        }
        return JS_FALSE;
    }
    /* Style resolution recognises the carrier by this native-only mark
       (shadow composition, document.h). Marking is a host style write,
       which restyles only the host's subtree: its light children now
       compose through the carrier, which itself became one. */
    lxb_dom_node_t *carrier = bridge->nodes[slot];
    uint64_t before = document_style_generation();
    bool manual = argc > 2 && JS_ToBool(context, argv[2]) > 0;
    if (!(manual ? document_mark_manual_shadow_carrier(bridge->document, carrier)
                 : document_mark_shadow_carrier(carrier))) return JS_FALSE;
    lxb_dom_node_t *host = carrier->parent;
    if (host != NULL && host->type == LXB_DOM_NODE_TYPE_ELEMENT
        && js_rt_bridge_computed_style_drop_within(bridge, &host, 1))
        js_rt_bridge_computed_style_host_described(bridge, before);
    bridge->shadow_root_handles[write] = (uint32_t) handle;
    bridge->shadow_root_count = write + 1u;
    bridge->shadow_detached_version = 0;
    bridge->shadow_reclaim_gc_skip = 0;
    bridge->shadow_reclaim_gc_backoff = 0;
    return JS_TRUE;
}

static void bridge_wrapper_ref_clear(DomBridge *bridge, size_t slot);
static void bridge_set_event_state(DomBridge *bridge, size_t slot,
                                   unsigned char event, bool stuck);

/* Event state, defined in js_event_state.inc (included further down). */
static void bridge_hold_detached_event_state(DomBridge *bridge, size_t slot);
static void bridge_reopen_stuck_tree(DomBridge *bridge, lxb_dom_node_t *root);
static bool bridge_event_retry_open(const DomBridge *bridge);
static TILEFINCH_COLD_PATH void bridge_retry_event_releases(DomBridge *bridge);

static int64_t bridge_invalidate_node_slot_impl(
    DomBridge *bridge, size_t slot, bool notify)
{
    if (bridge == NULL || slot >= bridge->node_count
        || bridge->nodes[slot] == NULL) return 0;
    int64_t retired_handle = bridge_node_handle(bridge, slot);
    if (retired_handle != 0
        && bridge->fullscreen_node_handle == retired_handle) {
        if (bridge->stylesheet != NULL) {
            ((Stylesheet *) bridge->stylesheet)->fullscreen_node = NULL;
        }
        bridge->fullscreen_node_handle = 0;
        if (bridge->relayout_dirty != NULL) *bridge->relayout_dirty = true;
    }
    bridge_node_index_remove(bridge, slot);
    bridge->nodes[slot] = NULL;
    bridge_wrapper_ref_clear(bridge, slot);
    bridge->node_owner_document_identities[slot] = 0;
    if (bridge->node_owner_tags != NULL) bridge->node_owner_tags[slot] = 0;
    /* Never wrap an incarnation: a wrapped handle could make an arbitrarily
       old JavaScript wrapper refer to an unrelated replacement node.  A slot
       that reaches DOM_BRIDGE_NODE_GENERATION_MAX (about 32,000
       incarnations) is retired. */
    if (bridge->node_generations[slot]
        < DOM_BRIDGE_NODE_GENERATION_MAX) {
        bridge->node_generations[slot]++;
    }
    bridge_node_set_reusable(
        bridge, slot,
        bridge->node_generations[slot] < DOM_BRIDGE_NODE_GENERATION_MAX);
    bridge->node_handle_kept_bits[slot / 32u] &=
        ~(UINT32_C(1) << (slot % 32u));
    bridge_set_event_state(bridge, slot, 0, false);
    bridge->events.holder_epoch++;
    bridge->node_retention_flags[slot] =
        notify ? 0 : BRIDGE_NODE_PENDING_RETIRE_NOTIFY;
    if (bridge->result != NULL
        && bridge->result->dom_handle_slots_live != 0) {
        bridge->result->dom_handle_slots_live--;
    }
    if (notify) bridge_notify_node_state_retired(bridge, retired_handle, false);
    return retired_handle;
}

void bridge_invalidate_node_slot(DomBridge *bridge, size_t slot)
{
    (void) bridge_invalidate_node_slot_impl(bridge, slot, true);
}

/* Deliver the deferred retirement callbacks for the slots one discard
   retired. Only that discard sets the pending bit, and it always drains its
   own slots here, so the retire bitmap names every pending slot. */
static void bridge_notify_pending_node_retirements(
    DomBridge *bridge, const unsigned char *retire_slots,
    size_t first_slot, size_t last_slot)
{
    if (bridge == NULL || retire_slots == NULL || first_slot > last_slot)
        return;
    size_t bytes = (bridge->node_count + 7u) / 8u;
    if (bytes > last_slot / 8u + 1u) bytes = last_slot / 8u + 1u;
    for (size_t byte = first_slot / 8u; byte < bytes; byte++) {
        if (retire_slots[byte] == 0) continue;
        for (size_t bit = 0; bit < 8u; bit++) {
            if ((retire_slots[byte] & (1u << bit)) == 0) continue;
            size_t slot = byte * 8u + bit;
            /* A callback below may reenter and grow the table. */
            if (slot >= bridge->node_count
                || (bridge->node_retention_flags[slot]
                    & BRIDGE_NODE_PENDING_RETIRE_NOTIFY) == 0) continue;
            bridge->node_retention_flags[slot] &=
                (unsigned char) ~BRIDGE_NODE_PENDING_RETIRE_NOTIFY;
            uint32_t generation = bridge->node_generations[slot];
            if (generation <= 1) continue;
            int64_t handle = (int64_t) (
                ((generation - 1u) << DOM_BRIDGE_NODE_INDEX_BITS)
                | (uint32_t) (slot + 1u));
            bridge_notify_node_state_retired(bridge, handle, false);
        }
    }
}

/* The adopted owner tag (see DomBridge.node_owner_tags) of a node no
   adoption has tagged: the document's for a connected node, the template
   contents owner's inside template contents, else that of the nearest
   tagged ancestor of its detached tree. Nodes parsed into an adopted tree
   thereby take its owner, as the DOM's insert steps adopt them. */
unsigned char js_dom_bridge_node_owner_tag_inherited(
    const DomBridge *bridge, const lxb_dom_node_t *node)
{
    const lxb_dom_node_t *root = node;
    for (size_t steps = 0; root->parent != NULL; steps++) {
        if (steps >= DOM_TRAVERSAL_VISIT_LIMIT) return 1;
        root = root->parent;
    }
    if (root->type == LXB_DOM_NODE_TYPE_DOCUMENT) return 1;
    if (root->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT
        && lxb_dom_interface_document_fragment(root)->host != NULL)
        return 2;
    for (const lxb_dom_node_t *at = node->parent;
         at != NULL && bridge->node_owner_tags != NULL; at = at->parent) {
        size_t slot = js_dom_bridge_node_index_find(bridge, at);
        if (slot != SIZE_MAX && bridge->node_owner_tags[slot] != 0)
            return bridge->node_owner_tags[slot];
    }
    return 1;
}

int64_t js_rt_bridge_find_node_handle(const DomBridge *bridge,
                                      const lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL || bridge->nodes == NULL) return 0;
    size_t slot = js_dom_bridge_node_index_find(bridge, node);
    /* A slot captured for another document's node at this address is not
       this node's handle; registration replaces it. */
    if (slot == SIZE_MAX || bridge->node_owner_document_identities[slot]
            != js_rt_node_owner_identity(node)) return 0;
    return bridge_node_handle(bridge, slot);
}

int64_t js_rt_bridge_register_node(DomBridge *bridge, lxb_dom_node_t *node)
{
    if (bridge == NULL || node == NULL) return 0;
    if (bridge->nodes == NULL) return 0;
    uintptr_t owner = js_rt_node_owner_identity(node);
    const size_t none = SIZE_MAX;
    size_t reusable = none;
    size_t existing = js_dom_bridge_node_index_find(bridge, node);
    if (existing != SIZE_MAX) {
        if (bridge->node_owner_document_identities[existing] == owner)
            return bridge_node_handle(bridge, existing);
        /* An allocator may reuse a just-destroyed address for a node in a
           different document.  The captured owner prevents an old handle
           from silently acquiring that new identity. */
        bridge_invalidate_node_slot(bridge, existing);
        /* The retirement callback is JavaScript; it may have registered
           this node or claimed the freed slot meanwhile. */
        size_t again = js_dom_bridge_node_index_find(bridge, node);
        if (again != SIZE_MAX
            && bridge->node_owner_document_identities[again] == owner)
            return bridge_node_handle(bridge, again);
        if ((bridge->node_reusable_bits[existing / 32u]
             & (UINT32_C(1) << (existing % 32u))) != 0u)
            reusable = existing;
    }
    if (reusable == none) {
        size_t first = bridge_first_reusable_slot(bridge);
        if (first != SIZE_MAX) reusable = first;
    }
    /* A table below DOM_BRIDGE_NODE_LIMIT grows as soon as it is full: a
       table of that size would have had a free slot, so reclaiming here
       would run a collection no page ran before tables started small. */
    if (reusable == none && bridge->node_count == bridge->node_capacity
        && bridge->node_capacity < DOM_BRIDGE_NODE_LIMIT)
        (void) bridge_node_table_grow(bridge);
    if (reusable == none
        && bridge->node_count == bridge->node_capacity) {
        /* Dead wrappers are reclaimed first, exactly as at a fixed-size
           table; only a table that is genuinely live grows. */
        js_dom_bridge_reclaim_node_slots(bridge, node, false);
        /* Reclamation runs retirement callbacks, which may have registered
           this node meanwhile. */
        size_t again = js_dom_bridge_node_index_find(bridge, node);
        if (again != SIZE_MAX
            && bridge->node_owner_document_identities[again] == owner)
            return bridge_node_handle(bridge, again);
        size_t first = bridge_first_reusable_slot(bridge);
        if (first != SIZE_MAX) reusable = first;
        else if (bridge->node_count == bridge->node_capacity)
            (void) bridge_node_table_grow(bridge);
    }
    if (reusable == none) {
        if (bridge->node_count == bridge->node_capacity) {
            if (bridge->result != NULL
                && bridge->result->dom_handle_exhaustions != SIZE_MAX) {
                bridge->result->dom_handle_exhaustions++;
            }
            return 0;
        }
        reusable = bridge->node_count++;
        bridge->node_generations[reusable] = 1;
        if (bridge->result != NULL
            && bridge->result->dom_handle_slots_high_water
                   < bridge->node_count) {
            bridge->result->dom_handle_slots_high_water = bridge->node_count;
        }
    } else if (bridge->result != NULL
               && bridge->result->dom_handle_slot_reuses != SIZE_MAX) {
        bridge->result->dom_handle_slot_reuses++;
    }
    bridge->nodes[reusable] = node;
    bridge->node_owner_document_identities[reusable] = owner;
    /* An owner turn's sweep may release it if no wrapper or record names
       it by then. */
    bridge_arm_wrapper_sweep(bridge);
    bridge_node_set_reusable(bridge, reusable, false);
    bridge_node_index_insert(bridge, reusable);
    /* Tag at registration: once script holds the node, removal from its
       tree must not change its owner. */
    if (bridge->node_owner_tags != NULL)
        bridge->node_owner_tags[reusable] =
            js_dom_bridge_node_owner_tag_inherited(bridge, node);
    if (bridge->result != NULL) {
        if (bridge->result->dom_handle_slots_live != SIZE_MAX) {
            bridge->result->dom_handle_slots_live++;
        }
        if (bridge->result->dom_handle_slots_peak
            < bridge->result->dom_handle_slots_live) {
            bridge->result->dom_handle_slots_peak =
                bridge->result->dom_handle_slots_live;
        }
    }
    return bridge_node_handle(bridge, reusable);
}

static void bridge_wrapper_ref_clear(DomBridge *bridge, size_t slot)
{
    if (bridge == NULL || bridge->wrapper_refs == NULL
        || bridge->host == NULL || bridge->host->runtime == NULL) return;
    /* A kept wrapper's reference ends with its slot's weak target (only a
       rebind replaces that while the wrapper lives). */
    if ((bridge->node_retention_flags[slot] & BRIDGE_NODE_EVENT_KEPT) != 0)
        bridge_set_event_state(bridge, slot, 0, false);
    if (bridge->wrapper_refs[slot] != NULL)
        JS_FreeWeakTarget(bridge->host->runtime,
                          js_rt_bridge_wrapper_ref(bridge, slot));
    bridge->wrapper_refs[slot] = NULL;
}

/* Before the realm is freed: drop every stored reference and the table. */
void js_rt_bridge_wrapper_refs_free(DomBridge *bridge)
{
    if (bridge == NULL) return;
    if (bridge->fast_proto_mask != 0) {
        for (uint32_t i = 0; i < DOM_FAST_PROTO_COUNT; i++) {
            if ((bridge->fast_proto_mask & (UINT32_C(1) << i)) != 0)
                JS_FreeValueRT(bridge->host->runtime, bridge->fast_protos[i]);
        }
        bridge->fast_proto_mask = 0;
    }
    for (size_t i = 0; i < DOM_LOCAL_NAME_CACHE_SLOTS; i++) {
        if (bridge->local_name_cache_tags[i] != 0) {
            JS_FreeValueRT(bridge->host->runtime,
                           bridge->local_name_cache_values[i]);
            bridge->local_name_cache_tags[i] = 0;
        }
    }
    for (int i = 0; i < bridge->wrapper_plain_key_count; i++)
        JS_FreeAtomRT(bridge->host->runtime, bridge->wrapper_plain_keys[i]);
    bridge->wrapper_plain_key_count = 0;
    if (bridge->atom_handle != JS_ATOM_NULL) {
        JS_FreeAtomRT(bridge->host->runtime, bridge->atom_handle);
        bridge->atom_handle = JS_ATOM_NULL;
    }
    if (bridge->atom_detached_parent != JS_ATOM_NULL) {
        JS_FreeAtomRT(bridge->host->runtime, bridge->atom_detached_parent);
        bridge->atom_detached_parent = JS_ATOM_NULL;
    }
    if (bridge->wrapper_refs == NULL) return;
    for (size_t slot = 0; slot < bridge->node_capacity; slot++)
        bridge_wrapper_ref_clear(bridge, slot);
    budget_free(bridge->budget, bridge->wrapper_refs);
    bridge->wrapper_refs = NULL;
}

static lxb_dom_node_t *bridge_owned_lifetime_root(lxb_dom_node_t *node);
static JSGCWeakTrace bridge_trace_detached;
static bool bridge_wrapper_slot_live(DomBridge *bridge, size_t slot);

static bool bridge_tree_has_peers(const lxb_dom_node_t *root,
                                  const lxb_dom_node_t *node)
{
    return root != node || root->first_child || root->local_name == LXB_TAG_TEMPLATE;
}

/* Around a collection. A wrapper with nothing on it can die and be remade
   from its node; one with an expando, or that is a WeakMap key, cannot: the
   page reaches that state through the element, and the element is still in
   the document. So for one collection those wrappers count as referenced.
   The hold ends with the collection and is decided afresh by the next, so a
   removed element's wrapper dies as any other, and no wrapper of a plain
   node stays. The collections js_dom_bridge_reclaim_detached adds hold a
   detached tree's too (detached_state_held). Neither direction may allocate
   or call script. */
void js_rt_bridge_hold_stateful_wrappers(DomBridge *bridge, bool hold)
{
    if (bridge == NULL || bridge->wrapper_refs == NULL
        || bridge->host == NULL || bridge->wrapper_plain_key_count == 0) return;
    JSRuntime *runtime = bridge->host->runtime;
    if (!hold) {
        if (bridge->node_wrappers_held == 0) return;
        if (bridge->result != NULL
            && bridge->node_wrappers_held > bridge->result->dom_handle_wrappers_held_peak)
            bridge->result->dom_handle_wrappers_held_peak = bridge->node_wrappers_held;
        for (size_t word = 0; word <= bridge->node_count / 32u
             && word < bridge->node_capacity / 32u; word++) {
            uint32_t bits = bridge->node_wrapper_held_bits[word];
            bridge->node_wrapper_held_bits[word] = 0;
            for (unsigned bit = 0; bits != 0; bit++, bits >>= 1)
                if ((bits & 1u) != 0)
                    JS_FreeValueRT(runtime,
                                   js_rt_bridge_wrapper_ref(
                                       bridge, word * 32u + bit));
        }
        bridge->node_wrappers_held = 0;
        return;
    }
    for (size_t slot = 0; slot < bridge->node_count; slot++) {
        if ((bridge->node_retention_flags[slot] & BRIDGE_NODE_LIVE_WRAPPER) == 0
            || bridge->nodes[slot] == NULL
            || !JS_WeakTargetCarriesState(runtime,
                                          js_rt_bridge_wrapper_ref(
                                              bridge, slot),
                                          bridge->wrapper_plain_keys,
                                          bridge->wrapper_plain_key_count))
            continue;
        lxb_dom_node_t *root = bridge_owned_lifetime_root(bridge->nodes[slot]);
        if (root != NULL && root->type != LXB_DOM_NODE_TYPE_DOCUMENT
            && !bridge->detached_state_held) {
            /* Do not root the whole detached tree. Only the collector can
               distinguish a reachable peer from a cycle of wrappers. */
            if (bridge_tree_has_peers(root, bridge->nodes[slot]))
                JS_TraceWeakEdges(runtime, bridge_trace_detached);
            continue;
        }
        JS_DupValueRT(runtime, js_rt_bridge_wrapper_ref(bridge, slot));
        bridge->node_wrapper_held_bits[slot / 32u] |= 1u << (slot % 32u);
        bridge->node_wrappers_held++;
    }
}

/* __tilefinchNodeWrapper(handle): the live wrapper the handle's slot
   references, else null. The slot's weak target is the wrapper cache: a
   script-side map and a WeakRef object per wrapper cost two records per
   wrapper. Without an argument: how many slots reference a live wrapper;
   with a true second argument: the slot's lease (both for tests). */
JSValue js_dom_node_wrapper(JSContext *context, JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    size_t slot = 0;
    if (argc == 0) {
        uint32_t live = 0;
        for (size_t at = 0; bridge != NULL && bridge->wrapper_refs != NULL
             && at < bridge->node_count; at++) {
            if (bridge->wrapper_refs[at] == NULL) continue;
            JSValue wrapper = JS_WeakTargetDeref(context,
                js_rt_bridge_wrapper_ref(bridge, at));
            if (JS_IsObject(wrapper)) live++;
            JS_FreeValue(context, wrapper);
        }
        return JS_NewUint32(context, live);
    }
    if (bridge == NULL || bridge->wrapper_refs == NULL) return JS_NULL;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        return JS_NULL;
    if (argc > 1 && JS_ToBool(context, argv[1]))
        return JS_NewUint32(context, bridge->node_wrapper_leases[slot]);
    if (bridge->wrapper_refs[slot] == NULL) return JS_NULL;
    JSValue wrapper = JS_WeakTargetDeref(context,
        js_rt_bridge_wrapper_ref(bridge, slot));
    if (JS_IsObject(wrapper)) return wrapper;
    JS_FreeValue(context, wrapper);
    return JS_NULL;
}

/* __tilefinchKeepNodeHandle(handle): a handle-keyed bootstrap table names
   the handle, so its connected node keeps the slot when its wrapper dies. */
JSValue js_dom_keep_node_handle(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    if (bridge != NULL && argc > 0) {
        if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
        js_rt_bridge_keep_node_handle(bridge, handle);
    }
    return JS_UNDEFINED;
}

/* A new lease on the slot for `wrapper` (held weakly: that is the wrapper
   cache), or none for a non-object. */
static JSValue bridge_retain_wrapper(JSContext *context, DomBridge *bridge,
                                     size_t slot, JSValueConst wrapper)
{
    uint32_t lease = bridge->node_wrapper_leases[slot];
    if (lease == UINT32_MAX) {
        /* At this practically unreachable boundary, retain the native handle
           permanently rather than wrap a lease and let an ancient finalizer
           invalidate a current wrapper. */
        bridge_pin_node_slot(bridge, slot);
        return JS_NewInt32(context, 0);
    }
    if (JS_IsObject(wrapper)) {
        if (bridge->wrapper_refs == NULL) {
            bridge->wrapper_refs = budget_calloc(
                bridge->budget, bridge->node_capacity, sizeof(void *));
        }
        if (bridge->wrapper_refs == NULL) {
            /* Rebinding can be materializing an author-held secondary node.
               Keep its native lifetime safe even when tracking refuses, but
               do not publish an untrackable lease as a successful cache. */
            bridge_pin_node_slot(bridge, slot);
            return JS_ThrowOutOfMemory(context);
        }
        void *ptr = JS_VALUE_GET_PTR(wrapper);
        if (bridge->wrapper_refs[slot] == ptr) {
            /* Renew the lease without acquiring another weak reference. */
            if ((bridge->node_retention_flags[slot]
                 & BRIDGE_NODE_EVENT_KEPT) != 0)
                bridge_set_event_state(bridge, slot, 0, false);
        } else {
            /* Acquire before replacing: a refusal leaves the old cache,
               lease and held event state intact. */
            JSValue target = JS_NewWeakTarget(context, wrapper);
            if (JS_IsException(target)) return target;
            bridge_wrapper_ref_clear(bridge, slot);
            bridge->wrapper_refs[slot] = JS_VALUE_GET_PTR(target);
        }
    } else {
        bridge_wrapper_ref_clear(bridge, slot);
    }
    lease++;
    if (lease == 0) lease = 1;
    bridge->node_wrapper_leases[slot] = lease;
    bridge->node_retention_flags[slot] |= BRIDGE_NODE_LIVE_WRAPPER;
    bridge->node_wrapper_sweep_remaining = bridge->node_count;
    return JS_NewInt64(context, lease);
}

JSValue js_dom_retain_node_wrapper(JSContext *context,
                                   JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    size_t slot = 0;
    if (argc < 1) return JS_NewInt32(context, 0);
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) {
        return JS_NewInt32(context, 0);
    }
    return bridge_retain_wrapper(context, bridge, slot,
                                 argc > 1 ? argv[1] : JS_UNDEFINED);
}

/* What a wrapper holds that a new wrapper would have again: the three keys
   every wrapper is built with, then bootstrap's caches of what its node can
   answer (the owner document and namespace, from native state, and the live
   children collection and childNodes list). Bootstrap's private slots (attribute objects, a
   sheet) count as caches too, and are not listed: they were reclaimed with
   the wrapper before and a page's sheets can be large. Anything else on a
   wrapper is the page's, and keeps it through a collection. */
static void bridge_note_plain_wrapper_keys(JSContext *context,
                                           DomBridge *bridge,
                                           const JSAtom keys[3])
{
    static const char *const caches[] = {
        "__tilefinchAdoptedOwner", "__tilefinchChildrenCollection",
        "__tilefinchChildNodeList", "__namespaceURI"
    };
    _Static_assert(3u + sizeof(caches) / sizeof(caches[0])
                       <= DOM_BRIDGE_WRAPPER_PLAIN_KEYS,
                   "plain wrapper keys must fit");
    int count = 0;
    for (unsigned i = 0; i < 3; i++)
        bridge->wrapper_plain_keys[count++] = JS_DupAtom(context, keys[i]);
    for (size_t i = 0; i < sizeof(caches) / sizeof(caches[0]); i++) {
        JSAtom atom = JS_NewAtom(context, caches[i]);
        /* A refused name only holds more wrappers than it needs to. */
        if (atom != JS_ATOM_NULL) bridge->wrapper_plain_keys[count++] = atom;
    }
    bridge->wrapper_plain_key_count = count;
}

static JSValue bridge_build_plain_wrapper(
    JSContext *context, DomBridge *bridge, JSValueConst proto,
    int64_t handle, JSValueConst handle_value, JSValueConst listeners)
{
    JSValue node = JS_NewObjectProto(context, proto);
    if (JS_IsException(node)) return node;
    const JSAtom *keys = bridge->wrapper_plain_keys;
    bool ok = JS_DefinePropertyValue(context, node, keys[0],
                                     JS_DupValue(context, handle_value), 0) >= 0
        && JS_DefinePropertyValue(context, node, keys[1],
                                  JS_DupValue(context, node),
                                  JS_PROP_WRITABLE) >= 0
        && JS_DefinePropertyValue(context, node, keys[2],
                                  JS_DupValue(context, listeners),
                                  JS_PROP_WRITABLE) >= 0;
    size_t slot = 0;
    if (ok && js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) {
        JSValue lease = bridge_retain_wrapper(context, bridge, slot, node);
        ok = !JS_IsException(lease);
    }
    if (ok) return node;
    JS_FreeValue(context, node);
    return JS_EXCEPTION;
}

/* __tilefinchCacheFastProto(index, proto): lazily caches the nativeLayer
   prototype for one fast-path node/tag kind once the realm first wraps it. */
JSValue js_dom_cache_fast_proto(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int32_t index = -1;
    if (bridge == NULL || argc < 2) return JS_UNDEFINED;
    if (JS_ToInt32(context, &index, argv[0]) < 0) return JS_EXCEPTION;
    if (index < 0 || (uint32_t) index >= DOM_FAST_PROTO_COUNT
        || !JS_IsObject(argv[1]))
        return JS_UNDEFINED;
    uint32_t bit = UINT32_C(1) << (uint32_t) index;
    if ((bridge->fast_proto_mask & bit) != 0)
        JS_FreeValue(context, bridge->fast_protos[index]);
    bridge->fast_protos[index] = JS_DupValue(context, argv[1]);
    bridge->fast_proto_mask |= bit;
    return JS_UNDEFINED;
}

/* Maps a common native node to its fast_protos[] index, or -1 to fall back
   to the full JavaScript wrapper path (SVG, non-HTML namespaces, custom
   elements, Document/Doctype, or uncommon tags). */
static int bridge_fast_proto_index(lxb_dom_node_t *node)
{
    if (node == NULL) return -1;
    switch (node->type) {
    case LXB_DOM_NODE_TYPE_TEXT: return 0;
    case LXB_DOM_NODE_TYPE_COMMENT: return 1;
    case LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT: return 2;
    case LXB_DOM_NODE_TYPE_ELEMENT:
        break;
    default:
        return -1;
    }
    if (node->ns != LXB_NS_HTML || node->prefix != LXB_NS__UNDEF
        || node->owner_document == NULL)
        return -1;
    lxb_dom_element_t *el = lxb_dom_interface_element(node);
    int cstate = (int) el->custom_state;
    if (cstate == 1 || cstate == 3) return -1;
    if (el->first_attr != NULL) {
        size_t is_len = 0;
        if (document_attribute(node, "is", &is_len) != NULL) return -1;
    }
    switch (node->local_name) {
    case LXB_TAG_ARTICLE: case LXB_TAG_ASIDE: case LXB_TAG_B:
    case LXB_TAG_CODE: case LXB_TAG_DD: case LXB_TAG_DT: case LXB_TAG_EM:
    case LXB_TAG_FIGCAPTION: case LXB_TAG_FIGURE: case LXB_TAG_FOOTER:
    case LXB_TAG_HEADER: case LXB_TAG_I: case LXB_TAG_KBD: case LXB_TAG_MAIN:
    case LXB_TAG_MARK: case LXB_TAG_NAV: case LXB_TAG_NOSCRIPT:
    case LXB_TAG_S: case LXB_TAG_SECTION: case LXB_TAG_SMALL:
    case LXB_TAG_STRONG: case LXB_TAG_SUB: case LXB_TAG_SUP:
    case LXB_TAG_U: case LXB_TAG_WBR:
        return 3; /* HTMLElement */
    case LXB_TAG_DIV: return 4;
    case LXB_TAG_SPAN: return 5;
    case LXB_TAG_P: return 6;
    case LXB_TAG_A: return 7;
    case LXB_TAG_BUTTON: return 8;
    case LXB_TAG_INPUT: return 9;
    case LXB_TAG_IMG: return 10;
    case LXB_TAG_UL: return 11;
    case LXB_TAG_OL: return 12;
    case LXB_TAG_LI: return 13;
    case LXB_TAG_H1: case LXB_TAG_H2: case LXB_TAG_H3:
    case LXB_TAG_H4: case LXB_TAG_H5: case LXB_TAG_H6:
        return 14;
    case LXB_TAG_PRE: return 15;
    case LXB_TAG_BR: return 16;
    case LXB_TAG_HR: return 17;
    case LXB_TAG_TEMPLATE: return 18;
    case LXB_TAG_SCRIPT: return 19;
    case LXB_TAG_STYLE: return 20;
    case LXB_TAG_FORM: return 21;
    case LXB_TAG_TEXTAREA: return 22;
    case LXB_TAG_LABEL: return 23;
    case LXB_TAG_BLOCKQUOTE: case LXB_TAG_Q:
        return 24;
    case LXB_TAG_BODY: return 25;
    case LXB_TAG_TABLE: return 26;
    case LXB_TAG_TR: return 27;
    case LXB_TAG_TD: case LXB_TAG_TH:
        return 28;
    case LXB_TAG_THEAD: case LXB_TAG_TBODY: case LXB_TAG_TFOOT:
        return 29;
    default:
        return -1;
    }
}

/* __tilefinchWrapFast(handle, listeners): single-call wrapper creation for
   ordinary HTML/Text/Comment/Fragment nodes using lazily cached nativeLayer
   prototypes & key atoms. Returns the wrapper object on hit, an integer slot
   index (0..DOM_FAST_PROTO_COUNT-1) when that kind's prototype should be
   cached after the general path builds it, or undefined to bypass caching. */
JSValue js_dom_wrap_fast(JSContext *context, JSValueConst this_value,
                         int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    size_t slot = 0;
    if (bridge == NULL || argc < 2) return JS_UNDEFINED;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    if (handle <= 0
        || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot))
        return JS_UNDEFINED;
    int proto_index = bridge_fast_proto_index(bridge->nodes[slot]);
    if (proto_index < 0) return JS_UNDEFINED;
    uint32_t bit = UINT32_C(1) << (uint32_t) proto_index;
    if ((bridge->fast_proto_mask & bit) == 0
        || bridge->wrapper_plain_key_count < 3)
        return JS_NewInt32(context, proto_index);
    return bridge_build_plain_wrapper(
        context, bridge, bridge->fast_protos[proto_index],
        handle, argv[0], argv[1]);
}

/* __tilefinchMakeWrapper(prototype, handle, handleKey, classListKey,
   listenersKey, listeners): an ordinary node's wrapper, built and cached in
   one call. wrap()'s other cases stay in script. The keys come from there so
   the shape matches a wrapper it builds: three defineProperty calls and their
   descriptor objects cost more than the rest of a new wrapper together. */
JSValue js_dom_make_wrapper(JSContext *context, JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    if (argc < 6)
        return JS_ThrowTypeError(context, "makeWrapper requires 6 arguments");
    if (JS_ToInt64(context, &handle, argv[1]) < 0)
        return JS_EXCEPTION;
    if (bridge != NULL && bridge->wrapper_plain_key_count >= 3) {
        return bridge_build_plain_wrapper(
            context, bridge, argv[0], handle, argv[1], argv[5]);
    }
    JSValue node = JS_NewObjectProto(context, argv[0]);
    if (JS_IsException(node)) return node;
    JSAtom keys[3] = {JS_ValueToAtom(context, argv[2]),
                      JS_ValueToAtom(context, argv[3]),
                      JS_ValueToAtom(context, argv[4])};
    bool ok = keys[0] != JS_ATOM_NULL && keys[1] != JS_ATOM_NULL
        && keys[2] != JS_ATOM_NULL
        && JS_DefinePropertyValue(context, node, keys[0],
                                  JS_DupValue(context, argv[1]), 0) >= 0
        && JS_DefinePropertyValue(context, node, keys[1],
                                  JS_DupValue(context, node),
                                  JS_PROP_WRITABLE) >= 0
        && JS_DefinePropertyValue(context, node, keys[2],
                                  JS_DupValue(context, argv[5]),
                                  JS_PROP_WRITABLE) >= 0;
    if (ok && bridge != NULL && bridge->wrapper_plain_key_count == 0)
        bridge_note_plain_wrapper_keys(context, bridge, keys);
    for (unsigned i = 0; i < 3; i++)
        if (keys[i] != JS_ATOM_NULL) JS_FreeAtom(context, keys[i]);
    size_t slot = 0;
    if (ok && bridge != NULL
        && js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) {
        JSValue lease = bridge_retain_wrapper(context, bridge, slot, node);
        ok = !JS_IsException(lease);
    }
    if (ok) return node;
    JS_FreeValue(context, node);
    return JS_EXCEPTION;
}

bool bridge_node_is_connected(const lxb_dom_node_t *node)
{
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) return true;
    }
    return false;
}

/* The root that answered yes last is tried first, live: one ancestor walk
   while it stays connected (a removal is noted before the node leaves, so
   no version says when a yes went stale). A no is kept until the tree
   changes: a host connects only by a mutation the bridge notes after it
   (tree_version; document.write() advances it too) or by a registration.
   A reclaimed handle names a freed node: skipped, as the registration's
   compaction does. */
bool js_rt_bridge_shadow_roots_render(DomBridge *bridge)
{
    if (bridge == NULL || bridge->shadow_root_count == 0) return false;
    size_t count = bridge->shadow_root_count;
    size_t hint = bridge->shadow_rendering_hint < count
        ? bridge->shadow_rendering_hint : 0;
    size_t slot = 0;
    if (js_rt_bridge_node_slot_for_handle(
            bridge, bridge->shadow_root_handles[hint], &slot)
        && bridge_node_is_connected(bridge->nodes[slot])) return true;
    if (bridge->shadow_detached_version == bridge->tree_version + 1u)
        return false;
    for (size_t i = 1; i < count; i++) {
        size_t at = (hint + i) % count;
        if (!js_rt_bridge_node_slot_for_handle(
                bridge, bridge->shadow_root_handles[at], &slot)) continue;
        if (bridge_node_is_connected(bridge->nodes[slot])) {
            bridge->shadow_rendering_hint = at;
            return true;
        }
    }
    bridge->shadow_detached_version = bridge->tree_version + 1u;
    return false;
}

static lxb_dom_node_t *bridge_owned_lifetime_root(lxb_dom_node_t *node);
static bool bridge_subtree_may_contain(lxb_dom_node_t *root,
                                       const lxb_dom_node_t *node);

/* Wrapper-only retirements a sweep hands to the bootstrap in one call,
   instead of one JavaScript call per released wrapper. */
typedef struct {
    int64_t handles[64];
    size_t count;
} BridgeRetiredWrappers;

static void bridge_retired_wrappers_flush(DomBridge *bridge,
                                          BridgeRetiredWrappers *batch)
{
    if (batch == NULL || batch->count == 0) return;
    size_t count = batch->count;
    batch->count = 0;
    JSContext *context = bridge->host == NULL ? NULL : bridge->host->context;
    JSValue list = JS_UNDEFINED;
    if (count > 1 && context != NULL
        && JS_IsFunction(context,
                         js_rt_bridge_trusted_hook(
                             bridge, SCRIPT_HOST_RETIRE_NATIVE_NODE_STATE))) {
        /* Handles are below 2^53, so a Float64Array carries them exactly. */
        double values[sizeof(batch->handles) / sizeof(batch->handles[0])];
        for (size_t i = 0; i < count; i++) values[i] = (double) batch->handles[i];
        JSValue buffer = JS_NewArrayBufferCopy(
            context, (const uint8_t *) values, count * sizeof(values[0]));
        /* The constructor reads (buffer, byteOffset, length) unpadded. */
        JSValueConst view[3] = {buffer, JS_UNDEFINED, JS_UNDEFINED};
        if (!JS_IsException(buffer))
            list = JS_NewTypedArray(context, 3, view, JS_TYPED_ARRAY_FLOAT64);
        JS_FreeValue(context, buffer);
    }
    bool listed = JS_IsObject(list);
    if (!listed) {
        /* A refused list falls back to the per-handle notice. */
        JS_FreeValue(context, list);
        if (context != NULL && JS_HasException(context))
            JS_FreeValue(context, JS_GetException(context));
        for (size_t i = 0; i < count; i++)
            bridge_notify_node_state_retired(bridge, batch->handles[i], true);
        return;
    }
    JSValue arguments[2] = {list, JS_TRUE};
    JSValue result = JS_Call(
        context,
        js_rt_bridge_trusted_hook(bridge,
                                  SCRIPT_HOST_RETIRE_NATIVE_NODE_STATE),
        JS_UNDEFINED, 2, arguments);
    JS_FreeValue(context, list);
    if (JS_IsException(result)) JS_FreeValue(context, JS_GetException(context));
    JS_FreeValue(context, result);
}

/* Whether the slot of `node`, connected, whose wrapper just died, may
   retire now, so that the node's next registration takes a new slot and
   handle and its next wrapper is built as on a first access. Nothing that
   names the old handle may outlive it:
   - no native pin, event state (rooted, held or kept listeners and
     handlers) or held-tree mark;
   - no kept handle: no native record or handle-keyed bootstrap table names
     it (node_handle_kept_bits);
   - no adopted owner tag a new registration would not inherit (only the
     document's: connected nodes inherit 1);
   - not the document, a shadow root's carrier or the fullscreen element.
   A dead wrapper carried no page state: one with an expando or used as a
   weak key is held through each collection while its node is connected
   (js_rt_bridge_hold_stateful_wrappers). Only the owner-turn sweep asks:
   inside a task the bootstrap may hold handles native code returned that
   it has not wrapped yet. */
static bool bridge_connected_slot_releasable(const DomBridge *bridge,
                                             size_t slot,
                                             const lxb_dom_node_t *node)
{
    if ((bridge->node_retention_flags[slot]
         & (BRIDGE_NODE_RETAINING | BRIDGE_NODE_EVENT_STATE
            | BRIDGE_NODE_EVENT_STUCK | BRIDGE_NODE_EVENT_IN_HELD_TREE)) != 0
        || bridge_node_slot_kept(bridge, slot)
        || (bridge->node_owner_tags != NULL
            && bridge->node_owner_tags[slot] > 1u)
        || node->type == LXB_DOM_NODE_TYPE_DOCUMENT
        || document_node_is_shadow_carrier(node))
        return false;
    int64_t handle = bridge_node_handle(bridge, slot);
    return handle != 0 && handle != bridge->fullscreen_node_handle;
}

/* Retires a releasable connected slot. No retirement notice: no bootstrap
   table names the handle (a dead wrapper's wrapper-only notice has gone to
   its batch already). */
static void bridge_release_connected_slot(DomBridge *bridge, size_t slot)
{
    (void) bridge_invalidate_node_slot_impl(bridge, slot, false);
    bridge->node_retention_flags[slot] = 0;
    if (bridge->result != NULL
        && bridge->result->dom_handle_connected_releases != SIZE_MAX)
        bridge->result->dom_handle_connected_releases++;
}

/* Ends the live wrapper identity of `slot` and reclaims its detached
   lifetime tree unless something else retains it. A tree that may contain
   `keep` (a node native code is still using) is left for the wrapper's own
   finalizer. With `batch`, the wrapper-only notice joins it instead of
   calling into JavaScript now. With `release_connected` (the owner-turn
   sweep), a connected node's slot retires too when nothing names its
   handle (bridge_connected_slot_releasable). Returns the handle slots
   released. */
static size_t bridge_release_wrapper_slot(DomBridge *bridge, size_t slot,
                                          const lxb_dom_node_t *keep,
                                          BridgeRetiredWrappers *batch,
                                          bool release_connected)
{
    lxb_dom_node_t *node = bridge->nodes[slot];
    int64_t handle = bridge_node_handle(bridge, slot);
    if (batch == NULL) {
        bridge_notify_node_state_retired(bridge, handle, true);
    } else if (handle > 0) {
        if (batch->count == sizeof(batch->handles) / sizeof(batch->handles[0]))
            bridge_retired_wrappers_flush(bridge, batch);
        batch->handles[batch->count++] = handle;
    }
    bridge_wrapper_ref_clear(bridge, slot);
    bridge->node_retention_flags[slot] &=
        (unsigned char) ~BRIDGE_NODE_LIVE_WRAPPER;
    if ((bridge->node_retention_flags[slot] & BRIDGE_NODE_NATIVE_PIN) != 0
        || bridge_node_is_connected(node)) {
        if (release_connected
            && bridge_connected_slot_releasable(bridge, slot, node)) {
            bridge_release_connected_slot(bridge, slot);
            return 1;
        }
        /* A later owner turn may release it (js_rt_bridge_sweep_node_wrappers). */
        if (!release_connected) bridge_arm_wrapper_sweep(bridge);
        if (bridge->result != NULL
            && bridge->result->dom_handle_connected_preserves != SIZE_MAX) {
            bridge->result->dom_handle_connected_preserves++;
        }
        return 0;
    }
    /* A discard below sends full retirements; this wrapper's notice (and
       the batch before it) goes first, as without batching. That is
       JavaScript, so read the slot's node again afterwards. */
    if (batch != NULL && batch->count != 0) {
        bridge_retired_wrappers_flush(bridge, batch);
        node = bridge->nodes[slot];
        if (node == NULL) return 0;
    }
    lxb_dom_node_t *root = bridge_owned_lifetime_root(node);
    /* Template contents have no DOM parent but do have an explicit native
       host. Follow that ownership before deciding: a connected or retained
       template must survive, while an independent discarded fragment must
       not wait forever for another descendant wrapper to die. */
    if (root == NULL || bridge_node_is_connected(root)) return 0;
    /* A detached tree lost a wrapper: perhaps the frozen one that kept it
       from being held. Let the sweep try that tree again. */
    if (bridge->events.stuck_slots != 0) bridge_reopen_stuck_tree(bridge, root);
    if (keep != NULL && bridge_subtree_may_contain(root, keep)) return 0;
    size_t released = js_dom_bridge_discard_unretained_detached_subtree(
        bridge, root);
    if (released != 0 && bridge->result != NULL
        && bridge->result->dom_handle_wrapper_releases != SIZE_MAX) {
        js_rt_saturating_add_size(
            &bridge->result->dom_handle_wrapper_releases, released);
    }
    return released;
}

#ifdef JS_RT_TEST_INSTRUMENTS
JSValue js_dom_release_node_wrapper(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0, lease_value = 0;
    size_t slot = 0;
    if (argc < 2 || JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToInt64(context, &lease_value, argv[1]) < 0
        || lease_value <= 0 || (uint64_t) lease_value > UINT32_MAX
        || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        || bridge->node_wrapper_leases[slot]
               != (uint32_t) lease_value) {
        if (bridge != NULL && bridge->result != NULL
            && bridge->result->dom_handle_stale_releases != SIZE_MAX) {
            bridge->result->dom_handle_stale_releases++;
        }
        return JS_FALSE;
    }
    return bridge_release_wrapper_slot(bridge, slot, NULL, NULL, false) != 0
        ? JS_TRUE : JS_FALSE;
}
#endif

/* Owner turns release dead wrappers' slots in bounded slices. A long
   synchronous task can still fill the table before its next owner turn.
   Registration then sweeps the whole table, collecting first when that alone
   frees too little (a wrapper cycle clears only at a collection). The sweep
   is linear in the table; a collection that frees little backs off within
   one entry into JavaScript, so a genuinely full table cannot turn every
   refused registration into a collection. */
#define BRIDGE_RECLAIM_ENOUGH(bridge) ((bridge)->node_capacity / 64u)
#define BRIDGE_RECLAIM_BACKOFF_MAX 1024u

static size_t bridge_release_dead_wrappers(DomBridge *bridge,
                                           const lxb_dom_node_t *keep)
{
    JSContext *context = bridge->host->context;
    size_t released = 0;
    BridgeRetiredWrappers batch = {.count = 0};
    /* Release callbacks are JavaScript and may grow the table. */
    for (size_t slot = 0; slot < bridge->node_count; slot++) {
        if (bridge->wrapper_refs == NULL) break;
        if ((bridge->node_retention_flags[slot]
             & BRIDGE_NODE_LIVE_WRAPPER) == 0
            || bridge->nodes[slot] == NULL
            || bridge->wrapper_refs[slot] == NULL) continue;
        JSValue wrapper = JS_WeakTargetDeref(context,
            js_rt_bridge_wrapper_ref(bridge, slot));
        bool live = JS_IsObject(wrapper);
        JS_FreeValue(context, wrapper);
        if (!live)
            released += bridge_release_wrapper_slot(bridge, slot, keep, &batch,
                                                    false);
    }
    bridge_retired_wrappers_flush(bridge, &batch);
    return released;
}

void js_rt_bridge_sweep_node_wrappers(DomBridge *bridge)
{
    if (bridge == NULL || bridge->host == NULL || bridge->host->context == NULL
        || bridge->node_reclaim_active) return;
    if (bridge->wrapper_refs == NULL || bridge->node_count == 0) {
        bridge->node_wrapper_sweep_remaining = 0;
        return;
    }
    bridge->node_reclaim_active = true;
    bool holds_open = bridge_event_retry_open(bridge);
    if (bridge->events.release_pending && holds_open) {
        bridge_retry_event_releases(bridge);
        holds_open = bridge_event_retry_open(bridge);
    }
    BridgeRetiredWrappers batch = {.count = 0};
    /* Only between entries into JavaScript (see
       bridge_connected_slot_releasable). */
    bool release_connected = bridge->host->runtime != NULL
        && !JS_IsStackActive(bridge->host->runtime);
    /* Detached nodes whose event state is still rooted. */
    size_t holds[64], hold_count = 0;
    for (size_t work = 0; work < 64 && bridge->node_wrapper_sweep_remaining != 0;
         work++) {
        if (bridge->node_wrapper_sweep_cursor >= bridge->node_count)
            bridge->node_wrapper_sweep_cursor = 0;
        size_t slot = bridge->node_wrapper_sweep_cursor++;
        bridge->node_wrapper_sweep_remaining--;
        if ((bridge->node_retention_flags[slot]
             & (BRIDGE_NODE_EVENT_ROOTED | BRIDGE_NODE_EVENT_KEPT)) != 0
            && (bridge->node_retention_flags[slot]
                & BRIDGE_NODE_EVENT_STUCK) == 0
            && holds_open
            && hold_count < sizeof(holds) / sizeof(holds[0])
            && bridge->nodes[slot] != NULL
            && !bridge_node_is_connected(bridge->nodes[slot]))
            holds[hold_count++] = slot;
        if (bridge->nodes[slot] == NULL) continue;
        if ((bridge->node_retention_flags[slot] & BRIDGE_NODE_LIVE_WRAPPER)
            == 0) {
            /* No wrapper since registration, or a dead one a registration's
               reclaim found mid-task: an owner turn may release it now. */
            if (release_connected
                && bridge_connected_slot_releasable(bridge, slot,
                                                    bridge->nodes[slot])
                && bridge_node_is_connected(bridge->nodes[slot]))
                bridge_release_connected_slot(bridge, slot);
            continue;
        }
        if (bridge->wrapper_refs[slot] == NULL) continue;
        JSValue wrapper = JS_WeakTargetDeref(bridge->host->context,
                                         js_rt_bridge_wrapper_ref(
                                             bridge, slot));
        bool live = JS_IsObject(wrapper);
        JS_FreeValue(bridge->host->context, wrapper);
        if (!live)
            (void) bridge_release_wrapper_slot(bridge, slot, NULL, &batch,
                                               release_connected);
    }
    bridge_retired_wrappers_flush(bridge, &batch);
    /* After the releases: a tree they discarded needs no holder. */
    for (size_t i = 0; i < hold_count; i++)
        bridge_hold_detached_event_state(bridge, holds[i]);
    bridge->node_reclaim_active = false;
}

static bool bridge_shadow_slot_reclaimed(const DomBridge *bridge)
{
    for (size_t i = 0; i < bridge->shadow_root_count; i++)
        if (!js_rt_bridge_node_slot_for_handle(
                bridge, bridge->shadow_root_handles[i], NULL)) return true;
    return false;
}

void js_dom_bridge_reclaim_node_slots(DomBridge *bridge,
                                      const lxb_dom_node_t *keep,
                                      bool shadow_pressure)
{
    if (bridge->host == NULL || bridge->host->runtime == NULL
        || bridge->host->context == NULL || bridge->wrapper_refs == NULL
        || bridge->node_reclaim_active) return;
    bridge->node_reclaim_active = true;
    /* A full shadow registry needs one root, not a fraction of the much
       larger handle table. Its fruitless-collection backoff is independent
       so ordinary handle pressure cannot veto its first useful collection. */
    uint16_t *skip = shadow_pressure ? &bridge->shadow_reclaim_gc_skip
                                    : &bridge->node_reclaim_gc_skip;
    uint16_t *backoff_state = shadow_pressure ? &bridge->shadow_reclaim_gc_backoff
                                            : &bridge->node_reclaim_gc_backoff;
    size_t released = bridge_release_dead_wrappers(bridge, keep);
    bool enough = shadow_pressure ? bridge_shadow_slot_reclaimed(bridge)
        : released >= BRIDGE_RECLAIM_ENOUGH(bridge);
    if (!enough) {
        if (*skip != 0) {
            (*skip)--;
        } else {
            /* As at every explicit full collection: one pass breaks a
               wrapper self-cycle and the next collects what it freed. */
            JS_RunGC(bridge->host->runtime);
            JS_RunGC(bridge->host->runtime);
            released += bridge_release_dead_wrappers(bridge, keep);
            enough = shadow_pressure ? bridge_shadow_slot_reclaimed(bridge)
                : released >= BRIDGE_RECLAIM_ENOUGH(bridge);
            if (!enough) {
                uint32_t backoff = *backoff_state == 0
                    ? 8u : 2u * (uint32_t) *backoff_state;
                if (backoff > BRIDGE_RECLAIM_BACKOFF_MAX)
                    backoff = BRIDGE_RECLAIM_BACKOFF_MAX;
                *backoff_state = (uint16_t) backoff;
                *skip = (uint16_t) backoff;
            }
        }
    }
    if (enough) {
        *skip = 0;
        *backoff_state = 0;
    }
    bridge->node_reclaim_active = false;
}

/* A tree script dropped (a clone, a fragment, a parsed document) is freed
   once a collection has cleared its wrappers, and the collector's threshold
   counts only the JavaScript heap: a page that clones or parses in a loop
   grew the document's memory until something else ran one. The natives that
   create nodes therefore ask here first. A document that grew by a step since
   the last look has its detached trees measured, and only trees worth half a
   step are worth a collection: a page building what it then inserts pays for
   the look alone. */
#define BRIDGE_DETACHED_STEP_MAX (512u * 1024u)
#define BRIDGE_DETACHED_STEP_MIN (96u * 1024u)

static size_t bridge_node_bytes(const lxb_dom_node_t *node)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return node->type == LXB_DOM_NODE_TYPE_TEXT
                || node->type == LXB_DOM_NODE_TYPE_COMMENT
            ? sizeof(lxb_dom_text_t)
                + ((const lxb_dom_character_data_t *) node)->data.length
            : sizeof(*node);
    }
    size_t bytes = sizeof(lxb_html_element_t);
    for (const lxb_dom_attr_t *attr =
             ((const lxb_dom_element_t *) node)->first_attr;
         attr != NULL; attr = attr->next)
        bytes += sizeof(*attr) + (attr->value == NULL ? 0
                                  : attr->value->length);
    return bytes;
}

/* The bytes of the trees outside the document that only wrappers keep.
   Template contents and shadow trees are not walked. */
static size_t bridge_detached_bytes(const DomBridge *bridge)
{
    size_t bytes = 0;
    for (size_t slot = 0; slot < bridge->node_count; slot++) {
        lxb_dom_node_t *root = bridge->nodes[slot];
        if (root == NULL || root->parent != NULL
            || root->type == LXB_DOM_NODE_TYPE_DOCUMENT
            || (root->type == LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT
                && lxb_dom_interface_document_fragment(root)->host != NULL)
            || (bridge->node_retention_flags[slot]
                & BRIDGE_NODE_NATIVE_PIN) != 0) continue;
        DomDocumentOrderTraversal traversal = {.next = root, .boundary = root};
        for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
             at != NULL; at = dom_document_order_next(&traversal))
            bytes += bridge_node_bytes(at);
    }
    return bytes;
}

/* The document's live allocations: nodes, attributes and their strings. */
static size_t bridge_document_allocations(const DomBridge *bridge)
{
    const lxb_dom_document_t *document =
        bridge->document == NULL || bridge->document->html == NULL ? NULL
        : &bridge->document->html->dom_document;
    return document == NULL ? 0
        : document->mraw->ref_count + document->text->ref_count;
}

/* `keep`'s tree is not discarded. The caller holds no other native node. */
void js_dom_bridge_reclaim_detached(DomBridge *bridge,
                                    const lxb_dom_node_t *keep)
{
    if (bridge == NULL || bridge->budget == NULL) return;
    const size_t *current =
        &bridge->budget->categories[BUDGET_CATEGORY_DOM].current;
    size_t allocations = bridge_document_allocations(bridge);
    if (*current < bridge->detached_reclaim_at
        && allocations < bridge->detached_reclaim_allocations) return;
    size_t step = budget_remaining(bridge->budget) / 8u;
    if (step > BRIDGE_DETACHED_STEP_MAX) step = BRIDGE_DETACHED_STEP_MAX;
    if (step < BRIDGE_DETACHED_STEP_MIN) step = BRIDGE_DETACHED_STEP_MIN;
    size_t freed = 0;
    if (bridge->detached_reclaim_at != 0 && !bridge->node_reclaim_active
        && bridge->wrapper_refs != NULL && bridge->host != NULL
        && bridge->host->runtime != NULL && bridge->host->context != NULL) {
        bridge->node_reclaim_active = true;
        (void) bridge_release_dead_wrappers(bridge, keep);
        size_t held = bridge_detached_bytes(bridge);
        if (held >= step / 2u) {
            /* Script may still reach page state on one node of a tree through
               another, which a collection cannot see. This one is only for
               memory, so it leaves such trees to the ordinary ones. */
            bridge->detached_state_held = true;
            JS_RunGC(bridge->host->runtime);
            bridge->detached_state_held = false;
            (void) bridge_release_dead_wrappers(bridge, keep);
            size_t survivors = bridge_detached_bytes(bridge);
            freed = held > survivors ? held - survivors : 0;
            /* As a collector's own threshold: what survived sets the next
               growth, within half of what is left. */
            size_t most = budget_remaining(bridge->budget) / 2u;
            if (survivors > most) survivors = most;
            if (survivors > step) step = survivors;
        }
        bridge->node_reclaim_active = false;
    }
    /* The document's memory never shrinks: freed nodes wait there for its
       next ones. Live allocations therefore count the growth, at the mean
       size so far, and new memory only what the freed did not cover (a few
       long strings). */
    allocations = bridge_document_allocations(bridge);
    size_t mean = allocations == 0 ? 0 : *current / allocations;
    if (mean < 48u) mean = 48u;
    if (mean > 192u) mean = 192u;
    bridge->detached_reclaim_allocations = allocations + step / mean;
    bridge->detached_reclaim_at = *current
        + (step > freed + BRIDGE_DETACHED_STEP_MIN
               ? step - freed : BRIDGE_DETACHED_STEP_MIN);
}

typedef enum {
    BRIDGE_SUBTREE_NOT_FOUND = 0,
    BRIDGE_SUBTREE_FOUND,
    BRIDGE_SUBTREE_INDETERMINATE
} BridgeSubtreeSearchResult;

/* Visits every node of `root`'s live subtree, descending into template
   contents. Returns FOUND when `visit` stops the walk, INDETERMINATE when a
   bound cuts it short, NOT_FOUND after a complete walk. */
typedef bool (*BridgeSubtreeVisitor)(void *opaque, lxb_dom_node_t *node);

static BridgeSubtreeSearchResult bridge_live_subtree_visit(
    lxb_dom_node_t *root, size_t ownership_depth,
    BridgeSubtreeVisitor visit, void *opaque)
{
    if (root == NULL) return BRIDGE_SUBTREE_NOT_FOUND;
    if (ownership_depth >= 8) return BRIDGE_SUBTREE_INDETERMINATE;
    DomDocumentOrderTraversal traversal = {
        .next = root, .boundary = root
    };
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL; at = dom_document_order_next(&traversal)) {
        if (visit(opaque, at)) return BRIDGE_SUBTREE_FOUND;
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && at->ns == LXB_NS_HTML) {
            size_t name_length = 0;
            const char *name = document_element_name(at, &name_length);
            if (name != NULL && name_length == 8
                && strncasecmp(name, "template", 8) == 0) {
                lxb_html_template_element_t *element =
                    lxb_html_interface_template(at);
                lxb_dom_node_t *content = element->content == NULL ? NULL
                    : lxb_dom_interface_node(element->content);
                BridgeSubtreeSearchResult nested =
                    bridge_live_subtree_visit(
                        content, ownership_depth + 1, visit, opaque);
                if (nested != BRIDGE_SUBTREE_NOT_FOUND) return nested;
            }
        }
    }
    return traversal.next == NULL
        ? BRIDGE_SUBTREE_NOT_FOUND : BRIDGE_SUBTREE_INDETERMINATE;
}

static bool bridge_subtree_visit_is_candidate(void *opaque,
                                              lxb_dom_node_t *node)
{
    return node == (const lxb_dom_node_t *) opaque;
}

static BridgeSubtreeSearchResult bridge_live_subtree_contains_node(
    lxb_dom_node_t *root, const lxb_dom_node_t *candidate)
{
    if (root == NULL || candidate == NULL) return BRIDGE_SUBTREE_NOT_FOUND;
    return bridge_live_subtree_visit(
        root, 0, bridge_subtree_visit_is_candidate, (void *) candidate);
}

/* Whether `node` may lie in `root`'s lifetime tree; a walk a bound cut
   short counts as a possible match. */
static bool bridge_subtree_may_contain(lxb_dom_node_t *root,
                                       const lxb_dom_node_t *node)
{
    return root == NULL || root == node
        || bridge_live_subtree_contains_node(root, node)
               != BRIDGE_SUBTREE_NOT_FOUND;
}

static lxb_dom_node_t *bridge_owned_lifetime_root(lxb_dom_node_t *node)
{
    if (node == NULL) return NULL;
    lxb_dom_node_t *root = node;
    size_t ownership_hops = 0;
    for (;;) {
        lxb_dom_node_t *parent = NULL;
        while (root != NULL) {
            parent = root->parent;
            if (parent == NULL) break;
            root = parent;
        }
        if (root == NULL
            || root->type != LXB_DOM_NODE_TYPE_DOCUMENT_FRAGMENT) break;
        lxb_dom_document_fragment_t *fragment =
            lxb_dom_interface_document_fragment(root);
        lxb_dom_element_t *host = fragment->host;
        if (host == NULL) break;
        /* A fragment owned by a template is not an independent lifetime
           root. Refuse reclamation when the bounded ownership walk cannot
           prove that it reached the outermost host. */
        if (ownership_hops++ >= 8) return NULL;
        root = lxb_dom_interface_node(host);
    }
    return root;
}

typedef struct {
    DomBridge *bridge;
    size_t remaining;
} BridgeTreeTrace;

static bool bridge_reached_peer(void *opaque, lxb_dom_node_t *node)
{
    BridgeTreeTrace *trace = opaque;
    if (!trace->remaining) return true; /* keep on inconclusive walk */
    trace->remaining--;
    DomBridge *bridge = trace->bridge;
    size_t slot = js_dom_bridge_node_index_find(bridge, node);
    return slot != SIZE_MAX && bridge_wrapper_slot_live(bridge, slot);
}

/* The JS graph has settled for this round. A live wrapper anywhere in a
   detached tree makes the other nodes discoverable, including through a
   sibling or a template. The marked references use the existing one-GC
   hold bitmap. No holder object, allocation or JS call during collection. */
static void bridge_trace_detached(void *opaque, JS_MarkFunc *mark, int last)
{
    ScriptRuntime *host = opaque;
    DomBridge *bridge = &host->bridge;
    BridgeTreeTrace trace = {bridge, DOM_TRAVERSAL_VISIT_LIMIT};
    lxb_dom_node_t *previous = NULL;
    bool reached = false;
    for (size_t i = 0; i < bridge->node_count; i++) {
        if (!bridge->wrapper_refs[i] || !bridge->nodes[i]) continue;
        JSValue target = js_rt_bridge_wrapper_ref(bridge, i);
        if (!JS_GCPendingStatefulTarget(host->runtime, target,
                bridge->wrapper_plain_keys, bridge->wrapper_plain_key_count))
            continue;
        lxb_dom_node_t *root = bridge_owned_lifetime_root(bridge->nodes[i]);
        if (!root || !bridge_tree_has_peers(root, bridge->nodes[i])) continue;
        if (root != previous) {
            previous = root;
            reached = last || bridge_live_subtree_visit(
                root, 0, bridge_reached_peer, &trace) != BRIDGE_SUBTREE_NOT_FOUND;
        }
        if (!reached) continue;
        JS_MarkValue(host->runtime, target, mark);
        bridge->node_wrapper_held_bits[i / 32u] |= 1u << (i % 32u);
        bridge->node_wrappers_held++;
    }
}

#include "js_event_state.inc"

typedef struct {
    const DomBridge *bridge;
    unsigned char *retire_slots;
    /* The marked slot range, so retirement need not scan the table. */
    size_t first_slot;
    size_t last_slot;
} BridgeSubtreeHandleScan;

/* Marks each handle slot inside the subtree for retirement; stops at the
   first slot whose identity is still retained. */
static bool bridge_subtree_visit_handles(void *opaque, lxb_dom_node_t *node)
{
    BridgeSubtreeHandleScan *scan = opaque;
    size_t slot = js_dom_bridge_node_index_find(scan->bridge, node);
    if (slot == SIZE_MAX) return false;
    if ((scan->bridge->node_retention_flags[slot] & BRIDGE_NODE_RETAINING)
        != 0) return true;
    scan->retire_slots[slot / 8u] |= (unsigned char) (1u << (slot % 8u));
    if (slot < scan->first_slot) scan->first_slot = slot;
    if (slot > scan->last_slot) scan->last_slot = slot;
    return false;
}

/* The preflight walk below proves the depth/visit bounds before teardown.
   HTML-specific Lexbor destructors free their element record, but not its
   attributes. Deep destroy also follows child links, not template.content;
   the template destructor frees the fragment itself but not its children. */
static void bridge_prepare_owned_tree_destroy(DomBridge *bridge,
                                               lxb_dom_node_t *root,
                                               size_t ownership_depth)
{
    if (root == NULL || ownership_depth >= 8) return;
    DomDocumentOrderTraversal traversal = {.next = root, .boundary = root};
    for (lxb_dom_node_t *at = dom_document_order_next(&traversal);
         at != NULL; at = dom_document_order_next(&traversal)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT || at->ns != LXB_NS_HTML)
            continue;
        lxb_dom_element_t *html = lxb_dom_interface_element(at);
        for (size_t count = 0; html->first_attr != NULL
             && count < DOM_TRAVERSAL_VISIT_LIMIT; count++) {
            lxb_dom_attr_t *attr = html->first_attr;
            (void) lxb_dom_element_attr_remove(html, attr);
            lxb_dom_attr_interface_destroy(attr);
        }
        size_t length = 0;
        const char *name = document_element_name(at, &length);
        if (name == NULL || length != 8 || strncasecmp(name, "template", 8) != 0)
            continue;
        lxb_html_template_element_t *element = lxb_html_interface_template(at);
        lxb_dom_node_t *content = element->content == NULL ? NULL
            : lxb_dom_interface_node(element->content);
        if (content == NULL) continue;
        /* Child-link retirement does not cross template.content. Announce
           each owned fragment while all its nodes still exist, so native
           image/style/layout consumers cannot retain freed descendants. */
        images_retire_subtree(bridge->images, content);
        js_rt_bridge_canvas_taints_retire_subtree(bridge, content);
        js_rt_bridge_scroll_intents_retire(bridge, content);
        if (bridge->node_retirement != NULL)
            bridge->node_retirement(bridge->node_retirement_opaque, content);
        document_parser_insertions_discard_subtree(bridge->document, content);
        bridge_prepare_owned_tree_destroy(bridge, content, ownership_depth + 1u);
        for (size_t count = 0; content->first_child != NULL
             && count < DOM_TRAVERSAL_VISIT_LIMIT; count++)
            lxb_dom_node_destroy_deep(content->first_child);
    }
}

/* Takes `root` into the deferred destroy list (DomBridge.native_depth). */
static bool bridge_defer_subtree_destroy(DomBridge *bridge,
                                         lxb_dom_node_t *root)
{
    if (bridge->deferred_discard_count == bridge->deferred_discard_capacity) {
        size_t capacity = bridge->deferred_discard_capacity == 0 ? 16u
            : bridge->deferred_discard_capacity * 2u;
        if (capacity > JS_RT_DEFERRED_DISCARD_LIMIT)
            capacity = JS_RT_DEFERRED_DISCARD_LIMIT;
        lxb_dom_node_t **grown = capacity <= bridge->deferred_discard_capacity
            ? NULL
            : budget_realloc(bridge->budget, bridge->deferred_discards,
                             capacity * sizeof(*grown));
        if (grown == NULL) {
            if (bridge->deferred_discard_refusals != SIZE_MAX)
                bridge->deferred_discard_refusals++;
            return false;
        }
        bridge->deferred_discards = grown;
        bridge->deferred_discard_capacity = capacity;
    }
    bridge->deferred_discards[bridge->deferred_discard_count++] = root;
    return true;
}

/* `root` is about to be destroyed: a deferred root inside it goes with it
   and leaves the list. One whose ownership walk is cut short is dropped
   too (it stays undestroyed), never left to dangle. */
static void bridge_forget_deferred_inside(DomBridge *bridge,
                                          lxb_dom_node_t *root)
{
    for (size_t i = 0; i < bridge->deferred_discard_count; i++) {
        lxb_dom_node_t *pending = bridge->deferred_discards[i];
        if (pending == NULL) continue;
        lxb_dom_node_t *owner = bridge_owned_lifetime_root(pending);
        if (owner == root || owner == NULL) bridge->deferred_discards[i] = NULL;
    }
}

static size_t bridge_discard_subtree(DomBridge *bridge, lxb_dom_node_t *root,
                                     bool defer_destroy);

size_t js_dom_bridge_discard_unretained_detached_subtree(
    DomBridge *bridge, lxb_dom_node_t *root)
{
    return bridge_discard_subtree(
        bridge, root, bridge != NULL && bridge->native_depth > 0);
}

/* A guarded native's own removal of a child it detached: destroyed at once
   unless page code the native called is itself inside another native. */
size_t js_dom_bridge_discard_own_child(DomBridge *bridge,
                                       lxb_dom_node_t *root)
{
    return bridge_discard_subtree(
        bridge, root, bridge != NULL && bridge->native_depth > 1);
}

void js_rt_bridge_drain_deferred_discards(JSContext *context,
                                          DomBridge *bridge)
{
    if (bridge == NULL || bridge->deferred_draining) return;
    bridge->deferred_draining = true;
    /* The native's own exception survives the cleanup hooks. */
    JSValue pending = JS_HasException(context) ? JS_GetException(context)
                                               : JS_UNINITIALIZED;
    /* Each root is discarded afresh: a native may have registered nodes
       in it, inserted it again or let a wrapper hold it since. A guarded
       native called from a hook appends; this loop takes those too. */
    for (size_t i = 0; i < bridge->deferred_discard_count; i++) {
        lxb_dom_node_t *root = bridge->deferred_discards[i];
        bridge->deferred_discards[i] = NULL;
        if (root != NULL && root->parent == NULL)
            (void) bridge_discard_subtree(bridge, root, false);
    }
    budget_free(bridge->budget, bridge->deferred_discards);
    bridge->deferred_discards = NULL;
    bridge->deferred_discard_count = 0;
    bridge->deferred_discard_capacity = 0;
    if (!JS_IsUninitialized(pending)) JS_Throw(context, pending);
    bridge->deferred_draining = false;
}

static size_t bridge_discard_subtree_marking(DomBridge *bridge,
                                             lxb_dom_node_t *root,
                                             bool defer_destroy,
                                             unsigned char *retire_slots);

/* The retirement bitmap has one bit per slot the table has now (callbacks
   that grow the table later only add slots the walk never marked). Up to
   the Budget capacity it lives on the stack, as it always did; a larger
   table's comes from the Budget, and without it the subtree stays until a
   later sweep. */
static size_t bridge_discard_subtree(DomBridge *bridge, lxb_dom_node_t *root,
                                     bool defer_destroy)
{
    if (bridge == NULL || root == NULL || root->parent != NULL) return 0;
    if (bridge->node_count <= DOM_BRIDGE_NODE_BUDGET_CAPACITY) {
        unsigned char retire_slots[
            (DOM_BRIDGE_NODE_BUDGET_CAPACITY + 7u) / 8u] = {0};
        return bridge_discard_subtree_marking(bridge, root, defer_destroy,
                                              retire_slots);
    }
    unsigned char *retire_slots = budget_calloc(
        bridge->budget, (bridge->node_count + 7u) / 8u, 1);
    if (retire_slots == NULL) return 0;
    size_t released = bridge_discard_subtree_marking(
        bridge, root, defer_destroy, retire_slots);
    budget_free(bridge->budget, retire_slots);
    return released;
}

static size_t bridge_discard_subtree_marking(DomBridge *bridge,
                                             lxb_dom_node_t *root,
                                             bool defer_destroy,
                                             unsigned char *retire_slots)
{
    /* One walk finds every handle inside the subtree through the pointer
       index; any still-retained identity keeps the whole subtree. */
    BridgeSubtreeHandleScan handle_scan = {
        bridge, retire_slots, SIZE_MAX, 0
    };
    if (bridge_live_subtree_visit(
            root, 0, bridge_subtree_visit_handles, &handle_scan)
        != BRIDGE_SUBTREE_NOT_FOUND) return 0;
    for (size_t i = 0; i < bridge->script_element_count; i++) {
        BridgeSubtreeSearchResult result =
            bridge_live_subtree_contains_node(
                root, bridge->script_elements[i].node);
        if (result == BRIDGE_SUBTREE_INDETERMINATE) return 0;
        bridge->script_elements[i].retiring = result == BRIDGE_SUBTREE_FOUND;
    }
    ScriptMutationJournal *journal = bridge->mutations;
    size_t mutation_count = journal == NULL ? 0
        : journal->count < SCRIPT_MUTATION_JOURNAL_LIMIT
            ? journal->count : SCRIPT_MUTATION_JOURNAL_LIMIT;
    unsigned char mutation_slots[
        (SCRIPT_MUTATION_JOURNAL_LIMIT + 7u) / 8u] = {0};
    bool mutations_retired = false;
    unsigned char scope_slots[
        (SCRIPT_MUTATION_JOURNAL_LIMIT + 7u) / 8u] = {0};
    for (size_t i = 0; i < mutation_count; i++) {
        lxb_dom_node_t *scope = journal->records[i].scope;
        if (scope == NULL) continue;
        BridgeSubtreeSearchResult result =
            bridge_live_subtree_contains_node(root, scope);
        if (result == BRIDGE_SUBTREE_INDETERMINATE) return 0;
        if (result == BRIDGE_SUBTREE_FOUND) {
            scope_slots[i / 8u] |= (unsigned char) (1u << (i % 8u));
        }
    }
    for (size_t i = 0; i < mutation_count; i++) {
        lxb_dom_node_t *target = journal->records[i].node;
        if (target == NULL) continue;
        BridgeSubtreeSearchResult result =
            bridge_live_subtree_contains_node(root, target);
        if (result == BRIDGE_SUBTREE_INDETERMINATE) return 0;
        if (result == BRIDGE_SUBTREE_FOUND) {
            mutation_slots[i / 8u] |= (unsigned char) (1u << (i % 8u));
            mutations_retired = true;
        }
    }
    bool overflow_root_retired = false;
    for (size_t i = 0;
         journal != NULL && i < journal->overflow_root_count; i++) {
        BridgeSubtreeSearchResult result = bridge_live_subtree_contains_node(
            root, journal->overflow_roots[i]);
        if (result == BRIDGE_SUBTREE_INDETERMINATE) return 0;
        if (result == BRIDGE_SUBTREE_FOUND) overflow_root_retired = true;
    }
    BridgeSubtreeSearchResult declared_marker =
        bridge->document->declared_video_card_node == NULL
            ? BRIDGE_SUBTREE_NOT_FOUND
            : bridge_live_subtree_contains_node(
                  root, bridge->document->declared_video_card_node);
    BridgeSubtreeSearchResult reader_marker =
        bridge->document->reader_declared_video_card_node == NULL
            ? BRIDGE_SUBTREE_NOT_FOUND
            : bridge_live_subtree_contains_node(
                  root, bridge->document->reader_declared_video_card_node);
    if (declared_marker == BRIDGE_SUBTREE_INDETERMINATE
        || reader_marker == BRIDGE_SUBTREE_INDETERMINATE
        || !document_control_state_discard_subtree(
               bridge->document, root)) {
        return 0;
    }
    if (declared_marker == BRIDGE_SUBTREE_FOUND)
        bridge->document->declared_video_card_node = NULL;
    if (reader_marker == BRIDGE_SUBTREE_FOUND)
        bridge->document->reader_declared_video_card_node = NULL;
    /* A detached-node reclamation can retire a mutation target before the
       host consumes the journal. Preserve the conservative rebuild signal,
       but never let layout reuse dereference a retired raw pointer.

       Only the records this subtree actually owns may be cleared. Nulling
       the whole journal also raised `overflowed`, which the history runtime
       reads as a destructive tick and answers with a layout-reuse cache
       reset plus a full-document resource scan; since assigning to
       textContent discards one detached child at a time, every such
       assignment paid for both. */
    for (size_t i = 0; i < mutation_count; i++) {
        if ((scope_slots[i / 8u]
             & (unsigned char) (1u << (i % 8u))) == 0) continue;
        journal->records[i].scope = NULL;
    }
    if (overflow_root_retired) {
        /* The pointer dies; so does the scoped overflow fallback. */
        journal->overflow_root_count = 0;
        journal->overflow_roots_lost = true;
    }
    if (mutations_retired) {
        for (size_t i = 0; i < mutation_count; i++) {
            if ((mutation_slots[i / 8u]
                 & (unsigned char) (1u << (i % 8u))) == 0) continue;
            journal->records[i].node = NULL;
        }
        journal->conservative_resource_scan = true;
        /* Without a retirement listener the host cannot know which cached
           node pointers die here; with one, the retired records are simply
           skipped and the surviving removal scopes carry the structural
           change. */
        if (bridge->node_retirement == NULL) {
            journal->overflowed = true;
            journal->retirement_unobserved = true;
        }
    }
    js_rt_script_element_states_purge_retiring(bridge);
    size_t released = 0;
    for (size_t i = handle_scan.first_slot;
         i <= handle_scan.last_slot && i < bridge->node_count; i++) {
        if ((retire_slots[i / 8u]
             & (unsigned char) (1u << (i % 8u))) != 0) {
            /* A detached canvas context can be collected without an explicit
               context-loss call. Retire its bounded color/depth ownership
               while the native node is still valid; otherwise a stale node
               can occupy one of two WebGL depth slots until page teardown. */
            if (bridge->nodes[i] != NULL
                && bridge->nodes[i]->local_name == LXB_TAG_CANVAS
                && bridge->images != NULL && bridge->budget != NULL) {
                (void) images_release_canvas(
                    bridge->images, bridge->budget, bridge->nodes[i]);
            }
            (void) bridge_invalidate_node_slot_impl(bridge, i, false);
            released++;
        }
    }
    script_runtime_end_parser_layouts(bridge->host);
    images_retire_subtree(bridge->images, root);
    js_rt_bridge_canvas_taints_retire_subtree(bridge, root);
    js_rt_bridge_scroll_intents_retire(bridge, root);
    /* Every handle in the subtree, template contents included, is retired
       above. */
    js_rt_image_preload_forget_released(bridge);
    if (bridge->node_retirement != NULL) {
        bridge->node_retirement(bridge->node_retirement_opaque, root);
    }
    document_parser_insertions_discard_subtree(bridge->document, root);
    /* Adoption lists of shadow roots inside the subtree go with it; the
       sheets they alone adopted lose their pin below. */
    lxb_dom_node_t *unadopted[DOCUMENT_CONSTRUCTED_SHEET_LIMIT];
    size_t unadopted_count = document_adoptions_discard_subtree(
        bridge->document, root, unadopted, DOCUMENT_CONSTRUCTED_SHEET_LIMIT);
    /* Lexbor keeps the parser's <head> in document->head after script
       removes it and reads it again: the "after head" insertion mode
       pushes it back to insert a later <meta>, <link>, <script> or
       <title>, and document_apply_meta_csp looks inside it. A subtree
       holding it gives up its handles like any other but is not destroyed;
       the document frees it. */
    lxb_html_head_element_t *parser_head = bridge->document == NULL
        || bridge->document->html == NULL ? NULL
        : lxb_html_document_head_element(bridge->document->html);
    const lxb_dom_node_t *head_root = parser_head == NULL ? NULL
        : lxb_dom_interface_node(parser_head);
    while (head_root != NULL && head_root->parent != NULL)
        head_root = head_root->parent;
    /* Detached: no style can change, and the removal walk is wasted.
       Inside a guarded native the nodes outlive it (native_depth); the
       handles above are already gone, so script sees no difference. */
    if (head_root == root) {
        if (bridge->deferred_discard_count != 0)
            bridge_forget_deferred_inside(bridge, root);
    } else if (!defer_destroy
               || !bridge_defer_subtree_destroy(bridge, root)) {
        if (bridge->deferred_discard_count != 0)
            bridge_forget_deferred_inside(bridge, root);
        if (!defer_destroy) {
            document_style_quiet_begin();
            bridge_prepare_owned_tree_destroy(bridge, root, 0);
            lxb_dom_node_destroy_deep(root);
            document_style_quiet_end();
        }
    }
    for (size_t i = 0; i < unadopted_count; i++)
        js_dom_bridge_adopted_sheet_unpin(bridge, unadopted[i]);
    /* Cleanup callbacks are JavaScript. Run them only after native teardown
       and handle retirement are complete, so author reentrancy cannot destroy
       the subtree a second time. */
    bridge_notify_pending_node_retirements(
        bridge, retire_slots, handle_scan.first_slot, handle_scan.last_slot);
    return released;
}

void bridge_release_native_node_pin(DomBridge *bridge, int64_t handle)
{
    size_t slot = 0;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) return;
    lxb_dom_node_t *node = bridge->nodes[slot];
    bridge->node_retention_flags[slot] &=
        (unsigned char) ~BRIDGE_NODE_NATIVE_PIN;
    if (node == NULL || bridge_node_is_connected(node)) return;
    /* Its tree's rooted event state may now move to its wrappers. */
    bridge_arm_wrapper_sweep(bridge);
    lxb_dom_node_t *root = bridge_owned_lifetime_root(node);
    (void) js_dom_bridge_discard_unretained_detached_subtree(bridge, root);
}

/* Constructed stylesheets (document.h, document_adopted_sheets_active).
   A sheet's text lives in a CSSOM override keyed by a detached <style> held by its
   CSSStyleSheet; while any adoptedStyleSheets list names it the bridge pins
   it, so a collected wrapper cannot free an element the cascade parses. */
void js_dom_bridge_adopted_sheet_unpin(DomBridge *bridge,
                                       lxb_dom_node_t *sheet)
{
    if (bridge == NULL || sheet == NULL
        || document_constructed_sheet_adopted(bridge->document, sheet))
        return;
    size_t slot = js_dom_bridge_node_index_find(bridge, sheet);
    if (slot == SIZE_MAX) return;
    bridge_release_native_node_pin(bridge, bridge_node_handle(bridge, slot));
}

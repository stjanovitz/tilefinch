/* Detached HTMLImageElements are active resource clients, not layout nodes.
   Keep their small asynchronous lane separate from the connected image table
   so stylesheet/resource replacement cannot invalidate an in-flight job.
   All storage, encoded bytes and decoder scratch share the page Budget. */
/* The lane's image table: fetch attempts and encoded/decoded bytes. */
#define SCRIPT_IMAGE_PRELOAD_BYTES (1024u * 1024u)
/* Images queued for or holding a load. Slots grow on demand up to this
   bound; an image past it (or past a refused growth) is queued for an
   error event instead, as a browser reports a fetch it could not start.
   Each queued error holds a distinct live node handle, so that queue never
   outgrows the handle table. */
#define SCRIPT_IMAGE_PRELOAD_SLOT_LIMIT IMAGE_PRELOAD_SLOT_LIMIT
#define SCRIPT_IMAGE_PRELOAD_SLOT_INITIAL 16u
#define SCRIPT_IMAGE_PRELOAD_ERROR_LIMIT DOM_BRIDGE_NODE_LIMIT_MAX
/* Bound the inline URL syntax check performed in the src setter. Longer
   sources still go through the asynchronous loader as usual. */
#define SCRIPT_IMAGE_URL_PREFLIGHT_LIMIT 256u
typedef struct {
    long handle;
    lxb_dom_node_t *node;
    JSValue owner;
    bool queued;
    bool event_pending;
    bool failed;
    bool finished;
    /* A rejection filter only. Always compare the full selected source. */
    uint16_t source_hint;
    /* When the current run of refused job starts began (0: none yet). A
       queued slot waits behind earlier ones; that wait is not its timeout. */
    uint64_t start_attempt_ns;
} ScriptImagePreload;

/* Every outstanding decode() holds a ticket from its first microtask,
   queued ones included (platform.js runs 16 at once): 1 KiB on the PSP,
   allocated on first use. */
#define SCRIPT_IMAGE_DECODE_TICKET_LIMIT 256
typedef struct ScriptImageDecodeTickets {
    /* Only outstanding decode() waiters have tickets. A canceled ticket
       stays occupied (negative handle) until its own waiter releases it:
       returning to the same URL cannot revive it. No wrapper is retained. */
    long handles[SCRIPT_IMAGE_DECODE_TICKET_LIMIT];
    unsigned count;
} ScriptImageDecodeTickets;

typedef struct ScriptImagePreloads {
    ImageResources images;
    ImagePriorityLoadJob *job;
    size_t active;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    /* Optional second request stays queued until commit. Its slot always
       follows active, so zero means none. */
    size_t companion;
    bool serial_next;
#endif
    /* Entries detached from their node (set to NULL) while a job was open,
       or when the node was released; compacted once no job is open. */
    bool orphans;
    size_t slot_capacity;
    ScriptImagePreload *slots;
    /* Images awaiting their error event, in order: refused a slot, or
       `broken`: with nothing to select, or failed in the page's image
       table. Each names the source hash it is for, which a newer source
       supersedes. A connection hands an image refused a slot to the page's
       loader; a broken request's error fires connected or not. */
    struct {
        long handle;
        JSValue owner;
        uint64_t source_hash;
        bool broken;
    } *errors;
    size_t error_head;
    size_t error_count;
    size_t error_capacity;
    /* Images whose queued error was dispatched: broken, so complete, until
       their source changes. Room for every queued error is reserved when
       it is queued, so dispatching one never allocates. */
    long *broken;
    size_t broken_count;
    size_t broken_capacity;
} ScriptImagePreloads;

/* Pictures loaded from blob: addresses, by the hash of their source. A page
   revokes such an address as soon as the picture has loaded, while the image
   table may drop a picture off screen and read it again later: the realm
   holds the Blob's bytes for as long as something shows them. */
typedef struct ScriptPictureBlobs {
    struct {
        uint64_t source_hash;
        JSValue state;
        size_t bytes;
        /* Asked for since the last sweep: no table may list it yet. */
        bool fresh;
    } *items;
    size_t count, capacity;
    /* What the next sweep waits for: it runs once the entries and bytes
       added outgrow those the last one kept. */
    size_t added, added_bytes, kept, kept_bytes;
} ScriptPictureBlobs;

static bool image_preload_active(const ScriptImagePreloads *loads, size_t at)
{
    if (!loads->job) return false;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    if (loads->companion && at == loads->companion) return true;
#endif
    return at == loads->active;
}

void js_rt_image_preload_cancel_job(ScriptRuntime *runtime)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    if (loads == NULL || loads->job == NULL) return;
    images_priority_load_destroy(loads->job);
    loads->job = NULL;
    loads->slots[loads->active].queued = true;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    /* One source changing repeatedly cannot keep restarting its neighbour. */
    loads->serial_next = loads->companion != 0;
    loads->companion = 0;
#endif
}

void script_runtime_pause_image_preloads(ScriptRuntime *runtime)
{
    if (runtime != NULL) js_rt_image_preload_cancel_job(runtime);
}

/* Compacts the entries of slots cleared while a job was open. */
static void image_preloads_compact(ScriptImagePreloads *loads)
{
    if (loads->job != NULL || !loads->orphans) return;
    lxb_dom_node_t *orphan = NULL;
    images_discard_nodes(&loads->images, &orphan, 1u,
                         image_attempt_limit(loads->images.budget));
    loads->orphans = false;
}

static void image_preload_detach_entries(ScriptImagePreloads *loads, lxb_dom_node_t *node)
{
    for (size_t i = 0; i < loads->images.count; i++)
        if (loads->images.items[i].node == node) {
            loads->images.items[i].node = NULL;
            loads->orphans = true;
        }
    for (size_t i = 0; i < loads->images.failure_count; i++)
        if (loads->images.failures[i].node == node) {
            loads->images.failures[i].node = NULL;
            loads->orphans = true;
        }
}

static void image_preload_clear(ScriptRuntime *runtime, size_t at)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    ScriptImagePreload *slot = &loads->slots[at];
    /* Only this slot's own load ends here. The loader's rollback snapshot
       covers the table's count and stats, so while another slot's job is
       open this slot's older entries are only detached from their node (no
       lookup finds them) and compacted after that job ends. */
    if (image_preload_active(loads, at))
        js_rt_image_preload_cancel_job(runtime);
    lxb_dom_node_t *node = slot->node;
    if (node != NULL && loads->job == NULL) {
        images_discard_nodes(&loads->images, &node, 1u,
                             image_attempt_limit(runtime->budget));
    } else if (node != NULL) {
        image_preload_detach_entries(loads, node);
    }
    JSValue owner = slot->owner;
    *slot = (ScriptImagePreload) {.owner = JS_UNDEFINED};
    JS_FreeValue(runtime->context, owner);
}

void js_rt_image_preloads_destroy(ScriptRuntime *runtime)
{
    budget_free(runtime->budget, runtime->image_decode_tickets);
    runtime->image_decode_tickets = NULL;
    ScriptPictureBlobs *blobs = runtime->picture_blobs;
    for (size_t i = 0; blobs != NULL && i < blobs->count; i++)
        JS_FreeValue(runtime->context, blobs->items[i].state);
    if (blobs != NULL) budget_free(runtime->budget, blobs->items);
    budget_free(runtime->budget, blobs);
    runtime->picture_blobs = NULL;
    ScriptImagePreloads *loads = runtime->image_preloads;
    if (loads == NULL) return;
    js_rt_image_preload_cancel_job(runtime);
    for (size_t i = 0; i < loads->slot_capacity; i++)
        image_preload_clear(runtime, i);
    for (size_t i = 0; i < loads->error_count; i++)
        JS_FreeValue(runtime->context,
                     loads->errors[loads->error_head + i].owner);
    images_destroy(&loads->images);
    budget_free(runtime->budget, loads->broken);
    budget_free(runtime->budget, loads->errors);
    budget_free(runtime->budget, loads->slots);
    budget_free(runtime->budget, loads);
    runtime->image_preloads = NULL;
}

const ImageResource *js_rt_image_preload_find(DomBridge *bridge,
                                             const lxb_dom_node_t *node)
{
    if (js_rt_image_preload_status(bridge, node) != 1) return NULL;
    return images_find_node(&bridge->host->image_preloads->images, node);
}

ImageResources *js_rt_image_preload_resources(DomBridge *bridge)
{
    return bridge == NULL || bridge->host == NULL
        || bridge->host->image_preloads == NULL ? NULL
        : &bridge->host->image_preloads->images;
}

bool js_rt_image_preload_prepare_pin(DomBridge *bridge, size_t index, size_t full_bytes)
{
    ScriptImagePreloads *loads = bridge == NULL || bridge->host == NULL
        ? NULL : bridge->host->image_preloads;
    /* Pinning only marks the surface unless it must be decoded again. Only
       that restore changes the stats the open job's rollback snapshot
       covers, so only it ends the job (which then restarts). Reading a
       pending or an already full-size image leaves the job running. */
    if (loads == NULL || index >= loads->images.count) return false;
    if (images_retarget_pin_full_restores(&loads->images, index)) {
        const ImageResource *item = &loads->images.items[index];
        size_t old = item->pixels ? (size_t) item->width * item->height * 4u : 0;
        size_t limit = bridge->host->maximum_detached_image_bytes;
        if (!limit) limit = SCRIPT_IMAGE_PRELOAD_BYTES;
        size_t used = loads->images.stats.decoded_bytes;
        if (used < old || full_bytes > limit) return false;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
        if (used - old > limit - full_bytes && loads->images.preload_limit) {
            /* Finish rollback before changing stats covered by its snapshot. */
            js_rt_image_preload_cancel_job(bridge->host);
            images_preload_trim(&loads->images, limit - full_bytes + old,
                                index, bridge->session);
            used = loads->images.stats.decoded_bytes;
        }
#endif
        if (used - old > limit - full_bytes) return false;
        if (loads->job != NULL) js_rt_image_preload_cancel_job(bridge->host);
    }
    return true;
}

int js_rt_image_preload_status(DomBridge *bridge, const lxb_dom_node_t *node)
{
    if (bridge == NULL || bridge->host == NULL
        || bridge->host->image_preloads == NULL) return -1;
    ScriptRuntime *runtime = bridge->host;
    for (size_t i = 0; i < runtime->image_preloads->slot_capacity; i++) {
        ScriptImagePreload *slot = &runtime->image_preloads->slots[i];
        if (slot->handle != 0
            && script_runtime_node_handle_resolve(runtime, slot->handle) == node)
            return slot->finished ? (slot->failed ? 2 : 1) : 0;
    }
    return -1;
}

bool js_rt_image_preload_broken(DomBridge *bridge, const lxb_dom_node_t *node)
{
    if (bridge == NULL || bridge->host == NULL || node == NULL
        || bridge->host->image_preloads == NULL) return false;
    const ScriptImagePreloads *loads = bridge->host->image_preloads;
    for (size_t i = 0; i < loads->broken_count; i++)
        if (script_runtime_node_handle_resolve(bridge->host, loads->broken[i])
            == node) return true;
    return false;
}

/* Drops the broken marks of `node` (NULL: of released nodes). */
static void image_preload_forget_broken(ScriptRuntime *runtime,
                                        const lxb_dom_node_t *node)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    size_t kept = 0;
    for (size_t i = 0; i < loads->broken_count; i++) {
        lxb_dom_node_t *marked = script_runtime_node_handle_resolve(
            runtime, loads->broken[i]);
        if (marked != NULL && marked != node)
            loads->broken[kept++] = loads->broken[i];
    }
    loads->broken_count = kept;
}

/* A delivered slot (not queued, not awaiting its event, not loading)
   whose wrapper has been collected; only it may be cleared early. */
static bool image_preload_slot_dead(ScriptRuntime *runtime, size_t at)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    ScriptImagePreload *slot = &loads->slots[at];
    DomBridge *bridge = &runtime->bridge;
    if (slot->handle == 0 || slot->queued || slot->event_pending
        || (loads->job != NULL && loads->active == at)) return false;
    size_t native_slot = 0;
    JSValue owner = JS_UNDEFINED;
    if (js_rt_bridge_node_slot_for_handle(bridge, slot->handle, &native_slot)
        && bridge->wrapper_refs != NULL)
        owner = JS_WeakTargetDeref(runtime->context,
            js_rt_bridge_wrapper_ref(bridge, native_slot));
    bool live = JS_IsObject(owner);
    JS_FreeValue(runtime->context, owner);
    return !live;
}

/* Queues the error event of an image for its source `source_hash`;
   takes `owner`. An image already queued keeps its one event, now for that
   source. False on a refused growth. */
static bool image_preload_queue_error(ScriptRuntime *runtime, long handle,
                                      JSValue owner, uint64_t source_hash,
                                      bool broken)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    for (size_t i = 0; i < loads->error_count; i++) {
        if (loads->errors[loads->error_head + i].handle != handle) continue;
        loads->errors[loads->error_head + i].source_hash = source_hash;
        loads->errors[loads->error_head + i].broken = broken;
        if (JS_IsObject(owner)
            && !JS_IsObject(loads->errors[loads->error_head + i].owner)) {
            loads->errors[loads->error_head + i].owner = owner;
            owner = JS_UNDEFINED;
        }
        JS_FreeValue(runtime->context, owner);
        return true;
    }
    if (loads->error_head + loads->error_count == loads->error_capacity
        && loads->error_head != 0) {
        memmove(loads->errors, loads->errors + loads->error_head,
                loads->error_count * sizeof(*loads->errors));
        loads->error_head = 0;
    }
    /* Reserve the broken mark this error leaves once dispatched. Each
       mark and queued error holds a distinct live handle; the marks of
       released nodes are dropped only when that room is needed. */
    if (loads->broken_count + loads->error_count == loads->broken_capacity)
        image_preload_forget_broken(runtime, NULL);
    if (loads->broken_count + loads->error_count == loads->broken_capacity) {
        size_t capacity = loads->broken_capacity == 0
            ? SCRIPT_IMAGE_PRELOAD_SLOT_INITIAL : loads->broken_capacity * 2u;
        if (capacity > SCRIPT_IMAGE_PRELOAD_ERROR_LIMIT)
            capacity = SCRIPT_IMAGE_PRELOAD_ERROR_LIMIT;
        long *broken = capacity <= loads->broken_capacity ? NULL
            : budget_realloc_category(runtime->budget,
                  BUDGET_CATEGORY_JAVASCRIPT, loads->broken,
                  capacity * sizeof(*loads->broken));
        if (broken == NULL) {
            JS_FreeValue(runtime->context, owner);
            return false;
        }
        loads->broken = broken;
        loads->broken_capacity = capacity;
    }
    if (loads->error_count == loads->error_capacity) {
        size_t capacity = loads->error_capacity == 0
            ? SCRIPT_IMAGE_PRELOAD_SLOT_INITIAL : loads->error_capacity * 2u;
        if (capacity > SCRIPT_IMAGE_PRELOAD_ERROR_LIMIT)
            capacity = SCRIPT_IMAGE_PRELOAD_ERROR_LIMIT;
        void *errors = capacity <= loads->error_capacity ? NULL
            : budget_realloc_category(runtime->budget,
                  BUDGET_CATEGORY_JAVASCRIPT, loads->errors,
                  capacity * sizeof(*loads->errors));
        if (errors == NULL) {
            JS_FreeValue(runtime->context, owner);
            return false;
        }
        loads->errors = errors;
        loads->error_capacity = capacity;
    }
    size_t at = loads->error_head + loads->error_count++;
    loads->errors[at].handle = handle;
    loads->errors[at].owner = owner;
    loads->errors[at].source_hash = source_hash;
    loads->errors[at].broken = broken;
    return true;
}

static bool picture_blob_shown(const ScriptRuntime *runtime, uint64_t hash)
{
    const ImageResources *tables[2] = {
        runtime->bridge.images,
        runtime->image_preloads == NULL ? NULL : &runtime->image_preloads->images
    };
    for (size_t t = 0; t < 2u; t++)
        for (size_t i = 0; tables[t] != NULL && i < tables[t]->count; i++)
            if (tables[t]->items[i].source_hash == hash) return true;
    for (size_t i = 0; i < runtime->image_load_state_count; i++)
        if (runtime->image_load_states[i].source_hash == hash) return true;
    return false;
}

void js_rt_picture_blobs_sweep(ScriptRuntime *runtime)
{
    ScriptPictureBlobs *blobs = runtime->picture_blobs;
    if (blobs == NULL || runtime->bridge.images == NULL) return;
    size_t kept = 0;
    blobs->kept_bytes = 0;
    for (size_t i = 0; i < blobs->count; i++) {
        if (!blobs->items[i].fresh
            && !picture_blob_shown(runtime, blobs->items[i].source_hash)) {
            JS_FreeValue(runtime->context, blobs->items[i].state);
            continue;
        }
        blobs->items[i].fresh = false;
        blobs->kept_bytes += blobs->items[i].bytes;
        blobs->items[kept++] = blobs->items[i];
    }
    blobs->count = blobs->kept = kept;
    blobs->added = blobs->added_bytes = 0;
}

/* The bytes of a held state, alive as long as it is. */
static const uint8_t *picture_blob_bytes(JSContext *context,
                                         JSValueConst state, size_t *size)
{
    size_t offset = 0, element = 0, whole = 0;
    *size = 0;
    JSValue view = JS_GetPropertyStr(context, state, "bytes");
    JSValue buffer = JS_IsException(view)
        ? JS_EXCEPTION
        : JS_GetTypedArrayBuffer(context, view, &offset, size, &element);
    const uint8_t *data = JS_IsException(buffer) ? NULL
        : JS_GetArrayBuffer(context, &whole, buffer);
    if (JS_HasException(context)) {
        JS_FreeValue(context, JS_GetException(context));
        data = NULL;
        *size = 0;
    } else if (element != 1u || offset > whole || *size > whole - offset
               || (data == NULL && *size != 0u)) {
        data = NULL;
        *size = 0;
    }
    JS_FreeValue(context, buffer);
    JS_FreeValue(context, view);
    return data == NULL ? NULL : data + offset;
}

/* The state of the picture at `source`, live or held; undefined when the
   address was revoked before anything asked for it. Borrowed. */
static JSValueConst picture_blob_claim(ScriptRuntime *runtime, uint64_t hash,
                                       const char *source, size_t length)
{
    JSContext *context = runtime->context;
    ScriptPictureBlobs *blobs = runtime->picture_blobs;
    for (size_t i = 0; blobs != NULL && i < blobs->count; i++) {
        if (blobs->items[i].source_hash != hash) continue;
        blobs->items[i].fresh = true;
        return blobs->items[i].state;
    }
    if (blobs == NULL) {
        blobs = runtime->picture_blobs = budget_calloc_category(
            runtime->budget, BUDGET_CATEGORY_JAVASCRIPT, 1u, sizeof(*blobs));
        if (blobs == NULL) return JS_UNDEFINED;
    }
    if (blobs->added > blobs->kept + 8u
        || (blobs->added != 0 && blobs->added_bytes > blobs->kept_bytes))
        js_rt_picture_blobs_sweep(runtime);
    const char *fragment = memchr(source, '#', length);
    JSValue url = JS_NewStringLen(
        context, source, fragment == NULL ? length : (size_t) (fragment - source));
    if (JS_IsException(url)) {
        JS_FreeValue(context, JS_GetException(context));
        return JS_UNDEFINED;
    }
    JSValue state = JS_UNDEFINED;
    bool found = js_runtime_call_host(runtime, SCRIPT_HOST_PICTURE_BLOB, 1,
                                      &url, &state) && JS_IsObject(state);
    JS_FreeValue(context, url);
    if (!found) {
        JS_FreeValue(context, state);
        return JS_UNDEFINED;
    }
    size_t size = 0;
    (void) picture_blob_bytes(context, state, &size);
    /* Re-read runtime->picture_blobs and grow capacity AFTER JS reentrancy so
       reentrant claims cannot overflow blobs->items. */
    blobs = runtime->picture_blobs;
    if (blobs == NULL) {
        JS_FreeValue(context, state);
        return JS_UNDEFINED;
    }
    for (size_t i = 0; i < blobs->count; i++) {
        if (blobs->items[i].source_hash != hash) continue;
        blobs->items[i].fresh = true;
        JS_FreeValue(context, state);
        return blobs->items[i].state;
    }
    if (blobs->count == blobs->capacity) {
        size_t capacity = blobs->capacity == 0 ? 8u : blobs->capacity * 2u;
        void *items = budget_realloc_category(
            runtime->budget, BUDGET_CATEGORY_JAVASCRIPT, blobs->items,
            capacity * sizeof(*blobs->items));
        if (items == NULL) {
            JS_FreeValue(context, state);
            return JS_UNDEFINED;
        }
        blobs->items = items;
        blobs->capacity = capacity;
    }
    blobs->items[blobs->count].source_hash = hash;
    blobs->items[blobs->count].state = state;
    blobs->items[blobs->count].bytes = size;
    blobs->items[blobs->count++].fresh = true;
    blobs->added++;
    blobs->added_bytes += size;
    return state;
}

int js_rt_picture_blob_read(void *opaque, Budget *budget, uint64_t source_hash,
                            const char *source, size_t length, size_t maximum,
                            unsigned char **body, size_t *body_length,
                            char *type, size_t capacity)
{
    ScriptRuntime *runtime = opaque;
    JSContext *context = runtime->context;
    JSValueConst state = picture_blob_claim(runtime, source_hash, source, length);
    if (!JS_IsObject(state)) return DATA_URL_INVALID;
    int result = DATA_URL_INVALID;
    size_t size = 0;
    const uint8_t *data = picture_blob_bytes(context, state, &size);
    if (data == NULL && size != 0) {
        result = DATA_URL_INVALID;
    } else if (size > maximum) {
        result = DATA_URL_TOO_LARGE;
    } else if ((*body = budget_malloc(budget, size + 1u)) == NULL) {
        result = DATA_URL_NO_MEMORY;
    } else {
        if (size != 0) memcpy(*body, data, size);
        (*body)[size] = '\0';
        *body_length = size;
        result = DATA_URL_DECODED;
        JSValue value = JS_GetPropertyStr(context, state, "type");
        const char *text = JS_IsException(value)
            ? NULL : JS_ToCString(context, value);
        if (text == NULL && JS_HasException(context)) {
            JS_FreeValue(context, JS_GetException(context));
        }
        snprintf(type, capacity, "%s", text == NULL ? "" : text);
        JS_FreeCString(context, text);
        JS_FreeValue(context, value);
    }
    return result;
}

/* The lane, made on first use; NULL when the Budget refuses it. */
static ScriptImagePreloads *image_preloads_open(ScriptRuntime *runtime)
{
    if (runtime->image_preloads == NULL)
        runtime->image_preloads = budget_calloc_category(
            runtime->budget, BUDGET_CATEGORY_JAVASCRIPT, 1u,
            sizeof(*runtime->image_preloads));
    return runtime->image_preloads;
}

/* 4: acquire (-1 when every ticket is out), 5: still current?, 6: release.
   Zero is not a ticket. */
int js_rt_image_decode_ticket(DomBridge *bridge, long handle, int op, int ticket)
{
    ScriptRuntime *runtime = bridge->host;
    ScriptImageDecodeTickets *waiters = runtime->image_decode_tickets;
    if (op == 4) {
        if (!waiters) {
            waiters = budget_calloc_category(runtime->budget,
                BUDGET_CATEGORY_JAVASCRIPT, 1u, sizeof(*waiters));
            if (!waiters) return 0;
            runtime->image_decode_tickets = waiters;
        }
        for (int i = 0; i < SCRIPT_IMAGE_DECODE_TICKET_LIMIT; i++)
            if (!waiters->handles[i]) {
                waiters->handles[i] = handle;
                waiters->count++;
                return i + 1;
            }
        return -1;
    } else if (waiters && ticket > 0
               && ticket <= SCRIPT_IMAGE_DECODE_TICKET_LIMIT) {
        long *current = &waiters->handles[ticket - 1];
        if (op == 5) return *current == handle;
        if (op == 6 && (*current == handle || *current == -handle)) {
            *current = 0;
            waiters->count--;
        }
    }
    return 0;
}

/* The live wrapper of `handle`, held until its task (undefined without
   one). Never reconstruct author state from a handle. */
static JSValue image_preload_owner(ScriptRuntime *runtime, long handle)
{
    DomBridge *bridge = &runtime->bridge;
    size_t native_slot = 0;
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &native_slot)
        || bridge->wrapper_refs == NULL) return JS_UNDEFINED;
    JSValue owner = JS_WeakTargetDeref(runtime->context,
                                    js_rt_bridge_wrapper_ref(
                                        bridge, native_slot));
    if (JS_IsObject(owner)) return owner;
    JS_FreeValue(runtime->context, owner);
    return JS_UNDEFINED;
}

/* An image with nothing to select fires error when it has a src or srcset
   to select from (an empty src); one with neither (its src removed) fires
   nothing. */
static bool image_preload_empty_source_errs(lxb_dom_node_t *node)
{
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    return lxb_dom_element_has_attribute(
               element, (const lxb_char_t *) "src", 3)
        || lxb_dom_element_has_attribute(
               element, (const lxb_char_t *) "srcset", 6);
}

/* Queues the error events of the page image table's failed <img>
   elements whose source is still the one that failed, once per request:
   an image already broken or queued for it is not queued again. */
void js_rt_image_queue_page_failures(ScriptRuntime *runtime,
                                      const ImageResources *images)
{
    DomBridge *bridge = &runtime->bridge;
    for (size_t i = 0; i < images->failure_count; i++) {
        lxb_dom_node_t *node = images->failures[i].node;
        uint64_t hash = images->failures[i].source_hash;
        if (node == NULL) continue;
        size_t length = 0;
        /* Never the <noscript> fallback's failure: script never saw it. */
        const char *source = image_select_author_source(
            bridge->stylesheet, node, &length);
        if (image_source_hash(source, length) != hash
            || ((source == NULL || length == 0)
                && !image_preload_empty_source_errs(node))
            || image_resource_available(images_find_node(images, node))
            || js_rt_image_preload_broken(bridge, node)) continue;
        long handle = (long) js_rt_bridge_find_node_handle(bridge, node);
        if (handle == 0) handle = script_runtime_node_weak_handle(runtime, node);
        if (handle == 0 || image_preloads_open(runtime) == NULL) continue;
        js_rt_bridge_keep_node_handle(bridge, handle);
        ScriptImagePreloads *loads = runtime->image_preloads;
        bool queued = false;
        for (size_t at = 0; at < loads->error_count && !queued; at++)
            queued = loads->errors[loads->error_head + at].handle == handle
                && loads->errors[loads->error_head + at].source_hash == hash;
        if (queued) continue;
        (void) image_preload_queue_error(
            runtime, handle, image_preload_owner(runtime, handle), hash, true);
    }
}

/* A free slot index, reclaiming a dead delivered one or growing the lane;
   SIZE_MAX when the lane is at its bound or growth is refused. */
static size_t image_preload_slot_take(ScriptRuntime *runtime)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    for (size_t i = 0; i < loads->slot_capacity; i++)
        if (loads->slots[i].handle == 0) return i;
    /* A full lane first reclaims a delivered slot whose wrapper is gone,
       as the next pump would. */
    for (size_t i = 0; i < loads->slot_capacity; i++) {
        if (!image_preload_slot_dead(runtime, i)) continue;
        image_preload_clear(runtime, i);
        return i;
    }
    size_t capacity = loads->slot_capacity == 0
        ? SCRIPT_IMAGE_PRELOAD_SLOT_INITIAL : loads->slot_capacity * 2u;
    if (capacity > SCRIPT_IMAGE_PRELOAD_SLOT_LIMIT)
        capacity = SCRIPT_IMAGE_PRELOAD_SLOT_LIMIT;
    if (capacity <= loads->slot_capacity) return SIZE_MAX;
    ScriptImagePreload *slots = budget_realloc_category(
        runtime->budget, BUDGET_CATEGORY_JAVASCRIPT, loads->slots,
        capacity * sizeof(*slots));
    if (slots == NULL) return SIZE_MAX;
    size_t at = loads->slot_capacity;
    for (size_t i = at; i < capacity; i++)
        slots[i] = (ScriptImagePreload) {.owner = JS_UNDEFINED};
    loads->slots = slots;
    loads->slot_capacity = capacity;
    return at;
}

bool js_rt_image_preload_changed(DomBridge *bridge, lxb_dom_node_t *node)
{
    if (bridge == NULL || bridge->host == NULL || node == NULL
        || node->ns != LXB_NS_HTML || node->local_name != LXB_TAG_IMG) return true;
    ScriptRuntime *runtime = bridge->host;
    ScriptImagePreloads *loads = runtime->image_preloads;
    size_t at = SIZE_MAX;
    ScriptImageDecodeTickets *waiters = runtime->image_decode_tickets;
    bool has_records = runtime->image_load_state_count || (waiters && waiters->count)
        || (loads && loads->error_count);
    long h = has_records ? (long) js_rt_bridge_find_node_handle(bridge, node) : 0;
    /* Same URL does not mean the same request after an intervening swap. */
    bool connected = bridge_node_is_connected(node);
    const ImageResource *old = connected
        ? images_find_node(bridge->images, node) : NULL;
    if (old && old->source_hash)
        bridge->images->items[old - bridge->images->items].request_replaced = true;
    /* A source set again is a new request, also for one that failed. The
       record stays, for the slot of the image count it may hold. */
    for (size_t i = 0; connected && bridge->images != NULL
                       && i < bridge->images->failure_count; i++)
        if (bridge->images->failures[i].node == node)
            bridge->images->failures[i].source_hash = 0;
    if (h > 0 && runtime->image_load_state_count) {
        size_t hint = 0, i = js_runtime_image_load_find(runtime, h, &hint);
        if (i < runtime->image_load_state_count) {
            ScriptImageLoadState *s = &runtime->image_load_states[i];
            if (s->pending) runtime->image_load_pending--;
            *s = (ScriptImageLoadState){.handle = h};
        }
    }
    if (h > 0 && waiters && waiters->count)
        for (size_t i = 0; i < SCRIPT_IMAGE_DECODE_TICKET_LIMIT; i++)
            if (waiters->handles[i] == h) waiters->handles[i] = -h;
    if (loads != NULL) {
        for (size_t i = 0; h > 0 && i < loads->error_count; i++) {
            size_t j = loads->error_head + i;
            if (loads->errors[j].handle != h) continue;
            JS_FreeValue(runtime->context, loads->errors[j].owner);
            memmove(loads->errors + j, loads->errors + j + 1,
                    (--loads->error_count - i) * sizeof(*loads->errors));
            if (!loads->error_count) loads->error_head = 0;
            break;
        }
        image_preload_forget_broken(runtime, node);
        for (size_t i = 0; i < loads->slot_capacity; i++) {
            if (script_runtime_node_handle_resolve(runtime, loads->slots[i].handle)
                == node) { at = i; break; }
        }
        if (at != SIZE_MAX) image_preload_clear(runtime, at);
    }
    size_t source_length = 0;
    const char *source = image_select_source(bridge->stylesheet, node, &source_length);
    bool empty = source == NULL || source_length == 0;
    /* A connected image with a source loads through the page's table. */
    if (empty ? !image_preload_empty_source_errs(node)
              : connected) return true;
    /* Hold the actual wrapper until its completion task. A raw native pin
       would not retain its event handlers/expandos and can overlap another
       native owner's pin. */
    long handle = script_runtime_node_weak_handle(runtime, node);
    JSValue owner = handle == 0 ? JS_UNDEFINED
        : image_preload_owner(runtime, handle);
    if (!JS_IsObject(owner)) return true;
    if (image_preloads_open(runtime) == NULL) {
        JS_FreeValue(runtime->context, owner);
        JS_ThrowOutOfMemory(runtime->context);
        return false;
    }
    loads = runtime->image_preloads;
    uint64_t source_hash = image_current_source_hash(bridge->stylesheet, node);
    /* A short, malformed inline URL cannot start a fetch or a decode. Its
       error task can be queued now, even behind a blocked image request. */
    bool broken = empty || (source_length <= SCRIPT_IMAGE_URL_PREFLIGHT_LIMIT
        && data_url_is_invalid(source, source_length));
    if (!broken && at == SIZE_MAX) at = image_preload_slot_take(runtime);
    if (broken || at == SIZE_MAX) {
        if (image_preload_queue_error(runtime, handle, owner, source_hash,
                                      broken)) return true;
        JS_ThrowOutOfMemory(runtime->context);
        return false;
    }
    loads->slots[at] = (ScriptImagePreload) {
        .handle = handle, .node = node, .owner = owner, .queued = true,
        .source_hint = (uint16_t) source_hash};
    return true;
}

void js_rt_image_preload_forget_released(DomBridge *bridge)
{
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    ScriptImagePreloads *loads = runtime == NULL ? NULL : runtime->image_preloads;
    ScriptImageDecodeTickets *waiters = runtime ? runtime->image_decode_tickets : NULL;
    for (size_t i = 0; waiters && waiters->count
         && i < SCRIPT_IMAGE_DECODE_TICKET_LIMIT; i++) {
        long h = waiters->handles[i];
        if (h && !js_rt_bridge_node_slot_for_handle(bridge, h > 0 ? h : -h, NULL)) {
            waiters->handles[i] = 0;
            waiters->count--;
        }
    }
    if (loads == NULL) return;
    /* A slot whose handle no longer resolves names a node that is gone or
       about to be freed, and its address may be reused by a new image
       before the next pump. Forget the pointer now, by identity only (it is
       never dereferenced): entries keyed by a reused address would answer
       for the new image, and a later clear of the stale slot would discard
       the new image's entries. */
    for (size_t i = 0; i < loads->slot_capacity; i++) {
        ScriptImagePreload *slot = &loads->slots[i];
        if (slot->node == NULL
            || js_rt_bridge_node_slot_for_handle(bridge, slot->handle, NULL))
            continue;
        if (image_preload_active(loads, i))
            js_rt_image_preload_cancel_job(runtime);
        image_preload_detach_entries(loads, slot->node);
        slot->node = NULL;
    }
}

size_t js_rt_image_preloads_pending(const ScriptRuntime *runtime)
{
    const ScriptImagePreloads *loads = runtime->image_preloads;
    size_t pending = loads != NULL && loads->job != NULL;
    if (loads != NULL) pending += loads->error_count;
    if (loads != NULL) for (size_t i = 0; i < loads->slot_capacity; i++)
        pending += loads->slots[i].queued || loads->slots[i].event_pending;
    return pending;
}

/* A failed detached request is already remembered by its slot. Share its
   error with identical outstanding requests, never a subsequent retry.
   Leave dispatch to the usual per-wrapper pump so a src change can still
   supersede the event. No negative cache or sharing of decoded pixels. */
static void image_preload_failed(ScriptRuntime *runtime, lxb_dom_node_t *node)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    size_t length = 0;
    const char *source = image_select_source(runtime->bridge.stylesheet, node, &length);
    if (source && length && length <= SCRIPT_IMAGE_URL_PREFLIGHT_LIMIT
        && images_node_source_failed(&loads->images, node, source, length)) {
        for (size_t i = 0; i < loads->slot_capacity; i++) {
            ScriptImagePreload *other = &loads->slots[i];
            if (!other->queued || other->source_hint != loads->slots[loads->active].source_hint)
                continue;
            lxb_dom_node_t *target = script_runtime_node_handle_resolve(runtime, other->handle);
            if (!target || bridge_node_is_connected(target)) continue;
            size_t size = 0;
            const char *url = image_select_source(runtime->bridge.stylesheet, target, &size);
            if (!url || size != length || memcmp(url, source, size)) continue;
            other->queued = false;
            other->failed = other->finished = other->event_pending = true;
        }
    }
    /* Keep the work charge, but don't spend a live surface slot on an
       error. The standard swap-work cap still limits repeated attempts. */
    images_discard_nodes(&loads->images, &node, 1u,
                         image_attempt_limit(runtime->budget));
}

#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
/* Only overlap ordinary external requests. Keep data: decodes single and
   identical requests together in the success/error sharing path. */
static bool image_preload_external(DomBridge *bridge, lxb_dom_node_t *node)
{
    size_t n = 0;
    const char *s = image_select_source(bridge->stylesheet, node, &n);
    return s && n && (s[0] == '/' || s[0] == '.'
        || (n >= 8 && !memcmp(s, "https://", 8))
        || (n >= 7 && !memcmp(s, "http://", 7)));
}
#endif

static void image_preload_complete(ScriptRuntime *runtime, ImagePriorityLoadStatus status)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    ScriptImagePreload *slot = &loads->slots[loads->active];
    lxb_dom_node_t *node = script_runtime_node_handle_resolve(runtime, slot->handle);
    const ImageResource *image = images_find_node(&loads->images, node);
    bool loaded = status == IMAGE_PRIORITY_LOAD_COMPLETE && image != NULL
        && image->pixels != NULL;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    /* A new alias can refer to a validated, currently cold raster. */
    if (loads->images.preload_limit && status == IMAGE_PRIORITY_LOAD_COMPLETE
        && image_resource_available(image) && (image->retarget_flags & IMAGE_RETARGET_DROPPED))
        loaded = true;
#endif
    if (!loaded && node && images_node_failed(&loads->images, node))
        image_preload_failed(runtime, node);
    slot->failed = !loaded;
    slot->finished = true;
    slot->event_pending = true;
}

static void image_preloads_pump(ScriptRuntime *runtime)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    DomBridge *bridge = &runtime->bridge;
    if (loads == NULL || bridge->document == NULL || bridge->stylesheet == NULL) return;
    bool sweep = true;
#ifdef TILEFINCH_TEST_FAULTS
    sweep = !tilefinch_test_faults()->defer_image_preload_sweep;
#endif
    for (size_t i = 0; sweep && i < loads->slot_capacity; i++) {
        if (image_preload_slot_dead(runtime, i)) image_preload_clear(runtime, i);
    }
    image_preloads_compact(loads);
    if (loads->job == NULL) {
        for (size_t i = 0; i < loads->slot_capacity; i++) {
            ScriptImagePreload *slot = &loads->slots[i];
            if (!slot->queued) continue;
            lxb_dom_node_t *node = script_runtime_node_handle_resolve(runtime, slot->handle);
            if (node == NULL) { image_preload_clear(runtime, i); continue; }
            if (bridge_node_is_connected(node)) {
                image_preload_clear(runtime, i);
                continue;
            }
            /* A busy decoder defers the start; it is not this load failing. */
            if (image_decode_busy()) return;
            /* Larger embedder profiles prefer eager pixels; stock preloads
               validate readiness now and import exact canvas pixels on use. */
            ImagePriorityTarget targets[IMAGE_PRIORITY_LOAD_BATCH_LIMIT];
            targets[0] = (ImagePriorityTarget) {.node = node,
                .weak_handle = slot->handle, .kind = IMAGE_PRIORITY_KIND_PRELOAD,
                .stock_preload = !runtime->maximum_detached_image_bytes};
            size_t count = 1;
            const char *base = js_rt_bridge_calculated_base_url(bridge);
            size_t refusals = runtime->budget->failure_count;
            FetchScheduler *scheduler = script_runtime_fetch_scheduler(runtime);
            size_t bytes = runtime->maximum_detached_image_bytes;
            if (bytes == 0) bytes = SCRIPT_IMAGE_PRELOAD_BYTES;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
            /* Keep room for one more eager decode. Never change the table
               during a load: its rollback owns a snapshot of these stats. */
            if (loads->images.preload_limit && bytes >= SCRIPT_IMAGE_PRELOAD_BYTES)
                images_preload_trim(&loads->images, bytes - SCRIPT_IMAGE_PRELOAD_BYTES,
                                    SIZE_MAX, bridge->session);
            if (!loads->serial_next && image_large_preload_limit(runtime->budget, bytes)
                && image_preload_external(bridge, node)) {
                for (size_t j = i + 1; j < loads->slot_capacity; j++) {
                    ScriptImagePreload *other = &loads->slots[j];
                    if (!other->queued) continue;
                    lxb_dom_node_t *next = script_runtime_node_handle_resolve(runtime, other->handle);
                    if (next && other->source_hint != slot->source_hint
                        && !bridge_node_is_connected(next) && image_preload_external(bridge, next)) {
                        targets[count++] = (ImagePriorityTarget){.node = next,
                            .weak_handle = other->handle, .kind = IMAGE_PRIORITY_KIND_PRELOAD};
                        loads->companion = j;
                    }
                    break;
                }
            }
#endif
            loads->job = images_priority_load_begin_batch(bridge->document,
                (Stylesheet *) bridge->stylesheet, &loads->images, targets, count,
                runtime->budget, base, bridge->document_url, bridge->referrer_policy,
                IMAGE_PRELOAD_SLOT_LIMIT, bytes,
                SCRIPT_IMAGE_PRELOAD_BYTES, bytes, runtime->timeout_ms,
                scheduler, bridge->session);
            if (loads->job == NULL) {
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
                loads->companion = 0;
#endif
                /* The timeout runs from this slot's first refused start, not
                   from its enqueue behind earlier slots. */
                uint64_t now = js_rt_monotonic_time_ns();
                if (slot->start_attempt_ns == 0) slot->start_attempt_ns = now | 1u;
                if (runtime->budget->failure_count != refusals
                    || (now >= slot->start_attempt_ns
                        && now - slot->start_attempt_ns
                        >= (uint64_t) runtime->timeout_ms * UINT64_C(1000000))) {
                    slot->queued = false;
                    slot->failed = slot->finished = slot->event_pending = true;
                }
                return;
            }
            loads->active = i;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
            loads->serial_next = false;
#endif
            slot->start_attempt_ns = 0;
            slot->queued = false;
            break;
        }
    }
    if (loads->job == NULL) return;
    lxb_dom_node_t *active_node = script_runtime_node_handle_resolve(
        runtime, loads->slots[loads->active].handle);
    if (active_node == NULL || bridge_node_is_connected(active_node)) {
        image_preload_clear(runtime, loads->active);
        return;
    }
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    if (loads->companion) {
        lxb_dom_node_t *node = script_runtime_node_handle_resolve(
            runtime, loads->slots[loads->companion].handle);
        if (!node || bridge_node_is_connected(node)) {
            image_preload_clear(runtime, loads->companion);
            return;
        }
    }
#endif
    ImagePriorityLoadStatus status = images_priority_load_pump(loads->job);
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    if (images_priority_load_target_count(loads->job) < 2) loads->companion = 0;
    if (status == IMAGE_PRIORITY_LOAD_FAILED && loads->companion) {
        js_rt_image_preload_cancel_job(runtime);
        return;
    }
#endif
    if (status == IMAGE_PRIORITY_LOAD_PENDING) return;
    images_priority_load_commit_progress(loads->job);
    images_priority_load_destroy(loads->job);
    loads->job = NULL;
    image_preloads_compact(loads);
    image_preload_complete(runtime, status);
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    if (loads->companion) {
        loads->active = loads->companion;
        loads->companion = 0;
        loads->slots[loads->active].queued = false;
        image_preload_complete(runtime, status);
    }
#endif
}

/* Fires one image's load or error event; takes `owner`. */
static bool image_preload_fire(ScriptRuntime *runtime, long handle,
                               bool failed, JSValue owner)
{
    JSValue args[2] = {JS_NewInt64(runtime->context, handle),
        JS_NewString(runtime->context, failed ? "error" : "load")};
    bool ok = !JS_IsException(args[1]);
    if (ok) ok = js_runtime_call_captured(
        runtime, runtime->host_callbacks[SCRIPT_HOST_DISPATCH_HANDLE],
        "image preload", 2, args, NULL);
    else js_rt_record_exception(runtime->context, &runtime->result);
    JS_FreeValue(runtime->context, args[0]);
    JS_FreeValue(runtime->context, args[1]);
    JS_FreeValue(runtime->context, owner);
    return ok;
}

static bool link_token(const char *text, size_t length, const char *token)
{
    size_t size = strlen(token);
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        size_t start = at;
        while (at < length && !isspace((unsigned char) text[at])) at++;
        if (at - start == size && strncasecmp(text + start, token, size) == 0)
            return true;
    }
    return false;
}

/* What a preload, modulepreload or prefetch link asks for; false when it
   asks for nothing or is the stylesheet loader's. */
static bool link_preload_destination(
    const DomBridge *bridge, lxb_dom_node_t *node,
    TilefinchRequestDestination *destination, const char **name)
{
    static const struct {
        const char *as;
        TilefinchRequestDestination destination;
    } kinds[] = {
        {"script", TILEFINCH_DESTINATION_SCRIPT},
        {"image", TILEFINCH_DESTINATION_IMAGE},
        {"font", TILEFINCH_DESTINATION_FONT},
        {"fetch", TILEFINCH_DESTINATION_FETCH},
        {"audio", TILEFINCH_DESTINATION_MEDIA},
        {"video", TILEFINCH_DESTINATION_MEDIA},
        {"track", TILEFINCH_DESTINATION_MEDIA}
    };
    size_t length = 0, as_length = 0, media_length = 0;
    const char *rel = document_attribute(node, "rel", &length);
    if (rel == NULL || link_token(rel, length, "stylesheet")) return false;
    const char *media = document_attribute(node, "media", &media_length);
    if (media != NULL && media_length != 0 && bridge->stylesheet != NULL
        && !stylesheet_media_matches(bridge->stylesheet, media, media_length))
        return false;
    *destination = TILEFINCH_DESTINATION_SCRIPT;
    *name = "script";
    if (link_token(rel, length, "modulepreload")) return true;
    if (link_token(rel, length, "preload")) {
        const char *as = document_attribute(node, "as", &as_length);
        for (size_t i = 0; as != NULL
             && i < sizeof(kinds) / sizeof(kinds[0]); i++) {
            if (strlen(kinds[i].as) != as_length
                || strncasecmp(as, kinds[i].as, as_length) != 0) continue;
            *destination = kinds[i].destination;
            *name = kinds[i].as;
            return true;
        }
        return false;
    }
    *destination = TILEFINCH_DESTINATION_OTHER;
    *name = "";
    return link_token(rel, length, "prefetch");
}

void js_rt_queue_link_event(DomBridge *bridge, lxb_dom_node_t *node)
{
    TilefinchRequestDestination destination;
    const char *name = NULL;
    size_t length = 0;
    if (!link_preload_destination(bridge, node, &destination, &name)
        || document_attribute(node, "href", &length) == NULL
        || length == 0) return;
    int64_t handle = js_rt_bridge_register_node(bridge, node);
    if (handle <= 0) return;
    for (size_t i = 0; i < bridge->link_event_count; i++)
        if (bridge->link_events[i] == (long) handle) return;
    if (bridge->link_event_count == bridge->link_event_capacity) {
        size_t grown = bridge->link_event_capacity == 0
            ? 8u : bridge->link_event_capacity * 2u;
        long *events = budget_realloc(bridge->budget, bridge->link_events,
                                      grown * sizeof(*events));
        if (events == NULL) return;
        bridge->link_events = events;
        bridge->link_event_capacity = grown;
    }
    bridge->link_events[bridge->link_event_count++] = (long) handle;
}

/* The resource is fetched when the page uses it, not ahead: the link
   reports success, or an error for an address the page may not load. */
static bool link_event_dispatch(ScriptRuntime *runtime, bool *dispatched)
{
    DomBridge *bridge = &runtime->bridge;
    while (bridge->link_event_count != 0) {
        long handle = bridge->link_events[0];
        memmove(bridge->link_events, bridge->link_events + 1,
                --bridge->link_event_count * sizeof(*bridge->link_events));
        lxb_dom_node_t *node =
            script_runtime_node_handle_resolve_connected(runtime, handle);
        TilefinchRequestDestination destination;
        const char *name = NULL;
        size_t length = 0;
        const char *href = node == NULL ? NULL
            : document_attribute(node, "href", &length);
        if (href == NULL || length == 0
            || !link_preload_destination(bridge, node, &destination, &name))
            continue;
        const TilefinchContentSecurityPolicy *csp =
            &bridge->document->content_security_policy;
        const char *base = js_rt_bridge_calculated_base_url(bridge);
        char *reference = budget_malloc(bridge->budget, length + 1u);
        char resolved[2048];
        bool allowed = false;
        if (reference != NULL && base != NULL) {
            memcpy(reference, href, length);
            reference[length] = '\0';
            allowed = fetch_resolve_url(base, reference, resolved,
                                        sizeof(resolved))
                && tilefinch_csp_allows_request_granted(
                       csp, destination, resolved,
                       tilefinch_csp_element_grant(csp, destination, node,
                                                   false))
                && !(bridge->session != NULL
                     && content_blocker_would_block(
                            bridge->session->content_blocker, resolved,
                            bridge->document_url, name, "no-cors"));
        }
        budget_free(bridge->budget, reference);
        *dispatched = true;
        return image_preload_fire(runtime, handle, !allowed, JS_UNDEFINED);
    }
    return true;
}

static bool image_preload_dispatch(ScriptRuntime *runtime, bool *dispatched)
{
    ScriptImagePreloads *loads = runtime->image_preloads;
    *dispatched = false;
    if (loads == NULL) return true;
    while (loads->error_count != 0) {
        long handle = loads->errors[loads->error_head].handle;
        JSValue owner = loads->errors[loads->error_head].owner;
        uint64_t source_hash = loads->errors[loads->error_head].source_hash;
        bool broken = loads->errors[loads->error_head].broken;
        loads->error_head++;
        if (--loads->error_count == 0) loads->error_head = 0;
        /* A newer source, a later assignment that got a slot, or (for an
           image with a source refused a slot) a connection owns the
           image's events now. */
        lxb_dom_node_t *node = script_runtime_node_handle_resolve(runtime, handle);
        if (node == NULL
            || image_current_source_hash(runtime->bridge.stylesheet, node)
                   != source_hash
            || (!broken && bridge_node_is_connected(node))
            || js_rt_image_preload_status(&runtime->bridge, node) != -1) {
            JS_FreeValue(runtime->context, owner);
            continue;
        }
        /* The request is broken from its error event on. */
        if (loads->broken_count < loads->broken_capacity)
            loads->broken[loads->broken_count++] = handle;
        *dispatched = true;
        return image_preload_fire(runtime, handle, true, owner);
    }
    for (size_t i = 0; i < loads->slot_capacity; i++) {
        ScriptImagePreload *slot = &loads->slots[i];
        if (!slot->event_pending) continue;
        slot->event_pending = false;
        JSValue owner = slot->owner;
        slot->owner = JS_UNDEFINED;
        *dispatched = true;
        return image_preload_fire(runtime, slot->handle, slot->failed, owner);
    }
    return true;
}

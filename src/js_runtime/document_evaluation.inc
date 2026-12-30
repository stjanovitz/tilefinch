/* Common server-rendered pages place large JSON bootstrap objects in classic
   inline scripts. Compiling those objects as JavaScript creates bytecode that
   is executed once and immediately discarded. Keep the shortcut deliberately
   narrower than JavaScript object-literal syntax so an uncertain program
   always reaches the established compiler. */
#define SCRIPT_INLINE_DATA_ASSIGNMENT_LIMIT 8u
#define SCRIPT_INLINE_DATA_PROPERTY_LIMIT 63u
#define SCRIPT_INLINE_DATA_DEPTH_LIMIT 32u
#define SCRIPT_INLINE_DATA_SOURCE_LIMIT (256u * 1024u)

typedef struct {
    char property[SCRIPT_INLINE_DATA_PROPERTY_LIMIT + 1u];
    size_t value_begin;
    size_t value_end;
} ScriptInlineDataAssignment;

static size_t script_inline_data_skip_space(
    const char *source, size_t length, size_t at)
{
    while (at < length && isspace((unsigned char) source[at])) at++;
    return at;
}

static bool script_inline_data_identifier_start(char value)
{
    unsigned char byte = (unsigned char) value;
    return value == '_' || value == '$' || isalpha(byte);
}

static bool script_inline_data_identifier_continue(char value)
{
    unsigned char byte = (unsigned char) value;
    return value == '_' || value == '$' || isalnum(byte);
}

static bool script_inline_data_scan(
    const char *source, size_t length, ScriptInlineDataAssignment *items,
    size_t *item_count)
{
    if (source == NULL || length == 0
        || length > SCRIPT_INLINE_DATA_SOURCE_LIMIT || items == NULL
        || item_count == NULL) return false;
    size_t count = 0;
    size_t at = script_inline_data_skip_space(source, length, 0);
    while (at < length) {
        while (at < length && source[at] == ';') {
            at = script_inline_data_skip_space(source, length, at + 1u);
        }
        if (at == length) break;
        if (count >= SCRIPT_INLINE_DATA_ASSIGNMENT_LIMIT) return false;
        static const char var_prefix[] = "var";
        static const char window_prefix[] = "window.";
        static const char global_prefix[] = "globalThis.";
        size_t prefix_length = 0;
        if (sizeof(var_prefix) - 1u < length - at
            && memcmp(source + at, var_prefix,
                      sizeof(var_prefix) - 1u) == 0
            && isspace((unsigned char) source[at + sizeof(var_prefix) - 1u])) {
            at = script_inline_data_skip_space(
                source, length, at + sizeof(var_prefix) - 1u);
        } else if (sizeof(window_prefix) - 1u <= length - at
            && memcmp(source + at, window_prefix,
                      sizeof(window_prefix) - 1u) == 0) {
            prefix_length = sizeof(window_prefix) - 1u;
        } else if (sizeof(global_prefix) - 1u <= length - at
                   && memcmp(source + at, global_prefix,
                             sizeof(global_prefix) - 1u) == 0) {
            prefix_length = sizeof(global_prefix) - 1u;
        }
        at += prefix_length;
        if (at == length || !script_inline_data_identifier_start(source[at])) {
            return false;
        }
        size_t name_begin = at++;
        while (at < length
               && script_inline_data_identifier_continue(source[at])) at++;
        size_t name_length = at - name_begin;
        if (name_length == 0
            || name_length > SCRIPT_INLINE_DATA_PROPERTY_LIMIT) return false;
        memcpy(items[count].property, source + name_begin, name_length);
        items[count].property[name_length] = '\0';
        at = script_inline_data_skip_space(source, length, at);
        if (at == length || source[at] != '=') return false;
        at = script_inline_data_skip_space(source, length, at + 1u);
        if (at == length || (source[at] != '{' && source[at] != '[')) {
            return false;
        }
        items[count].value_begin = at;
        char stack[SCRIPT_INLINE_DATA_DEPTH_LIMIT];
        size_t depth = 0;
        bool string = false;
        for (; at < length; at++) {
            char value = source[at];
            if (string) {
                if (value == '\\') {
                    if (++at >= length) return false;
                } else if (value == '"') {
                    string = false;
                } else if ((unsigned char) value < 0x20u) {
                    return false;
                }
                continue;
            }
            if (value == '"') {
                string = true;
            } else if (value == '{' || value == '[') {
                if (depth == SCRIPT_INLINE_DATA_DEPTH_LIMIT) return false;
                stack[depth++] = value;
            } else if (value == '}' || value == ']') {
                if (depth == 0) return false;
                char open = stack[--depth];
                if ((value == '}' && open != '{')
                    || (value == ']' && open != '[')) return false;
                if (depth == 0) {
                    items[count].value_end = ++at;
                    break;
                }
            }
        }
        if (string || depth != 0 || items[count].value_end == 0) return false;
        count++;
        at = script_inline_data_skip_space(source, length, at);
        if (at < length && source[at] == ';') {
            at = script_inline_data_skip_space(source, length, at + 1u);
        } else if (at < length) {
            return false;
        }
    }
    if (count == 0) return false;
    *item_count = count;
    return true;
}

static void script_inline_data_clear_exception(JSContext *context)
{
    JSValue exception = JS_GetException(context);
    JS_FreeValue(context, exception);
}

static bool script_inline_data_source(
    lxb_dom_node_t *script_node, const char **source, size_t *source_length)
{
    if (source != NULL) *source = NULL;
    if (source_length != NULL) *source_length = 0;
    if (script_node == NULL || source == NULL || source_length == NULL) {
        return false;
    }
    for (lxb_dom_node_t *child = script_node->first_child;
         child != NULL; child = child->next) {
        size_t length = 0;
        const char *text = document_text_data(child, &length);
        if (text == NULL || length == 0) continue;
        /* Requiring one raw-text span keeps classification allocation-free. */
        if (*source != NULL) return false;
        *source = text;
        *source_length = length;
    }
    return *source != NULL;
}

bool script_runtime_inline_data_candidate(
    lxb_dom_node_t *script_node, size_t *source_bytes)
{
    if (source_bytes != NULL) *source_bytes = 0;
    const char *source = NULL;
    size_t source_length = 0;
    if (!script_inline_data_source(script_node, &source, &source_length)) {
        return false;
    }
    ScriptInlineDataAssignment items[SCRIPT_INLINE_DATA_ASSIGNMENT_LIMIT];
    memset(items, 0, sizeof(items));
    size_t item_count = 0;
    bool candidate = script_inline_data_scan(
        source, source_length, items, &item_count);
    if (candidate && source_bytes != NULL) *source_bytes = source_length;
    return candidate;
}

ScriptInlineDataEvaluation script_runtime_evaluate_inline_data(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node)
{
    if (runtime == NULL || script_node == NULL) {
        return SCRIPT_INLINE_DATA_FAILED;
    }
    const char *source = NULL;
    size_t source_length = 0;
    if (!script_inline_data_source(script_node, &source, &source_length)) {
        return SCRIPT_INLINE_DATA_FALLBACK;
    }
    ScriptInlineDataAssignment items[SCRIPT_INLINE_DATA_ASSIGNMENT_LIMIT];
    memset(items, 0, sizeof(items));
    size_t item_count = 0;
    if (!script_inline_data_scan(
            source, source_length, items, &item_count)) {
        return SCRIPT_INLINE_DATA_FALLBACK;
    }
    if (source_length == SIZE_MAX) return SCRIPT_INLINE_DATA_FAILED;
    char *copy = budget_malloc(runtime->budget, source_length + 1u);
    if (copy == NULL) return SCRIPT_INLINE_DATA_FAILED;
    memcpy(copy, source, source_length);
    copy[source_length] = '\0';

    if (!JS_IsStackActive(runtime->runtime))
        js_rt_runtime_arm_watchdog(runtime);
    if (!script_runtime_refresh_named_properties(runtime)) {
        budget_free(runtime->budget, copy);
        js_rt_runtime_finish_slice_state(runtime);
        return SCRIPT_INLINE_DATA_FAILED;
    }
    JSValue values[SCRIPT_INLINE_DATA_ASSIGNMENT_LIMIT];
    for (size_t i = 0; i < item_count; i++) values[i] = JS_UNDEFINED;
    for (size_t i = 0; i < item_count; i++) {
        size_t begin = items[i].value_begin;
        size_t end = items[i].value_end;
        char saved = copy[end];
        copy[end] = '\0';
        values[i] = JS_ParseJSON(
            runtime->context, copy + begin, end - begin,
            "<inline-data>");
        copy[end] = saved;
        if (JS_IsException(values[i])) {
            script_inline_data_clear_exception(runtime->context);
            for (size_t j = 0; j < i; j++) {
                JS_FreeValue(runtime->context, values[j]);
            }
            budget_free(runtime->budget, copy);
            js_rt_runtime_finish_slice_state(runtime);
            return SCRIPT_INLINE_DATA_FALLBACK;
        }
    }

    ScriptCurrentScriptScope previous_current_script = {
        .value = JS_UNDEFINED
    };
    bool scoped = js_rt_current_script_scope_begin(
        runtime->context, script_node, false, &previous_current_script,
        &runtime->result);
    bool evaluated = scoped;
    JSValue global = evaluated
        ? JS_GetGlobalObject(runtime->context) : JS_UNDEFINED;
    if (evaluated && JS_IsException(global)) {
        js_rt_record_exception(runtime->context, &runtime->result);
        evaluated = false;
    }
    for (size_t i = 0; i < item_count; i++) {
        if (!evaluated) {
            JS_FreeValue(runtime->context, values[i]);
            continue;
        }
        int set = JS_SetPropertyStr(
            runtime->context, global, items[i].property, values[i]);
        values[i] = JS_UNDEFINED;
        if (set < 0) {
            js_rt_record_exception(runtime->context, &runtime->result);
            evaluated = false;
        }
    }
    JS_FreeValue(runtime->context, global);
    if (evaluated) evaluated = js_rt_runtime_run_jobs(runtime);
    if (scoped && !js_rt_current_script_scope_end(
            runtime->context, &previous_current_script,
            &runtime->result)) evaluated = false;
    budget_free(runtime->budget, copy);
    js_lazy_webpack_recover_failure(runtime);
    if (evaluated) evaluated = js_rt_runtime_refresh(runtime);
    if (evaluated) runtime->result.scripts_evaluated++;
    runtime->result.success = evaluated;
    js_rt_runtime_finish_slice_state(runtime);
    return evaluated ? SCRIPT_INLINE_DATA_APPLIED
                     : SCRIPT_INLINE_DATA_FAILED;
}

bool script_runtime_block_inline_tracker(ScriptRuntime *runtime, lxb_dom_node_t *node)
{
    return runtime != NULL
        && js_rt_inline_tracker_blocked(&runtime->bridge, node, NULL, 0);
}

/* The total text length of a script's children (the text an inline
   script runs), SIZE_MAX on overflow; *text_children, when given, gets the
   number of children with text. */
static size_t js_rt_inline_source_length(lxb_dom_node_t *script_node,
                                         size_t *text_children)
{
    size_t total = 0, children = 0;
    for (lxb_dom_node_t *child = script_node->first_child;
         child != NULL; child = child->next) {
        size_t length = 0;
        const char *source = document_text_data(child, &length);
        if (source == NULL || length == 0) continue;
        if (length >= SIZE_MAX - total) return SIZE_MAX;
        total += length;
        children++;
    }
    if (text_children != NULL) *text_children = children;
    return total;
}

/* The script's text where the DOM keeps it, when it is one child's
   NUL-terminated text of `source_length` bytes; NULL otherwise. Lexbor
   keeps character data terminated (it allocates one byte more). */
static const char *js_rt_inline_source_in_place(lxb_dom_node_t *script_node,
                                                size_t source_length)
{
    size_t children = 0;
    if (js_rt_inline_source_length(script_node, &children) != source_length
        || children != 1u) return NULL;
    for (lxb_dom_node_t *child = script_node->first_child;
         child != NULL; child = child->next) {
        size_t length = 0;
        const char *source = document_text_data(child, &length);
        if (source == NULL || length == 0) continue;
        return length == source_length && source[length] == '\0'
            ? source : NULL;
    }
    return NULL;
}

/* The script's children's text assembled into one terminated Budget
   copy, or NULL when the Budget refuses it. */
static char *js_rt_inline_source_assemble(ScriptRuntime *runtime,
                                          lxb_dom_node_t *script_node,
                                          size_t source_length)
{
    char *copy = budget_malloc(runtime->budget, source_length + 1);
    if (copy == NULL) return NULL;
    size_t copied = 0;
    for (lxb_dom_node_t *child = script_node->first_child;
         child != NULL; child = child->next) {
        size_t length = 0;
        const char *source = document_text_data(child, &length);
        if (source == NULL || length == 0) continue;
        if (length > source_length - copied) break;
        memcpy(copy + copied, source, length);
        copied += length;
    }
    copy[copied] = '\0';
    return copy;
}

static bool script_runtime_evaluate_inline_run(ScriptRuntime *runtime,
                                               lxb_dom_node_t *script_node,
                                               bool module,
                                               ScriptResult *result)
{
    /* A script document.write() runs inside its writer (nested) shares the
       writer's watchdog deadline; re-arming would let a writing loop run
       forever. */
    if (!JS_IsStackActive(runtime->runtime))
        js_rt_runtime_arm_watchdog(runtime);
    if (!script_runtime_refresh_named_properties(runtime)) {
        js_rt_runtime_update_result(runtime, result);
        return false;
    }
    size_t source_length = js_rt_inline_source_length(script_node, NULL);
    if (source_length == SIZE_MAX) return false;
    /* A script of one text child (every parsed script) compiles from the
       DOM's own text instead of a copy; several children are assembled
       into one, before the inline-tracker check that reads them. */
    char *source_copy = NULL;
    const char *source = NULL;
    if (source_length != 0
        && js_rt_inline_source_in_place(script_node, source_length)
               == NULL) {
        source_copy = js_rt_inline_source_assemble(runtime, script_node,
                                                   source_length);
        if (source_copy == NULL) return false;
    }
    if (!module && source_length != 0
        && js_rt_inline_tracker_blocked(
               &runtime->bridge, script_node,
               source_copy != NULL ? source_copy
                   : js_rt_inline_source_in_place(script_node,
                                                  source_length),
               source_length)) {
        budget_free(runtime->budget, source_copy);
        return true;
    }
    ScriptCurrentScriptScope previous_current_script = {
        .value = JS_UNDEFINED
    };
    bool current_script_active = js_rt_current_script_scope_begin(
        runtime->context, script_node, module, &previous_current_script,
        &runtime->result);
    bool evaluated = current_script_active;
    /* The in-place text is taken just before the compile, after the
       currentScript wrapper exists. Nothing can change or free it before
       the compile ends: the compile runs no author code (its cooperate
       callback only presents and polls; author tasks wait for the event
       loop), its collections do not destroy DOM nodes, and the Budget's
       reclaim hook frees only caches. QuickJS keeps no pointer into its
       input once the compile returns (lazy functions hold their own copy or
       the realm's stored one), so the script may then rewrite or remove its
       own text. Should the text no longer be one terminated child of the
       same length, it is assembled after all. */
    if (evaluated && source_length != 0 && source_copy == NULL) {
        source = js_rt_inline_source_in_place(script_node, source_length);
        if (source == NULL) {
            source_length = js_rt_inline_source_length(script_node, NULL);
            source_copy = source_length == SIZE_MAX ? NULL
                : js_rt_inline_source_assemble(runtime, script_node,
                                               source_length);
            if (source_copy == NULL && source_length != 0)
                evaluated = false;
        }
    }
    if (source_copy != NULL) source = source_copy;
    char module_name[2200];
    char module_referrer_policy[BROWSER_MODULE_REFERRER_POLICY_LIMIT] = {0};
    const char *name = "<inline-script>";
    const char *module_base = NULL;
    if (module && source_length != 0) {
        runtime->active_module_credentials =
            js_rt_module_credentials_for_node(script_node);
        js_rt_module_referrer_policy_for_node(
            script_node, runtime->bridge.referrer_policy,
            module_referrer_policy);
        module_base = js_rt_bridge_calculated_base_url(&runtime->bridge);
        if (module_base == NULL) evaluated = false;
        snprintf(module_name, sizeof(module_name), "%s#inline-module-%zu",
                 module_base == NULL ? runtime->document_url : module_base,
                 ++runtime->inline_module_sequence);
        name = module_name;
    }
    if (evaluated && source_length != 0) {
        ScriptLazyEvaluation inline_lazy = SCRIPT_LAZY_EVALUATION_FALLBACK;
        if (!module && source_length >= SCRIPT_LAZY_WEBPACK_MINIMUM_BYTES) {
            inline_lazy = js_rt_evaluate_inline_lazy_webpack(
                runtime, source, source_length, &runtime->result);
        }
        if (inline_lazy != SCRIPT_LAZY_EVALUATION_FALLBACK) {
            evaluated = inline_lazy == SCRIPT_LAZY_EVALUATION_SUCCEEDED;
        } else {
            evaluated = js_rt_evaluate_source_type_at(
                runtime->context, source, source_length, name,
                module ? module_base : name,
                module ? module_referrer_policy : NULL,
                module ? runtime->active_module_credentials
                       : TILEFINCH_CREDENTIALS_SAME_ORIGIN,
                module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL,
                module ? SCRIPT_COMPILE_SOURCE_MODULE
                       : SCRIPT_COMPILE_SOURCE_INLINE,
                &runtime->result);
        }
    }
    if (evaluated) evaluated = js_rt_runtime_run_jobs(runtime);
    if (current_script_active
        && !js_rt_current_script_scope_end(
               runtime->context, &previous_current_script,
               &runtime->result)) evaluated = false;
    budget_free(runtime->budget, source_copy);
    js_lazy_webpack_recover_failure(runtime);
    if (evaluated) evaluated = js_rt_runtime_refresh(runtime);
    if (evaluated) runtime->result.scripts_evaluated++;
    runtime->result.success = evaluated;
    /* Parser checkpoints do not consume the diagnostic snapshot. Avoid
       walking dozens of global telemetry properties after every inline
       script; the final loading boundary and explicit callers still request
       the complete ScriptResult. */
    if (result != NULL) js_rt_runtime_update_result(runtime, result);
    else js_rt_runtime_finish_slice_state(runtime);
    return evaluated;
}

/* A failure is the script's own (script_runtime_last_script_author_error)
   only when its exception reached the window error event at this level:
   a script it ran nested (document.write, an inserted inline script)
   reports for itself. */
bool script_runtime_evaluate_inline(ScriptRuntime *runtime,
                                    lxb_dom_node_t *script_node,
                                    bool module, ScriptResult *result)
{
    if (runtime == NULL || script_node == NULL) return false;
    bool outer_author_error = runtime->script_author_error;
    runtime->script_author_error = false;
    bool evaluated = script_runtime_evaluate_inline_run(
        runtime, script_node, module, result);
    runtime->last_script_author_error =
        !evaluated && runtime->script_author_error;
    runtime->script_author_error = outer_author_error;
    return evaluated;
}

/* Whether the document holds anything its load event waits for. Also gives
   the preload links of the markup their event, where a script may listen. */
static bool runtime_document_delays_load(ScriptRuntime *runtime)
{
    bool delays = runtime->bridge.dynamic_script_count != 0u
        || js_rt_image_preloads_pending(runtime) != 0
        || script_runtime_has_pending_resource_mutations(runtime);
    lxb_dom_node_t *root = lxb_dom_interface_node(runtime->document->html);
    for (lxb_dom_node_t *node = root; node != NULL;) {
        size_t length = 0;
        const char *loading = NULL;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (node->local_name == LXB_TAG_IMG
                || node->local_name == LXB_TAG_IFRAME)
            && (document_attribute(node, "src", &length) != NULL
                || document_attribute(node, "srcset", &length) != NULL
                || document_attribute(node, "srcdoc", &length) != NULL)
            && ((loading = document_attribute(node, "loading", &length)) == NULL
                || length != 4u || strncasecmp(loading, "lazy", 4u) != 0))
            delays = true;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->local_name == LXB_TAG_LINK
            && (js_rt_bridge_find_node_handle(&runtime->bridge, node) > 0
                || document_attribute(node, "onload", &length) != NULL
                || document_attribute(node, "onerror", &length) != NULL))
            js_rt_queue_link_event(&runtime->bridge, node);
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    return delays;
}

bool script_runtime_waits_for_load(const ScriptRuntime *runtime)
{
    return runtime != NULL && runtime->bridge.load_waiting;
}

bool script_runtime_settle_load(ScriptRuntime *runtime, bool pending,
                                ScriptResult *result)
{
    if (!script_runtime_waits_for_load(runtime)) return true;
    DomBridge *bridge = &runtime->bridge;
    uint64_t now = js_rt_bridge_elapsed_ms(bridge);
    if (bridge->load_limit_ms == 0) {
        /* The first turn only starts what the document asked for. */
        bridge->load_limit_ms = now + SCRIPT_LOAD_EVENT_WAIT_MS;
        return true;
    }
    pending = pending || bridge->dynamic_script_count != 0u
        || runtime->image_load_pending != 0u
        || js_rt_image_preloads_pending(runtime) != 0
        || script_runtime_has_pending_resource_mutations(runtime);
    if ((pending && now < bridge->load_limit_ms)
        || !script_runtime_message_dispatch_ready(runtime)) return true;
    bridge->load_waiting = false;
    js_rt_runtime_arm_watchdog(runtime);
    bool evaluated = js_runtime_call_captured(
        runtime, runtime->host_callbacks[SCRIPT_HOST_DISPATCH_LOAD],
        "__tilefinchDispatchLoad", 0, NULL, NULL);
    if (evaluated) evaluated = js_rt_runtime_run_jobs(runtime);
    if (evaluated) evaluated = js_rt_runtime_refresh(runtime);
    js_rt_preloaded_scripts_note_load(bridge);
    runtime->result.success = evaluated;
    js_rt_runtime_update_result(runtime, result);
    return evaluated;
}

bool script_runtime_finish_parsing(ScriptRuntime *runtime)
{
    if (runtime->result.dom_content_loaded_dispatched) return true;
    js_rt_runtime_arm_watchdog(runtime);
    JSValueConst deferred_scripts_follow = JS_NULL;
    return js_runtime_call_captured(
               runtime,
               runtime->host_callbacks[
                   SCRIPT_HOST_DISPATCH_DOM_CONTENT_LOADED],
               "__tilefinchDispatchDOMContentLoaded", 1,
               &deferred_scripts_follow, NULL)
        && js_rt_runtime_run_jobs(runtime);
}

bool script_runtime_finish_loading(ScriptRuntime *runtime,
                                   ScriptResult *result)
{
    if (runtime == NULL) return false;
    if (runtime->result.dom_content_loaded_dispatched) {
        js_rt_runtime_update_result(runtime, result);
        return true;
    }
    js_rt_runtime_arm_watchdog(runtime);
    /*
     * Parser-script temporaries are no longer observable at this boundary.
     * Reclaim them before lifecycle-event allocation when a bounded realm is
     * close to its ceiling and has allocated enough since its last
     * collection (js_rt_gc_due); ordinary realms avoid the collection.
     */
    if (script_runtime_heap_remaining(runtime) < 512u * 1024u)
        (void) script_runtime_collect_and_trim_when_due(runtime);
    /* The dispatcher is part of the trusted bootstrap and already compiled.
       Calling it directly avoids compiling a fresh wrapper at every document
       boundary.  That transient compilation could exhaust a tight 2 MiB
       realm even though the dispatcher and author script both fit. */
    /* The candidate keeps deferred parser scripts' feature probes under
       the image-only rule. Lifecycle listeners instead get fresh geometry,
       including after their own mutations, within a work allowance: a
       first layout only on a page small enough by estimate, then a share
       of its work (script_runtime_flush_geometry_layout_reuse). The
       browser's own reads, and a page whose handlers measure nothing, pay
       for no layout here. */
    DomBridge *bridge = &runtime->bridge;
    bridge->loading_layout_allowance = 0;
    bridge->loading_layout_first = 0;
    bridge->loading_count_valid = false;
    bridge->synchronous_layout_loading = bridge->synchronous_layout_images_only;
    bridge->load_waiting = runtime_document_delays_load(runtime)
        && bridge->load_owned;
    JSValueConst waits = JS_NewBool(runtime->context, bridge->load_waiting);
    bool evaluated = js_runtime_call_captured(
        runtime,
        runtime->host_callbacks[SCRIPT_HOST_DISPATCH_DOM_CONTENT_LOADED],
        "__tilefinchDispatchDOMContentLoaded", 1, &waits, NULL);
    js_lazy_webpack_recover_failure(runtime);
    if (evaluated) evaluated = js_rt_runtime_run_jobs(runtime);
    bridge->synchronous_layout_loading = false;
    if (evaluated) evaluated = js_rt_runtime_refresh(runtime);
    if (!evaluated) capture_cached_error_source(runtime);
    runtime->result.dom_content_loaded_dispatched = evaluated;
    if (!bridge->load_waiting)
        js_rt_preloaded_scripts_note_load(&runtime->bridge);
    runtime->result.success = evaluated;
    js_rt_runtime_update_result(runtime, result);
    return evaluated;
}

void script_runtime_invalidate_document_base(ScriptRuntime *runtime)
{
    if (runtime != NULL) runtime->bridge.document_base_dirty = true;
}

bool script_runtime_copy_document_url(
    const ScriptRuntime *runtime, char *output, size_t output_size)
{
    if (runtime == NULL || output == NULL || output_size == 0
        || runtime->bridge.document_url == NULL
        || strlen(runtime->bridge.document_url) >= output_size) {
        if (output != NULL && output_size != 0) output[0] = '\0';
        return false;
    }
    snprintf(output, output_size, "%s", runtime->bridge.document_url);
    return true;
}

const TilefinchContentSecurityPolicy *script_runtime_content_security_policy(
    const ScriptRuntime *runtime)
{
    return runtime == NULL || runtime->bridge.document == NULL
        ? NULL : &runtime->bridge.document->content_security_policy;
}

bool script_runtime_copy_top_level_url(
    const ScriptRuntime *runtime, char *output, size_t output_size)
{
    if (runtime == NULL || output == NULL || output_size == 0
        || runtime->bridge.top_level_url == NULL
        || strlen(runtime->bridge.top_level_url) >= output_size) {
        if (output != NULL && output_size != 0) output[0] = '\0';
        return false;
    }
    snprintf(output, output_size, "%s", runtime->bridge.top_level_url);
    return true;
}

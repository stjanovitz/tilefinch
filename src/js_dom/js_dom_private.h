/* The DOM bridge: the native side of the DOM that the JavaScript
   bootstrap calls (node handles and wrappers, queries, attribute and
   style reads, event state, mutations). Its binding symbols are installed
   by the runtime's native tables (src/js_runtime/js_runtime_host.c).

   src/js_dom_bindings.c          selector queries, traversal and node
                                  reads, the CSSOM natives and the
                                  page-level natives
   src/js_dom/
     js_dom_handles.c             the node-handle table, wrappers, their
                                  sweep and reclamation, and detached-
                                  subtree lifetime; includes
                                  js_event_state.inc (event-state
                                  retention)
     js_dom_mutations.c           the mutation natives and the mutation
                                  journal

   Private to these files: nothing outside the owner includes this
   header. What the runtime, tests and other subsystems share with the
   DOM bridge stays in src/js_runtime_internal.h. */
#ifndef TILEFINCH_JS_DOM_PRIVATE_H
#define TILEFINCH_JS_DOM_PRIVATE_H

#include "style_cssom.h"
#include "style_cache_internal.h"
#include "style_scopes.h"
#include "js_runtime_internal.h"
#include <lexbor/dom/interfaces/character_data.h>
#include <lexbor/dom/interfaces/text.h>
#include <lexbor/dom/interfaces/attr.h>

#include "tilefinch/platform.h"
#include "tilefinch/resources.h"
#include "tilefinch/script_admission.h"
#include "tilefinch_compiler.h"
#include "tilefinch/media_discovery.h"

#include <lexbor/dom/interfaces/element.h>
#include <lexbor/html/interfaces/template_element.h>
#include <lexbor/html/node.h>
#include <lexbor/html/serialize.h>
#include <lexbor/ns/ns.h>
#include <SheenBidi/SBCodepoint.h>

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

/* Restarts the owner-turn wrapper sweep over the whole table. */
static inline void bridge_arm_wrapper_sweep(DomBridge *bridge)
{
    if (bridge->wrapper_refs != NULL)
        bridge->node_wrapper_sweep_remaining = bridge->node_count;
}

/* A handle for `node` as a DOM binding returns it: 0 for no node, and a
   RangeError, rather than a null that bootstrap code would dereference,
   when the handle table cannot admit the node even after reclamation. */
static inline JSValue bridge_throw_handles_exhausted(JSContext *context)
{
    return JS_ThrowRangeError(context, "DOM node handle table exhausted");
}

static inline JSValue bridge_node_handle_value(JSContext *context,
                                        DomBridge *bridge,
                                        lxb_dom_node_t *node)
{
    int64_t handle = js_rt_bridge_register_node(bridge, node);
    if (handle == 0 && bridge != NULL && node != NULL)
        return bridge_throw_handles_exhausted(context);
    return JS_NewInt64(context, handle);
}

static inline bool bridge_node_is_carrier(const lxb_dom_node_t *node)
{
    return node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->local_name == LXB_TAG_DIV
        && document_node_is_shadow_carrier(node);
}

/* src/js_dom/js_dom_handles.c: handles, wrappers, event state, lifetime */
size_t js_dom_bridge_discard_unretained_detached_subtree(
    DomBridge *bridge, lxb_dom_node_t *root);
size_t js_dom_bridge_discard_own_child(DomBridge *bridge,
                                       lxb_dom_node_t *root);
void js_dom_bridge_adopted_sheet_unpin(DomBridge *bridge,
                                       lxb_dom_node_t *sheet);
size_t js_dom_bridge_node_index_find(const DomBridge *bridge,
                                     const lxb_dom_node_t *node);
unsigned char js_dom_bridge_node_owner_tag_inherited(
    const DomBridge *bridge, const lxb_dom_node_t *node);
void js_dom_bridge_reclaim_node_slots(DomBridge *bridge,
                                      const lxb_dom_node_t *keep,
                                      bool shadow_pressure);
void js_dom_bridge_reclaim_detached(DomBridge *bridge,
                                    const lxb_dom_node_t *keep);
void js_dom_bridge_event_state_splitting(DomBridge *bridge,
                                         lxb_dom_node_t *parent);
void js_dom_bridge_event_state_joining(DomBridge *bridge,
                                       lxb_dom_node_t *parent,
                                       lxb_dom_node_t *node);
int64_t js_dom_bridge_wrapper_event_holder(DomBridge *bridge, size_t slot);

/* src/js_dom/js_dom_mutations.c: mutation natives and the journal */
void js_dom_bridge_mutation_journal_append(
    DomBridge *bridge, ScriptMutationKind kind, lxb_dom_node_t *node,
    const char *attribute, size_t attribute_length, uint16_t effects,
    const uint32_t *changed_tokens, size_t changed_token_count,
    bool relational, uint64_t has_entries, uint32_t has_serial);

#endif

#include "tilefinch/document.h"
#include "tilefinch/runtime_services.h"

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <lexbor/dom/interface.h>
#include <lexbor/dom/interfaces/document_type.h>
#include <lexbor/dom/interfaces/text.h>
#include <lexbor/html/interfaces/template_element.h>
#include <lexbor/html/parser.h>
#include <lexbor/html/tokenizer/state_script.h>
#include <lexbor/html/tree.h>
#include <lexbor/html/tree/insertion_mode.h>
#include <lexbor/ns/const.h>

#include "tilefinch/platform.h"
#include "tilefinch/resources.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/font.h"
#include "tilefinch/text_encoding.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/url.h"
#include "tilefinch_test_faults.h"
#include "style_animations.h"

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_DOM, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_DOM, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_DOM, (p), (s))

/* A malformed or author-generated tree must not turn maintenance passes into
   unbounded work.  The walkers below use parent/sibling links rather than the
   C call stack and fail their public operation if this ceiling is reached. */
/* A whole-document parse is a single call, and a site adapter makes it the
   first thing a navigation pump does once the adapter hands its document
   over.  Every later stage of that commit -- statistics, style, resources,
   images, layout -- already carries both a work bound and a cooperate
   checkpoint; without one here the pump owns the CPU for the whole parse,
   which is long enough on the device that cancel cannot be sampled and the
   supervisor cannot paint.  The checkpoint is taken per window of fed bytes
   rather than per chunk, so a document smaller than one window costs
   nothing. */
#define DOCUMENT_PARSE_COOPERATE_BYTES (8u * 1024u)
/* Lexbor's tokenizer collects every token that spans input windows (a whole
   <style> or <script> body, a long comment or attribute) in one temporary
   buffer that grows to the largest such token and never shrinks. Above
   this capacity the buffer is trimmed between input windows once most of it
   is unused, so one 2 MiB inline block does not stay resident for the rest of
   the parse. Lexbor's default capacity is 16 KiB. */
#define DOCUMENT_TOKENIZER_RETAINED_BYTES (64u * 1024u)
#define DOCUMENT_TOKENIZER_TRIM_SLACK (16u * 1024u)
/* Each record is charged to the page budget; only a runaway page gets here. */
#define DOCUMENT_CONTROL_STATE_LIMIT 65536u
#define DOCUMENT_CONTROL_STATE_MAGIC UINT32_C(0x4354524c)
#define DOCUMENT_BODY_SNAPSHOT_LIMIT (256u * 1024u)
#define DOCUMENT_BODY_SNAPSHOT_CAPACITY (DOCUMENT_BODY_SNAPSHOT_LIMIT + 1u)

static const char document_cssom_style_marker;

static bool document_attr_id_named(const lxb_dom_document_t *document,
                                   lxb_dom_attr_id_t id, const char *name,
                                   size_t length)
{
    if (id == 0) return false;
    const lxb_dom_attr_data_t *data =
        lxb_dom_attr_data_by_id(document->attrs, id);
    return data != NULL && data->entry.length == length
        && memcmp(lexbor_hash_entry_str(&data->entry), name, length) == 0;
}

#if !defined(__PSP__)
static size_t document_attribute_table_lookups;

size_t document_test_attribute_table_lookups(void)
{
    return document_attribute_table_lookups;
}
#endif

/* lxb_dom_element_attr_by_name for an HTML element and a lowercase name, the
   usual question, comparing each attribute's stored names instead of hashing
   the name into the document's table for every element of every layout pass.
   That lookup lowers the name and matches stored names exactly, so this finds
   the same attribute; anything else still takes it. */
static lxb_dom_attr_t *document_attribute_node(lxb_dom_node_t *node,
                                               const char *name, size_t length)
{
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    const lxb_dom_document_t *document = node->owner_document;
    bool plain = node->ns == LXB_NS_HTML
        && document->type == LXB_DOM_DOCUMENT_DTYPE_HTML && length != 0;
    for (size_t at = 0; plain && at < length; at++)
        plain = name[at] < 'A' || name[at] > 'Z';
    if (!plain) {
#if !defined(__PSP__)
        document_attribute_table_lookups++;
#endif
        return lxb_dom_element_attr_by_name(
            element, (const lxb_char_t *) name, length);
    }
    for (lxb_dom_attr_t *attr = element->first_attr; attr != NULL;
         attr = attr->next) {
        if (document_attr_id_named(document, attr->node.local_name, name,
                                   length)
            || document_attr_id_named(document, attr->qualified_name, name,
                                      length)) return attr;
    }
    return NULL;
}

bool document_style_attribute_cssom_authorized(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    lxb_dom_attr_t *attribute = lxb_dom_element_attr_by_name(
        lxb_dom_interface_element(node), (const lxb_char_t *) "style", 5);
    return attribute != NULL
        && attribute->node.user == &document_cssom_style_marker;
}

void document_style_attribute_set_cssom_authorized(lxb_dom_node_t *node,
                                                    bool authorized)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return;
    lxb_dom_attr_t *attribute = lxb_dom_element_attr_by_name(
        lxb_dom_interface_element(node), (const lxb_char_t *) "style", 5);
    if (attribute == NULL) return;
    if (authorized) {
        attribute->node.user = (void *) &document_cssom_style_marker;
    } else if (attribute->node.user == &document_cssom_style_marker) {
        attribute->node.user = NULL;
    }
}

/* Shadow-root carriers (document.h). The bridge represents a shadow root
   as a display:contents element appended to its host; the carrier's marker
   attribute holds a provenance pointer only native code can set, so author
   markup naming the same attribute is not a carrier. */
static const char document_shadow_carrier_marker;
static const char document_manual_shadow_carrier_marker;
/* Carriers this process has ever marked: a fast path that keeps the
   per-element and per-text checks free on pages without shadow roots (it
   only ever gates, so sharing it between documents is harmless). */
static size_t document_shadow_carriers_marked;

/* Hosts with child lists that hold no carrier. A flat-tree walk asks about a
   node's parent at every step, and layout walks each list several times, so
   without this a list of n children costs n^2 per walk once any carrier exists,
   short lists included: they are most of a document. A host gains a carrier only by a mark, which changes
   `marked`, or by an insertion at its ends: script sees a shadow root as a
   fragment, so it can move only the root's children, never the carrier, and a
   clone drops the carriers it copied (js_dom_clone). */
#define DOCUMENT_SHADOW_MISS_SLOTS 64u
#define DOCUMENT_SHADOW_MISS_MIN_CHILDREN 2u
typedef struct {
    const lxb_dom_node_t *host;
    const lxb_dom_node_t *first_child;
    const lxb_dom_node_t *last_child;
    size_t marked;
} DocumentShadowMiss;
static DocumentShadowMiss document_shadow_misses[DOCUMENT_SHADOW_MISS_SLOTS];
#if !defined(__PSP__)
static size_t document_shadow_scan_visits;
static size_t document_shadow_attribute_visits;

size_t document_test_shadow_scan_visits(void)
{
    return document_shadow_scan_visits;
}

size_t document_test_shadow_attribute_visits(void)
{
    return document_shadow_attribute_visits;
}
#endif
#define DOCUMENT_SHADOW_CARRIER_ATTRIBUTE "data-tilefinch-shadow-root"
#define DOCUMENT_SHADOW_SLOT_SEARCH_LIMIT 512u

static bool document_mark_shadow_carrier_mode(lxb_dom_node_t *node, bool manual)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    lxb_dom_attr_t *attribute = lxb_dom_element_set_attribute(
        lxb_dom_interface_element(node),
        (const lxb_char_t *) DOCUMENT_SHADOW_CARRIER_ATTRIBUTE,
        sizeof(DOCUMENT_SHADOW_CARRIER_ATTRIBUTE) - 1u,
        (const lxb_char_t *) "", 0);
    if (attribute == NULL) return false;
    attribute->node.user = manual ? (void *) &document_manual_shadow_carrier_marker
                                  : (void *) &document_shadow_carrier_marker;
    if (document_shadow_carriers_marked < SIZE_MAX)
        document_shadow_carriers_marked++;
    return true;
}

/* Nodes under `root`, counted no further than one past the limit. */
static size_t document_count_descendants(const lxb_dom_node_t *root)
{
    size_t count = 0;
    const lxb_dom_node_t *node = root->first_child;
    while (node != NULL && count <= DOCUMENT_TRAVERSAL_NODE_LIMIT) {
        count++;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    return count;
}

bool document_admit_markup(PocDocument *document, const lxb_dom_node_t *parent,
                           bool connected, const lxb_dom_node_t *parsed,
                           size_t length, size_t *nodes)
{
    /* Markup makes no more nodes than it has bytes, so most sets need no
       count of their own. */
    *nodes = length;
    if (length <= DOCUMENT_TRAVERSAL_NODE_LIMIT
        && document->node_bound <= DOCUMENT_TRAVERSAL_NODE_LIMIT - length) {
        if (connected) document->node_bound += length;
        return true;
    }
    *nodes = document_count_descendants(parsed);
    size_t kept = document_count_descendants(
        lxb_dom_interface_node(document->html));
    if (connected) {
        size_t old = document_count_descendants(parent);
        kept -= old < kept ? old : kept;
    }
    if (*nodes > DOCUMENT_TRAVERSAL_NODE_LIMIT
        || kept > DOCUMENT_TRAVERSAL_NODE_LIMIT - *nodes) return false;
    if (connected) document->node_bound = kept + *nodes;
    return true;
}

bool document_mark_shadow_carrier(lxb_dom_node_t *node)
{
    return document_mark_shadow_carrier_mode(node, false);
}


bool document_node_is_shadow_carrier(const lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        ) return false;
    /* Only document_mark_shadow_carrier sets this marker, so the attribute's
       name adds nothing, and hashing it for every child a flat-tree walk
       passes costs more than the walk. */
    for (const lxb_dom_attr_t *attribute =
             lxb_dom_interface_element((lxb_dom_node_t *) node)->first_attr;
         attribute != NULL; attribute = attribute->next) {
#if !defined(__PSP__)
        document_shadow_attribute_visits++;
#endif
        if (attribute->node.user == &document_shadow_carrier_marker
            || attribute->node.user == &document_manual_shadow_carrier_marker)
            return true;
    }
    return false;
}

static bool document_manual_shadow_enabled(const lxb_dom_node_t *node);

static bool document_shadow_manual(const lxb_dom_node_t *carrier)
{
    if (!document_manual_shadow_enabled(carrier)) return false;
    for (const lxb_dom_attr_t *attribute =
             lxb_dom_interface_element((lxb_dom_node_t *) carrier)->first_attr;
         attribute != NULL; attribute = attribute->next) {
        if (attribute->node.user == &document_manual_shadow_carrier_marker) return true;
        if (attribute->node.user == &document_shadow_carrier_marker) return false;
    }
    return false;
}

static lxb_dom_node_t *document_manual_slot_of(const lxb_dom_node_t *carrier,
                                             lxb_dom_node_t *child);
static lxb_dom_node_t *document_manual_slot_next(const lxb_dom_node_t *carrier,
    const lxb_dom_node_t *slot, const lxb_dom_node_t *after);

bool document_shadow_attribute_protected(const lxb_dom_node_t *node,
                                          const char *name, size_t length)
{
    return name != NULL
        && length == sizeof(DOCUMENT_SHADOW_CARRIER_ATTRIBUTE) - 1u
        && strncasecmp(name, DOCUMENT_SHADOW_CARRIER_ATTRIBUTE, length) == 0
        && document_node_is_shadow_carrier(node);
}

lxb_dom_node_t *document_shadow_carrier_of_host(const lxb_dom_node_t *host)
{
    if (document_shadow_carriers_marked == 0 || host == NULL
        || host->type != LXB_DOM_NODE_TYPE_ELEMENT) return NULL;
    uintptr_t address = (uintptr_t) host;
    DocumentShadowMiss *miss = &document_shadow_misses[
        ((address >> 4) ^ (address >> 10)) % DOCUMENT_SHADOW_MISS_SLOTS];
    if (miss->host == host && miss->first_child == host->first_child
        && miss->last_child == host->last_child
        && miss->marked == document_shadow_carriers_marked) return NULL;
    size_t children = 0;
    for (lxb_dom_node_t *child = host->first_child; child != NULL;
         child = child->next) {
        children++;
#if !defined(__PSP__)
        document_shadow_scan_visits++;
#endif
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT
            && child->local_name == LXB_TAG_DIV
            && document_node_is_shadow_carrier(child)) return child;
    }
    if (children >= DOCUMENT_SHADOW_MISS_MIN_CHILDREN) {
        *miss = (DocumentShadowMiss) {
            host, host->first_child, host->last_child,
            document_shadow_carriers_marked
        };
    }
    return NULL;
}

lxb_dom_node_t *document_shadow_carrier_containing(
    const lxb_dom_node_t *node)
{
    if (document_shadow_carriers_marked == 0) return NULL;
    size_t steps = 0;
    for (const lxb_dom_node_t *at = node; at != NULL && steps < DOCUMENT_ANCESTOR_LIMIT;
         at = at->parent, steps++) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && at->local_name == LXB_TAG_DIV
            && document_node_is_shadow_carrier(at))
            return (lxb_dom_node_t *) at;
    }
    return NULL;
}

static bool document_name_equal(const char *a, size_t a_length,
                                const char *b, size_t b_length)
{
    return a_length == b_length && (a_length == 0 || memcmp(a, b, a_length) == 0);
}

/* DOM "find a slot" for a host's light child in named slot-assignment mode:
   the first slot in tree order whose name matches the child's slot
   attribute, outside nested shadow trees. A search that runs past its
   bound reports `*bounded` so callers can degrade to rendering the child
   in place rather than hiding content. */
static lxb_dom_node_t *document_shadow_find_slot(
    const lxb_dom_node_t *carrier, lxb_dom_node_t *child, bool *bounded)
{
    *bounded = false;
    if (document_shadow_manual(carrier)) return document_manual_slot_of(carrier, child);
    size_t wanted_length = 0;
    const char *wanted = child->type == LXB_DOM_NODE_TYPE_ELEMENT
        ? document_attribute(child, "slot", &wanted_length) : NULL;
    if (wanted == NULL) wanted_length = 0;
    size_t visited = 0;
    lxb_dom_node_t *at = carrier->first_child;
    while (at != NULL) {
        if (++visited > DOCUMENT_SHADOW_SLOT_SEARCH_LIMIT) {
            *bounded = true;
            return NULL;
        }
        bool descend = at->type == LXB_DOM_NODE_TYPE_ELEMENT;
        if (descend && at->local_name == LXB_TAG_DIV
            && document_node_is_shadow_carrier(at)) descend = false;
        if (descend && at->local_name == LXB_TAG_TEMPLATE) descend = false;
        if (descend && at->local_name == LXB_TAG_SLOT
            && at->ns == LXB_NS_HTML) {
            size_t name_length = 0;
            const char *name = document_attribute(at, "name", &name_length);
            if (name == NULL) name_length = 0;
            if (document_name_equal(wanted == NULL ? "" : wanted,
                                    wanted_length,
                                    name == NULL ? "" : name, name_length))
                return at;
        }
        if (descend && at->first_child != NULL) {
            at = at->first_child;
            continue;
        }
        while (at != NULL && at != carrier && at->next == NULL)
            at = at->parent;
        if (at == NULL || at == carrier) break;
        at = at->next;
    }
    return NULL;
}

/* Whether a host's light child renders: its slot exists and has no
   `hidden` ancestor up to the root. Past the search bound it renders. */
bool document_shadow_light_child_rendered(const lxb_dom_node_t *carrier,
                                          lxb_dom_node_t *child)
{
    if (carrier == NULL || child == NULL || child == carrier) return true;
    bool bounded = false;
    lxb_dom_node_t *slot = document_shadow_find_slot(carrier, child, &bounded);
    if (bounded) return true;
    if (slot == NULL) return false;
    for (const lxb_dom_node_t *ancestor = slot;
         ancestor != NULL && ancestor != carrier;
         ancestor = ancestor->parent) {
        if (ancestor->type == LXB_DOM_NODE_TYPE_ELEMENT
            && lxb_dom_element_has_attribute(
                   lxb_dom_interface_element((lxb_dom_node_t *) ancestor),
                   (const lxb_char_t *) "hidden", 6))
            return false;
    }
    return true;
}

bool document_shadow_trees_present(void)
{
    return document_shadow_carriers_marked != 0;
}

/* The host's carrier when `node` is a light child (not the carrier). */
static lxb_dom_node_t *document_flat_light_carrier(const lxb_dom_node_t *node)
{
    if (node == NULL || node->parent == NULL) return NULL;
    lxb_dom_node_t *carrier = document_shadow_carrier_of_host(node->parent);
    return carrier == node ? NULL : carrier;
}

bool document_manual_shadow_excludes(const lxb_dom_node_t *node)
{
    if (!document_manual_shadow_enabled(node)) return false;
    for (unsigned depth = 0; node != NULL && depth < DOCUMENT_ANCESTOR_LIMIT;
         node = node->parent, depth++) {
        lxb_dom_node_t *carrier = document_flat_light_carrier(node);
        if (carrier != NULL && document_shadow_manual(carrier)
            && document_manual_slot_of(carrier, (lxb_dom_node_t *) node) == NULL)
            return true;
    }
    return false;
}

/* The light child of `host` after `from` (or its first one) assigned to
   `slot`, bounded by the host's child count. */
static lxb_dom_node_t *document_flat_assigned_from(
    lxb_dom_node_t *carrier, lxb_dom_node_t *slot, lxb_dom_node_t *from)
{
    size_t visited = 0;
    for (lxb_dom_node_t *at = from; at != NULL; at = at->next) {
        if (++visited > DOCUMENT_SHADOW_SLOT_SEARCH_LIMIT) return NULL;
        if (at == carrier
            || (at->type != LXB_DOM_NODE_TYPE_ELEMENT
                && at->type != LXB_DOM_NODE_TYPE_TEXT)) continue;
        bool bounded = false;
        if (document_shadow_find_slot(carrier, at, &bounded) == slot)
            return at;
    }
    return NULL;
}

static lxb_dom_node_t *document_flat_slot_carrier(const lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->local_name != LXB_TAG_SLOT || node->ns != LXB_NS_HTML)
        return NULL;
    lxb_dom_node_t *carrier = document_shadow_carrier_containing(node);
    return carrier != NULL && carrier->parent != NULL ? carrier : NULL;
}

lxb_dom_node_t *document_flat_first_child(lxb_dom_node_t *node)
{
    if (node == NULL) return NULL;
    if (document_shadow_carriers_marked == 0) return node->first_child;
    lxb_dom_node_t *carrier = document_shadow_carrier_of_host(node);
    if (carrier != NULL) return carrier;
    carrier = document_flat_slot_carrier(node);
    if (carrier != NULL) {
        lxb_dom_node_t *assigned = document_shadow_manual(carrier)
            ? document_manual_slot_next(carrier, node, NULL)
            : document_flat_assigned_from(carrier, node, carrier->parent->first_child);
        if (assigned != NULL) return assigned;
    }
    return node->first_child;
}

lxb_dom_node_t *document_flat_next_sibling(lxb_dom_node_t *node)
{
    if (node == NULL) return NULL;
    if (document_shadow_carriers_marked == 0) return node->next;
    /* A shadow tree is its host's only flat child. */
    if (node->parent != NULL
        && document_shadow_carrier_of_host(node->parent) == node)
        return NULL;
    lxb_dom_node_t *carrier = document_flat_light_carrier(node);
    if (carrier == NULL) return node->next;
    bool bounded = false;
    lxb_dom_node_t *slot = document_shadow_find_slot(carrier, node, &bounded);
    return slot == NULL ? NULL
        : document_shadow_manual(carrier) ? document_manual_slot_next(carrier, slot, node)
        : document_flat_assigned_from(carrier, slot, node->next);
}

lxb_dom_node_t *document_details_summary(const lxb_dom_node_t *details)
{
    if (details == NULL || !document_node_is_tag(details, LXB_TAG_DETAILS))
        return NULL;
    for (lxb_dom_node_t *child = details->first_child; child != NULL;
         child = child->next)
        if (document_node_is_tag(child, LXB_TAG_SUMMARY)) return child;
    return NULL;
}

bool document_text_in_closed_details(const lxb_dom_node_t *text)
{
    lxb_dom_node_t *parent = text->parent;
    return parent != NULL && document_node_is_tag(parent, LXB_TAG_DETAILS)
        && !lxb_dom_element_has_attribute(lxb_dom_interface_element(parent),
               (const lxb_char_t *) "open", 4);
}

lxb_dom_node_t *document_flat_parent(lxb_dom_node_t *node)
{
    if (node == NULL) return NULL;
    if (document_shadow_carriers_marked == 0) return node->parent;
    lxb_dom_node_t *carrier = document_flat_light_carrier(node);
    if (carrier == NULL) return node->parent;
    bool bounded = false;
    lxb_dom_node_t *slot = document_shadow_find_slot(carrier, node, &bounded);
    return slot != NULL ? slot : node->parent;
}

lxb_dom_node_t *document_flat_slot_above(lxb_dom_node_t *node)
{
    if (document_shadow_carriers_marked == 0) return NULL;
    size_t steps = 0;
    for (; node != NULL && node->parent != NULL && steps < 1024u;
         node = node->parent, steps++) {
        lxb_dom_node_t *parent = document_flat_parent(node);
        if (parent != node->parent) return parent;
    }
    return NULL;
}

bool document_flat_node_within(const lxb_dom_node_t *node,
                               const lxb_dom_node_t *ancestor)
{
    if (document_node_within(node, ancestor)) return true;
    if (document_shadow_carriers_marked == 0 || node == NULL) return false;
    /* Only a shadow tree is entered through a slot, by what its outermost
       host contains: most pairs end here, before any slot search. */
    const lxb_dom_node_t *host = NULL;
    for (const lxb_dom_node_t *at = ancestor; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && at->local_name == LXB_TAG_DIV
            && document_node_is_shadow_carrier(at)) host = at->parent;
    }
    if (host == NULL || !document_node_within(node, host)) return false;
    lxb_dom_node_t *at = (lxb_dom_node_t *) node;
    for (size_t steps = 0; at != NULL && at != host && steps < 1024u; steps++) {
        if (at == ancestor) return true;
        at = document_flat_parent(at);
    }
    return false;
}

unsigned document_modal_order(const lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->local_name != LXB_TAG_DIALOG || node->ns != LXB_NS_HTML
        || document_attribute_node((lxb_dom_node_t *) node, "open", 4u) == NULL)
        return 0;
    const lxb_dom_attr_t *modal = document_attribute_node(
        (lxb_dom_node_t *) node, "data-tilefinch-modal", 20u);
    if (modal == NULL) return 0;
    size_t length = 0;
    const lxb_char_t *digits = lxb_dom_attr_value((lxb_dom_attr_t *) modal, &length);
    unsigned order = 0;
    for (size_t i = 0; i < length && i < 9u && digits[i] >= '0' && digits[i] <= '9'; i++)
        order = order * 10u + (unsigned) (digits[i] - '0');
    return order == 0 ? 1u : order;
}

bool document_node_is_inert(lxb_dom_node_t *node)
{
    size_t depth = 0;
    for (; node != NULL && depth < 512u;
         node = document_flat_parent(node), depth++) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (document_attribute_node(node, "inert", 5u) != NULL) return true;
        if (document_modal_order(node) != 0) return false;
    }
    return node != NULL;
}

bool document_tabindex(const lxb_dom_node_t *node, int *value)
{
    size_t length = 0;
    const char *text = document_attribute(
        (lxb_dom_node_t *) node, "tabindex", &length);
    if (text == NULL || length == 0) return false;
    char *end = NULL;
    long parsed = strtol(text, &end, 10);
    *value = parsed > 32767 ? 32767 : parsed < -1 ? -1 : (int) parsed;
    return end != text;
}

bool document_shadow_text_rendered(lxb_dom_node_t *text)
{
    if (document_shadow_carriers_marked == 0 || text == NULL
        || text->type != LXB_DOM_NODE_TYPE_TEXT || text->parent == NULL)
        return true;
    const lxb_dom_node_t *carrier =
        document_shadow_carrier_of_host(text->parent);
    return carrier == NULL
        || document_shadow_light_child_rendered(carrier, text);
}

/* HTML [[CryptographicNonce]] values (document.h). Values are interned per
   document and immutable: an element refers to one through node->user, or
   through its control state when it is a form control, so the reference
   lives and dies with the node and needs no per-node bookkeeping. */
#define DOCUMENT_NONCE_REGISTRY_MAGIC UINT32_C(0x4e4f4e52)
#define DOCUMENT_NONCE_VALUE_MAGIC UINT32_C(0x4e4f4e56)
/* Distinct values that no enforced policy lists. Values a policy lists are
   interned when hiding is enabled and never count against this. */
#define DOCUMENT_NONCE_UNLISTED_LIMIT 64u
#define DOCUMENT_NONCE_VALUE_LIMIT 512u

struct DocumentNonceSlot {
    uint32_t magic;
    struct DocumentNonceSlot *next;
    bool listed;
    size_t length;
    char value[];
};

struct DocumentNonceRegistry {
    uint32_t magic;
    Budget *budget;
    BudgetAllocationOwner owner;
    lxb_dom_document_t *document;
    DocumentNonceSlot *values;
    size_t unlisted;
    bool hide;
    struct DocumentCssomSheets *cssom;
    struct DocumentManualSlot *manual_slots;
    StyleAnimations animations;
    /* This document has marked a manual-assignment shadow carrier, so its
       flat-tree steps must look for the manual marker. */
    bool manual_shadow;
};

typedef struct DocumentManualSlot {
    struct DocumentManualSlot *next;
    lxb_dom_node_t *slot;
    size_t count;
    lxb_dom_node_t *nodes[];
} DocumentManualSlot;

static DocumentNonceRegistry *document_nonce_registry(
    const lxb_dom_node_t *node)
{
    DocumentNonceRegistry *registry = node == NULL
        || node->owner_document == NULL ? NULL : node->owner_document->user;
    return registry != NULL
        && registry->magic == DOCUMENT_NONCE_REGISTRY_MAGIC ? registry : NULL;
}

static bool document_manual_shadow_enabled(const lxb_dom_node_t *node)
{
    const DocumentNonceRegistry *registry = document_nonce_registry(node);
    return registry != NULL && registry->manual_shadow;
}

static lxb_dom_node_t *document_manual_slot_of(const lxb_dom_node_t *carrier,
                                             lxb_dom_node_t *child)
{
    DocumentNonceRegistry *registry = document_nonce_registry(carrier);
    for (DocumentManualSlot *entry = registry == NULL ? NULL : registry->manual_slots;
         entry != NULL; entry = entry->next) {
        for (size_t i = 0; i < entry->count; i++)
            if (entry->nodes[i] == child)
                return document_shadow_carrier_containing(entry->slot) == carrier
                    ? entry->slot : NULL;
    }
    return NULL;
}

static lxb_dom_node_t *document_manual_slot_next(const lxb_dom_node_t *carrier,
    const lxb_dom_node_t *slot, const lxb_dom_node_t *after)
{
    DocumentNonceRegistry *registry = document_nonce_registry(carrier);
    for (DocumentManualSlot *entry = registry == NULL ? NULL : registry->manual_slots;
         entry != NULL; entry = entry->next) {
        if (entry->slot != slot) continue;
        for (size_t i = 0; i < entry->count; i++) {
            lxb_dom_node_t *node = entry->nodes[i];
            if (after == NULL && node->parent == carrier->parent && node != carrier)
                return node;
            if (node == after) after = NULL;
        }
        break;
    }
    return NULL;
}

/* Membership, not a magic read: node->user may be a copy Lexbor made while
   cloning from another document. */
static DocumentNonceSlot *document_nonce_value_of(
    const DocumentNonceRegistry *registry, const void *candidate)
{
    if (registry == NULL || candidate == NULL) return NULL;
    for (DocumentNonceSlot *value = registry->values; value != NULL;
         value = value->next) {
        if (value == candidate) return value;
    }
    return NULL;
}

struct DocumentControlState {
    uint32_t magic;
    lxb_dom_node_t *node;
    /* The element's [[CryptographicNonce]] while the state owns node->user. */
    DocumentNonceSlot *nonce;
    lxb_dom_node_t *parser_form_owner;
    char *value;
    size_t length;
    size_t value_capacity;
    char *default_value;
    size_t default_length;
    bool default_value_known;
    /* Script holds a longer value than memory let this record copy. */
    bool value_refused;
    /* The user changed the value (document_control_mark_user_edit). */
    bool user_edited;
    int resized_width;
    int resized_height;
    uint8_t checked_state;
    uint8_t validity; /* DOCUMENT_CONTROL_INVALID, DOCUMENT_CONTROL_TOUCHED */
    struct DocumentControlState *next;
};

static bool document_parser_form_associated_tag(lxb_tag_id_t tag_id)
{
    return tag_id == LXB_TAG_BUTTON || tag_id == LXB_TAG_FIELDSET
        || tag_id == LXB_TAG_INPUT || tag_id == LXB_TAG_OBJECT
        || tag_id == LXB_TAG_OUTPUT || tag_id == LXB_TAG_SELECT
        || tag_id == LXB_TAG_TEXTAREA;
}

static bool document_node_has_tag(lxb_dom_node_t *node,
                                  lxb_tag_id_t tag_id)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML && node->local_name == tag_id;
}

/* node->user as a control state; NULL when it holds a nonce value. */
static DocumentControlState *document_control_state_of(
    const lxb_dom_node_t *node)
{
    if (node == NULL || node->user == NULL
        || document_nonce_value_of(document_nonce_registry(node), node->user)
               != NULL) return NULL;
    return node->user;
}

/* The node's own live state: Lexbor copies node->user into clones, so a
   pointer is the node's only when the record names it. */
static DocumentControlState *document_control_state_live(
    const lxb_dom_node_t *node)
{
    DocumentControlState *state = document_control_state_of(node);
    return state != NULL && state->magic == DOCUMENT_CONTROL_STATE_MAGIC
        && state->node == node ? state : NULL;
}

/* What node->user returns to when a control state is retired. */
static void *document_control_state_released_user(
    const DocumentControlState *state)
{
    return state == NULL ? NULL : state->nonce;
}

static DocumentControlState *document_control_state_ensure(
    PocDocument *document, lxb_dom_node_t *node)
{
    if (document == NULL || document->budget == NULL || node == NULL
        || node->owner_document != &document->html->dom_document) return NULL;
    DocumentControlState *state = document_control_state_of(node);
    if (state != NULL) {
        return state->magic == DOCUMENT_CONTROL_STATE_MAGIC
                    && state->node == node
            ? state : NULL;
    }
    DocumentNonceSlot *nonce = node->user;
    if (document->control_state_count >= DOCUMENT_CONTROL_STATE_LIMIT) {
        return NULL;
    }
    state = budget_calloc(document->budget, 1, sizeof(*state));
    if (state == NULL) return NULL;
    state->magic = DOCUMENT_CONTROL_STATE_MAGIC;
    state->node = node;
    state->nonce = nonce;
    state->next = document->control_states;
    document->control_states = state;
    document->control_state_count++;
    node->user = state;
    return state;
}

static bool document_control_parser_form_set(
    PocDocument *document, lxb_dom_node_t *node, lxb_dom_node_t *form)
{
    DocumentControlState *state =
        document_control_state_ensure(document, node);
    if (state == NULL) return false;
    if (state->parser_form_owner == NULL && form != NULL) {
        document->parser_form_owner_count++;
    }
    state->parser_form_owner = form;
    return true;
}

/* Parser-insertion journal. Ancestor walks share the traversal ceiling. */
#define DOCUMENT_PARSER_INSERTION_INITIAL_CAPACITY 64u

/* The document whose tree builder is processing a token with the journal
   armed. Lexbor's insertion callback receives only the node, and the
   callback table is installed on the document only for the duration of that
   token, so ordinary DOM API insertions never reach it. */
static PocDocument *document_insertion_recorder;

typedef enum {
    DOCUMENT_ANCESTRY_OUTSIDE,
    DOCUMENT_ANCESTRY_INSIDE,
    DOCUMENT_ANCESTRY_UNKNOWN
} DocumentAncestry;

static DocumentAncestry document_ancestry(const lxb_dom_node_t *ancestor,
                                          const lxb_dom_node_t *node)
{
    for (size_t depth = 0; node != NULL; depth++, node = node->parent) {
        if (depth >= DOCUMENT_TRAVERSAL_NODE_LIMIT)
            return DOCUMENT_ANCESTRY_UNKNOWN;
        if (node == ancestor) return DOCUMENT_ANCESTRY_INSIDE;
    }
    return DOCUMENT_ANCESTRY_OUTSIDE;
}

static size_t document_node_depth(const lxb_dom_node_t *node)
{
    size_t depth = 0;
    while (node != NULL && node->parent != NULL
           && depth < DOCUMENT_TRAVERSAL_NODE_LIMIT) {
        node = node->parent;
        depth++;
    }
    return depth;
}

lxb_dom_node_t *document_common_ancestor(lxb_dom_node_t *left,
                                         lxb_dom_node_t *right)
{
    size_t left_depth = document_node_depth(left);
    size_t right_depth = document_node_depth(right);
    while (left != NULL && left_depth > right_depth) {
        left = left->parent;
        left_depth--;
    }
    while (right != NULL && right_depth > left_depth) {
        right = right->parent;
        right_depth--;
    }
    for (size_t steps = 0; left != NULL && right != NULL
         && steps < DOCUMENT_TRAVERSAL_NODE_LIMIT; steps++) {
        if (left == right) return left;
        left = left->parent;
        right = right->parent;
    }
    return NULL;
}

/* Past the journal, an insertion folds into a root {parent, first} (see
   DocumentParserInsertionJournal). An insertion anywhere below a root's
   parent is covered: the tree builder appends only to open elements, so it
   lies in the run from first onward. Out of root slots, every root and the
   insertion collapse into one root at their common ancestor, whose run
   starts at the child leading to the earliest root. */
static void document_parser_journal_coalesce(PocDocument *document,
                                             lxb_dom_node_t *node)
{
    DocumentParserInsertionJournal *journal = &document->parser_insertions;
    if (journal->coalesced != SIZE_MAX) journal->coalesced++;
    for (size_t i = 0; i < journal->root_count; i++) {
        if (document_ancestry(journal->roots[i].parent, node->parent)
            == DOCUMENT_ANCESTRY_INSIDE) return;
    }
    if (journal->root_count < DOCUMENT_PARSER_INSERTION_ROOT_LIMIT) {
        journal->roots[journal->root_count++] = (DocumentParserInsertionRoot) {
            .parent = node->parent,
            .first = node
        };
        return;
    }
    lxb_dom_node_t *common = node->parent;
    for (size_t i = 0; common != NULL && i < journal->root_count; i++)
        common = document_common_ancestor(common, journal->roots[i].parent);
    /* Roots and insertions are all connected, so the document itself is the
       worst case; a failed bounded walk leaves this insertion unreported. */
    if (common == NULL) return;
    lxb_dom_node_t *first = journal->roots[0].first;
    for (size_t depth = 0; first != NULL && first->parent != common
         && depth < DOCUMENT_TRAVERSAL_NODE_LIMIT; depth++)
        first = first->parent;
    if (first == NULL || first->parent != common) return;
    journal->roots[0] = (DocumentParserInsertionRoot) {
        .parent = common,
        .first = first
    };
    journal->root_count = 1;
}

static void document_parser_journal_record(PocDocument *document,
                                           lxb_dom_node_t *node)
{
    DocumentParserInsertionJournal *journal = &document->parser_insertions;
    if (journal->root_count == 0 && journal->count == journal->capacity
        && journal->capacity < DOCUMENT_PARSER_INSERTION_LIMIT) {
        size_t capacity = journal->capacity == 0
            ? DOCUMENT_PARSER_INSERTION_INITIAL_CAPACITY
            : journal->capacity * 2u;
        if (capacity > DOCUMENT_PARSER_INSERTION_LIMIT)
            capacity = DOCUMENT_PARSER_INSERTION_LIMIT;
        DocumentParserInsertion *entries = budget_realloc(
            document->budget, journal->entries,
            capacity * sizeof(*entries));
        if (entries != NULL) {
            journal->entries = entries;
            journal->capacity = capacity;
        }
    }
    if (journal->root_count != 0 || journal->count == journal->capacity) {
        document_parser_journal_coalesce(document, node);
        return;
    }
    journal->entries[journal->count++] = (DocumentParserInsertion) {
        .parent = node->parent,
        .node = node,
        .previous = node->prev,
        .next = node->next
    };
    if (journal->recorded != SIZE_MAX) journal->recorded++;
}

/* Interns a value. A full table refuses only values no policy lists. */
static DocumentNonceSlot *document_nonce_intern(
    DocumentNonceRegistry *registry, const char *value, size_t length,
    bool listed)
{
    if (registry == NULL || length > DOCUMENT_NONCE_VALUE_LIMIT
        || (value == NULL && length != 0)) return NULL;
    for (DocumentNonceSlot *at = registry->values; at != NULL;
         at = at->next) {
        if (at->length == length
            && (length == 0 || memcmp(at->value, value, length) == 0)) {
            if (listed && !at->listed) {
                at->listed = true;
                registry->unlisted--;
            }
            return at;
        }
    }
    if (!listed && registry->unlisted >= DOCUMENT_NONCE_UNLISTED_LIMIT)
        return NULL;
    BudgetAllocationOwner previous = budget_allocation_owner_enter(
        registry->budget, registry->owner);
    DocumentNonceSlot *slot = budget_malloc(
        registry->budget, sizeof(*slot) + length + 1u);
    budget_allocation_owner_leave(registry->budget, previous);
    if (slot == NULL) return NULL;
    slot->magic = DOCUMENT_NONCE_VALUE_MAGIC;
    slot->listed = listed;
    slot->length = length;
    if (length != 0) memcpy(slot->value, value, length);
    slot->value[length] = '\0';
    slot->next = registry->values;
    registry->values = slot;
    if (!listed) registry->unlisted++;
    return slot;
}

/* The element's slot, from node->user or its control state. */
static DocumentNonceSlot *document_nonce_slot(lxb_dom_node_t *node)
{
    if (node == NULL || node->user == NULL) return NULL;
    DocumentNonceRegistry *registry = document_nonce_registry(node);
    DocumentNonceSlot *slot = document_nonce_value_of(registry, node->user);
    if (slot != NULL) return slot;
    DocumentControlState *state = node->user;
    return registry != NULL && state->magic == DOCUMENT_CONTROL_STATE_MAGIC
        && state->node == node
        ? document_nonce_value_of(registry, state->nonce) : NULL;
}

/* Points the element at `slot` (NULL clears it), beside any control state. */
static void document_nonce_attach(lxb_dom_node_t *node,
                                  DocumentNonceSlot *slot)
{
    DocumentControlState *state = document_control_state_of(node);
    if (state != NULL && state->magic == DOCUMENT_CONTROL_STATE_MAGIC
        && state->node == node) {
        state->nonce = slot;
        return;
    }
    /* Anything else in node->user is a value or a stale clone copy. */
    node->user = slot;
}

static DocumentNonceRegistry *document_nonce_registry_ensure(
    PocDocument *document)
{
    if (document == NULL || document->html == NULL
        || document->budget == NULL) return NULL;
    lxb_dom_document_t *dom = &document->html->dom_document;
    if (document->nonce_registry != NULL) {
        dom->user = document->nonce_registry;
        return document->nonce_registry;
    }
    BudgetAllocationOwner previous = document_allocation_owner_enter(document);
    DocumentNonceRegistry *registry = budget_calloc(
        document->budget, 1, sizeof(*registry));
    document_allocation_owner_leave(document, previous);
    if (registry == NULL) return NULL;
    registry->magic = DOCUMENT_NONCE_REGISTRY_MAGIC;
    registry->budget = document->budget;
    registry->owner = document->allocation_owner;
    registry->animations.budget = document->budget;
    registry->document = dom;
    document->nonce_registry = registry;
    dom->user = registry;
    return registry;
}

bool document_mark_manual_shadow_carrier(PocDocument *document,
                                         lxb_dom_node_t *node)
{
    DocumentNonceRegistry *registry = document_nonce_registry_ensure(document);
    if (registry == NULL) return false;
    registry->manual_shadow = true;
    return document_mark_shadow_carrier_mode(node, true);
}

static bool document_manual_node_dropped(const lxb_dom_node_t *node,
    lxb_dom_node_t *const *nodes, size_t count, const lxb_dom_node_t *root)
{
    for (size_t i = 0; i < count; i++)
        if (nodes[i] == node) return true;
    return root != NULL && document_node_within(node, root);
}

/* One pass over the bounded lists: drops `slot`'s own entry, the listed
   `nodes` from every other entry, and every slot and node inside `root`.
   An emptied entry is freed. */
static void document_manual_slots_compact(PocDocument *document,
    const lxb_dom_node_t *slot, lxb_dom_node_t *const *nodes, size_t count,
    const lxb_dom_node_t *root)
{
    DocumentManualSlot **link = &document->nonce_registry->manual_slots;
    while (*link != NULL) {
        DocumentManualSlot *entry = *link;
        size_t kept = 0;
        if (entry->slot != slot
            && !document_manual_node_dropped(entry->slot, NULL, 0, root)) {
            for (size_t i = 0; i < entry->count; i++)
                if (!document_manual_node_dropped(entry->nodes[i], nodes, count, root))
                    entry->nodes[kept++] = entry->nodes[i];
        }
        if (kept == 0) {
            *link = entry->next;
            budget_free(document->budget, entry);
        } else {
            entry->count = kept;
            link = &entry->next;
        }
    }
}

bool document_shadow_assign_manually(PocDocument *document, lxb_dom_node_t *slot,
                                     lxb_dom_node_t *const *nodes, size_t count)
{
    if (slot == NULL || slot->type != LXB_DOM_NODE_TYPE_ELEMENT ||
        slot->local_name != LXB_TAG_SLOT || slot->ns != LXB_NS_HTML ||
        count > DOCUMENT_MANUAL_SLOT_LIST_LIMIT || document == NULL ||
        document->html == NULL || slot->owner_document != &document->html->dom_document)
        return false;
    DocumentNonceRegistry *registry = count == 0 ? document_nonce_registry(slot)
        : document_nonce_registry_ensure(document);
    if (registry == NULL) return count == 0;
    size_t slots = 0, total = 0;
    for (DocumentManualSlot *entry = registry->manual_slots;
         entry != NULL; entry = entry->next) {
        if (entry->slot == slot) continue;
        slots++;
        total += entry->count;
    }
    DocumentManualSlot *fresh = NULL;
    if (count != 0) {
        if (slots >= DOCUMENT_MANUAL_SLOT_LIMIT
            || count > DOCUMENT_MANUAL_SLOT_NODE_LIMIT - total) return false;
        BudgetAllocationOwner previous = document_allocation_owner_enter(document);
        fresh = budget_malloc(document->budget, sizeof(*fresh) + count * sizeof(*nodes));
        document_allocation_owner_leave(document, previous);
        if (fresh == NULL) return false;
        fresh->slot = slot;
        /* A node is assigned once; a repeat would make the flat-tree
           successor walk cycle. */
        size_t unique = 0;
        for (size_t i = 0; i < count; i++)
            if (!document_manual_node_dropped(nodes[i], fresh->nodes, unique, NULL))
                fresh->nodes[unique++] = nodes[i];
        fresh->count = unique;
    }
    /* Allocation/validation finished. Remove previous ownership without
       publishing a partially rewritten list on refusal. */
    document_manual_slots_compact(document, slot, nodes, count, NULL);
    if (fresh != NULL) {
        fresh->next = registry->manual_slots;
        registry->manual_slots = fresh;
    }
    return true;
}

StyleAnimations *document_animations(const lxb_dom_node_t *node)
{
    DocumentNonceRegistry *registry = document_nonce_registry(node);
    return registry == NULL ? NULL : &registry->animations;
}

struct DocumentCssomSheets *document_cssom_registry(const lxb_dom_node_t *node)
{
    DocumentNonceRegistry *registry = document_nonce_registry(node);
    return registry == NULL ? NULL : registry->cssom;
}

bool document_cssom_registry_attach(PocDocument *document,
                                    struct DocumentCssomSheets *cssom)
{
    DocumentNonceRegistry *registry = document_nonce_registry_ensure(document);
    if (registry == NULL) return false;
    registry->cssom = cssom;
    return true;
}

static void document_nonce_registry_destroy(PocDocument *document)
{
    DocumentNonceRegistry *registry = document->nonce_registry;
    if (registry == NULL) return;
    if (document->html != NULL
        && document->html->dom_document.user == registry) {
        document->html->dom_document.user = NULL;
    }
    for (DocumentNonceSlot *slot = registry->values; slot != NULL;) {
        DocumentNonceSlot *next = slot->next;
        budget_free(document->budget, slot);
        slot = next;
    }
    while (registry->manual_slots != NULL) {
        DocumentManualSlot *entry = registry->manual_slots;
        registry->manual_slots = entry->next;
        budget_free(document->budget, entry);
    }
    style_animations_destroy(&registry->animations);
    registry->magic = 0;
    budget_free(document->budget, registry);
    document->nonce_registry = NULL;
}

void document_cssom_registry_detach(PocDocument *document,
                                    bool release_new_routing_registry)
{
    DocumentNonceRegistry *registry = document == NULL
        ? NULL : document->nonce_registry;
    if (registry == NULL) return;
    registry->cssom = NULL;
    /* Roll back only metadata created by this CSSOM admission, never an
       existing nonce-policy registry or its independently owned values. */
    if (release_new_routing_registry && !registry->hide
        && registry->values == NULL && registry->unlisted == 0)
        document_nonce_registry_destroy(document);
}

/* HTML "nonce attributes": an element that becomes connected to a document
   with a header-delivered policy moves a non-empty nonce attribute into its
   slot and empties the attribute, so neither markup nor selectors can read
   it. A value no policy lists is still hidden when the bounded table is
   full; it then reads back empty from the IDL attribute too, which costs
   nothing a policy could match, and a listed value always has a slot. The
   attribute is emptied in place: its bytes are already interned, and the
   insertion that brought us here has noted the style change. */
static void document_nonce_hide(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return;
    DocumentNonceRegistry *registry = document_nonce_registry(node);
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (registry == NULL || !registry->hide || element->first_attr == NULL)
        return;
    lxb_dom_attr_t *attribute = lxb_dom_element_attr_by_name(
        element, (const lxb_char_t *) "nonce", 5);
    if (attribute == NULL || attribute->value == NULL
        || attribute->value->length == 0) return;
    const lxb_dom_node_t *root = node;
    for (size_t depth = 0; root->parent != NULL; depth++) {
        if (depth >= DOCUMENT_TRAVERSAL_NODE_LIMIT) return;
        root = root->parent;
    }
    if (root != lxb_dom_interface_node(registry->document)) return;
    document_nonce_attach(node, document_nonce_intern(
        registry, (const char *) attribute->value->data,
        attribute->value->length, false));
    attribute->value->data[0] = 0x00;
    attribute->value->length = 0;
}

/* An author write to the nonce attribute sets the slot to the new value
   (HTML attribute change steps): drop the slot so the attribute speaks. */
static void document_nonce_attribute_changed(lxb_dom_element_t *element,
                                             lxb_dom_attr_id_t name)
{
    lxb_dom_node_t *node = lxb_dom_interface_node(element);
    if (node->user == NULL || document_nonce_slot(node) == NULL) return;
    const lxb_dom_attr_data_t *data = lxb_dom_attr_data_by_id(
        node->owner_document->attrs, name);
    if (data == NULL || data->entry.length != 5
        || strncasecmp((const char *) lexbor_hash_entry_str(&data->entry),
                       "nonce", 5) != 0) return;
    document_nonce_attach(node, NULL);
}

const char *document_element_nonce(lxb_dom_node_t *node, size_t *length)
{
    if (length != NULL) *length = 0;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return NULL;
    const DocumentNonceSlot *slot = document_nonce_slot(node);
    if (slot == NULL) return document_attribute(node, "nonce", length);
    if (length != NULL) *length = slot->length;
    return slot->value;
}

bool document_element_set_nonce(PocDocument *document,
                                 lxb_dom_node_t *node, const char *value,
                                 size_t length)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || (value == NULL && length != 0)) return false;
    DocumentNonceRegistry *registry = document_nonce_registry(node);
    if (registry == NULL && document != NULL && document->html != NULL
        && node->owner_document == &document->html->dom_document) {
        registry = document_nonce_registry_ensure(document);
    }
    DocumentNonceSlot *slot = document_nonce_intern(
        registry, value == NULL ? "" : value, length, false);
    if (slot == NULL) return false;
    document_nonce_attach(node, slot);
    return true;
}

bool document_nonce_clone_subtree(lxb_dom_node_t *source,
                                  lxb_dom_node_t *clone, bool deep)
{
    if (source == NULL || clone == NULL
        || document_nonce_registry(source) == NULL
        || document_nonce_registry(source)->values == NULL) return true;
    lxb_dom_node_t *from = source, *to = clone;
    for (size_t visited = 0;; visited++) {
        if (visited >= DOCUMENT_TRAVERSAL_NODE_LIMIT || to == NULL)
            return false;
        DocumentNonceSlot *slot = document_nonce_slot(from);
        if (slot != NULL) {
            /* Values are per document: re-intern into the clone's. */
            DocumentNonceRegistry *registry = document_nonce_registry(to);
            DocumentNonceSlot *copy = registry == NULL ? NULL
                : document_nonce_intern(registry, slot->value, slot->length,
                                        slot->listed);
            if (copy != NULL) document_nonce_attach(to, copy);
        }
        if (!deep) return true;
        if (from->first_child != NULL) {
            from = from->first_child;
            to = to->first_child;
            continue;
        }
        while (from != source && from->next == NULL) {
            from = from->parent;
            to = to->parent;
        }
        if (from == source) return true;
        from = from->next;
        to = to == NULL ? NULL : to->next;
    }
}

static void document_nonce_list_value(void *opaque, const char *value,
                                      size_t length)
{
    (void) document_nonce_intern(opaque, value, length, true);
}

bool document_nonce_hiding_enable(PocDocument *document)
{
    DocumentNonceRegistry *registry = document_nonce_registry_ensure(document);
    if (registry == NULL) return false;
    registry->hide = true;
    tilefinch_csp_visit_nonce_sources(
        &document->content_security_policy, document_nonce_list_value,
        registry);
    /* A frame document is parsed before its policy is known: hide what is
       already connected. A streaming document has no elements yet. */
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root->first_child;
    for (size_t visited = 0; node != NULL; visited++) {
        if (visited >= DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        document_nonce_hide(node);
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        node = node == NULL || node == root ? NULL : node->next;
    }
    document_style_changed();
    return true;
}

/* <meta> insertions into any tracked document's trees (connected or not),
   counted by the insertion callbacks below: a cheap test before
   document_apply_meta_csp scans a head. */
static uint64_t document_meta_insertions;

static bool document_meta_csp_content(lxb_dom_node_t *node,
                                      const char **content, size_t *length)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT || node->ns != LXB_NS_HTML
        || node->local_name != LXB_TAG_META) return false;
    size_t equiv_length = 0;
    const char *equiv = document_attribute(node, "http-equiv", &equiv_length);
    /* An enumerated keyword: Content-Security-Policy-Report-Only and any
       other spelling are not this state. */
    if (equiv == NULL || equiv_length != 23u
        || strncasecmp(equiv, "content-security-policy", 23u) != 0)
        return false;
    *content = document_attribute(node, "content", length);
    return *content != NULL && *length != 0;
}

/* Match the loader's two URL paths. data: bodies may exceed the network
   URL buffer, so retain a fixed-size cryptographic identity, not a copy.
   The input is DOM-owned and cannot exceed its owning page Budget. */
static bool document_meta_csp_script_target(
    const PocDocument *document, lxb_dom_node_t *node, const char *base_url,
    uint8_t digest[TILEFINCH_SHA256_DIGEST_BYTES])
{
    size_t length = 0;
    const char *source = document_attribute(node, "src", &length);
    if (source == NULL || length == 0 || length > document->budget->limit
        || memchr(source, '\0', length) != NULL) return false;
    if (length >= 5u && strncasecmp(source, "data:", 5u) == 0)
        return tilefinch_sha256_digest((const uint8_t *) source, length, digest);
    if (length >= TILEFINCH_URL_SERIALIZED_LIMIT) return false;
    char reference[TILEFINCH_URL_SERIALIZED_LIMIT];
    char resolved[TILEFINCH_URL_SERIALIZED_LIMIT];
    memcpy(reference, source, length);
    reference[length] = '\0';
    return tilefinch_url_resolve(base_url, reference, resolved, sizeof(resolved))
        && tilefinch_sha256_digest((const uint8_t *) resolved, strlen(resolved),
                                   digest);
}

void document_meta_csp_prepare_script(PocDocument *document,
                                      lxb_dom_node_t *node,
                                      const char *document_url)
{
    if (document == NULL || document->html == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->ns != LXB_NS_HTML || node->local_name != LXB_TAG_SCRIPT
        || document_ancestry(lxb_dom_interface_node(document->html), node)
               != DOCUMENT_ANCESTRY_INSIDE
        || lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                                         (const lxb_char_t *) "nomodule", 8)
        || (!lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                                          (const lxb_char_t *) "defer", 5)
            && !lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                                             (const lxb_char_t *) "async", 5)))
        return;
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    bool module = false;
    if (!script_type_attribute_classify(type, length, &module) || module)
        return;
    size_t capacity = sizeof(document->meta_csp_prepared)
        / sizeof(document->meta_csp_prepared[0]);
    size_t free_slot = capacity;
    for (size_t i = 0; i < capacity; i++) {
        if (document->meta_csp_prepared[i].node == node) return;
        if (document->meta_csp_prepared[i].node == NULL) free_slot = i;
    }
    if (free_slot == capacity) return;
    char base[TILEFINCH_URL_SERIALIZED_LIMIT];
    uint8_t digest[TILEFINCH_SHA256_DIGEST_BYTES];
    if (!document_base_url(document, document_url, base, sizeof(base))
        || !document_meta_csp_script_target(document, node, base, digest))
        return;
    document->meta_csp_prepared[free_slot].node = node;
    memcpy(document->meta_csp_prepared[free_slot].target_digest, digest,
           sizeof(digest));
    document->meta_csp_prepared[free_slot].policies_before =
        (uint8_t) document->content_security_policy.policy_count;
}

uint8_t document_meta_csp_take_prepared_grant(PocDocument *document,
                                             const lxb_dom_node_t *node,
                                             const char *base_url)
{
    if (document == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->local_name != LXB_TAG_SCRIPT) return 0;
    size_t count = document->content_security_policy.policy_count;
    for (size_t i = 0; i < sizeof(document->meta_csp_prepared)
                              / sizeof(document->meta_csp_prepared[0]); i++) {
        if (document->meta_csp_prepared[i].node != node) continue;
        uint8_t grant = 0;
        uint8_t digest[TILEFINCH_SHA256_DIGEST_BYTES];
        if (document_meta_csp_script_target(document, (lxb_dom_node_t *) node,
                                             base_url, digest)
            && memcmp(digest, document->meta_csp_prepared[i].target_digest,
                       sizeof(digest)) == 0)
            for (size_t policy = document->meta_csp_prepared[i].policies_before;
                 policy < count && policy < TILEFINCH_CSP_POLICY_LIMIT; policy++)
                grant |= (uint8_t) (1u << policy);
        memset(&document->meta_csp_prepared[i], 0,
               sizeof(document->meta_csp_prepared[i]));
        return grant;
    }
    return 0;
}

bool document_apply_meta_csp(PocDocument *document, bool force)
{
    if (document == NULL || document->html == NULL
        || (!force && document->meta_insertions_seen
                          == document_meta_insertions)) return false;
    document->meta_insertions_seen = document_meta_insertions;
    /* The live head: the parser's cached pointer can name a replaced or
       destroyed one (document_head_node). */
    lxb_dom_node_t *head = document_head_node(document);
    if (head == NULL) return false;
    bool changed = false;
    lxb_dom_node_t *node = head->first_child;
    for (size_t visited = 0; node != NULL; visited++) {
        /* A head past the traversal ceiling keeps the policies found so far;
           the next insertion scans again. */
        if (visited >= DOCUMENT_TRAVERSAL_NODE_LIMIT) break;
        const char *content = NULL;
        size_t length = 0;
        if (document_meta_csp_content(node, &content, &length)
            && tilefinch_csp_add_meta_policy(
                   &document->content_security_policy, content, length))
            changed = true;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != head && node->next == NULL) node = node->parent;
        node = node == head ? NULL : node->next;
    }
    if (!changed) return false;
    /* A header policy hides nonces and keeps the values policies list; the
       values a meta policy lists join them. */
    DocumentNonceRegistry *registry = document->nonce_registry;
    if (registry != NULL && registry->hide)
        tilefinch_csp_visit_nonce_sources(
            &document->content_security_policy, document_nonce_list_value,
            registry);
    if (document->content_security_policy_changed != NULL)
        document->content_security_policy_changed(
            document->content_security_policy_changed_opaque);
    return true;
}

/* Host-side style generation (document.h). One browser thread owns every
   page DOM, so process-wide state is enough; a change in any page document
   conservatively reaches every cache. */
#define DOCUMENT_REMOVAL_LISTENER_LIMIT 8u

static uint64_t document_style_generation_value = 1;
/* A change seen since the generation was last read. Folding it in lazily
   leaves a burst of host writes (one parser window, one innerHTML) with a
   flag test each after the first; the connectivity walk runs only while
   nothing is pending. */
static bool document_style_change_pending;
/* A page document whose Lexbor callbacks could not be routed here: its host
   writes are invisible, so every read reports a change. */
static bool document_style_untracked;
static unsigned document_style_quiet_depth;
static struct {
    DocumentNodeRemovalListener listener;
    void *opaque;
} document_removal_listeners[DOCUMENT_REMOVAL_LISTENER_LIMIT];
static const lxb_dom_document_mutation_cb_t *document_style_tree_base;
static const lxb_dom_document_attr_mutation_cb_t *document_style_attr_base;
static lxb_dom_document_mutation_cb_t document_style_tree_callbacks;
static lxb_dom_document_attr_mutation_cb_t document_style_attr_callbacks;
/* <iframe> and <frame> insertions into any tracked document's trees. */
static uint64_t document_frame_insertions;
static uint64_t document_noscript_insertions;

uint64_t document_style_generation(void)
{
    if (document_style_change_pending || document_style_untracked) {
        document_style_change_pending = false;
        document_style_generation_value++;
    }
    return document_style_generation_value;
}

void document_style_changed(void)
{
    document_style_change_pending = true;
}

void document_style_quiet_begin(void)
{
    if (document_style_quiet_depth != UINT_MAX)
        document_style_quiet_depth++;
}

void document_style_quiet_end(void)
{
    if (document_style_quiet_depth != 0) document_style_quiet_depth--;
}

bool document_node_removal_listen(DocumentNodeRemovalListener listener,
                                  void *opaque)
{
    if (listener == NULL) return false;
    for (size_t i = 0; i < DOCUMENT_REMOVAL_LISTENER_LIMIT; i++) {
        if (document_removal_listeners[i].listener == listener
            && document_removal_listeners[i].opaque == opaque) return true;
    }
    for (size_t i = 0; i < DOCUMENT_REMOVAL_LISTENER_LIMIT; i++) {
        if (document_removal_listeners[i].listener != NULL) continue;
        document_removal_listeners[i].listener = listener;
        document_removal_listeners[i].opaque = opaque;
        return true;
    }
    return false;
}

void document_node_removal_unlisten(DocumentNodeRemovalListener listener,
                                    void *opaque)
{
    for (size_t i = 0; i < DOCUMENT_REMOVAL_LISTENER_LIMIT; i++) {
        if (document_removal_listeners[i].listener != listener
            || document_removal_listeners[i].opaque != opaque) continue;
        document_removal_listeners[i].listener = NULL;
        document_removal_listeners[i].opaque = NULL;
    }
}

/* Only a change to a tree rooted at a document can restyle anything:
   detached construction trees (SVG raster clones, fragments being built)
   and nodes being destroyed off-tree do not count. */
static void document_style_note_write(const lxb_dom_node_t *node)
{
    if (document_style_quiet_depth != 0 || document_style_change_pending
        || node == NULL) return;
    for (size_t depth = 0; depth < DOCUMENT_TRAVERSAL_NODE_LIMIT; depth++) {
        if (node->type == LXB_DOM_NODE_TYPE_DOCUMENT) {
            document_style_change_pending = true;
            return;
        }
        if (node->parent == NULL) return;
        node = node->parent;
    }
    document_style_change_pending = true;
}

static lxb_status_t document_style_node_inserted(lxb_dom_node_t *node)
{
    if (document_node_is_tag(node, LXB_TAG_NOSCRIPT))
        document_noscript_insertions++;
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML
        && (node->local_name == LXB_TAG_IFRAME
            || node->local_name == LXB_TAG_FRAME))
        document_frame_insertions++;
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML && node->local_name == LXB_TAG_META)
        document_meta_insertions++;
    document_style_note_write(node);
    document_nonce_hide(node);
    return document_style_tree_base->inserted == NULL ? LXB_STATUS_OK
        : document_style_tree_base->inserted(node);
}

static lxb_status_t document_style_node_removed(lxb_dom_node_t *node,
                                                lxb_dom_node_t *old_parent)
{
    document_cssom_sheet_reset(old_parent);
    for (size_t i = 0; i < DOCUMENT_REMOVAL_LISTENER_LIMIT; i++) {
        if (document_removal_listeners[i].listener != NULL)
            document_removal_listeners[i].listener(
                document_removal_listeners[i].opaque, node);
    }
    StyleAnimations *animations = document_animations(node);
    if (animations != NULL) style_animations_node_removed(animations, node);
    document_style_note_write(old_parent);
    return document_style_tree_base->removed == NULL ? LXB_STATUS_OK
        : document_style_tree_base->removed(node, old_parent);
}

static void document_control_checked_attribute_changed(lxb_dom_node_t *node);

/* Shared by the four hooks below; kept out of line so each hook stays a
   call and a tail call. */
__attribute__((noinline))
static void document_style_attribute_note(lxb_dom_element_t *element,
                                          lxb_dom_attr_id_t name,
                                          lxb_ns_id_t ns)
{
    document_style_note_write(lxb_dom_interface_node(element));
    document_nonce_attribute_changed(element, name);
    if (name == LXB_DOM_ATTR_CHECKED && ns == LXB_NS__UNDEF)
        document_control_checked_attribute_changed(
            lxb_dom_interface_node(element));
}

#define DOCUMENT_STYLE_ATTRIBUTE_HOOK(slot)                                  \
    static lxb_status_t document_style_attribute_##slot(                    \
        lxb_dom_element_t *element, lxb_dom_attr_id_t name,                 \
        const lxb_char_t *old_value, size_t old_length,                     \
        const lxb_char_t *value, size_t length, lxb_ns_id_t ns)             \
    {                                                                       \
        document_style_attribute_note(element, name, ns);                   \
        return document_style_attr_base->slot == NULL ? LXB_STATUS_OK       \
            : document_style_attr_base->slot(element, name, old_value,      \
                                             old_length, value, length, ns); \
    }
DOCUMENT_STYLE_ATTRIBUTE_HOOK(change)
DOCUMENT_STYLE_ATTRIBUTE_HOOK(append)
DOCUMENT_STYLE_ATTRIBUTE_HOOK(remove)
DOCUMENT_STYLE_ATTRIBUTE_HOOK(replace)
#undef DOCUMENT_STYLE_ATTRIBUTE_HOOK

bool document_frames_impossible(const PocDocument *document)
{
    return document != NULL && document->html != NULL
        && document->html->dom_document.mutation
               == &document_style_tree_callbacks
        && document->frame_insertions_at_parse == document_frame_insertions;
}

/* Route a new page document's tree and attribute callbacks through the
   style generation, keeping Lexbor's own steps behind them. Fragment and
   template documents copy their owner's tables and so inherit the routing. */
static void document_style_track(lxb_html_document_t *html)
{
    lxb_dom_document_t *dom = &html->dom_document;
    document_style_changed();
    if (document_style_tree_base == NULL && dom->mutation != NULL
        && document_style_attr_base == NULL && dom->attr_mutation != NULL) {
        document_style_tree_base = dom->mutation;
        document_style_attr_base = dom->attr_mutation;
        document_style_tree_callbacks = *dom->mutation;
        document_style_tree_callbacks.inserted = document_style_node_inserted;
        document_style_tree_callbacks.removed = document_style_node_removed;
        document_style_attr_callbacks = (lxb_dom_document_attr_mutation_cb_t) {
            .change = document_style_attribute_change,
            .append = document_style_attribute_append,
            .remove = document_style_attribute_remove,
            .replace = document_style_attribute_replace
        };
    }
    if (dom->mutation == document_style_tree_base
        && dom->attr_mutation == document_style_attr_base
        && document_style_tree_base != NULL) {
        dom->mutation = &document_style_tree_callbacks;
        dom->attr_mutation = &document_style_attr_callbacks;
    } else {
        document_style_untracked = true;
    }
}

static lxb_status_t document_parser_node_inserted(lxb_dom_node_t *node)
{
    if (document_node_is_tag(node, LXB_TAG_NOSCRIPT))
        document_noscript_insertions++;
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML
        && (node->local_name == LXB_TAG_IFRAME
            || node->local_name == LXB_TAG_FRAME))
        document_frame_insertions++;
    PocDocument *document = document_insertion_recorder;
    if (document != NULL && document->html != NULL && node != NULL
        && node->parent != NULL
        && document_ancestry(lxb_dom_interface_node(document->html),
                             node->parent) == DOCUMENT_ANCESTRY_INSIDE) {
        document_parser_journal_record(document, node);
    }
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML && node->local_name == LXB_TAG_META)
        document_meta_insertions++;
    document_nonce_hide(node);
    /* Only the inserted root is a parser insertion. Lexbor then walks its
       descendants, which exist only when the adoption agency reinserts an
       existing subtree; they moved with the root. Stop that walk. */
    return LXB_STATUS_STOP;
}

static const lxb_dom_document_mutation_cb_t document_parser_insertion_cbs = {
    .inserted = document_parser_node_inserted
};

void document_parser_insertions_arm(PocDocument *document, bool armed)
{
    if (document == NULL) return;
    DocumentParserInsertionJournal *journal = &document->parser_insertions;
    if (!armed && journal->entries != NULL && document->budget != NULL)
        budget_free(document->budget, journal->entries);
    if (!armed) {
        journal->entries = NULL;
        journal->capacity = 0;
        journal->count = 0;
        journal->root_count = 0;
    }
    journal->armed = armed;
}

bool document_parser_insertions_pending(const PocDocument *document)
{
    return document != NULL
        && (document->parser_insertions.count != 0
            || document->parser_insertions.root_count != 0);
}

void document_parser_insertions_clear(PocDocument *document)
{
    if (document == NULL) return;
    document->parser_insertions.count = 0;
    document->parser_insertions.root_count = 0;
}

static DocumentParser *document_active_parser(PocDocument *document);

void document_parser_insertions_discard_subtree(PocDocument *document,
                                                lxb_dom_node_t *root)
{
    if (root == NULL) return;
    for (size_t i = 0; document != NULL
             && i < sizeof(document->meta_csp_prepared)
                        / sizeof(document->meta_csp_prepared[0]); i++) {
        const lxb_dom_node_t *prepared = document->meta_csp_prepared[i].node;
        if (prepared == NULL
            || document_ancestry(root, prepared) == DOCUMENT_ANCESTRY_OUTSIDE)
            continue;
        memset(&document->meta_csp_prepared[i], 0,
               sizeof(document->meta_csp_prepared[i]));
    }
    /* A pending parsing-blocking script or a running script destroyed by
       its own document's script is forgotten, never dereferenced. */
    DocumentParser *parser = document_active_parser(document);
    if (parser != NULL && parser->blocking_script != NULL
        && document_ancestry(root, parser->blocking_script)
               != DOCUMENT_ANCESTRY_OUTSIDE)
        parser->blocking_script = NULL;
    for (size_t i = 0; parser != NULL && i < parser->executing_count; i++) {
        if (parser->executing[i] != NULL
            && document_ancestry(root, parser->executing[i])
                   != DOCUMENT_ANCESTRY_OUTSIDE)
            parser->executing[i] = NULL;
    }
    size_t write = 0;
    for (size_t i = 0; document != NULL
             && i < document->declared_shadow_root_count; i++) {
        DocumentDeclaredShadowRoot entry = document->declared_shadow_roots[i];
        if (document_ancestry(root, entry.carrier)
            == DOCUMENT_ANCESTRY_OUTSIDE)
            document->declared_shadow_roots[write++] = entry;
    }
    if (document != NULL) document->declared_shadow_root_count = write;
    if (!document_parser_insertions_pending(document)) return;
    DocumentParserInsertionJournal *journal = &document->parser_insertions;
    write = 0;
    for (size_t i = 0; i < journal->count; i++) {
        DocumentParserInsertion entry = journal->entries[i];
        /* An undecidable ancestry is treated as inside: dropping a record
           is recoverable, keeping a pointer the caller will free is not. */
        if (document_ancestry(root, entry.node) != DOCUMENT_ANCESTRY_OUTSIDE
            || document_ancestry(root, entry.parent)
                   != DOCUMENT_ANCESTRY_OUTSIDE) continue;
        if (entry.previous != NULL
            && document_ancestry(root, entry.previous)
                   != DOCUMENT_ANCESTRY_OUTSIDE) entry.previous = NULL;
        if (entry.next != NULL
            && document_ancestry(root, entry.next)
                   != DOCUMENT_ANCESTRY_OUTSIDE) entry.next = NULL;
        journal->entries[write++] = entry;
    }
    journal->count = write;
    write = 0;
    for (size_t i = 0; i < journal->root_count; i++) {
        DocumentParserInsertionRoot item = journal->roots[i];
        if (document_ancestry(root, item.parent)
            != DOCUMENT_ANCESTRY_OUTSIDE) continue;
        /* The run survives its first child's removal: restart it at the
           parent's first child, which still covers every later append. */
        if (document_ancestry(root, item.first) != DOCUMENT_ANCESTRY_OUTSIDE)
            item.first = item.parent->first_child;
        if (item.first == NULL) continue;
        journal->roots[write++] = item;
    }
    journal->root_count = write;
}

static bool document_parser_note_truncated_script(DocumentParser *parser,
                                                  lxb_dom_node_t *script);
static bool document_parser_inline_script_admitted(
    DocumentParser *parser, lxb_dom_node_t *script, size_t bytes);

/* Installed as the tokenizer state after a </script> token: Lexbor calls it
   with the first byte after that end tag, so it records the position, puts
   the real state back and ends the chunk there. When the end tag was the
   chunk's last byte Lexbor never calls it; document_parser_run restores the
   state itself. */
static const lxb_char_t *document_parser_stop_state(
    lxb_html_tokenizer_t *tokenizer, const lxb_char_t *data,
    const lxb_char_t *end)
{
    DocumentParser *parser = tokenizer->callback_token_ctx;
    parser->stop_at = data;
    tokenizer->state = parser->resume_state;
    return end;
}

/* A <script> or <style> body is held whole in Lexbor's temporary token
   buffer until its end tag, and Lexbor's text insertion then copies it into
   the document's text arena: the body exists twice, and the stale buffer
   capacity stays until the next input window trims it, after a
   parser-blocking script has already compiled. A body of at least
   DOCUMENT_TOKENIZER_RETAINED_BYTES is handed over instead. The buffer
   becomes the text node's storage in the text arena
   (patches/lexbor-v3.0.0-mraw-adopt.patch), with its bytes moved up by the
   arena's size header and NUL-terminated, and the tokenizer takes a fresh
   buffer. The node, its bytes and the insertion events are those Lexbor's
   own insertion makes. Called from the token callback: after a text token
   Lexbor's states reset pos to start and keep no pointer into the buffer
   (the end tag's name was read before the text was emitted). On success the
   token is left empty for Lexbor's insertion, which then appends nothing; on
   any refusal nothing has changed and Lexbor copies as before. When the
   arena accepted the block but the insertion failed, *orphan is the adopted
   text, which the token now points at for Lexbor's ordinary insertion and
   which the caller frees once that is done. */
static bool document_parser_adopt_raw_text(
    DocumentParser *parser, lxb_html_tokenizer_t *tokenizer,
    lxb_html_token_t *token, lxb_char_t **orphan)
{
    *orphan = NULL;
    lxb_html_tree_t *tree = parser->original_token_context;
    if (tree == NULL || tree->document == NULL
        || token->tag_id != LXB_TAG__TEXT
        || tree->mode != lxb_html_tree_insertion_mode_text
        || tokenizer->base != NULL || tokenizer->start == NULL
        || token->text_start != tokenizer->start
        || token->text_end != tokenizer->pos
        || tokenizer->pos < tokenizer->start
        || tokenizer->end < tokenizer->pos) return false;
    size_t length = (size_t) (token->text_end - token->text_start);
    if (length < DOCUMENT_TOKENIZER_RETAINED_BYTES) return false;
    lxb_dom_node_t *current = lxb_html_tree_current_node(tree);
    if (current == NULL || current->ns != LXB_NS_HTML
        || lxb_html_tree_adjusted_current_node(tree) != current
        || (current->local_name != LXB_TAG_SCRIPT
            && current->local_name != LXB_TAG_STYLE)) return false;
    lexbor_mraw_t *arena = tree->document->dom_document.text;
    const size_t header = lexbor_mraw_meta_size();
    if (arena == NULL || length > SIZE_MAX / 2u) return false;
    const size_t stored = lexbor_mem_align(length + 1u);
    const size_t needed = header + stored;
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->refuse_raw_text_adoption) return false;
#endif
    lxb_char_t *fresh = lexbor_malloc(DOCUMENT_TOKENIZER_TRIM_SLACK);
    if (fresh == NULL) return false;
    lxb_char_t *block = tokenizer->start;
    size_t capacity = (size_t) (tokenizer->end - tokenizer->start);
    if (capacity < needed) {
        lxb_char_t *grown = lexbor_realloc(block, needed);
        if (grown == NULL) {
            lexbor_free(fresh);
            return false;
        }
        block = grown;
        capacity = needed;
        tokenizer->start = block;
        tokenizer->pos = block + length;
        tokenizer->end = block + capacity;
        token->text_start = block;
        token->text_end = block + length;
    }
    memmove(block + header, block, length);
    block[header + length] = 0x00;
    if (capacity - needed >= DOCUMENT_TOKENIZER_TRIM_SLACK) {
        /* Return the growth slack. A refused shrink keeps the block. */
        lxb_char_t *shrunk = lexbor_realloc(block, needed);
        if (shrunk != NULL) {
            block = shrunk;
            capacity = needed;
        }
    }
    lxb_char_t *data = lexbor_mraw_adopt(arena, block, capacity, length + 1u);
    if (data == NULL) {
        memmove(block, block + header, length);
        tokenizer->start = block;
        tokenizer->pos = block + length;
        tokenizer->end = block + capacity;
        token->text_start = block;
        token->text_end = block + length;
        lexbor_free(fresh);
        return false;
    }
    tokenizer->start = fresh;
    tokenizer->pos = fresh;
    tokenizer->end = fresh + DOCUMENT_TOKENIZER_TRIM_SLACK;
    lexbor_str_t text = { .data = data, .length = length };
    if (lxb_html_tree_insert_character_for_data(tree, &text, NULL)
        != LXB_STATUS_OK) {
        token->text_start = data;
        token->text_end = data + length;
        *orphan = data;
        return false;
    }
    token->text_start = fresh;
    token->text_end = fresh;
#ifdef TILEFINCH_TEST_FAULTS
    tilefinch_test_faults()->raw_text_adoptions++;
#endif
    return true;
}

/* Whether an element with this name may host a shadow tree. */
static bool document_shadow_host_name(lxb_dom_node_t *node)
{
    if (node->ns != LXB_NS_HTML) return false;
    switch (node->local_name) {
    case LXB_TAG_ARTICLE: case LXB_TAG_ASIDE: case LXB_TAG_BLOCKQUOTE:
    case LXB_TAG_BODY: case LXB_TAG_DIV: case LXB_TAG_FOOTER:
    case LXB_TAG_H1: case LXB_TAG_H2: case LXB_TAG_H3: case LXB_TAG_H4:
    case LXB_TAG_H5: case LXB_TAG_H6: case LXB_TAG_HEADER:
    case LXB_TAG_MAIN: case LXB_TAG_NAV: case LXB_TAG_P:
    case LXB_TAG_SECTION: case LXB_TAG_SPAN:
        return true;
    default: {
        size_t length = 0;
        const char *name = document_element_name(node, &length);
        return node->local_name >= LXB_TAG__LAST_ENTRY && name != NULL
            && memchr(name, '-', length) != NULL;
    }
    }
}

/* A closed <template shadowrootmode>: its contents become the shadow tree
   of its parent, laid out as script's attachShadow() does (a marked <div>),
   and it leaves the document. It stays a plain template when the parent
   cannot host one, already does, or memory is short. */
static void document_parser_declare_shadow_root(PocDocument *document,
                                                lxb_dom_node_t *template_node)
{
    size_t length = 0;
    const char *mode = document_attribute(template_node, "shadowrootmode",
                                          &length);
    bool closed = mode != NULL && length == 6
        && strncasecmp(mode, "closed", 6) == 0;
    lxb_dom_node_t *host = template_node->parent;
    if (mode == NULL
        || (!closed && !(length == 4 && strncasecmp(mode, "open", 4) == 0))
        || host == NULL || host->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !document_shadow_host_name(host)
        || document_shadow_carrier_of_host(host) != NULL) return;
    if (document->declared_shadow_root_count
        == document->declared_shadow_root_capacity) {
        size_t capacity = document->declared_shadow_root_capacity == 0
            ? 8u : document->declared_shadow_root_capacity * 2u;
        DocumentDeclaredShadowRoot *grown = budget_realloc(
            document->budget, document->declared_shadow_roots,
            capacity * sizeof(*grown));
        if (grown == NULL) return;
        document->declared_shadow_roots = grown;
        document->declared_shadow_root_capacity = capacity;
    }
    lxb_dom_element_t *carrier = lxb_dom_document_create_element(
        host->owner_document, (const lxb_char_t *) "div", 3, NULL);
    if (carrier == NULL) return;
    lxb_dom_node_t *root = lxb_dom_interface_node(carrier);
    if (lxb_dom_element_set_attribute(
            carrier, (const lxb_char_t *) "style", 5,
            (const lxb_char_t *) "display:contents", 16) == NULL
        || !document_mark_shadow_carrier(root)) return;
    unsigned flags = closed ? DOCUMENT_DECLARED_SHADOW_CLOSED : 0;
    if (document_attribute(template_node, "shadowrootdelegatesfocus",
                           &length) != NULL)
        flags |= DOCUMENT_DECLARED_SHADOW_DELEGATES_FOCUS;
    if (document_attribute(template_node, "shadowrootclonable", &length)
        != NULL) flags |= DOCUMENT_DECLARED_SHADOW_CLONABLE;
    lxb_dom_node_t *content = lxb_dom_interface_node(
        lxb_html_interface_template(template_node)->content);
    while (content != NULL && content->first_child != NULL) {
        lxb_dom_node_t *child = content->first_child;
        lxb_dom_node_remove(child);
        lxb_dom_node_insert_child(root, child);
    }
    document_parser_insertions_discard_subtree(document, template_node);
    lxb_dom_node_remove(template_node);
    lxb_dom_node_insert_child(host, root);
    document->declared_shadow_roots[document->declared_shadow_root_count++] =
        (DocumentDeclaredShadowRoot) { root, flags };
    document_style_changed();
}

/* The <template> an end tag about to be processed closes, or NULL. */
static lxb_dom_node_t *document_parser_open_template(lxb_html_tree_t *tree)
{
    size_t count = tree->open_elements == NULL ? 0
        : lexbor_array_length(tree->open_elements);
    while (count != 0) {
        lxb_dom_node_t *node = lexbor_array_get(tree->open_elements, --count);
        if (node != NULL && node->local_name == LXB_TAG_TEMPLATE
            && node->ns == LXB_NS_HTML) return node;
    }
    return NULL;
}

static lxb_html_token_t *document_parser_token(
    lxb_html_tokenizer_t *tokenizer, lxb_html_token_t *token, void *opaque)
{
    DocumentParser *parser = opaque;
    lxb_html_tree_t *tree = parser->original_token_context;
    if (tree != NULL && token->tag_id == LXB_TAG__TEXT) {
        lxb_dom_node_t *current = lxb_html_tree_current_node(tree);
        if (current != NULL && current->local_name == LXB_TAG_SCRIPT) {
            size_t type_length = 0;
            const char *type = document_attribute(
                current, "type", &type_length);
            bool json_ld = type != NULL && type_length == 19u
                && strncasecmp(
                       type, "application/ld+json", type_length) == 0;
            size_t length = (size_t) (token->text_end - token->text_start);
            if (parser->discard_inert_script_text) {
                bool preserve = json_ld
                    && length <= parser->maximum_json_script_bytes
                    && parser->retained_json_script_bytes
                           <= parser->maximum_json_script_bytes - length;
                if (preserve) {
                    parser->retained_json_script_bytes += length;
                } else {
                    token->text_start = token->text_end;
                }
            } else if (parser->scripting_enabled && !json_ld
                       && parser->maximum_inline_script_bytes != 0u) {
                if (parser->current_script_node != current) {
                    parser->current_script_node = current;
                    parser->retained_current_script_bytes = 0u;
                }
                bool truncated = false;
                for (size_t at = 0; at < parser->truncated_script_count;
                     at++) {
                    if (parser->truncated_script_nodes[at] == current) {
                        truncated = true;
                        break;
                    }
                }
                bool pressure = budget_pressure_required(
                    parser->budget, length, 1024u * 1024u);
                if (!truncated
                    && (pressure
                        || length > parser->maximum_inline_script_bytes
                        || parser->retained_current_script_bytes
                               > parser->maximum_inline_script_bytes
                                     - length)) {
                    if (parser->truncated_script_count
                        < sizeof(parser->truncated_script_nodes)
                              / sizeof(parser->truncated_script_nodes[0])) {
                        parser->truncated_script_nodes[
                            parser->truncated_script_count++] = current;
                    } else {
                        parser->truncated_script_overflow = true;
                    }
                    truncated = true;
                }
                if (!truncated && length != 0
                    && !document_parser_inline_script_admitted(
                           parser, current,
                           parser->retained_current_script_bytes
                                   > SIZE_MAX - length
                               ? SIZE_MAX
                               : parser->retained_current_script_bytes
                                     + length)) {
                    (void) document_parser_note_truncated_script(
                        parser, current);
                    truncated = true;
                }
                if (truncated) token->text_start = token->text_end;
                else parser->retained_current_script_bytes += length;
            }
        }
    }
    bool record_form_owner = tree != NULL && tree->form != NULL
        && (token->type & LXB_HTML_TOKEN_TYPE_CLOSE) == 0
        && document_parser_form_associated_tag(token->tag_id);
    lxb_dom_node_t *current_before = !record_form_owner
        ? NULL : lxb_html_tree_current_node(tree);
    lxb_dom_node_t *last_child_before = current_before == NULL
        ? NULL : current_before->last_child;
    lxb_dom_node_t *parser_form = !record_form_owner
        ? NULL : lxb_dom_interface_node(tree->form);
    lxb_dom_node_t *closed = NULL;
    lxb_dom_node_t *closed_template = tree != NULL
            && token->tag_id == LXB_TAG_TEMPLATE
            && (token->type & LXB_HTML_TOKEN_TYPE_CLOSE) != 0
        ? document_parser_open_template(tree) : NULL;
    lxb_dom_node_t *self_closing_parent = NULL;
    if ((token->type & LXB_HTML_TOKEN_TYPE_CLOSE) != 0
        && tree != NULL) {
        lxb_dom_node_t *current = lxb_html_tree_current_node(tree);
        if (current != NULL && current->local_name == token->tag_id) {
            closed = current;
        }
    } else if ((token->type & LXB_HTML_TOKEN_TYPE_CLOSE_SELF) != 0
               && tree != NULL) {
        lxb_dom_node_t *current = lxb_html_tree_current_node(tree);
        /* In the HTML namespace the self-closing flag on non-void elements
           is ignored. In foreign content it closes the element immediately,
           so it is also a parser-script execution checkpoint. */
        if (current != NULL && current->ns == LXB_NS_SVG) {
            self_closing_parent = current;
        }
    }
    /* A template left open is a shadow root all the same. */
    if (tree != NULL && token->tag_id == LXB_TAG__END_OF_FILE
        && tree->open_elements != NULL)
        for (size_t at = lexbor_array_length(tree->open_elements); at-- > 0;) {
            lxb_dom_node_t *open = lexbor_array_get(tree->open_elements, at);
            if (open != NULL && open->local_name == LXB_TAG_TEMPLATE
                && open->ns == LXB_NS_HTML)
                document_parser_declare_shadow_root(&parser->document, open);
        }
    lxb_dom_document_t *dom = parser->document.parser_insertions.armed
            && parser->document.html != NULL
        ? &parser->document.html->dom_document : NULL;
    const lxb_dom_document_mutation_cb_t *mutation =
        dom == NULL ? NULL : dom->mutation;
    PocDocument *previous_recorder = document_insertion_recorder;
    if (dom != NULL) {
        dom->mutation = &document_parser_insertion_cbs;
        document_insertion_recorder = &parser->document;
    }
    lxb_char_t *orphan = NULL;
    (void) document_parser_adopt_raw_text(parser, tokenizer, token, &orphan);
    lxb_html_token_t *processed = parser->original_token_callback(
        tokenizer, token, parser->original_token_context);
    if (orphan != NULL) {
        token->text_start = token->text_end = tokenizer->start;
        lexbor_mraw_free(tree->document->dom_document.text, orphan);
    }
    if (dom != NULL) {
        dom->mutation = mutation;
        document_insertion_recorder = previous_recorder;
    }
    if (processed != NULL && closed_template != NULL
        && document_parser_open_template(tree) != closed_template)
        document_parser_declare_shadow_root(&parser->document,
                                            closed_template);
    /* A <meta> policy takes effect where the parser inserts it: before the
       next token, so a later script, style or image is checked against it
       and an earlier one is not. */
    if (processed != NULL && parser->apply_meta_csp)
        (void) document_apply_meta_csp(&parser->document, false);
    if (processed != NULL && parser_form != NULL) {
        lxb_dom_node_t *current_after = lxb_html_tree_current_node(tree);
        lxb_dom_node_t *candidate =
            document_node_has_tag(current_after, token->tag_id)
                ? current_after : NULL;
        if (candidate == NULL && current_after != NULL
            && current_after->last_child != last_child_before
            && document_node_has_tag(
                   current_after->last_child, token->tag_id)) {
            candidate = current_after->last_child;
        }
        if (candidate == NULL && current_before != NULL
            && current_before->last_child != last_child_before
            && document_node_has_tag(
                   current_before->last_child, token->tag_id)) {
            candidate = current_before->last_child;
        }
        bool ordinary_ancestor = false;
        lxb_dom_node_t *ancestor = candidate == NULL
            ? NULL : candidate->parent;
        for (size_t depth = 0; ancestor != NULL && depth < DOCUMENT_ANCESTOR_LIMIT;
             depth++, ancestor = ancestor->parent) {
            if (ancestor != parser_form) continue;
            ordinary_ancestor = true;
            break;
        }
        if (candidate != NULL && !ordinary_ancestor
            && !document_control_parser_form_set(
                   &parser->document, candidate, parser_form)) {
            tokenizer->status = LXB_STATUS_ERROR_MEMORY_ALLOCATION;
            return NULL;
        }
    }
    if (processed != NULL && closed == NULL
        && self_closing_parent != NULL) {
        lxb_dom_node_t *candidate = self_closing_parent->last_child;
        if (candidate != NULL && candidate->ns == LXB_NS_SVG
            && candidate->local_name == token->tag_id) {
            closed = candidate;
        }
    }
    if (processed != NULL && closed != NULL
        && parser->element_closed != NULL
        && closed->local_name == LXB_TAG_SCRIPT) {
        /* Stop Lexbor right after this end tag: the script runs between
           Lexbor calls (document_parser_run), so the markup it writes is
           fed at this point of the input with the tokenizer at rest. */
        parser->closed_script = closed;
        parser->resume_state = tokenizer->state;
        tokenizer->state = document_parser_stop_state;
        return processed;
    }
    /* Markup a script writes runs no other close-element checkpoint: those
       lay out and paint, which must not happen inside the script. A
       written </head> or </body> is still reported, so the document knows
       it was closed; its callback skips the checkpoint's work. */
    if (processed != NULL && closed != NULL
        && parser->element_closed != NULL
        && (parser->write_depth == 0
            || (closed->ns == LXB_NS_HTML
                && (closed->local_name == LXB_TAG_HEAD
                    || closed->local_name == LXB_TAG_BODY)))
        && !parser->element_closed(parser->element_closed_opaque,
                                   &parser->document, closed)) {
        /* DOM changes made by a parser-blocking script belong to the
           candidate too. Higher-level non-DOM consumers are torn down by the
           caller before the owner-scoped DOM rollback. */
        tokenizer->status = LXB_STATUS_ABORTED;
        return NULL;
    }
    return processed;
}

typedef struct {
    size_t nodes;
    size_t elements;
    size_t text_nodes;
    size_t attributes;
    size_t attribute_value_bytes;
    size_t body_bytes;
    size_t body_text_nodes;
    uint16_t glyph_script_mask;
    uint64_t font_text_pages;
    /* Majority vote for the page (codepoint / 256) most of the text beyond
       Latin and its shared symbols is on; see document_primary_font_page. */
    size_t font_ascii_bytes;
    size_t font_script_letters;
    size_t font_page_votes;
    uint8_t font_page;
    /* Saturating visible-codepoint counts per DocumentGlyphScript bit and
       the census samples; reduced to DocumentGlyphCensus after the walk. */
    uint16_t glyph_script_counts[DOCUMENT_GLYPH_SCRIPT_KINDS];
    DocumentGlyphCensus glyph_census;
    bool bidi_text_present;
    bool bidi_markup_present;
    bool pointer_event_attributes_present;
    bool authored_constraints_present;
    bool autofocus_attribute_present;
    bool noscript_present;
} DocumentStats;

static uint16_t document_codepoint_glyph_script(unsigned codepoint)
{
    /* U+0964/U+0965 have Common script: Bengali, Assamese and other Indic
       prose use them too. Let the surrounding script's letters select the
       pack; punctuation alone must not hint or offer Devanagari. This also
       works when markup splits the punctuation into its own text node. */
    if (codepoint == 0x0964u || codepoint == 0x0965u) return 0;
    if (codepoint >= 0x0980u && codepoint <= 0x09ffu)
        return DOCUMENT_GLYPH_SCRIPT_BENGALI_ASSAMESE;
    if ((codepoint >= 0x0900u && codepoint <= 0x097fu)
        || (codepoint >= 0xa8e0u && codepoint <= 0xa8ffu)
        || (codepoint >= 0x11b00u && codepoint <= 0x11b09u)) {
        return DOCUMENT_GLYPH_SCRIPT_DEVANAGARI;
    }
    if ((codepoint >= 0x3400u && codepoint <= 0x4dbfu)
        || (codepoint >= 0x4e00u && codepoint <= 0x9fffu)
        || (codepoint >= 0xf900u && codepoint <= 0xfaffu)
        || (codepoint >= 0x20000u && codepoint <= 0x323afu)) {
        return DOCUMENT_GLYPH_SCRIPT_HAN;
    }
    if ((codepoint >= 0x3040u && codepoint <= 0x30ffu)
        || (codepoint >= 0x31f0u && codepoint <= 0x31ffu)
        || (codepoint >= 0xff66u && codepoint <= 0xff9fu)) {
        return DOCUMENT_GLYPH_SCRIPT_JAPANESE;
    }
    if ((codepoint >= 0x1100u && codepoint <= 0x11ffu)
        || (codepoint >= 0x3130u && codepoint <= 0x318fu)
        || (codepoint >= 0xa960u && codepoint <= 0xa97fu)
        || (codepoint >= 0xac00u && codepoint <= 0xd7afu)
        || (codepoint >= 0xd7b0u && codepoint <= 0xd7ffu)) {
        return DOCUMENT_GLYPH_SCRIPT_KOREAN;
    }
    if ((codepoint >= 0x0400u && codepoint <= 0x052fu)
        || (codepoint >= 0x1c80u && codepoint <= 0x1c8fu)
        || (codepoint >= 0x2de0u && codepoint <= 0x2dffu)
        || (codepoint >= 0xa640u && codepoint <= 0xa69fu)) {
        return DOCUMENT_GLYPH_SCRIPT_CYRILLIC;
    }
    if ((codepoint >= 0x0100u && codepoint <= 0x024fu)
        || (codepoint >= 0x1e00u && codepoint <= 0x1effu)
        || (codepoint >= 0x2c60u && codepoint <= 0x2c7fu)
        || (codepoint >= 0xa720u && codepoint <= 0xa7ffu)
        || (codepoint >= 0xab30u && codepoint <= 0xab6fu)) {
        return DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED;
    }
    if ((codepoint >= 0x0590u && codepoint <= 0x05ffu)
        || (codepoint >= 0xfb1du && codepoint <= 0xfb4fu)) {
        return DOCUMENT_GLYPH_SCRIPT_HEBREW;
    }
    if ((codepoint >= 0x0600u && codepoint <= 0x08ffu)
        || (codepoint >= 0xfb50u && codepoint <= 0xfdffu)
        || (codepoint >= 0xfe70u && codepoint <= 0xfeffu)) {
        return DOCUMENT_GLYPH_SCRIPT_ARABIC;
    }
    return 0;
}

/* U+0300-036F serves several alphabets, so it takes the script of the letter it
   sits on: a stress mark in Russian needs the Cyrillic pack and no other, and an
   accent on a Latin letter needs Extended Latin, as the embedded faces lack it. */
static uint16_t document_shared_mark_glyph_script(unsigned base)
{
    uint16_t script = document_codepoint_glyph_script(base);
    if (script == DOCUMENT_GLYPH_SCRIPT_CYRILLIC
        || script == DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED) return script;
    bool latin = (base >= 'A' && base <= 'Z') || (base >= 'a' && base <= 'z')
        || (base >= 0x00c0u && base <= 0x00ffu);
    return latin ? DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED : 0;
}

/* One add and compare per classified codepoint. The 1st, 4th, 16th and
   64th occurrences become the census samples. */
static void document_count_glyph_script(DocumentStats *stats,
                                        uint16_t script, unsigned codepoint)
{
    /* The classifier returns exactly one bit. */
    unsigned index = (unsigned) __builtin_ctz(script);
    if (index >= DOCUMENT_GLYPH_SCRIPT_KINDS) return;
    uint16_t count = stats->glyph_script_counts[index];
    if (count == UINT16_MAX) return;
    stats->glyph_script_counts[index] = ++count;
    if (count == 1u || count == 4u || count == 16u || count == 64u) {
        unsigned slot = count == 1u ? 0u
            : count == 4u ? 1u : count == 16u ? 2u : 3u;
        stats->glyph_census.samples[index][slot] = codepoint;
    }
}

uint16_t tilefinch_text_glyph_scripts(const char *text, size_t length)
{
    uint16_t scripts = 0;
    unsigned base = 0;
    for (size_t at = 0; text != NULL && at < length;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) break;
        if (codepoint >= 0x0300u && codepoint <= 0x036fu) {
            scripts |= document_shared_mark_glyph_script(base);
        } else {
            scripts |= document_codepoint_glyph_script(codepoint);
            base = codepoint;
        }
        at += used;
    }
    return scripts;
}

static void document_note_glyph_scripts(DocumentStats *stats,
                                        const char *text, size_t length)
{
    if (stats == NULL || text == NULL || length == 0) return;
    /* No early exit once every script bit is seen: the usage census needs
       the whole visible text. Before the census only pages carrying all
       seven scripts plus bidi text stopped early, so ordinary pages pay
       nothing new beyond one count per classified non-ASCII codepoint. */
    size_t at = 0;
    unsigned base = 0;
    while (at < length) {
        /* Most top-site text is ASCII. Skip it without calling the UTF-8
           decoder; this pass runs only once in the parser's existing visible
           text/statistics walk. */
        size_t ascii_begin = at;
        while (at < length && (unsigned char) text[at] < 0x80u) at++;
        if (at != ascii_begin) {
            stats->font_text_pages |= UINT64_C(1);
            stats->font_ascii_bytes += at - ascii_begin;
            base = (unsigned char) text[at - 1u];
        }
        if (at >= length) break;
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) {
            at++;
            continue;
        }
        uint8_t page = (uint8_t) ((codepoint >> 8u) & 63u);
        stats->font_text_pages |= UINT64_C(1) << page;
        if (codepoint >= 0x0370u && codepoint < 0xe000u
            && (codepoint < 0x1d00u || codepoint >= 0x2c00u)) {
            stats->font_script_letters++;
            if (stats->font_page_votes == 0) stats->font_page = page;
            if (stats->font_page == page) stats->font_page_votes++;
            else stats->font_page_votes--;
        }
        if ((codepoint >= 0x0590u && codepoint <= 0x08ffu)
            || (codepoint >= 0xfb1du && codepoint <= 0xfdffu)
            || (codepoint >= 0xfe70u && codepoint <= 0xfeffu)
            || (codepoint >= 0x10800u && codepoint <= 0x10fffu)
            || (codepoint >= 0x1e800u && codepoint <= 0x1eeffu)
            || codepoint == 0x200eu || codepoint == 0x200fu
            || (codepoint >= 0x202au && codepoint <= 0x202eu)
            || (codepoint >= 0x2066u && codepoint <= 0x2069u)) {
            stats->bidi_text_present = true;
        }
        uint16_t script;
        if (codepoint >= 0x0300u && codepoint <= 0x036fu) {
            script = document_shared_mark_glyph_script(base);
        } else {
            script = document_codepoint_glyph_script(codepoint);
            base = codepoint;
        }
        if (script != 0) {
            stats->glyph_script_mask |= script;
            document_count_glyph_script(stats, script, codepoint);
        }
        at += used;
    }
}

/* The page of 256 codepoints a web font must cover to show most of the
   text: Latin unless another script has at least half as many letters as
   there is ASCII (whose count includes spaces and punctuation). */
static uint8_t document_primary_font_page(const DocumentStats *stats)
{
    return stats->font_script_letters > stats->font_ascii_bytes / 2u
        ? stats->font_page : 0;
}

static bool pointer_event_attribute_name(
    const lxb_char_t *name, size_t length)
{
    return name != NULL
        && ((length >= 7u && memcmp(name, "onmouse", 7u) == 0)
            || (length >= 9u
                && memcmp(name, "onpointer", 9u) == 0));
}


static bool document_stats_add(size_t *value, size_t amount)
{
    if (value == NULL || amount > SIZE_MAX - *value) return false;
    *value += amount;
    return true;
}

/* Tag ids name exactly the elements whose local name is the static string,
   so these match what document_element_name_is() would, without resolving the name. */
static bool stats_hidden_container(const lxb_dom_node_t *node)
{
    return node->local_name == LXB_TAG_SCRIPT
        || node->local_name == LXB_TAG_STYLE
        || node->local_name == LXB_TAG_HEAD;
}

enum {
    STATS_ATTRIBUTE_POINTER_EVENT = 1u,
    STATS_ATTRIBUTE_AUTOFOCUS = 2u,
    STATS_ATTRIBUTE_DIR = 4u,
    STATS_ATTRIBUTE_KNOWN = 8u,
    STATS_ATTRIBUTE_MEMO_SIZE = 64u
};

typedef struct {
    uintptr_t id;
    uint8_t flags;
} StatsAttributeNameMemo;

/* The flags of an attribute's qualified name. A name id is a static index
   or the address of its interned entry, so it identifies the name within
   the document; a small memo keyed by it skips re-reading repeated names. */
static uint8_t stats_attribute_name_flags(const lxb_dom_attr_t *attr,
                                          StatsAttributeNameMemo *memo)
{
    uintptr_t id = attr->qualified_name != 0
        ? (uintptr_t) attr->qualified_name
        : (uintptr_t) attr->node.local_name;
    StatsAttributeNameMemo *entry =
        &memo[(id ^ (id >> 6) ^ (id >> 12)) % STATS_ATTRIBUTE_MEMO_SIZE];
    if ((entry->flags & STATS_ATTRIBUTE_KNOWN) != 0 && entry->id == id)
        return entry->flags;
    size_t name_length = 0;
    const lxb_char_t *name = lxb_dom_attr_qualified_name(attr, &name_length);
    uint8_t flags = STATS_ATTRIBUTE_KNOWN;
    if (pointer_event_attribute_name(name, name_length))
        flags |= STATS_ATTRIBUTE_POINTER_EVENT;
    if (name != NULL && name_length == 9u
        && memcmp(name, "autofocus", 9u) == 0)
        flags |= STATS_ATTRIBUTE_AUTOFOCUS;
    if (name != NULL && name_length == 3u && memcmp(name, "dir", 3u) == 0)
        flags |= STATS_ATTRIBUTE_DIR;
    entry->id = id;
    entry->flags = flags;
    return flags;
}

static bool gather_stats(lxb_dom_node_t *node, bool in_body, bool hidden,
                         DocumentStats *stats)
{
    if (node == NULL) return true;
    lxb_dom_node_t *boundary_parent = node->parent;
    size_t body_depth = in_body ? 1u : 0u;
    size_t hidden_depth = hidden ? 1u : 0u;
    size_t visited = 0;
    StatsAttributeNameMemo name_memo[STATS_ATTRIBUTE_MEMO_SIZE] = {{0}};
    while (node != NULL && node != boundary_parent) {
        if (++visited > DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        if ((visited & 255u) == 0
            && !tilefinch_platform_cooperate("document-stats", visited)) {
            return false;
        }
        if (!document_stats_add(&stats->nodes, 1)) return false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (!document_stats_add(&stats->elements, 1)) return false;
            if (node->local_name == LXB_TAG_NOSCRIPT)
                stats->noscript_present = true;
            if (node->local_name == LXB_TAG_INPUT && !stats->authored_constraints_present
                && document_attribute(node, "value", NULL)) {
                size_t n = 0;
                const char *type = document_attribute(node, "type", &n);
                stats->authored_constraints_present = document_attribute(node, "pattern", NULL)
                    || (type && n == 3 && !strncasecmp(type, "url", 3));
            }
            lxb_dom_element_t *element = lxb_dom_interface_element(node);
            for (lxb_dom_attr_t *attr = element->first_attr;
                 attr != NULL; attr = attr->next) {
                uint8_t flags = stats_attribute_name_flags(attr, name_memo);
                if ((flags & STATS_ATTRIBUTE_POINTER_EVENT) != 0)
                    stats->pointer_event_attributes_present = true;
                if ((flags & STATS_ATTRIBUTE_AUTOFOCUS) != 0)
                    stats->autofocus_attribute_present = true;
                /* dir="ltr" and dir="auto" cannot reorder text that has
                   no RTL codepoints (bidi_text_present covers those), and
                   many LTR sites set dir="ltr" on every content block. */
                if ((flags & STATS_ATTRIBUTE_DIR) != 0
                    && attr->value != NULL && attr->value->length == 3u
                    && strncasecmp((const char *) attr->value->data,
                                   "rtl", 3u) == 0)
                    stats->bidi_markup_present = true;
                if (!document_stats_add(&stats->attributes, 1)
                    || (attr->value != NULL
                        && !document_stats_add(
                            &stats->attribute_value_bytes,
                            attr->value->length))) return false;
            }
            if (node->local_name == LXB_TAG_BODY) body_depth++;
            if (stats_hidden_container(node)) hidden_depth++;
        }
        if (node->type == LXB_DOM_NODE_TYPE_TEXT
            && !document_stats_add(&stats->text_nodes, 1)) return false;
        if (node->type == LXB_DOM_NODE_TYPE_TEXT
            && body_depth != 0 && hidden_depth == 0) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            document_note_glyph_scripts(stats, text, length);
            if (!document_stats_add(&stats->body_bytes, length)
                || !document_stats_add(&stats->body_text_nodes, 1)) {
                return false;
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (;;) {
            if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
                if (node->local_name == LXB_TAG_BODY) body_depth--;
                if (stats_hidden_container(node)) hidden_depth--;
            }
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            if (node == NULL || node == boundary_parent) return true;
        }
    }
    return true;
}

static bool copy_body_text(lxb_dom_node_t *node, bool hidden, char *output,
                           size_t capacity, size_t *offset)
{
    if (node == NULL) return true;
    lxb_dom_node_t *boundary_parent = node->parent;
    size_t hidden_depth = hidden ? 1u : 0u;
    size_t visited = 0;
    while (node != NULL && node != boundary_parent) {
        if (++visited > DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        if ((visited & 255u) == 0
            && !tilefinch_platform_cooperate("document-text", visited)) {
            return false;
        }
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (stats_hidden_container(node)) hidden_depth++;
        }
        if (node->type == LXB_DOM_NODE_TYPE_TEXT && hidden_depth == 0) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            if (text != NULL && length != 0) {
                /* Leave room for this node's separator and the final NUL.
                   Stats are normally refreshed after every DOM mutation,
                   but this bound keeps materialization safe if a caller's
                   metadata is stale. */
                if (*offset > capacity || capacity - *offset < 2
                    || length > capacity - *offset - 2) return false;
                memcpy(output + *offset, text, length);
                *offset += length;
                output[(*offset)++] = ' ';
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (;;) {
            if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
                && stats_hidden_container(node)) hidden_depth--;
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            if (node == NULL || node == boundary_parent) return true;
        }
    }
    return true;
}

static void document_parser_release_prescan(DocumentParser *parser)
{
    if (parser->prescan_bytes != NULL && parser->budget != NULL) {
        budget_free(parser->budget, parser->prescan_bytes);
    }
    parser->prescan_bytes = NULL;
    parser->prescan_length = 0;
}

static void document_parser_pending_release(DocumentParser *parser);

void document_parser_abort(DocumentParser *parser)
{
    if (parser == NULL) return;
    document_parser_release_prescan(parser);
    document_parser_pending_release(parser);
    /* Parser-blocking scripts run against parser->document before abort and
       can populate non-DOM side tables (JAVASCRIPT, STYLE, RESOURCE). Free
       them before rolling back BUDGET_CATEGORY_DOM so nothing leaks. */
    if (parser->document.budget != NULL) {
        media_declared_video_cache_destroy(&parser->document);
        (void) media_json_responses_release(&parser->document);
        document_cssom_sheets_destroy(&parser->document);
        document_nonce_registry_destroy(&parser->document);
        document_adopted_sheets_destroy(&parser->document);
        while (parser->document.registered_properties != NULL) {
            DocumentRegisteredProperty *property =
                parser->document.registered_properties;
            parser->document.registered_properties = property->next;
            budget_free(parser->document.budget, property);
        }
        parser->document.registered_property_count = 0;
        DocumentControlState *state = parser->document.control_states;
        while (state != NULL) {
            DocumentControlState *next = state->next;
            budget_free(parser->document.budget, state->value);
            budget_free(parser->document.budget, state->default_value);
            budget_free(parser->document.budget, state);
            state = next;
        }
        budget_free(parser->document.budget,
                    parser->document.parser_insertions.entries);
        budget_free(parser->document.budget,
                    parser->document.declared_shadow_roots);
        budget_free(parser->document.budget, parser->document.title);
        budget_free(parser->document.budget, parser->document.body_text);
        budget_free(parser->document.budget,
                    parser->document.base_href_snapshot);
        budget_free(parser->document.budget,
                    parser->document.frozen_base_url);
        image_noscript_release(&parser->document);
    }
    BudgetAllocationOwner allocation_owner =
        parser->document.allocation_owner;
    /* Lexbor can retain inconsistent internal pointers after an OOM. The
       parser transaction owns no external resources, so reclaim its complete
       allocation generation without calling back through that partial state. */
    memset(&parser->document, 0, sizeof(parser->document));
    if (parser->budget != NULL) {
        budget_rollback_owner_category(parser->budget,
                                       allocation_owner,
                                       BUDGET_CATEGORY_DOM);
    }
    memset(parser, 0, sizeof(*parser));
}

bool document_parser_begin(DocumentParser *parser, Budget *budget)
{
    if (parser == NULL) return false;
    memset(parser, 0, sizeof(*parser));
    parser->transport_encoding = TILEFINCH_ENCODING_NONE;
    parser->input_ascii = true;
    tilefinch_decoder_init(&parser->decoder, TILEFINCH_ENCODING_UTF8);
    if (budget == NULL || !budget_lexbor_is_installed(budget)) return false;
    parser->budget = budget;
    if (!budget_allocation_owner_create(
            budget, &parser->document.allocation_owner)) {
        memset(parser, 0, sizeof(*parser));
        return false;
    }
    parser->document.budget = budget;
    BudgetAllocationOwner previous = budget_allocation_owner_enter(
        budget, parser->document.allocation_owner);
    parser->document.html = lxb_html_document_create();
    if (parser->document.html != NULL) {
        document_style_track(parser->document.html);
        /* Its animations live there. Without it nothing animates. */
        (void) document_nonce_registry_ensure(&parser->document);
    }
    parser->document.frame_insertions_at_parse = document_frame_insertions;
    bool began = parser->document.html != NULL
        && lxb_html_document_parse_chunk_begin(parser->document.html)
               == LXB_STATUS_OK;
    budget_allocation_owner_leave(budget, previous);
    if (!began) {
        document_parser_abort(parser);
        return false;
    }
    lxb_dom_document_t *dom = lxb_dom_interface_document(
        parser->document.html);
    lxb_html_parser_t *html_parser = dom->parser;
    if (html_parser == NULL || html_parser->tkz == NULL) {
        document_parser_abort(parser);
        return false;
    }
    parser->tokenizer = html_parser->tkz;
    parser->original_token_callback = parser->tokenizer->callback_token_done;
    parser->original_token_context = parser->tokenizer->callback_token_ctx;
    lxb_html_tokenizer_callback_token_done_set(
        parser->tokenizer, document_parser_token, parser);
    parser->active = true;
    return true;
}

bool document_parser_set_meta_csp(DocumentParser *parser, bool enabled)
{
    if (parser == NULL || !parser->active || parser->bytes_fed != 0)
        return false;
    parser->apply_meta_csp = enabled;
    parser->document.meta_insertions_seen = document_meta_insertions;
    return true;
}

bool document_parser_set_scripting(DocumentParser *parser, bool enabled)
{
    if (parser == NULL || !parser->active || parser->bytes_fed != 0
        || parser->document.html == NULL) return false;
    lxb_dom_document_t *dom = lxb_dom_interface_document(
        parser->document.html);
    lxb_html_parser_t *html_parser = dom == NULL ? NULL : dom->parser;
    if (html_parser == NULL) return false;
    lxb_html_parser_scripting_set(html_parser, enabled);
    lxb_html_document_scripting_set(parser->document.html, enabled);
    parser->scripting_enabled = enabled;
    parser->document.noscript_rendered = !enabled;
    return true;
}

bool document_parser_set_inert_script_policy(
    DocumentParser *parser, bool discard, size_t maximum_json_bytes,
    size_t maximum_inline_script_bytes)
{
    if (parser == NULL || !parser->active || parser->bytes_fed != 0) {
        return false;
    }
    parser->discard_inert_script_text = discard;
    parser->maximum_json_script_bytes = maximum_json_bytes;
    parser->maximum_inline_script_bytes = maximum_inline_script_bytes;
    parser->retained_json_script_bytes = 0;
    return true;
}

bool document_parser_script_was_truncated(
    const DocumentParser *parser, const lxb_dom_node_t *script)
{
    if (parser == NULL || script == NULL) return false;
    if (parser->truncated_script_overflow) return true;
    for (size_t at = 0; at < parser->truncated_script_count; at++) {
        if (parser->truncated_script_nodes[at] == script) return true;
    }
    return false;
}

bool document_parser_discard_remaining_script_text(DocumentParser *parser)
{
    if (parser == NULL || !parser->active) return false;
    parser->discard_inert_script_text = true;
    return true;
}

BudgetAllocationOwner document_allocation_owner_enter(
    const PocDocument *document)
{
    if (document == NULL || document->budget == NULL) {
        return BUDGET_ALLOCATION_OWNER_NONE;
    }
    return budget_allocation_owner_enter(document->budget,
                                          document->allocation_owner);
}

void document_allocation_owner_leave(const PocDocument *document,
                                     BudgetAllocationOwner previous_owner)
{
    if (document == NULL || document->budget == NULL) return;
    budget_allocation_owner_leave(document->budget, previous_owner);
}

void document_parser_set_element_closed_callback(
    DocumentParser *parser, DocumentElementClosedCallback callback,
    void *opaque)
{
    if (parser == NULL || !parser->active) return;
    parser->element_closed = callback;
    parser->element_closed_opaque = opaque;
}

void document_parser_set_inline_script_admit_callback(
    DocumentParser *parser, DocumentInlineScriptAdmitCallback callback,
    void *opaque)
{
    if (parser == NULL || !parser->active) return;
    parser->inline_script_admit = callback;
    parser->inline_script_admit_opaque = opaque;
}

/* Whether the streaming admission check still admits `script` with `bytes`
   of text. */
static bool document_parser_inline_script_admitted(
    DocumentParser *parser, lxb_dom_node_t *script, size_t bytes)
{
    if (parser->inline_script_admit == NULL) return true;
    bool may_collect = parser->inline_admit_collected_script != script;
    bool admitted = parser->inline_script_admit(
        parser->inline_script_admit_opaque, script, bytes, &may_collect);
    if (!may_collect) parser->inline_admit_collected_script = script;
    return admitted;
}

/* Lexbor's plain script-data state function is file-static. Its exported
   entry helper installs it; with is_eof set the helper touches nothing but
   tkz->state, so a zeroed probe yields the function pointer to compare
   against (Lexbor v3.0.0, pinned by the dependency hash). */
static lxb_html_tokenizer_state_f document_script_data_state(void)
{
    static lxb_html_tokenizer_state_f state;
    if (state == NULL) {
        lxb_html_tokenizer_t probe;
        memset(&probe, 0, sizeof(probe));
        probe.is_eof = true;
        (void) lxb_html_tokenizer_state_script_data_before(&probe, NULL, NULL);
        state = probe.state;
    }
    return state;
}

static bool document_parser_note_truncated_script(DocumentParser *parser,
                                                  lxb_dom_node_t *script)
{
    for (size_t at = 0; at < parser->truncated_script_count; at++) {
        if (parser->truncated_script_nodes[at] == script) return true;
    }
    if (parser->truncated_script_count
        < sizeof(parser->truncated_script_nodes)
              / sizeof(parser->truncated_script_nodes[0])) {
        parser->truncated_script_nodes[parser->truncated_script_count++] =
            script;
    } else {
        parser->truncated_script_overflow = true;
    }
    return true;
}

/* An inline script body that has already outgrown the inline-script limit
   (or that the inert-script policy discards) will be emptied when its text
   token is emitted. Drop the bytes accumulated so far instead of carrying
   them to the end tag: a multi-megabyte bundle otherwise occupies the
   tokenizer buffer for its whole download. Only the plain script-data state
   is touched; there the buffer holds nothing but script text (the end-tag
   states keep a start-relative offset into it). The script is recorded as
   truncated exactly as the token callback would record it. */
static void document_parser_discard_doomed_script_text(
    DocumentParser *parser, lxb_html_tokenizer_t *tokenizer)
{
    if (tokenizer->pos == tokenizer->start
        || tokenizer->state != document_script_data_state()) return;
    lxb_html_tree_t *tree = parser->original_token_context;
    lxb_dom_node_t *current = tree == NULL
        ? NULL : lxb_html_tree_current_node(tree);
    if (current == NULL || current->local_name != LXB_TAG_SCRIPT
        || current->ns != LXB_NS_HTML) return;
    size_t type_length = 0;
    const char *type = document_attribute(current, "type", &type_length);
    bool json_ld = type != NULL && type_length == 19u
        && strncasecmp(type, "application/ld+json", type_length) == 0;
    if (json_ld) return;
    size_t pending = (size_t) (tokenizer->pos - tokenizer->start);
    if (parser->discard_inert_script_text) {
        tokenizer->pos = tokenizer->start;
        return;
    }
    if (!parser->scripting_enabled
        || parser->maximum_inline_script_bytes == 0u) return;
    size_t retained = parser->current_script_node == current
        ? parser->retained_current_script_bytes : 0u;
    for (size_t at = 0; at < parser->truncated_script_count; at++) {
        if (parser->truncated_script_nodes[at] == current) {
            /* Already doomed: its later text is emptied at its token. */
            tokenizer->pos = tokenizer->start;
            return;
        }
    }
    if (retained > parser->maximum_inline_script_bytes
        || pending > parser->maximum_inline_script_bytes - retained
        || !document_parser_inline_script_admitted(
               parser, current, retained + pending)) {
        if (parser->current_script_node != current) {
            parser->current_script_node = current;
            parser->retained_current_script_bytes = 0u;
        }
        (void) document_parser_note_truncated_script(parser, current);
        tokenizer->pos = tokenizer->start;
    }
}

lxb_dom_node_t *document_parser_open_script(const DocumentParser *parser)
{
    if (parser == NULL || !parser->active || parser->failed
        || parser->tokenizer == NULL
        || parser->tokenizer->state != document_script_data_state())
        return NULL;
    lxb_html_tree_t *tree = parser->original_token_context;
    lxb_dom_node_t *current = tree == NULL
        ? NULL : lxb_html_tree_current_node(tree);
    return current != NULL && current->local_name == LXB_TAG_SCRIPT
            && current->ns == LXB_NS_HTML ? current : NULL;
}

lxb_dom_node_t *document_parser_current_node(const DocumentParser *parser)
{
    if (parser == NULL || !parser->active || parser->failed) return NULL;
    lxb_html_tree_t *tree = parser->original_token_context;
    return tree == NULL || tree->open_elements == NULL
        ? NULL : lxb_html_tree_current_node(tree);
}

/* Return the unused tail of Lexbor's temporary token buffer. Only called
   between input windows, where no tokenizer state function is running: the
   tokenizer then refers to its buffer solely through start/pos/end and
   start-relative entity offsets, exactly the invariant Lexbor's own
   lxb_html_tokenizer_temp_realloc relies on when it moves the buffer. A
   refused reallocation keeps the larger buffer, which is still valid. */
#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
static size_t document_tokenizer_capacity_high_water;
#endif

static void document_parser_trim_tokenizer(DocumentParser *parser)
{
    lxb_html_tokenizer_t *tokenizer = parser->tokenizer;
    if (tokenizer == NULL || tokenizer->start == NULL
        || tokenizer->pos < tokenizer->start
        || tokenizer->end < tokenizer->pos) return;
    document_parser_discard_doomed_script_text(parser, tokenizer);
    size_t capacity = (size_t) (tokenizer->end - tokenizer->start);
    size_t used = (size_t) (tokenizer->pos - tokenizer->start);
#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
    if (capacity > document_tokenizer_capacity_high_water)
        document_tokenizer_capacity_high_water = capacity;
#endif
    if (capacity <= DOCUMENT_TOKENIZER_RETAINED_BYTES
        || used > capacity / 4u) return;
    size_t target = used + DOCUMENT_TOKENIZER_TRIM_SLACK;
    lxb_char_t *trimmed = lexbor_realloc(tokenizer->start, target);
    if (trimmed == NULL) return;
    tokenizer->start = trimmed;
    tokenizer->pos = trimmed + used;
    tokenizer->end = trimmed + target;
}

/* A parser-blocking external script, the kind HTML makes the pending
   parsing-blocking script when write() closes it. */
static bool document_parser_script_blocks(lxb_dom_node_t *script)
{
    if (!document_script_is_parser_blocking(script)) return false;
    size_t length = 0;
    const char *source = document_attribute(script, "src", &length);
    if ((source == NULL || length == 0) && script->ns == LXB_NS_SVG)
        source = document_attribute(script, "href", &length);
    return source != NULL && length != 0;
}

/* Runs the closed callback of a script whose end tag the tokenizer has just
   consumed, or, inside a write(), keeps a parser-blocking external one as
   the pending parsing-blocking script (it runs once no write() is active).
   The script's insertion point starts at the front of the waiting input;
   the enclosing script's moves past whatever this one leaves waiting. */
static bool document_parser_script_closed(DocumentParser *parser,
                                          lxb_dom_node_t *script)
{
    if (parser->write_depth != 0 && document_parser_script_blocks(script)) {
        parser->blocking_script = script;
        return true;
    }
    size_t capacity = sizeof(parser->executing) / sizeof(parser->executing[0]);
    if (parser->executing_count >= capacity) return false;
    size_t insertion = parser->insertion;
    size_t pending_before = parser->pending_length;
    parser->executing[parser->executing_count++] = script;
    parser->insertion = 0;
    /* A written script sees what the write parsed before it. */
    if (parser->write_depth != 0) parser->document.parser_writes++;
    bool closed = parser->element_closed(parser->element_closed_opaque,
                                         &parser->document, script);
    parser->executing_count--;
    /* Nothing is taken from the waiting input while a script runs. */
    parser->insertion = insertion
        + (parser->pending_length >= pending_before
               ? parser->pending_length - pending_before : 0u);
    /* A write() of the script's that failed the parser fails its caller
       too: Lexbor is not fed again after an error. */
    return closed && !parser->failed;
}

/* Inserts `length` bytes into the waiting input at `offset`. The caller
   has checked DOCUMENT_PARSER_WRITE_PENDING_LIMIT. */
static bool document_parser_pending_insert(DocumentParser *parser,
                                           size_t offset, const char *data,
                                           size_t length)
{
    if (length == 0) return true;
    if (offset > parser->pending_length
        || length > SIZE_MAX - parser->pending_length) return false;
    size_t needed = parser->pending_length + length;
    if (needed > parser->pending_capacity) {
        size_t capacity = parser->pending_capacity < 256u
            ? 256u : parser->pending_capacity;
        while (capacity < needed)
            capacity = capacity > SIZE_MAX / 2u ? needed : capacity * 2u;
        BudgetAllocationOwner previous = budget_allocation_owner_enter(
            parser->budget, parser->document.allocation_owner);
        char *grown = budget_realloc(parser->budget, parser->pending_input,
                                     capacity);
        budget_allocation_owner_leave(parser->budget, previous);
        if (grown == NULL) return false;
        parser->pending_input = grown;
        parser->pending_capacity = capacity;
    }
    memmove(parser->pending_input + offset + length,
            parser->pending_input + offset,
            parser->pending_length - offset);
    memcpy(parser->pending_input + offset, data, length);
    parser->pending_length += length;
    return true;
}

static void document_parser_pending_release(DocumentParser *parser)
{
    if (parser->pending_input != NULL && parser->budget != NULL) {
        BudgetAllocationOwner previous = budget_allocation_owner_enter(
            parser->budget, parser->document.allocation_owner);
        budget_free(parser->budget, parser->pending_input);
        budget_allocation_owner_leave(parser->budget, previous);
    }
    parser->pending_input = NULL;
    parser->pending_length = 0;
    parser->pending_capacity = 0;
    parser->pending_reserved = 0;
    parser->insertion = 0;
    parser->blocking_script = NULL;
}

/* Input waits in front of the insertion point: a pending parsing-blocking
   script, or the waiting input such a script left behind when it was
   destroyed and forgotten (the next drain parses that input). Input from
   this point on goes after it. Waiting input behind the insertion point
   (a drained script's) does not hold up what the script writes. */
static bool document_parser_input_waiting(const DocumentParser *parser)
{
    return parser->blocking_script != NULL || parser->insertion != 0;
}

/* Feeds `data` to Lexbor, running each script it closes right after that
   script's end tag (document_parser_stop_state). Stops early, with
   `*consumed` short of `length`, once input waits at the insertion point
   (document_parser_input_waiting): what follows must wait for it. */
static bool document_parser_run(DocumentParser *parser, const char *data,
                                size_t length, size_t *consumed)
{
    const lxb_char_t *bytes = (const lxb_char_t *) data;
    size_t at = 0;
    bool ok = true;
    /* Each pass consumes at least the end tag that stopped it. */
    while (ok && at < length) {
        parser->closed_script = NULL;
        parser->stop_at = NULL;
        BudgetAllocationOwner previous = budget_allocation_owner_enter(
            parser->budget, parser->document.allocation_owner);
        lxb_status_t status = lxb_html_document_parse_chunk(
            parser->document.html, bytes + at, length - at);
        lxb_dom_node_t *script = parser->closed_script;
        parser->closed_script = NULL;
        size_t next = length;
        if (script != NULL) {
            if (parser->tokenizer->state == document_parser_stop_state) {
                parser->tokenizer->state = parser->resume_state;
            } else if (parser->stop_at != NULL && parser->stop_at > bytes + at
                       && parser->stop_at <= bytes + length) {
                next = (size_t) (parser->stop_at - bytes);
            }
        }
        if (status != LXB_STATUS_OK) ok = false;
        else if (script != NULL)
            ok = document_parser_script_closed(parser, script);
        budget_allocation_owner_leave(parser->budget, previous);
        at = next;
        if (document_parser_input_waiting(parser)) break;
    }
    *consumed = at;
    /* The caller owns callback-created consumers. Leave the transaction
       intact so it can destroy those consumers before the O(1) parser
       rollback. */
    if (!ok) parser->failed = true;
    return ok;
}

/* Bounds one drain: each round runs a script or parses waiting input. */
#define DOCUMENT_PARSER_DRAIN_ROUNDS 65536u

/* With no write() active: runs the pending parsing-blocking script, then
   parses the input waiting behind it, until neither remains. */
static bool document_parser_drain(DocumentParser *parser)
{
    if (parser->draining || parser->write_depth != 0) return true;
    parser->draining = true;
    bool ok = true;
    size_t round = 0;
    for (; ok && round < DOCUMENT_PARSER_DRAIN_ROUNDS; round++) {
        lxb_dom_node_t *blocking = parser->blocking_script;
        if (blocking != NULL) {
            parser->blocking_script = NULL;
            parser->insertion = 0;
            BudgetAllocationOwner previous = budget_allocation_owner_enter(
                parser->budget, parser->document.allocation_owner);
            ok = document_parser_script_closed(parser, blocking);
            budget_allocation_owner_leave(parser->budget, previous);
            if (!ok) parser->failed = true;
            continue;
        }
        if (parser->pending_length == 0) break;
        /* Take the waiting input: what its scripts write goes in front of
           what is left of it. */
        char *input = parser->pending_input;
        size_t length = parser->pending_length;
        parser->pending_input = NULL;
        parser->pending_length = 0;
        parser->pending_capacity = 0;
        parser->pending_reserved = length;
        parser->insertion = 0;
        size_t consumed = 0;
        ok = document_parser_run(parser, input, length, &consumed);
        parser->pending_reserved = 0;
        if (ok && consumed < length
            && !document_parser_pending_insert(
                   parser, parser->pending_length, input + consumed,
                   length - consumed)) {
            parser->failed = true;
            ok = false;
        }
        BudgetAllocationOwner previous = budget_allocation_owner_enter(
            parser->budget, parser->document.allocation_owner);
        budget_free(parser->budget, input);
        budget_allocation_owner_leave(parser->budget, previous);
    }
    /* A page that keeps writing scripts that write scripts loses only the
       written input still waiting. */
    if (round == DOCUMENT_PARSER_DRAIN_ROUNDS)
        document_parser_pending_release(parser);
    parser->draining = false;
    return ok;
}

static bool document_parser_feed_utf8(DocumentParser *parser,
                                      const char *data, size_t length)
{
    if (length > SIZE_MAX - parser->bytes_fed) return false;
    if (length == 0) return true;
    /* Tree-builder moves and text appends do not all raise Lexbor
       callbacks: parser input is a host style change as a whole. */
    document_style_changed();
    /* A transport may deliver one very large chunk. Lexbor does not yield
       inside its chunk entry point, so feed bounded windows while preserving
       tokenizer continuity and sample cancellation between windows. */
    size_t offset = 0;
    while (offset < length) {
        size_t window = length - offset;
        if (window > DOCUMENT_PARSE_COOPERATE_BYTES) {
            window = DOCUMENT_PARSE_COOPERATE_BYTES;
        }
        /* Each pass consumes at least one end tag. */
        for (size_t done = 0; done < window;) {
            size_t consumed = 0;
            if (!document_parser_run(parser, data + offset + done,
                                     window - done, &consumed)
                || !document_parser_drain(parser)) {
                return false;
            }
            done += consumed;
        }
        BudgetAllocationOwner previous = budget_allocation_owner_enter(
            parser->budget, parser->document.allocation_owner);
        document_parser_trim_tokenizer(parser);
        budget_allocation_owner_leave(parser->budget, previous);
        offset += window;
        parser->bytes_fed += window;
        if (offset < length
            && !tilefinch_platform_cooperate(
                "document-parse", parser->bytes_fed)) {
            parser->failed = true;
            return false;
        }
    }
    parser->chunks_fed++;
    return true;
}

/* `document`'s parser while it is active and still taking input. The
   tokenizer's callback context is the DocumentParser that installed
   document_parser_token, which is how a script's document finds it. */
static DocumentParser *document_active_parser(PocDocument *document)
{
    if (document == NULL || document->html == NULL) return NULL;
    lxb_dom_document_t *dom = lxb_dom_interface_document(document->html);
    lxb_html_parser_t *html_parser = dom == NULL ? NULL : dom->parser;
    if (html_parser == NULL || html_parser->tkz == NULL
        || html_parser->tkz->callback_token_done != document_parser_token)
        return NULL;
    DocumentParser *parser = html_parser->tkz->callback_token_ctx;
    return parser != NULL && &parser->document == document
            && parser->active && !parser->input_ended
            && parser->tokenizer == html_parser->tkz
        ? parser : NULL;
}

lxb_dom_node_t *document_parser_executing_script(PocDocument *document)
{
    DocumentParser *parser = document_active_parser(document);
    return parser == NULL || parser->executing_count == 0 ? NULL
        : parser->executing[parser->executing_count - 1];
}

DocumentWriteOutcome document_parser_write(PocDocument *document,
                                           const char *markup,
                                           size_t length)
{
    DocumentParser *parser = document_active_parser(document);
    if (parser == NULL || parser->executing_count == 0)
        return DOCUMENT_WRITE_NO_INSERTION_POINT;
    if (parser->failed) return DOCUMENT_WRITE_FAILED;
    if (parser->write_too_deep
        || parser->write_depth >= DOCUMENT_PARSER_WRITE_DEPTH_LIMIT) {
        parser->write_too_deep = true;
        return DOCUMENT_WRITE_IGNORED;
    }
    if (length == 0) return DOCUMENT_WRITE_INSERTED;
    size_t waiting = parser->pending_length
        > SIZE_MAX - parser->pending_reserved ? SIZE_MAX
        : parser->pending_length + parser->pending_reserved;
    document_style_changed();
    if (document_parser_input_waiting(parser)) {
        /* Behind a pending parsing-blocking script (or the input it left
           waiting): wait with the rest. */
        if (waiting > DOCUMENT_PARSER_WRITE_PENDING_LIMIT
            || length > DOCUMENT_PARSER_WRITE_PENDING_LIMIT - waiting)
            return DOCUMENT_WRITE_REFUSED;
        if (!document_parser_pending_insert(parser, parser->insertion,
                                            markup, length))
            return DOCUMENT_WRITE_REFUSED;
        parser->insertion += length;
        return DOCUMENT_WRITE_INSERTED;
    }
    parser->write_depth++;
    size_t consumed = 0;
    DocumentWriteOutcome outcome =
        document_parser_run(parser, markup, length, &consumed)
            ? DOCUMENT_WRITE_INSERTED : DOCUMENT_WRITE_FAILED;
    if (outcome == DOCUMENT_WRITE_INSERTED && consumed < length) {
        /* A written parser-blocking script stopped the tokenizer: the rest
           of this write waits at the insertion point. */
        size_t rest = length - consumed;
        waiting = parser->pending_length
            > SIZE_MAX - parser->pending_reserved ? SIZE_MAX
            : parser->pending_length + parser->pending_reserved;
        if (waiting > DOCUMENT_PARSER_WRITE_PENDING_LIMIT
            || rest > DOCUMENT_PARSER_WRITE_PENDING_LIMIT - waiting)
            outcome = DOCUMENT_WRITE_REFUSED;
        else if (!document_parser_pending_insert(
                     parser, parser->insertion, markup + consumed, rest))
            outcome = DOCUMENT_WRITE_REFUSED;
        else
            parser->insertion += rest;
    }
    parser->write_depth--;
    if (parser->write_depth == 0) parser->write_too_deep = false;
    parser->document.parser_writes++;
    return outcome;
}

bool document_parser_set_transport_encoding(DocumentParser *parser,
                                            TilefinchEncoding encoding)
{
    if (parser == NULL || !parser->active || parser->failed
        || parser->encoding_decided || parser->bytes_fed != 0) return false;
    parser->transport_encoding = (uint8_t) encoding;
    return true;
}

static void document_parser_use_encoding(DocumentParser *parser,
                                         TilefinchEncoding encoding)
{
    if (!tilefinch_encoding_decodable(encoding)) {
        encoding = TILEFINCH_ENCODING_UTF8;
    }
    tilefinch_decoder_init(&parser->decoder, encoding);
    parser->document.encoding = (uint8_t) encoding;
}

/* HTML 13.2.3.1 steps 1-4 and 9, decided on the first bytes received. */
static void document_parser_decide_encoding(DocumentParser *parser,
                                            const unsigned char *data,
                                            size_t length)
{
    parser->encoding_decided = true;
    size_t bom = 0;
    TilefinchEncoding encoding = tilefinch_encoding_sniff_bom(
        data, length, &bom);
    if (encoding != TILEFINCH_ENCODING_NONE) {
        parser->encoding_skip = bom;
        document_parser_use_encoding(parser, encoding);
        return;
    }
    encoding = (TilefinchEncoding) parser->transport_encoding;
    if (encoding != TILEFINCH_ENCODING_NONE) {
        /* A declared encoding without a decoder (GBK, Shift_JIS, ...)
           keeps the UTF-8 fallback rather than a prescan guess. */
        document_parser_use_encoding(parser, encoding);
        return;
    }
    encoding = tilefinch_encoding_prescan(data, length);
    if (encoding != TILEFINCH_ENCODING_NONE) {
        document_parser_use_encoding(parser, encoding);
        return;
    }
    document_parser_use_encoding(parser, TILEFINCH_ENCODING_UTF8);
    /* The prescan saw fewer than 1024 bytes: keep looking while they
       arrive. */
    parser->encoding_tentative = length < TILEFINCH_ENCODING_PRESCAN_BYTES;
}

/* More of the first 1024 bytes arrived after a tentative UTF-8 decision.
   Until a non-ASCII byte has been decoded every ASCII-compatible encoding
   agrees on the bytes so far, so a late declaration can still switch. */
static void document_parser_continue_prescan(DocumentParser *parser,
                                             const unsigned char *data,
                                             size_t length)
{
    if (parser->prescan_bytes == NULL) {
        parser->encoding_tentative = false;
        return;
    }
    size_t room = TILEFINCH_ENCODING_PRESCAN_BYTES - parser->prescan_length;
    size_t copy = length < room ? length : room;
    memcpy(parser->prescan_bytes + parser->prescan_length, data, copy);
    parser->prescan_length += copy;
    TilefinchEncoding encoding = tilefinch_encoding_prescan(
        parser->prescan_bytes, parser->prescan_length);
    if (encoding != TILEFINCH_ENCODING_NONE && parser->input_ascii) {
        document_parser_use_encoding(parser, encoding);
    }
    if (encoding != TILEFINCH_ENCODING_NONE
        || parser->prescan_length >= TILEFINCH_ENCODING_PRESCAN_BYTES
        || !parser->input_ascii) {
        parser->encoding_tentative = false;
        document_parser_release_prescan(parser);
    }
}

static bool document_parser_feed_decoded(DocumentParser *parser,
                                         const unsigned char *data,
                                         size_t length, bool flush)
{
    if (parser->decoder.encoding == TILEFINCH_ENCODING_UTF8) {
        return document_parser_feed_utf8(parser, (const char *) data,
                                         length);
    }
    unsigned char window[3u * 1024u];
    while (length != 0 || flush) {
        size_t before = length;
        size_t written = tilefinch_decoder_decode(
            &parser->decoder, &data, &length, window, sizeof(window), flush);
        if (written != 0
            && !document_parser_feed_utf8(parser, (const char *) window,
                                          written)) {
            return false;
        }
        if (length == before && written == 0) break;
    }
    return true;
}

bool document_parser_feed(DocumentParser *parser, const char *data,
                          size_t length)
{
    if (parser == NULL || !parser->active || parser->failed
        || (data == NULL && length != 0)) return false;
    if (length == 0) return true;
    const unsigned char *bytes = (const unsigned char *) data;
    if (!parser->encoding_decided) {
        document_parser_decide_encoding(parser, bytes, length);
        if (parser->encoding_tentative) {
            /* Seed the prescan window with this first chunk. */
            parser->prescan_bytes = budget_malloc(
                parser->budget, TILEFINCH_ENCODING_PRESCAN_BYTES);
            if (parser->prescan_bytes == NULL) {
                parser->encoding_tentative = false;
            } else {
                memcpy(parser->prescan_bytes, bytes, length);
                parser->prescan_length = length;
            }
        }
    } else if (parser->encoding_tentative) {
        document_parser_continue_prescan(parser, bytes, length);
    }
    if (parser->input_ascii) {
        for (size_t at = 0; at < length; at++) {
            if (bytes[at] >= 0x80u) {
                parser->input_ascii = false;
                break;
            }
        }
    }
    if (parser->encoding_skip != 0) {
        size_t skip = parser->encoding_skip < length
            ? parser->encoding_skip : length;
        bytes += skip;
        length -= skip;
        parser->encoding_skip -= skip;
    }
    return document_parser_feed_decoded(parser, bytes, length, false);
}

bool document_parser_end_input(DocumentParser *parser)
{
    if (parser == NULL || !parser->active || parser->failed) return false;
    if (parser->input_ended) return true;
    document_parser_release_prescan(parser);
    parser->encoding_tentative = false;
    /* A UTF-16 stream ending mid code unit decodes that unit to U+FFFD. */
    if ((parser->decoder.has_lead_byte || parser->decoder.lead_surrogate != 0)
        && !document_parser_feed_decoded(parser, NULL, 0, true)) {
        parser->failed = true;
        return false;
    }
    document_style_changed();
    BudgetAllocationOwner previous = budget_allocation_owner_enter(
        parser->budget, parser->document.allocation_owner);
    lxb_status_t status = lxb_html_document_parse_chunk_end(
        parser->document.html);
    /* EOF emits no end tag, so it closes no script (document_parser_run
       runs those); never leave the stop state installed. */
    parser->closed_script = NULL;
    if (parser->tokenizer != NULL
        && parser->tokenizer->state == document_parser_stop_state)
        parser->tokenizer->state = parser->resume_state;
    if (parser->tokenizer != NULL
        && parser->original_token_callback != NULL) {
        lxb_html_tokenizer_callback_token_done_set(
            parser->tokenizer, parser->original_token_callback,
            parser->original_token_context);
    }
    if (status == LXB_STATUS_OK) {
        /* The streaming parser is finished, but Lexbor keeps it on the
           document for later fragment parsing, together with its token
           pools and its temporary buffer sized for the page's largest
           token (megabytes on pages with large inline blocks). Release it:
           Lexbor creates a fresh parser on the first innerHTML or fragment
           parse that needs one, with token pools that start small
           (patches/lexbor-v3.0.0-compact-tokenizer-storage.patch). */
        lxb_dom_document_t *dom =
            lxb_dom_interface_document(parser->document.html);
        if (dom != NULL && dom->parser != NULL) {
            dom->parser = lxb_html_parser_unref(dom->parser);
        }
        parser->tokenizer = NULL;
    }
    budget_allocation_owner_leave(parser->budget, previous);
    if (status != LXB_STATUS_OK) {
        parser->failed = true;
        return false;
    }
    parser->input_ended = true;
    return true;
}

bool document_parser_finish(DocumentParser *parser, PocDocument *document)
{
    if (parser == NULL || document == NULL || !parser->active
        || parser->failed || !document_parser_end_input(parser)) return false;
    BudgetAllocationOwner previous = budget_allocation_owner_enter(
        parser->budget, parser->document.allocation_owner);
    bool refreshed = document_refresh(&parser->document);
    budget_allocation_owner_leave(parser->budget, previous);
    if (!refreshed) {
        parser->failed = true;
        return false;
    }
    parser->active = false;
    document_parser_pending_release(parser);
    /* No parser insertion can follow EOF. Keep the armed state for the
       committed document but return the journal's storage now. */
    bool armed = parser->document.parser_insertions.armed;
    document_parser_insertions_arm(&parser->document, false);
    parser->document.parser_insertions.armed = armed;
    *document = parser->document;
    memset(parser, 0, sizeof(*parser));
    return true;
}

bool document_parse(PocDocument *document, Budget *budget,
                    const char *html, size_t html_length, size_t chunk_size)
{
    return document_parse_with_transport_encoding(
        document, budget, html, html_length, chunk_size,
        TILEFINCH_ENCODING_NONE);
}

bool document_parse_with_transport_encoding(
    PocDocument *document, Budget *budget, const char *html,
    size_t html_length, size_t chunk_size, TilefinchEncoding transport)
{
    if (document == NULL || budget == NULL || html == NULL) {
        return false;
    }
    memset(document, 0, sizeof(*document));
    if (chunk_size == 0) return false;
    DocumentParser parser;
    if (!document_parser_begin(&parser, budget)) return false;
    (void) document_parser_set_transport_encoding(&parser, transport);

    size_t cooperated = 0;
    for (size_t offset = 0; offset < html_length; offset += chunk_size) {
        size_t length = html_length - offset;
        if (length > chunk_size) {
            length = chunk_size;
        }
        if (!document_parser_feed(&parser, html + offset, length)) {
            document_parser_abort(&parser);
            return false;
        }
        size_t fed = offset + length;
        if (fed - cooperated < DOCUMENT_PARSE_COOPERATE_BYTES) continue;
        cooperated = fed;
        if (!tilefinch_platform_cooperate("document-parse", fed)) {
            document_parser_abort(&parser);
            return false;
        }
    }
    if (!document_parser_finish(&parser, document)) {
        document_parser_abort(&parser);
        return false;
    }
    return true;
}

static bool document_refresh_content(PocDocument *document, bool title_changed)
{
    if (document == NULL || document->html == NULL
        || document->budget == NULL) return false;
#ifdef TILEFINCH_TEST_FAULTS
    tilefinch_test_faults()->document_refresh_calls++;
#endif
    BudgetAllocationOwner previous =
        document_allocation_owner_enter(document);
    DocumentStats stats = {0};
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    if (!gather_stats(root, false, false, &stats)) {
        document_allocation_owner_leave(document, previous);
        return false;
    }
    if (title_changed) {
        size_t title_length = 0;
        const lxb_char_t *title = lxb_html_document_title(document->html,
                                                          &title_length);
        if (title_length == SIZE_MAX) {
            document_allocation_owner_leave(document, previous);
            return false;
        }
        char *new_title = budget_malloc(document->budget, title_length + 1);
        if (new_title == NULL) {
            document_allocation_owner_leave(document, previous);
            return false;
        }
        if (title != NULL && title_length != 0) {
            memcpy(new_title, title, title_length);
        }
        new_title[title_length] = '\0';
        budget_free(document->budget, document->title);
        document->title = new_title;
    }
    budget_free(document->budget, document->body_text);
    document->body_text = NULL;
    document->node_count = stats.nodes;
    document->node_bound = stats.nodes;
    document->element_count = stats.elements;
    document->text_node_count = stats.text_nodes;
    document->attribute_count = stats.attributes;
    document->attribute_value_bytes = stats.attribute_value_bytes;
    document->attribute_totals_stale = false;
    document->text_bytes = stats.body_bytes;
    document->body_text_node_count = stats.body_text_nodes;
    document->body_text_length = 0;
    document->glyph_script_mask = stats.glyph_script_mask;
    document->font_text_pages = stats.font_text_pages;
    document->font_primary_page = document_primary_font_page(&stats);
    document->font_script_letters_present = stats.font_script_letters != 0;
    document->glyph_census = stats.glyph_census;
    document->glyph_census.offer_mask = 0;
    for (unsigned index = 0; index < DOCUMENT_GLYPH_SCRIPT_KINDS; index++) {
        size_t count = stats.glyph_script_counts[index];
        if (count >= DOCUMENT_GLYPH_OFFER_MINIMUM
            && count >= stats.body_bytes / DOCUMENT_GLYPH_OFFER_SHARE)
            document->glyph_census.offer_mask |= (uint16_t) (1u << index);
    }
    document->bidi_text_present = stats.bidi_text_present;
    document->bidi_markup_present = stats.bidi_markup_present;
    document->pointer_event_attributes_present =
        stats.pointer_event_attributes_present;
    document->autofocus_attribute_present =
        stats.autofocus_attribute_present;
    document->authored_constraints_present = stats.authored_constraints_present;
    document->noscript_present = stats.noscript_present;
    document->noscript_insertions_seen = document_noscript_insertions;
    document_note_connected_mutation(document);
    document_allocation_owner_leave(document, previous);
    return true;
}

bool document_refresh(PocDocument *document)
{
    return document_refresh_content(document, true);
}

bool document_refresh_restored_text(PocDocument *document)
{
    return document_refresh_content(document, false);
}

static bool document_name_is(lxb_dom_node_t *node, const char *wanted)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    size_t wanted_length = wanted == NULL ? 0 : strlen(wanted);
    return name != NULL && length == wanted_length
        && strncasecmp(name, wanted, length) == 0;
}

static lxb_dom_node_t *document_bounded_next(lxb_dom_node_t *node,
                                             lxb_dom_node_t *root,
                                             bool skip_children)
{
    if (node == NULL || root == NULL) return NULL;
    if (!skip_children && node->first_child != NULL) return node->first_child;
    while (node != root && node->next == NULL) node = node->parent;
    return node == root ? NULL : node->next;
}

bool document_may_have_noscript(PocDocument *document)
{
    if (document == NULL || document->html == NULL) return false;
    if (document->noscript_present) return true;
    /* Unknown mutation callbacks cannot prove a negative. */
    if (document->html->dom_document.mutation != &document_style_tree_callbacks)
        return true;
    if (document->noscript_insertions_seen == document_noscript_insertions)
        return false;
    /* A new insertion may belong to another tab or a detached fragment.
       Recheck once, not once per scroll or runtime tick. */
    document->noscript_insertions_seen = document_noscript_insertions;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    for (size_t i = 0; node != NULL && i < DOCUMENT_TRAVERSAL_NODE_LIMIT; i++) {
        if (document_node_is_tag(node, LXB_TAG_NOSCRIPT)) break;
        node = document_bounded_next(node, root, false);
    }
    return document->noscript_present = node != NULL;
}

static bool document_loading_only_body(lxb_dom_node_t *body)
{
    if (body == NULL) return false;
    char visible[80] = {0};
    size_t used = 0;
    lxb_dom_node_t *node = body;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        bool skip = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "script")
                || document_name_is(node, "style")
                || document_name_is(node, "template")
                || document_name_is(node, "svg"));
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            for (size_t at = 0; text != NULL && at < length; at++) {
                unsigned char character = (unsigned char) text[at];
                if (isspace(character)) character = ' ';
                if (character == ' ' && (used == 0 || visible[used - 1] == ' '))
                    continue;
                if (used + 1u >= sizeof(visible)) return false;
                visible[used++] = (char) tolower(character);
            }
        }
        node = document_bounded_next(node, body, skip);
    }
    while (used > 0 && visible[used - 1] == ' ') used--;
    visible[used] = '\0';
    return used > 0 && strstr(visible, "loading") != NULL;
}

static bool document_subtree_has_little_visible_text(lxb_dom_node_t *root,
                                                     size_t limit)
{
    if (root == NULL) return false;
    size_t visible = 0;
    bool previous_space = true;
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        bool skip = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "script")
                || document_name_is(node, "style")
                || document_name_is(node, "template")
                || document_name_is(node, "svg"));
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            for (size_t at = 0; text != NULL && at < length; at++) {
                bool space = isspace((unsigned char) text[at]) != 0;
                if (!space || !previous_space) visible++;
                previous_space = space;
                if (visible > limit) return false;
            }
        }
        node = document_bounded_next(node, root, skip);
    }
    return true;
}

static bool document_subtree_has_little_active_text(lxb_dom_node_t *root,
                                                    size_t limit)
{
    if (root == NULL) return false;
    size_t visible = 0;
    bool previous_space = true;
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        bool skip = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "script")
                || document_name_is(node, "style")
                || document_name_is(node, "template")
                || document_name_is(node, "svg")
                || document_name_is(node, "noscript"));
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            for (size_t at = 0; text != NULL && at < length; at++) {
                bool space = isspace((unsigned char) text[at]) != 0;
                if (!space || !previous_space) visible++;
                previous_space = space;
                if (visible > limit) return false;
            }
        }
        node = document_bounded_next(node, root, skip);
    }
    return true;
}

static bool document_static_shell_id(const char *id, size_t length)
{
    static const char *const ids[] = {"root", "app", "__next", "__nuxt"};
    for (size_t at = 0; at < sizeof(ids) / sizeof(ids[0]); at++) {
        size_t wanted = strlen(ids[at]);
        if (length == wanted && strncasecmp(id, ids[at], wanted) == 0)
            return true;
    }
    return false;
}

/* A failed or deliberately shed client bundle can leave a branded header and
   an otherwise empty hydration root. Fill a conventional empty root when one
   exists; a body with effectively no authored text is itself a safe fallback
   target for shells that mount without an id. Useful server-rendered content
   is never replaced by this compatibility path. */
static lxb_dom_node_t *document_static_shell_target(lxb_dom_node_t *body)
{
    if (body == NULL) return NULL;
    if (document_loading_only_body(body)) return body;
    if (!document_subtree_has_little_visible_text(body, 48u)) return NULL;
    lxb_dom_node_t *node = body;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            size_t id_length = 0;
            const char *id = document_attribute(node, "id", &id_length);
            if (id != NULL && document_static_shell_id(id, id_length)
                && document_subtree_has_little_visible_text(node, 12u)) {
                return node;
            }
        }
        node = document_bounded_next(node, body, false);
    }
    return document_subtree_has_little_visible_text(body, 12u) ? body : NULL;
}

static const char *document_meta_description(PocDocument *document,
                                             size_t *length)
{
    if (length != NULL) *length = 0;
    if (document == NULL || document->html == NULL) return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_name_is(node, "meta")) {
            size_t key_length = 0;
            const char *key = document_attribute(node, "name", &key_length);
            if (key == NULL) {
                key = document_attribute(node, "property", &key_length);
            }
            bool description = key != NULL
                && ((key_length == 11u
                     && strncasecmp(key, "description", key_length) == 0)
                    || (key_length == 14u
                        && strncasecmp(key, "og:description", key_length) == 0));
            if (description) {
                const char *content = document_attribute(
                    node, "content", length);
                if (content != NULL && length != NULL && *length >= 24u)
                    return content;
            }
        }
        node = document_bounded_next(node, root, false);
    }
    return NULL;
}

static const char *document_meta_preview_image(PocDocument *document,
                                               size_t *length)
{
    if (length != NULL) *length = 0;
    if (document == NULL || document->html == NULL) return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        size_t content_length = 0;
        const char *content = document_meta_image_content(node, &content_length);
        if (content != NULL && content_length >= 9u
            && content_length <= 512u
            && (strncasecmp(content, "https://", 8u) == 0
                || strncasecmp(content, "http://", 7u) == 0)) {
            if (length != NULL) *length = content_length;
            return content;
        }
        node = document_bounded_next(node, root, false);
    }
    if (length != NULL) *length = 0;
    return NULL;
}

static bool document_markup_append(char *output, size_t capacity,
                                   size_t *used, const char *text,
                                   size_t length, bool escape)
{
    if (output == NULL || used == NULL || text == NULL) return false;
    for (size_t at = 0; at < length; at++) {
        const char *piece = text + at;
        size_t piece_length = 1;
        if (escape) {
            if (text[at] == '&') { piece = "&amp;"; piece_length = 5; }
            else if (text[at] == '<') { piece = "&lt;"; piece_length = 4; }
            else if (text[at] == '>') { piece = "&gt;"; piece_length = 4; }
            else if (text[at] == '"') { piece = "&quot;"; piece_length = 6; }
        }
        if (piece_length > capacity - *used - 1u) return false;
        memcpy(output + *used, piece, piece_length);
        *used += piece_length;
    }
    output[*used] = '\0';
    return true;
}

typedef struct {
    const char *href;
    size_t href_length;
    char label[48];
    size_t label_length;
} DocumentStaticNavigationLink;

static bool document_node_is_within_named(lxb_dom_node_t *node,
                                          const char *name,
                                          lxb_dom_node_t **ancestor)
{
    for (size_t depth = 0; node != NULL && depth < 12u;
         depth++, node = node->parent) {
        if (!document_name_is(node, name)) continue;
        if (ancestor != NULL) *ancestor = node;
        return true;
    }
    return false;
}

static size_t document_static_link_label(lxb_dom_node_t *anchor,
                                         char *output, size_t capacity)
{
    if (anchor == NULL || output == NULL || capacity < 2u) return 0;
    size_t used = 0;
    lxb_dom_node_t *node = anchor;
    for (size_t visited = 0; node != NULL && visited < 96u; visited++) {
        bool skip = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "script")
                || document_name_is(node, "style")
                || document_name_is(node, "svg"));
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            for (size_t at = 0; text != NULL && at < length; at++) {
                unsigned char character = (unsigned char) text[at];
                if (isspace(character)) character = ' ';
                if (character == ' '
                    && (used == 0 || output[used - 1] == ' ')) continue;
                if (used + 1u >= capacity) break;
                output[used++] = (char) character;
            }
        }
        node = document_bounded_next(node, anchor, skip);
    }
    while (used > 0 && output[used - 1] == ' ') used--;
    if (used == 0) {
        static const char *const label_attributes[] = {
            "aria-label", "title"
        };
        for (size_t at = 0;
             at < sizeof(label_attributes) / sizeof(label_attributes[0]);
             at++) {
            size_t length = 0;
            const char *label = document_attribute(
                anchor, label_attributes[at], &length);
            if (label == NULL || length == 0) continue;
            if (length >= capacity) length = capacity - 1u;
            memcpy(output, label, length);
            used = length;
            break;
        }
    }
    if (used == 0) {
        lxb_dom_node_t *descendant = anchor->first_child;
        for (size_t visited = 0;
             descendant != NULL && visited < 32u; visited++) {
            if (descendant->type == LXB_DOM_NODE_TYPE_ELEMENT
                && document_name_is(descendant, "img")) {
                size_t length = 0;
                const char *alt = document_attribute(
                    descendant, "alt", &length);
                if (alt != NULL && length != 0) {
                    if (length >= capacity) length = capacity - 1u;
                    memcpy(output, alt, length);
                    used = length;
                    break;
                }
            }
            descendant = document_bounded_next(descendant, anchor, false);
        }
    }
    output[used] = '\0';
    return used;
}

static bool document_static_navigation_duplicate(
    const DocumentStaticNavigationLink *links, size_t count,
    const char *href, size_t href_length)
{
    for (size_t at = 0; at < count; at++) {
        if (links[at].href_length == href_length
            && memcmp(links[at].href, href, href_length) == 0) return true;
    }
    return false;
}

/* Author children may still be wrapped by a live realm: `replace` (when
   given) lets its bridge retire or keep them instead of freeing them here. */
static bool document_replace_author_children(
    PocDocument *document, lxb_dom_node_t *element,
    const char *markup, size_t length,
    DocumentInnerHtmlReplaceCallback replace, void *replace_opaque)
{
    return replace != NULL
        ? replace(replace_opaque, document, element, markup, length)
        : document_set_element_inner_html(document, element, markup, length);
}

/* Some server-rendered mobile headers leave an empty hydration placeholder
   while retaining a complete desktop navigation in the same header.  When
   page script was deliberately shed, turn that authored navigation into a
   small disclosure rather than inventing destinations or leaving a dead
   blank.  The scan, output, and number of copied links are all fixed-size. */
static bool document_install_static_navigation_fallback(
    PocDocument *document, DocumentInnerHtmlReplaceCallback replace,
    void *replace_opaque)
{
    if (document == NULL || document->html == NULL) return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *placeholder = NULL;
    lxb_dom_node_t *header = NULL;
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        lxb_dom_node_t *candidate_header = NULL;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_name_is(node, "noscript")
            && node->first_child == NULL
            && document_node_is_within_named(node, "header",
                                             &candidate_header)) {
            placeholder = node;
            header = candidate_header;
            break;
        }
        node = document_bounded_next(node, root, false);
    }
    if (placeholder == NULL || header == NULL) return false;

    DocumentStaticNavigationLink links[6] = {0};
    size_t link_count = 0;
    node = header;
    for (size_t visited = 0; node != NULL && visited < 384u
         && link_count < sizeof(links) / sizeof(links[0]); visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_name_is(node, "a")) {
            size_t href_length = 0;
            const char *href = document_attribute(node, "href", &href_length);
            size_t label_length = document_static_link_label(
                node, links[link_count].label,
                sizeof(links[link_count].label));
            if (href != NULL && href_length != 0u && label_length > 1u
                && href[0] != '#'
                && !document_static_navigation_duplicate(
                    links, link_count, href, href_length)) {
                links[link_count].href = href;
                links[link_count].href_length = href_length;
                links[link_count].label_length = label_length;
                link_count++;
            }
        }
        node = document_bounded_next(node, header, false);
    }
    if (link_count < 3u) return false;

    const size_t capacity = 1536u;
    char *markup = budget_malloc(document->budget, capacity);
    if (markup == NULL) return false;
    size_t used = 0;
#define APPEND_NAV_LITERAL(value) \
    document_markup_append(markup, capacity, &used, \
                           (value), sizeof(value) - 1u, false)
    bool valid = APPEND_NAV_LITERAL(
        "<details style=\"position:relative;font:16px sans-serif\">"
        "<summary aria-label=\"Menu\" style=\"font-size:26px;line-height:32px;"
        "width:36px\">&#59136;</summary><nav style=\"position:absolute;"
        "left:0;top:36px;width:190px;padding:8px;background:#fff;"
        "border:1px solid #c8ced5;border-radius:10px;z-index:20\">");
    for (size_t at = 0; valid && at < link_count; at++) {
        valid = APPEND_NAV_LITERAL(
                    "<a style=\"display:block;padding:7px;color:#111;\" href=\"")
            && document_markup_append(markup, capacity, &used,
                                      links[at].href,
                                      links[at].href_length, true)
            && APPEND_NAV_LITERAL("\">")
            && document_markup_append(markup, capacity, &used,
                                      links[at].label,
                                      links[at].label_length, true)
            && APPEND_NAV_LITERAL("</a>");
    }
    valid = valid && APPEND_NAV_LITERAL("</nav></details>");
#undef APPEND_NAV_LITERAL
    /* A scripting-aware UA hides <noscript> itself. Replace its immediate
       wrapper when one exists so the fallback remains visible even though
       the document did attempt scripts. */
    lxb_dom_node_t *target = placeholder;
    if (placeholder->parent != NULL
        && placeholder->parent->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        target = placeholder->parent;
    }
    bool changed = valid
        && document_replace_author_children(
               document, target, markup, used, replace, replace_opaque);
    budget_free(document->budget, markup);
    return changed;
}

static bool document_attribute_has_token(lxb_dom_node_t *node,
                                         const char *name,
                                         const char *wanted)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    size_t wanted_length = wanted == NULL ? 0u : strlen(wanted);
    if (value == NULL || wanted_length == 0u) return false;
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) value[at])) at++;
        size_t start = at;
        while (at < length && !isspace((unsigned char) value[at])) at++;
        if (at - start == wanted_length
            && strncasecmp(value + start, wanted, wanted_length) == 0) {
            return true;
        }
    }
    return false;
}

static bool document_attribute_contains(lxb_dom_node_t *node,
                                        const char *name,
                                        const char *wanted)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    size_t wanted_length = wanted == NULL ? 0u : strlen(wanted);
    if (value == NULL || wanted_length == 0u || wanted_length > length) {
        return false;
    }
    for (size_t at = 0; at <= length - wanted_length; at++) {
        if (strncasecmp(value + at, wanted, wanted_length) == 0) return true;
    }
    return false;
}

/* Whether the page shows a top bar of its own: a header with content, or
   navigation ahead of its main content (a bar that comes after it is a
   bottom or side bar). */
static bool document_has_authored_banner(lxb_dom_node_t *body)
{
    if (body == NULL) return false;
    lxb_dom_node_t *node = body;
    bool main_seen = false;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        bool banner = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "header")
                || document_attribute_has_token(node, "role", "banner"));
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && !main_seen) {
            main_seen = document_name_is(node, "main")
                || document_name_is(node, "h1")
                || document_attribute_has_token(node, "role", "main");
            banner = banner || document_name_is(node, "nav")
                || document_attribute_has_token(node, "role", "navigation");
        }
        if (banner
            && !document_subtree_has_little_active_text(node, 3u)) {
            return true;
        }
        if (banner) {
            lxb_dom_node_t *child = node;
            for (size_t nested = 0;
                 child != NULL && nested < 96u; nested++) {
                if (child->type == LXB_DOM_NODE_TYPE_ELEMENT
                    && document_name_is(child, "a")) return true;
                child = document_bounded_next(child, node, false);
            }
        }
        node = document_bounded_next(node, body, false);
    }
    return false;
}

static const char *document_app_name(PocDocument *document, size_t *length,
                                     bool *app_shell)
{
    if (length != NULL) *length = 0;
    if (app_shell != NULL) *app_shell = false;
    if (document == NULL || document->html == NULL) return NULL;
    const char *name = NULL;
    size_t name_length = 0;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 768u; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_name_is(node, "link")
            && document_attribute_has_token(node, "rel", "manifest")) {
            if (app_shell != NULL) *app_shell = true;
        } else if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
                   && document_name_is(node, "meta")) {
            size_t key_length = 0;
            const char *key = document_attribute(node, "name", &key_length);
            if (key == NULL) {
                key = document_attribute(node, "property", &key_length);
            }
            bool application_name = key != NULL
                && ((key_length == 16u
                     && strncasecmp(key, "application-name", key_length) == 0)
                    || (key_length == 25u
                        && strncasecmp(key, "apple-mobile-web-app-title",
                                       key_length) == 0)
                    || (key_length == 12u
                        && strncasecmp(key, "og:site_name", key_length) == 0));
            if (application_name) {
                size_t content_length = 0;
                const char *content = document_attribute(
                    node, "content", &content_length);
                if (content != NULL && content_length != 0u
                    && name == NULL) {
                    name = content;
                    name_length = content_length;
                }
                if (app_shell != NULL) *app_shell = true;
            }
        }
        node = document_bounded_next(node, root, false);
    }
    if (name == NULL && document->title != NULL
        && app_shell != NULL && *app_shell) {
        name = document->title;
        name_length = strlen(name);
    }
    if (name_length > 48u) name_length = 48u;
    if (length != NULL) *length = name_length;
    return name;
}

/* A client-rendered application can retain useful navigation and identity
   metadata while leaving its top bar entirely to a shed external bundle.
   Recover one compact, ordinary-flow header from that authored information.
   The evidence gates avoid adding browser-invented chrome to content pages;
   no destination is guessed and no new resource is fetched. */
static bool document_install_recovered_app_header(PocDocument *document)
{
    lxb_dom_node_t *body = document_body_node(document);
    bool authored_banner = document_has_authored_banner(body);
    if (body == NULL || authored_banner) return false;

    size_t name_length = 0;
    bool app_shell = false;
    const char *name = document_app_name(document, &name_length, &app_shell);
    if (!app_shell || name == NULL || name_length < 2u) return false;

    DocumentStaticNavigationLink links[6] = {0};
    size_t link_count = 0;
    lxb_dom_node_t *node = body;
    for (size_t visited = 0; node != NULL && visited < 1024u
         && link_count < sizeof(links) / sizeof(links[0]); visited++) {
        bool navigation = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "nav")
                || document_attribute_has_token(node, "role", "navigation")
                || document_attribute_contains(
                    node, "aria-label", "navigation")
                || document_attribute_contains(
                    node, "data-testid", "navigation"));
        if (navigation) {
            lxb_dom_node_t *candidate = node;
            for (size_t nested = 0; candidate != NULL && nested < 384u
                 && link_count < sizeof(links) / sizeof(links[0]); nested++) {
                if (candidate->type == LXB_DOM_NODE_TYPE_ELEMENT
                    && document_name_is(candidate, "a")) {
                    size_t href_length = 0;
                    const char *href = document_attribute(
                        candidate, "href", &href_length);
                    size_t label_length = document_static_link_label(
                        candidate, links[link_count].label,
                        sizeof(links[link_count].label));
                    if (href != NULL && href_length != 0u
                        && href[0] != '#' && label_length > 1u
                        && !document_static_navigation_duplicate(
                            links, link_count, href, href_length)) {
                        links[link_count].href = href;
                        links[link_count].href_length = href_length;
                        links[link_count].label_length = label_length;
                        link_count++;
                    }
                }
                candidate = document_bounded_next(candidate, node, false);
            }
            if (link_count >= 2u) break;
            link_count = 0;
        }
        node = document_bounded_next(node, body, false);
    }
    if (link_count < 2u) return false;

    const size_t capacity = 1792u;
    char *markup = budget_malloc(document->budget, capacity);
    if (markup == NULL) return false;
    size_t used = 0;
#define APPEND_APP_LITERAL(value) \
    document_markup_append(markup, capacity, &used, \
                           (value), sizeof(value) - 1u, false)
    bool valid = APPEND_APP_LITERAL(
        "<span style=\"display:block;flex:1 1 auto;min-width:0;"
        "max-width:320px;color:#111;font-weight:700;white-space:nowrap;"
        "overflow:hidden;text-overflow:ellipsis\">");
    valid = valid && document_markup_append(
        markup, capacity, &used, name, name_length, true);
    valid = valid && APPEND_APP_LITERAL(
        "</span><details style=\"position:relative;margin-left:12px\">");
    valid = valid && APPEND_APP_LITERAL(
            "<summary style=\"padding:7px 10px;border:1px solid #aeb6c2;"
            "border-radius:8px;color:#111\">Menu</summary>"
            "<nav style=\"position:absolute;right:0;top:38px;width:190px;"
            "padding:8px;background:#fff;border:1px solid #c8ced5;"
            "border-radius:10px;z-index:20\">");
    for (size_t at = 0; valid && at < link_count; at++) {
        valid = APPEND_APP_LITERAL(
                    "<a style=\"display:block;padding:7px;color:#111\" href=\"")
            && document_markup_append(markup, capacity, &used,
                                      links[at].href,
                                      links[at].href_length, true)
            && APPEND_APP_LITERAL("\">")
            && document_markup_append(markup, capacity, &used,
                                      links[at].label,
                                      links[at].label_length, true)
            && APPEND_APP_LITERAL("</a>");
    }
    valid = valid && APPEND_APP_LITERAL("</nav></details>");
#undef APPEND_APP_LITERAL

    BudgetAllocationOwner previous = document_allocation_owner_enter(document);
    static const lxb_char_t header_name[] = "header";
    lxb_dom_element_t *element = valid
        ? lxb_dom_document_create_element(
              &document->html->dom_document, header_name,
              sizeof(header_name) - 1u, NULL)
        : NULL;
    lxb_dom_node_t *header = element == NULL
        ? NULL : lxb_dom_interface_node(element);
    size_t body_style_length = 0;
    const char *body_style = document_attribute(
        body, "style", &body_style_length);
    char recovered_body_style[640];
    size_t recovered_body_style_length = 0;
    bool body_style_fits = body_style == NULL || body_style_length == 0u
        || body_style_length < sizeof(recovered_body_style) - 24u;
    if (body_style_fits && body_style != NULL && body_style_length != 0u) {
        memcpy(recovered_body_style, body_style, body_style_length);
        recovered_body_style_length = body_style_length;
        if (recovered_body_style[recovered_body_style_length - 1u] != ';') {
            recovered_body_style[recovered_body_style_length++] = ';';
        }
    }
    static const char reserved_top[] = "padding-top:48px";
    memcpy(recovered_body_style + recovered_body_style_length,
           reserved_top, sizeof(reserved_top) - 1u);
    recovered_body_style_length += sizeof(reserved_top) - 1u;
    recovered_body_style[recovered_body_style_length] = '\0';
    bool changed = body_style_fits && header != NULL
        && lxb_dom_element_set_attribute(
               element, (const lxb_char_t *) "style", 5u,
               (const lxb_char_t *)
                   "position:fixed;left:0;top:0;width:100%;height:48px;"
                   "display:flex;align-items:center;"
                   "justify-content:space-between;padding:0 16px;"
                   "border-bottom:1px solid #d8dee8;background:#fff;"
                   "font:15px sans-serif;box-sizing:border-box;z-index:30",
               sizeof("position:fixed;left:0;top:0;width:100%;height:48px;"
                      "display:flex;align-items:center;"
                      "justify-content:space-between;padding:0 16px;"
                      "border-bottom:1px solid #d8dee8;background:#fff;"
                      "font:15px sans-serif;box-sizing:border-box;z-index:30")
                   - 1u)
               != NULL
        && document_set_element_inner_html(document, header, markup, used)
        && (body->first_child == NULL
            ? lxb_dom_node_append_child(body, header) == LXB_DOM_EXCEPTION_OK
            : lxb_dom_node_insert_before_spec(
                  body, header, body->first_child) == LXB_DOM_EXCEPTION_OK)
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(body),
               (const lxb_char_t *) "style", 5u,
               (const lxb_char_t *) recovered_body_style,
               recovered_body_style_length) != NULL;
    if (!changed && header != NULL) {
        if (header->parent != NULL) lxb_dom_node_remove(header);
        lxb_dom_node_destroy_deep(header);
    }
    document_allocation_owner_leave(document, previous);
    budget_free(document->budget, markup);
    return changed;
}

/* If the bounded script pipeline could not start, a scripting parse can
   leave the page's authored <noscript> fallback as one raw-text node. On an
   otherwise empty shell, parse that bounded fragment exactly as a no-script
   user agent would. This is content-shaped recovery: useful active body text
   always wins, and script-bearing fallback markup is rejected. */
static bool document_install_static_noscript_fallback(
    PocDocument *document, DocumentInnerHtmlReplaceCallback replace,
    void *replace_opaque)
{
    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL
        || !document_subtree_has_little_active_text(body, 16u)) return false;
    lxb_dom_node_t *node = body;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_name_is(node, "noscript")
            && node->first_child != NULL
            && node->first_child->type == LXB_DOM_NODE_TYPE_TEXT
            && node->first_child->next == NULL) {
            size_t length = 0;
            const char *markup = document_text_data(node->first_child, &length);
            if (markup == NULL || length < 24u || length > 4096u) return false;
            size_t visible = 0;
            bool contains_script = false;
            for (size_t at = 0; at < length; at++) {
                if (!isspace((unsigned char) markup[at])) visible++;
                static const char script_open[] = "<script";
                if (at + sizeof(script_open) - 1u <= length
                    && strncasecmp(markup + at, script_open,
                                   sizeof(script_open) - 1u) == 0) {
                    contains_script = true;
                    break;
                }
            }
            return visible >= 24u && !contains_script
                && document_replace_author_children(
                       document, body, markup, length,
                       replace, replace_opaque)
                && document_refresh(document);
        }
        node = document_bounded_next(node, body, false);
    }
    return false;
}

bool document_install_static_shell_fallback(
    PocDocument *document, DocumentInnerHtmlReplaceCallback replace,
    void *replace_opaque)
{
    if (document_install_static_noscript_fallback(
            document, replace, replace_opaque)) return true;
    lxb_dom_node_t *body = document_body_node(document);
    lxb_dom_node_t *target = document_static_shell_target(body);
    size_t description_length = 0;
    const char *description = document_meta_description(
        document, &description_length);
    if (body == NULL || target == NULL || description == NULL) {
        bool navigation_changed =
            document_install_static_navigation_fallback(
                document, replace, replace_opaque);
        bool app_header_changed = navigation_changed ? false
            : document_install_recovered_app_header(document);
        return (navigation_changed || app_header_changed)
            && document_refresh(document);
    }
    if (description_length > 320u) description_length = 320u;
    size_t title_length = document->title == NULL
        ? 0 : strlen(document->title);
    if (title_length > 96u) title_length = 96u;
    size_t image_length = 0;
    const char *image = document_meta_preview_image(document, &image_length);

    const size_t capacity = 2048u;
    char *markup = budget_malloc(document->budget, capacity);
    if (markup == NULL) return false;
    size_t used = 0;
#define APPEND_LITERAL(value) \
    document_markup_append(markup, capacity, &used, \
                           (value), sizeof(value) - 1u, false)
    bool valid = APPEND_LITERAL(
        "<main style=\"max-width:420px;margin:28px auto;padding:22px;"
        "font:16px sans-serif;line-height:1.45;background:#fff;"
        "color:#1f2937;border:1px solid #d8dee8;border-radius:14px\">")
        && (image == NULL
            || (APPEND_LITERAL(
                    "<img id=\"tilefinch-static-preview\" alt=\"\" "
                    "style=\"display:block;max-width:160px;"
                    "max-height:96px;margin:0 auto 14px\" src=\"")
                && document_markup_append(markup, capacity, &used,
                                          image, image_length, true)
                && APPEND_LITERAL("\">")))
        && (title_length == 0
            || (APPEND_LITERAL("<h1 style=\"font-size:24px;margin:0 0 14px\">")
                && document_markup_append(markup, capacity, &used,
                                          document->title, title_length, true)
                && APPEND_LITERAL("</h1>")))
        && APPEND_LITERAL("<p>")
        && document_markup_append(markup, capacity, &used,
                                  description, description_length, true)
        && APPEND_LITERAL("</p><p style=\"color:#5f6875;font-size:13px\">"
                          "The interactive page could not start, so its "
                          "published summary is shown instead.</p></main>");
#undef APPEND_LITERAL
    bool changed = valid
        && document_replace_author_children(
               document, target, markup, used, replace, replace_opaque)
        && document_refresh(document);
    budget_free(document->budget, markup);
    return changed;
}

void document_note_connected_mutation(PocDocument *document)
{
    if (document == NULL) return;
    document->content_generation++;
    if (document->content_generation == 0) document->content_generation = 1;
}

void document_note_attribute_mutation(PocDocument *document,
                                      const char *name, size_t length)
{
    if (document == NULL) return;
    document->attribute_totals_stale = true;
    if (name == NULL) return;
    /* Case-insensitive, so a flag is never missed; a removed attribute
       keeps its flag until the next full refresh, which is conservative. */
    if ((length >= 7u && strncasecmp(name, "onmouse", 7u) == 0)
        || (length >= 9u && strncasecmp(name, "onpointer", 9u) == 0))
        document->pointer_event_attributes_present = true;
    if (length == 9u && strncasecmp(name, "autofocus", 9u) == 0)
        document->autofocus_attribute_present = true;
    if (length == 3u && strncasecmp(name, "dir", 3u) == 0)
        document->bidi_markup_present = true;
}

static bool text_is_ascii(const char *text, size_t length)
{
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char) text[i] >= 128) return false;
    return true;
}

bool document_text_change_is_ascii(lxb_dom_node_t *node,
                                   const char *text, size_t length)
{
    size_t old_length = 0;
    const char *old = document_text_data(node, &old_length);
    return text_is_ascii(old, old_length) && text_is_ascii(text, length);
}

bool document_note_text_mutation(PocDocument *document,
                                 const lxb_dom_node_t *node,
                                 size_t old_length, size_t new_length,
                                 bool ascii_change)
{
    if (document == NULL || document->html == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_TEXT) return false;
    bool in_body = false, hidden = false, connected = false;
    const lxb_dom_node_t *doc_root = lxb_dom_interface_node(document->html);
    for (const lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent) {
        if (at == doc_root) {
            connected = true;
            break;
        }
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (at->local_name == LXB_TAG_TITLE) return false;
        if (at->local_name == LXB_TAG_BODY) in_body = true;
        if (stats_hidden_container(at)) hidden = true;
    }
    if (!connected) return true;
    if (in_body && !hidden) {
        /* Samples and majority votes cannot be subtracted. Even an ASCII
           length change can move a mixed page across a share threshold,
           and clearing a node can remove the last Latin page bit. */
        if (!ascii_change || (old_length != new_length &&
            (!new_length || document->glyph_script_mask ||
             document->font_script_letters_present))) return false;
        if (document->body_text != NULL && document->budget != NULL) {
            BudgetAllocationOwner previous =
                document_allocation_owner_enter(document);
            budget_free(document->budget, document->body_text);
            document_allocation_owner_leave(document, previous);
            document->body_text = NULL;
            document->body_text_length = 0;
        }
        if (new_length >= old_length) {
            size_t delta = new_length - old_length;
            if (delta <= SIZE_MAX - document->text_bytes)
                document->text_bytes += delta;
        } else {
            size_t delta = old_length - new_length;
            document->text_bytes = document->text_bytes >= delta
                ? document->text_bytes - delta : 0;
        }
        if (new_length) document->font_text_pages |= UINT64_C(1);
    }
    document_note_connected_mutation(document);
    return true;
}

void document_refresh_attribute_totals(PocDocument *document)
{
    if (document == NULL || !document->attribute_totals_stale
        || document->html == NULL) return;
    DocumentStats stats = {0};
    if (!gather_stats(lxb_dom_interface_node(document->html), false, false,
                      &stats)) return;
    document->attribute_count = stats.attributes;
    document->attribute_value_bytes = stats.attribute_value_bytes;
    document->attribute_totals_stale = false;
}

bool document_set_element_inner_html(PocDocument *document,
                                     lxb_dom_node_t *element,
                                     const char *html, size_t length)
{
    if (document == NULL || document->html == NULL || element == NULL
        || element->type != LXB_DOM_NODE_TYPE_ELEMENT
        || (html == NULL && length != 0)
        || element->owner_document != &document->html->dom_document) {
        return false;
    }

    /* Engine-owned form state (and parser form-owner links into a replaced
       <form>) must not outlive the children Lexbor is about to destroy. */
    for (lxb_dom_node_t *child = element->first_child; child != NULL;
         child = child->next) {
        if (!document_control_state_discard_subtree(document, child)) {
            return false;
        }
    }

    lxb_dom_document_t *dom = &document->html->dom_document;
    lxb_html_parser_t *streaming_parser = dom->parser;
    /* A streaming parser that failed (a script may still run until its
       page is abandoned) is kept out of the fragment parse too: Lexbor
       would clean and reuse it under the document's DocumentParser. */
    lxb_html_parser_state_t streaming_state = streaming_parser == NULL
        ? LXB_HTML_PARSER_STATE_BEGIN
        : lxb_html_parser_state(streaming_parser);
    bool parser_active = streaming_state == LXB_HTML_PARSER_STATE_PROCESS
        || streaming_state == LXB_HTML_PARSER_STATE_ERROR;
    if (parser_active) dom->parser = NULL;

    bool updated = lxb_html_element_inner_html_set(
        lxb_html_interface_element(element),
        (const lxb_char_t *) (html == NULL ? "" : html), length) != NULL;

    if (parser_active) {
        lxb_html_parser_t *fragment_parser = dom->parser;
        dom->parser = streaming_parser;
        lxb_html_parser_destroy(fragment_parser);
    }
    return updated;
}

bool document_insert_markup_after(PocDocument *document,
                                  lxb_dom_node_t *after,
                                  const char *markup, size_t length)
{
    lxb_dom_node_t *parent = after == NULL ? NULL : after->parent;
    if (document == NULL || document->html == NULL || parent == NULL
        || parent->type != LXB_DOM_NODE_TYPE_ELEMENT
        || (markup == NULL && length != 0)) return false;
    size_t name_length = 0;
    const char *name = document_element_name(parent, &name_length);
    lxb_dom_element_t *container = name == NULL ? NULL
        : lxb_dom_document_create_element(
              &document->html->dom_document, (const lxb_char_t *) name,
              name_length, NULL);
    lxb_dom_node_t *holder = container == NULL ? NULL
        : lxb_dom_interface_node(container);
    if (holder != NULL
        && (parent->ns == LXB_NS_SVG || parent->ns == LXB_NS_MATH))
        holder->ns = parent->ns;
    bool parsed = holder != NULL
        && document_set_element_inner_html(
               document, holder, markup == NULL ? "" : markup, length);
    lxb_dom_node_t *before = after->next;
    while (parsed && holder->first_child != NULL) {
        lxb_dom_node_t *child = holder->first_child;
        lxb_dom_node_remove(child);
        if (before != NULL) lxb_dom_node_insert_before(before, child);
        else lxb_dom_node_insert_child(parent, child);
    }
    if (holder != NULL) lxb_dom_node_destroy_deep(holder);
    if (parsed) {
        document->parser_writes++;
        document_style_changed();
    }
    return parsed;
}

typedef struct {
    DocumentBodySnapshot *snapshot;
    bool failed;
} DocumentBodySnapshotWriter;

static bool document_snapshot_is_action(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    if (document_name_is(node, "button") || document_name_is(node, "input")
        || document_name_is(node, "select")
        || document_name_is(node, "textarea")
        || document_name_is(node, "form")) return true;
    if (!document_name_is(node, "a")) return false;
    size_t href_length = 0;
    const char *href = document_attribute(node, "href", &href_length);
    return href != NULL && href_length != 0;
}

static DocumentVisibleContent document_body_content(
    const PocDocument *document, size_t node_limit, bool inspect_text)
{
    DocumentVisibleContent content = {0};
    lxb_dom_node_t *root = document == NULL ? NULL
        : document_body_node(document);
    bool previous_space = true;
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < node_limit;
         visited++) {
        bool skip = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_name_is(node, "script")
                || document_name_is(node, "style")
                || document_name_is(node, "template")
                || document_name_is(node, "svg")
                || document_name_is(node, "noscript"));
        if (inspect_text && node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
#ifdef TILEFINCH_TEST_FAULTS
            tilefinch_test_faults()->document_body_text_bytes_inspected += length;
#endif
            for (size_t at = 0; text != NULL && at < length; at++) {
                bool space = isspace((unsigned char) text[at]) != 0;
                if (!space && content.text_bytes != SIZE_MAX)
                    content.text_bytes++;
                if ((!space || !previous_space)
                    && content.collapsed_text_bytes != SIZE_MAX)
                    content.collapsed_text_bytes++;
                previous_space = space;
            }
        }
        if (document_snapshot_is_action(node)
            && content.action_count != SIZE_MAX) {
            content.action_count++;
        }
        node = document_bounded_next(node, root, skip);
    }
    content.truncated = node != NULL;
    return content;
}

DocumentVisibleContent document_body_visible_content(
    const PocDocument *document, size_t node_limit)
{
    return document_body_content(document, node_limit, true);
}

size_t document_body_action_count(const PocDocument *document)
{
    /* Parser checkpoints only need controls. Reuse the traversal and skip
       predicates, without rescanning retained prose after each small append. */
    return document_body_content(
        document, DOCUMENT_SNAPSHOT_VISIT_LIMIT, false).action_count;
}

static lxb_status_t document_body_snapshot_receive(
    const lxb_char_t *data, size_t length, void *opaque)
{
    DocumentBodySnapshotWriter *writer = opaque;
    DocumentBodySnapshot *snapshot = writer == NULL ? NULL : writer->snapshot;
    if (snapshot == NULL || snapshot->budget == NULL || writer->failed
        || snapshot->length > DOCUMENT_BODY_SNAPSHOT_LIMIT
        || length > DOCUMENT_BODY_SNAPSHOT_LIMIT - snapshot->length) {
        if (writer != NULL) writer->failed = true;
        return LXB_STATUS_ERROR;
    }
    size_t needed = snapshot->length + length + 1u;
    if (needed > snapshot->capacity) {
        size_t capacity = snapshot->capacity == 0 ? 4096u
            : snapshot->capacity;
        while (capacity < needed) {
            if (capacity >= DOCUMENT_BODY_SNAPSHOT_LIMIT / 2u) {
                /* The serialized payload may occupy the entire public bound.
                   Keep one separately-accounted byte for its terminator. */
                capacity = DOCUMENT_BODY_SNAPSHOT_CAPACITY;
                break;
            }
            capacity *= 2u;
        }
        char *resized = budget_realloc(
            snapshot->budget, snapshot->markup, capacity);
        if (resized == NULL) {
            writer->failed = true;
            return LXB_STATUS_ERROR_MEMORY_ALLOCATION;
        }
        snapshot->markup = resized;
        snapshot->capacity = capacity;
    }
    memcpy(snapshot->markup + snapshot->length, data, length);
    snapshot->length += length;
    snapshot->markup[snapshot->length] = '\0';
    return LXB_STATUS_OK;
}

static void document_body_snapshot_send(DocumentBodySnapshotWriter *writer,
                                        const char *data, size_t length)
{
    if (!writer->failed && length != 0
        && document_body_snapshot_receive(
               (const lxb_char_t *) data, length, writer) != LXB_STATUS_OK)
        writer->failed = true;
}

/* The body's markup with every <script> element left out (template
   contents are inert and kept whole). A script-free copy fits pages whose
   body carries a large data or app script, and is all a page restored
   without its realm can use. */
static void document_body_snapshot_write_without_scripts(
    lxb_dom_node_t *body, DocumentBodySnapshotWriter *writer)
{
    lxb_dom_node_t *node = body->first_child;
    while (node != NULL && !writer->failed) {
        bool element = node->type == LXB_DOM_NODE_TYPE_ELEMENT;
        bool descend = false;
        if (element && document_name_is(node, "script")) {
            /* Left out with its contents. */
        } else if (!element || document_name_is(node, "template")) {
            if (lxb_html_serialize_tree_cb(
                    node, document_body_snapshot_receive, writer)
                != LXB_STATUS_OK) writer->failed = true;
        } else {
            if (lxb_html_serialize_cb(
                    node, document_body_snapshot_receive, writer)
                != LXB_STATUS_OK) {
                writer->failed = true;
                break;
            }
            if (!lxb_html_node_is_void(node)) {
                if (node->first_child != NULL) {
                    descend = true;
                } else {
                    size_t length = 0;
                    const lxb_char_t *name = lxb_dom_element_qualified_name(
                        lxb_dom_interface_element(node), &length);
                    document_body_snapshot_send(writer, "</", 2);
                    document_body_snapshot_send(
                        writer, (const char *) name, name == NULL ? 0 : length);
                    document_body_snapshot_send(writer, ">", 1);
                }
            }
        }
        if (descend) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node->next == NULL && !writer->failed) {
            node = node->parent;
            if (node == NULL || node == body) return;
            size_t length = 0;
            const lxb_char_t *name = lxb_dom_element_qualified_name(
                lxb_dom_interface_element(node), &length);
            document_body_snapshot_send(writer, "</", 2);
            document_body_snapshot_send(
                writer, (const char *) name, name == NULL ? 0 : length);
            document_body_snapshot_send(writer, ">", 1);
        }
        if (node != NULL) node = node->next;
    }
}

static bool document_body_snapshot_capture_markup(
    PocDocument *document, DocumentBodySnapshot *snapshot,
    bool without_scripts)
{
    if (snapshot == NULL) return false;
    *snapshot = (DocumentBodySnapshot) {0};
    lxb_dom_node_t *body = document_body_node(document);
    DocumentVisibleContent content = document_body_visible_content(
        document, DOCUMENT_SNAPSHOT_VISIT_LIMIT);
    if (document == NULL || document->budget == NULL || body == NULL
        || (content.collapsed_text_bytes < 128u
            && content.action_count == 0u)) return false;
    snapshot->budget = document->budget;
    snapshot->source_text_bytes = content.collapsed_text_bytes;
    snapshot->source_action_count = content.action_count;
    DocumentBodySnapshotWriter writer = {.snapshot = snapshot};
    if (without_scripts) {
        document_body_snapshot_write_without_scripts(body, &writer);
    } else {
        for (lxb_dom_node_t *child = body->first_child;
             child != NULL && !writer.failed; child = child->next) {
            if (lxb_html_serialize_tree_cb(
                    child, document_body_snapshot_receive, &writer)
                != LXB_STATUS_OK) writer.failed = true;
        }
    }
    if (writer.failed || snapshot->length == 0) {
        document_body_snapshot_destroy(snapshot);
        return false;
    }
    return true;
}

bool document_body_snapshot_capture(PocDocument *document,
                                    DocumentBodySnapshot *snapshot)
{
    return document_body_snapshot_capture_markup(document, snapshot, false);
}

bool document_body_snapshot_capture_without_scripts(
    PocDocument *document, DocumentBodySnapshot *snapshot)
{
    return document_body_snapshot_capture_markup(document, snapshot, true);
}

bool document_body_snapshot_restore_if_degraded(
    PocDocument *document, const DocumentBodySnapshot *snapshot,
    DocumentBodySnapshotReplaceCallback replace, void *replace_opaque)
{
    if (document == NULL || snapshot == NULL || snapshot->markup == NULL
        || snapshot->length == 0
        || (snapshot->source_text_bytes < 128u
            && snapshot->source_action_count == 0u)
        || !document_refresh(document)) return false;
    DocumentVisibleContent retained = document_body_visible_content(
        document, DOCUMENT_SNAPSHOT_VISIT_LIMIT);
    bool text_degraded = retained.collapsed_text_bytes
        < snapshot->source_text_bytes / 3u;
    /* Hydration failures often leave the server prose in place while
       replacing its only usable form/link with an inert application shell.
       The snapshot census already records semantic actions so treat their
       complete disappearance as degradation independently of text.  Keep the
       predicate conservative: a page retaining any action is not rolled back
       merely because normal author behavior changed the action count. */
    bool actions_degraded = snapshot->source_action_count != 0u
        && retained.action_count == 0u;
    if (!text_degraded && !actions_degraded) {
        return false;
    }
    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL) return false;
    bool restored = false;
    if (replace != NULL) {
        restored = replace(
            replace_opaque, document, snapshot->markup, snapshot->length);
    } else {
        /* Without a live JavaScript realm there are no external DOM handles,
           but engine-owned form state still points into the old subtree. */
        restored = document_control_state_discard_subtree(document, body)
            && document_set_element_inner_html(
                   document, body, snapshot->markup, snapshot->length);
    }
    if (!restored || !document_refresh(document)) return false;
    if (replace == NULL) document_note_connected_mutation(document);
    return true;
}

void document_body_snapshot_destroy(DocumentBodySnapshot *snapshot)
{
    if (snapshot == NULL) return;
    if (snapshot->budget != NULL && snapshot->markup != NULL)
        budget_free(snapshot->budget, snapshot->markup);
    *snapshot = (DocumentBodySnapshot) {0};
}

const char *document_body_text(PocDocument *document)
{
    if (document == NULL || document->html == NULL
        || document->budget == NULL) return NULL;
    if (document->body_text != NULL) return document->body_text;
    for (unsigned attempt = 0; attempt < 2; attempt++) {
        if (document->text_bytes > SIZE_MAX - document->body_text_node_count
            || document->text_bytes + document->body_text_node_count
                   == SIZE_MAX) return NULL;
        size_t capacity = document->text_bytes
                          + document->body_text_node_count + 1;
        BudgetAllocationOwner previous =
            document_allocation_owner_enter(document);
        char *body_text = budget_malloc(document->budget, capacity);
        if (body_text == NULL) {
            document_allocation_owner_leave(document, previous);
            return NULL;
        }
        size_t offset = 0;
        lxb_dom_node_t *body = document_body_node(document);
        bool copied = body == NULL || body->first_child == NULL
            || copy_body_text(body->first_child, false, body_text,
                              capacity, &offset);
        if (copied && offset < capacity) {
            body_text[offset] = '\0';
            document->body_text = body_text;
            document->body_text_length = offset;
            document_allocation_owner_leave(document, previous);
            return body_text;
        }
        budget_free(document->budget, body_text);
        document_allocation_owner_leave(document, previous);

        /* A raw or delayed mutation can invalidate the cached aggregate
           counts before its normal refresh boundary. Recompute once and
           retry; copy_body_text remains bounded if the inconsistency cannot
           be repaired. */
        if (attempt != 0 || !document_refresh(document)) return NULL;
    }
    return NULL;
}

void document_destroy(PocDocument *document)
{
    if (document == NULL) {
        return;
    }
    if (document->budget != NULL) {
        media_declared_video_cache_destroy(document);
        (void) media_json_responses_release(document);
        document_cssom_sheets_destroy(document);
        document_nonce_registry_destroy(document);
        document_adopted_sheets_destroy(document);
        while (document->registered_properties != NULL) {
            DocumentRegisteredProperty *property = document->registered_properties;
            document->registered_properties = property->next;
            budget_free(document->budget, property);
        }
        document->registered_property_count = 0;
        DocumentControlState *state = document->control_states;
        while (state != NULL) {
            DocumentControlState *next = state->next;
            if (state->node != NULL && state->node->user == state) {
                state->node->user = NULL;
            }
            budget_free(document->budget, state->value);
            budget_free(document->budget, state->default_value);
            budget_free(document->budget, state);
            state = next;
        }
        budget_free(document->budget, document->parser_insertions.entries);
        budget_free(document->budget, document->declared_shadow_roots);
        budget_free(document->budget, document->title);
        budget_free(document->budget, document->body_text);
        budget_free(document->budget, document->base_href_snapshot);
        budget_free(document->budget, document->frozen_base_url);
        image_noscript_release(document);
    }
    if (document->html != NULL) {
        document->html = lxb_html_document_destroy(document->html);
    }
    memset(document, 0, sizeof(*document));
}

lxb_dom_node_t *document_body_node(const PocDocument *document)
{
    if (document == NULL || document->html == NULL) {
        return NULL;
    }
    /* The parser's cached body pointer is not the live DOM contract. A head
       script may temporarily insert a BODY for geometry, or replace it later. */
    lxb_dom_element_t *root = lxb_dom_document_element(&document->html->dom_document);
    lxb_dom_node_t *node = root == NULL ? NULL : lxb_dom_interface_node(root)->first_child;
    for (size_t visited = 0; node != NULL && visited < DOCUMENT_TRAVERSAL_NODE_LIMIT;
         visited++, node = node->next) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && node->ns == LXB_NS_HTML
            && (node->local_name == LXB_TAG_BODY || node->local_name == LXB_TAG_FRAMESET))
            return node;
    }
    return NULL;
}

lxb_dom_node_t *document_head_node(const PocDocument *document)
{
    if (document == NULL || document->html == NULL) return NULL;
    /* lexbor sets its head pointer once, when the parser creates the head,
       and never clears it: a script that replaces the head, or the root's
       children, leaves it naming a detached node, and the node can be
       destroyed and its block reused. The head is the first HEAD child of
       the root element, as the HTML standard defines it. */
    lxb_dom_element_t *root = lxb_dom_document_element(&document->html->dom_document);
    lxb_dom_node_t *node = root == NULL ? NULL : lxb_dom_interface_node(root)->first_child;
    for (size_t visited = 0; node != NULL && visited < DOCUMENT_TRAVERSAL_NODE_LIMIT;
         visited++, node = node->next) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && node->ns == LXB_NS_HTML
            && node->local_name == LXB_TAG_HEAD)
            return node;
    }
    return NULL;
}

const char *document_element_name(lxb_dom_node_t *node, size_t *length)
{
    if (length != NULL) {
        *length = 0;
    }
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return NULL;
    }
    return (const char *) lxb_dom_element_local_name(
        lxb_dom_interface_element(node), length);
}

bool document_element_name_is(lxb_dom_node_t *node, const char *wanted)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    return name != NULL && strlen(wanted) == length
        && memcmp(name, wanted, length) == 0;
}

bool document_element_name_is_ignoring_case(lxb_dom_node_t *node,
                                            const char *wanted)
{
    size_t length = 0;
    const char *name = document_element_name(node, &length);
    return name != NULL && strlen(wanted) == length
        && strncasecmp(name, wanted, length) == 0;
}

const char *document_attribute(lxb_dom_node_t *node, const char *name,
                               size_t *length)
{
    if (length != NULL) {
        *length = 0;
    }
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT || name == NULL) {
        return NULL;
    }
    lxb_dom_attr_t *attr = document_attribute_node(node, name, strlen(name));
    if (attr == NULL) return NULL;
    const char *value = (const char *) lxb_dom_attr_value(attr, length);
    return value == NULL ? "" : value;
}

TilefinchCorsSettings document_cors_settings(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *value = document_attribute(node, "crossorigin", &length);
    return tilefinch_cors_settings(value, length);
}

bool document_is_refresh_meta(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->local_name != LXB_TAG_META || node->ns != LXB_NS_HTML)
        return false;
    size_t length = 0;
    const char *value = document_attribute(node, "http-equiv", &length);
    return value != NULL && length == 7u
        && strncasecmp(value, "refresh", 7u) == 0;
}

const char *document_meta_image_content(lxb_dom_node_t *node, size_t *length)
{
    *length = 0;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !document_name_is(node, "meta")) return NULL;
    size_t key_length = 0;
    const char *key = document_attribute(node, "property", &key_length);
    if (key == NULL || key_length == 0u)
        key = document_attribute(node, "name", &key_length);
    static const char *const keys[] = {
        "og:image", "og:image:secure_url", "twitter:image"
    };
    for (size_t i = 0; key != NULL && i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (key_length == strlen(keys[i])
            && strncasecmp(key, keys[i], key_length) == 0) {
            const char *content = document_attribute(node, "content", length);
            if (content == NULL) *length = 0;
            return content;
        }
    }
    return NULL;
}

const char *document_web_app_manifest_href(
    const PocDocument *document, size_t *length)
{
    if (length != NULL) *length = 0;
    if (document == NULL || document->html == NULL) return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 4096u; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_name_is(node, "link")
            && document_attribute_has_token(node, "rel", "manifest")) {
            size_t href_length = 0;
            const char *href = document_attribute(node, "href", &href_length);
            if (href != NULL && href_length != 0) {
                if (length != NULL) *length = href_length;
                return href;
            }
        }
        node = document_bounded_next(node, root, false);
    }
    return NULL;
}

const char *document_control_value(lxb_dom_node_t *node, size_t *length)
{
    if (length != NULL) *length = 0;
    const DocumentControlState *state = document_control_state_live(node);
    if (state == NULL) return NULL;
    if (length != NULL) *length = state->length;
    return state->value;
}

const char *document_control_text(lxb_dom_node_t *node, size_t *length)
{
    const char *text = document_control_value(node, length);
    if (text != NULL) return text;
    if (!document_name_is(node, "textarea"))
        return document_attribute(node, "value", length);
    for (node = node->first_child; node != NULL && *length == 0;
         node = node->next)
        if (node->type == LXB_DOM_NODE_TYPE_TEXT)
            text = document_text_data(node, length);
    return text;
}

bool document_control_value_changed(lxb_dom_node_t *node)
{
    const DocumentControlState *state = document_control_state_live(node);
    return state != NULL && state->value != NULL
        && (!state->default_value_known || state->length != state->default_length
            || (state->length != 0
                && memcmp(state->value, state->default_value, state->length) != 0));
}

void document_control_mark_user_edit(lxb_dom_node_t *node)
{
    DocumentControlState *state = document_control_state_live(node);
    if (state != NULL) state->user_edited = true;
}

bool document_control_user_draft(lxb_dom_node_t *node)
{
    const DocumentControlState *state = document_control_state_live(node);
    return state != NULL && state->user_edited
        && document_control_value_changed(node);
}

lxb_dom_node_t *document_control_parser_form_owner(lxb_dom_node_t *node)
{
    const DocumentControlState *state = document_control_state_live(node);
    if (state == NULL) return NULL;
    lxb_dom_node_t *owner = state->parser_form_owner;
    return owner != NULL && owner->owner_document == node->owner_document
        ? owner : NULL;
}

bool document_has_parser_form_owners(const PocDocument *document)
{
    return document != NULL && document->parser_form_owner_count != 0;
}

/* The value the markup gives a field. A NULL output only measures it. */
static bool document_control_authored_value(
    lxb_dom_node_t *node, char *output, size_t *length)
{
    if (node == NULL || length == NULL) return false;
    *length = 0;
    if (document_name_is(node, "input")) {
        const char *source = document_attribute(node, "value", length);
        if (*length > DOCUMENT_CONTROL_VALUE_LIMIT) return false;
        if (output != NULL && source != NULL && *length != 0)
            memcpy(output, source, *length);
        return true;
    }
    if (!document_name_is(node, "textarea")) return false;
    lxb_dom_node_t *at = node->first_child;
    size_t visited = 0;
    while (at != NULL && visited++ < DOCUMENT_TRAVERSAL_NODE_LIMIT) {
        if (at->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t text_length = 0;
            const char *text = document_text_data(at, &text_length);
            if (text_length > DOCUMENT_CONTROL_VALUE_LIMIT - *length)
                return false;
            if (output != NULL && text_length != 0)
                memcpy(output + *length, text, text_length);
            *length += text_length;
        }
        at = document_bounded_next(at, node, false);
    }
    return visited < DOCUMENT_TRAVERSAL_NODE_LIMIT;
}

bool document_control_value_set(PocDocument *document, lxb_dom_node_t *node,
                                const char *value, size_t length)
{
    if (document == NULL || document->budget == NULL || document->html == NULL
        || node == NULL || (value == NULL && length != 0)
        || length > DOCUMENT_CONTROL_VALUE_LIMIT
        || node->owner_document
               != &document->html->dom_document) return false;
    DocumentControlState *state = document_control_state_of(node);
    if (state != NULL
        && (state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node)) return false;
    size_t authored_length = 0;
    bool capture_default = state == NULL || !state->default_value_known;
    if (capture_default
        && !document_control_authored_value(
               node, NULL, &authored_length)) capture_default = false;
    if (!capture_default) authored_length = 0;
    BudgetAllocationOwner previous = document_allocation_owner_enter(document);
    size_t required_capacity = length > authored_length
        ? length + 1u : authored_length + 1u;
    char *copy = state != NULL && state->value != NULL
            && state->value_capacity >= required_capacity
        ? state->value : budget_malloc(document->budget, required_capacity);
    if (copy == NULL) {
        document_allocation_owner_leave(document, previous);
        return false;
    }
    char *default_copy = NULL;
    if (capture_default) {
        default_copy = budget_malloc(document->budget, authored_length + 1u);
        if (default_copy == NULL) {
            if (state == NULL || copy != state->value)
                budget_free(document->budget, copy);
            document_allocation_owner_leave(document, previous);
            return false;
        }
        (void) document_control_authored_value(node, default_copy,
                                               &authored_length);
        default_copy[authored_length] = '\0';
    }
    if (state == NULL) state = document_control_state_ensure(document, node);
    if (state == NULL) {
        budget_free(document->budget, default_copy);
        budget_free(document->budget, copy);
        document_allocation_owner_leave(document, previous);
        return false;
    }
    if (capture_default) {
        state->default_value = default_copy;
        state->default_length = authored_length;
        state->default_value_known = true;
    }
    if (length != 0) memmove(copy, value, length);
    copy[length] = '\0';
    if (document->control_writes_end == 0
        || (uintptr_t) copy < document->control_writes_start)
        document->control_writes_start = (uintptr_t) copy;
    if ((uintptr_t) copy + length + 1u > document->control_writes_end)
        document->control_writes_end = (uintptr_t) copy + length + 1u;
    if (copy != state->value)
        budget_free(document->budget, state->value);
    state->value = copy;
    state->length = length;
    state->value_refused = false;
    state->value_capacity = required_capacity > state->value_capacity
        ? required_capacity : state->value_capacity;
    document_allocation_owner_leave(document, previous);
    return true;
}

bool document_control_value_forget(PocDocument *document, lxb_dom_node_t *node)
{
    DocumentControlState *state = document_control_state_live(node);
    if (document == NULL || state == NULL
        || (state->value == NULL && !state->value_refused)) return false;
    budget_free(document->budget, state->value);
    state->value = NULL;
    state->length = state->value_capacity = 0;
    state->value_refused = false;
    return true;
}

void document_control_value_refuse(PocDocument *document, lxb_dom_node_t *node)
{
    DocumentControlState *state = document_control_state_ensure(document, node);
    if (state != NULL) state->value_refused = true;
    else document->control_value_lost = true;
}

unsigned document_control_validity(const lxb_dom_node_t *node)
{
    const DocumentControlState *state =
        document_control_state_live((lxb_dom_node_t *) node);
    return state != NULL ? state->validity : 0;
}

bool document_control_validity_set(PocDocument *document, lxb_dom_node_t *node,
                                   unsigned flag, bool on)
{
    if (((document_control_validity(node) & flag) != 0) == on) return false;
    DocumentControlState *state = document_control_state_ensure(document, node);
    if (state == NULL) return false;
    state->validity = (uint8_t) (state->validity ^ flag);
    return true;
}

bool document_control_value_refused(const PocDocument *document,
                                    lxb_dom_node_t *node)
{
    const DocumentControlState *state = document_control_state_live(node);
    return state != NULL ? state->value_refused : document->control_value_lost;
}

bool document_control_value_snapshot(
    PocDocument *document, lxb_dom_node_t *node,
    DocumentControlValueSnapshot *snapshot)
{
    if (snapshot == NULL) return false;
    *snapshot = (DocumentControlValueSnapshot) {0};
    if (document == NULL || document->html == NULL || node == NULL
        || node->owner_document != &document->html->dom_document) {
        return false;
    }
    DocumentControlState *state = document_control_state_of(node);
    if (state == NULL) {
        snapshot->valid = true;
        snapshot->node = node;
        return true;
    }
    if (state->magic != DOCUMENT_CONTROL_STATE_MAGIC || state->node != node
        || state->length > DOCUMENT_CONTROL_VALUE_LIMIT
        || (state->value == NULL
            && (state->length != 0 || state->value_capacity != 0))
        || (state->value != NULL
            && (state->value_capacity <= state->length
                || state->value_capacity
                       > DOCUMENT_CONTROL_VALUE_LIMIT + 1u))) return false;
    snapshot->valid = true;
    snapshot->node = node;
    snapshot->state_present = true;
    snapshot->value_present = state->value != NULL;
    snapshot->default_value_known = state->default_value_known;
    snapshot->value_length = state->length;
    snapshot->value_capacity = state->value_capacity;
    snapshot->retained_value = state->value;
    return true;
}

bool document_control_value_transaction_set(
    PocDocument *document, lxb_dom_node_t *node,
    const char *value, size_t length,
    DocumentControlValueSnapshot *snapshot)
{
    if (document == NULL || node == NULL || snapshot == NULL
        || !snapshot->valid || snapshot->transaction_active
        || snapshot->node != node
        || (value == NULL && length != 0)
        || length > DOCUMENT_CONTROL_VALUE_LIMIT) return false;
    DocumentControlState *state = document_control_state_of(node);
    if (snapshot->state_present) {
        if (state == NULL || state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node
            || state->value != snapshot->retained_value
            || state->length != snapshot->value_length
            || state->value_capacity != snapshot->value_capacity) {
            return false;
        }
        state->value = NULL;
        state->length = 0;
        state->value_capacity = 0;
    } else if (state != NULL) {
        return false;
    }
    if (!document_control_value_set(document, node, value, length)) {
        state = document_control_state_of(node);
        if (snapshot->state_present && state != NULL
            && state->magic == DOCUMENT_CONTROL_STATE_MAGIC
            && state->node == node && state->value == NULL) {
            state->value = snapshot->retained_value;
            state->length = snapshot->value_length;
            state->value_capacity = snapshot->value_capacity;
        }
        return false;
    }
    snapshot->transaction_active = true;
    return true;
}

void document_control_value_commit(
    PocDocument *document, DocumentControlValueSnapshot *snapshot)
{
    if (document == NULL || document->budget == NULL || snapshot == NULL
        || !snapshot->transaction_active) return;
    budget_free(document->budget, snapshot->retained_value);
    snapshot->retained_value = NULL;
    snapshot->transaction_active = false;
}

bool document_control_value_restore(
    PocDocument *document, lxb_dom_node_t *node,
    DocumentControlValueSnapshot *snapshot)
{
    if (document == NULL || document->budget == NULL || document->html == NULL
        || node == NULL || snapshot == NULL || !snapshot->valid
        || snapshot->node != node
        || snapshot->value_length > DOCUMENT_CONTROL_VALUE_LIMIT
        || (snapshot->value_present
            && (snapshot->value_capacity <= snapshot->value_length
                || snapshot->value_capacity
                       > DOCUMENT_CONTROL_VALUE_LIMIT + 1u))
        || (!snapshot->value_present && snapshot->value_capacity != 0)
        || node->owner_document != &document->html->dom_document) {
        return false;
    }
    DocumentControlState *state = document_control_state_of(node);
    if (!snapshot->transaction_active) {
        if (!snapshot->state_present) return state == NULL;
        if (state == NULL || state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node
            || (state->value != NULL) != snapshot->value_present
            || state->length != snapshot->value_length
            || state->value_capacity != snapshot->value_capacity
            || state->default_value_known
                   != snapshot->default_value_known) return false;
        return state->value == snapshot->retained_value;
    }
    if (!snapshot->state_present) {
        if (state == NULL) return false;
        if (state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node) return false;
        DocumentControlState **link = &document->control_states;
        while (*link != NULL && *link != state) link = &(*link)->next;
        if (*link != state) return false;
        *link = state->next;
        if (state->parser_form_owner != NULL
            && document->parser_form_owner_count != 0) {
            document->parser_form_owner_count--;
        }
        node->user = document_control_state_released_user(state);
        state->magic = 0;
        state->node = NULL;
        budget_free(document->budget, state->value);
        budget_free(document->budget, state->default_value);
        budget_free(document->budget, state);
        if (document->control_state_count != 0)
            document->control_state_count--;
        snapshot->retained_value = NULL;
        snapshot->transaction_active = false;
        return true;
    }
    if (state == NULL || state->magic != DOCUMENT_CONTROL_STATE_MAGIC
        || state->node != node) return false;
    budget_free(document->budget, state->value);
    state->value = snapshot->retained_value;
    state->length = snapshot->value_length;
    state->value_capacity = snapshot->value_capacity;
    snapshot->retained_value = NULL;
    snapshot->transaction_active = false;
    if (!snapshot->default_value_known && state->default_value_known) {
        budget_free(document->budget, state->default_value);
        state->default_value = NULL;
        state->default_length = 0;
        state->default_value_known = false;
    } else if (snapshot->default_value_known
               && !state->default_value_known) {
        return false;
    }
    return true;
}

bool document_control_checked_snapshot(
    PocDocument *document, lxb_dom_node_t *node,
    DocumentControlCheckedSnapshot *snapshot)
{
    if (snapshot == NULL) return false;
    *snapshot = (DocumentControlCheckedSnapshot) {0};
    if (document == NULL || document->html == NULL || node == NULL
        || node->owner_document != &document->html->dom_document) {
        return false;
    }
    DocumentControlState *state = document_control_state_of(node);
    if (state != NULL
        && (state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node)) return false;
    snapshot->valid = true;
    snapshot->node = node;
    snapshot->state_present = state != NULL;
    snapshot->checked_state = state == NULL ? -1 : (int) state->checked_state - 1;
    return true;
}

bool document_control_checked_restore(
    PocDocument *document, lxb_dom_node_t *node,
    const DocumentControlCheckedSnapshot *snapshot)
{
    if (document == NULL || document->budget == NULL || document->html == NULL
        || node == NULL || snapshot == NULL || !snapshot->valid
        || snapshot->node != node
        || node->owner_document != &document->html->dom_document) {
        return false;
    }
    DocumentControlState *state = document_control_state_of(node);
    if (!snapshot->state_present) {
        if (state == NULL) return true;
        if (state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node || state->parser_form_owner != NULL
            || state->value != NULL || state->default_value_known
            || state->resized_width != 0 || state->resized_height != 0)
            return false;
        DocumentControlState **link = &document->control_states;
        while (*link != NULL && *link != state) link = &(*link)->next;
        if (*link != state) return false;
        *link = state->next;
        node->user = document_control_state_released_user(state);
        state->magic = 0;
        state->node = NULL;
        budget_free(document->budget, state);
        if (document->control_state_count != 0)
            document->control_state_count--;
        return true;
    }
    if (state == NULL || state->magic != DOCUMENT_CONTROL_STATE_MAGIC
        || state->node != node) return false;
    state->checked_state = (uint8_t) (snapshot->checked_state + 1);
    return true;
}

bool document_control_default_value(
    PocDocument *document, lxb_dom_node_t *node,
    const char **value, size_t *length)
{
    if (value != NULL) *value = NULL;
    if (length != NULL) *length = 0;
    if (document == NULL || document->html == NULL || node == NULL
        || value == NULL || length == NULL
        || node->owner_document != &document->html->dom_document) return false;
    DocumentControlState *state = document_control_state_of(node);
    if (state != NULL
        && (state->magic != DOCUMENT_CONTROL_STATE_MAGIC
            || state->node != node)) return false;
    if (state == NULL || !state->default_value_known) {
        size_t live_length = 0;
        const char *live = document_control_value(node, &live_length);
        if (live == NULL) {
            /* Snapshot the authored default transactionally by setting the
               current live value to that same default. */
            size_t authored_length = 0;
            if (!document_control_authored_value(
                    node, NULL, &authored_length)) return false;
            char *authored = budget_malloc(document->budget,
                                           authored_length + 1u);
            bool set = authored != NULL
                && document_control_authored_value(
                       node, authored, &authored_length)
                && document_control_value_set(
                       document, node, authored, authored_length);
            budget_free(document->budget, authored);
            if (!set) return false;
        }
        state = document_control_state_of(node);
    }
    if (state == NULL || !state->default_value_known) return false;
    *value = state->default_value;
    *length = state->default_length;
    return true;
}

int document_control_checked_state(lxb_dom_node_t *node)
{
    const DocumentControlState *state = document_control_state_live(node);
    return state == NULL ? -1 : (int) state->checked_state - 1;
}

bool document_option_selected(lxb_dom_node_t *option)
{
    size_t length = 0;
    const char *state = document_attribute(option, "data-tilefinch-option-selected", &length);
    return state ? length == 4 && !memcmp(state, "true", 4)
        : document_attribute(option, "selected", &length) != NULL;
}

bool document_option_enabled(lxb_dom_node_t *option)
{
    return !document_attribute(option, "disabled", NULL)
        && !(document_node_is_tag(option->parent, LXB_TAG_OPTGROUP)
             && document_attribute(option->parent, "disabled", NULL));
}

bool document_select_list_box(lxb_dom_node_t *select)
{
    if (!document_node_is_tag(select, LXB_TAG_SELECT)) return false;
    if (document_attribute(select, "multiple", NULL) != NULL) return true;
    const char *size = document_attribute(select, "size", NULL);
    return size != NULL && strtol(size, NULL, 10) > 1;
}

/* Reset reads the authored defaults, not the browser's dirty markers.
   A live explicitly empty selection is distinct from no default. */
static lxb_dom_node_t *select_choice(lxb_dom_node_t *select, bool reset)
{
    if (!document_node_is_tag(select, LXB_TAG_SELECT)) return NULL;
    size_t length, visited = 0;
    bool multiple = document_attribute(select, "multiple", &length) != NULL;
    bool fallback = !document_select_list_box(select);
    lxb_dom_node_t *first = NULL, *selected = NULL;
    for (lxb_dom_node_t *at = select->first_child; at && visited++ < 65536u;) {
        if (document_node_is_tag(at, LXB_TAG_OPTION)) {
            if (reset ? document_attribute(at, "selected", NULL) != NULL
                      : document_option_selected(at)) {
                if (multiple) return at;
                selected = at;
            }
            if (!reset && document_attribute(at, "data-tilefinch-option-selected", &length))
                fallback = false;
            if (fallback && !first && document_option_enabled(at)) first = at;
        } else if (at->first_child && !document_node_is_tag(at, LXB_TAG_SELECT)
                   && !document_node_is_shadow_carrier(at)) {
            at = at->first_child;
            continue;
        }
        while (at != select && !at->next) at = at->parent;
        at = at == select ? NULL : at->next;
    }
    return selected ? selected : fallback ? first : NULL;
}

lxb_dom_node_t *document_selected_option(lxb_dom_node_t *select)
{
    return select_choice(select, false);
}

lxb_dom_node_t *document_default_option(lxb_dom_node_t *select)
{
    return select_choice(select, true);
}

bool document_control_checked(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    int state = document_control_checked_state(node);
    return state >= 0 ? (state & 1) != 0
        : lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
            (const lxb_char_t *) "checked", sizeof("checked") - 1u);
}

/* An authored checked attribute change only supersedes an undirtied override. */
static void document_control_checked_attribute_changed(lxb_dom_node_t *node)
{
    DocumentControlState *state = document_control_state_live(node);
    if (state != NULL && state->checked_state < 3) state->checked_state = 0;
}

bool document_control_checked_set(
    PocDocument *document, lxb_dom_node_t *node, int checked_state)
{
    if (document == NULL || document->html == NULL || node == NULL
        || checked_state < -1 || checked_state > 3
        || node->owner_document != &document->html->dom_document) return false;
    if (checked_state < 0) {
        DocumentControlState *state = document_control_state_live(node);
        if (state != NULL) state->checked_state = 0;
        return true;
    }
    BudgetAllocationOwner previous = document_allocation_owner_enter(document);
    DocumentControlState *state = document_control_state_ensure(document, node);
    if (state == NULL) {
        document_allocation_owner_leave(document, previous);
        return false;
    }
    state->checked_state = (uint8_t) (checked_state + 1);
    document_allocation_owner_leave(document, previous);
    return true;
}

bool document_control_resize_set(PocDocument *document, lxb_dom_node_t *node,
                                 int width, int height)
{
    if (document == NULL || document->html == NULL || node == NULL
        || width < 1 || height < 1 || width > 2048 || height > 2048
        || node->owner_document
               != &document->html->dom_document) return false;
    DocumentControlState *state = document_control_state_ensure(
        document, node);
    if (state == NULL) return false;
    state->resized_width = width;
    state->resized_height = height;
    return true;
}

bool document_control_resize(lxb_dom_node_t *node,
                             int *width, int *height)
{
    if (node == NULL) return false;
    DocumentControlState *state = document_control_state_of(node);
    if (state == NULL || state->magic != DOCUMENT_CONTROL_STATE_MAGIC
        || state->node != node || state->resized_width < 1
        || state->resized_height < 1) return false;
    if (width != NULL) *width = state->resized_width;
    if (height != NULL) *height = state->resized_height;
    return true;
}

static void document_control_state_discard_node(
    PocDocument *document, lxb_dom_node_t *node)
{
    if (document == NULL || document->budget == NULL || node == NULL
        || node->user == NULL) return;
    DocumentControlState *candidate = node->user;
    if (candidate->magic != DOCUMENT_CONTROL_STATE_MAGIC
        || candidate->node != node) {
        /* Lexbor copies node->user while cloning. A clone must never retire
           the original node's engine-owned state. */
        node->user = NULL;
        return;
    }
    DocumentControlState **link = &document->control_states;
    while (*link != NULL && *link != candidate) link = &(*link)->next;
    if (*link == NULL) return;
    DocumentControlState *state = *link;
    *link = state->next;
    node->user = NULL;
    if (state->parser_form_owner != NULL
        && document->parser_form_owner_count != 0) {
        document->parser_form_owner_count--;
    }
    state->magic = 0;
    state->node = NULL;
    budget_free(document->budget, state->value);
    budget_free(document->budget, state->default_value);
    budget_free(document->budget, state);
    if (document->control_state_count != 0) {
        document->control_state_count--;
    }
}

static bool document_control_state_walk(
    PocDocument *document, lxb_dom_node_t *root, size_t ownership_depth,
    size_t *visited, bool discard)
{
    if (root == NULL || visited == NULL || ownership_depth >= 8) return false;
    lxb_dom_node_t *node = root;
    for (;;) {
        if ((*visited)++ >= DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        if (discard) document_control_state_discard_node(document, node);
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->ns == LXB_NS_HTML) {
            size_t name_length = 0;
            const char *name = document_element_name(node, &name_length);
            if (name != NULL && name_length == 8
                && strncasecmp(name, "template", 8) == 0) {
                lxb_html_template_element_t *element =
                    lxb_html_interface_template(node);
                lxb_dom_node_t *content = element->content == NULL ? NULL
                    : lxb_dom_interface_node(element->content);
                if (content != NULL
                    && !document_control_state_walk(
                           document, content, ownership_depth + 1,
                           visited, discard)) {
                    return false;
                }
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) return true;
        node = node->next;
    }
}

static bool document_control_parser_owner_discard(
    PocDocument *document, lxb_dom_node_t *root, bool discard)
{
    if (document == NULL || root == NULL) return false;
    size_t visited = 0;
    for (DocumentControlState *state = document->control_states;
         state != NULL; state = state->next) {
        lxb_dom_node_t *owner = state->parser_form_owner;
        for (lxb_dom_node_t *at = owner; at != NULL; at = at->parent) {
            if (visited++ >= DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
            if (at != root) continue;
            if (discard) {
                state->parser_form_owner = NULL;
                if (document->parser_form_owner_count != 0) {
                    document->parser_form_owner_count--;
                }
            }
            break;
        }
    }
    return true;
}

bool document_control_state_discard_subtree(
    PocDocument *document, lxb_dom_node_t *root)
{
    if (document == NULL || root == NULL) return false;
    /* Prove the complete ordinary/template ownership walk before freeing the
       first state. A cap hit must retain everything, not partially unlink the
       control-state list and then report failure. */
    size_t visited = 0;
    if (!document_control_state_walk(
            document, root, 0, &visited, false)
        || !document_control_parser_owner_discard(
               document, root, false)) return false;
    if (!document_control_parser_owner_discard(
            document, root, true)) return false;
    /* Manual slot lists never hold template contents (another owner
       document), so one ancestry pass over them covers the subtree. */
    if (document->nonce_registry != NULL)
        document_manual_slots_compact(document, NULL, NULL, 0, root);
    visited = 0;
    return document_control_state_walk(
        document, root, 0, &visited, true);
}

const char *document_text_data(lxb_dom_node_t *node, size_t *length)
{
    if (length != NULL) {
        *length = 0;
    }
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_TEXT) {
        return NULL;
    }
    lxb_dom_text_t *text = lxb_dom_interface_text(node);
    if (length != NULL) {
        *length = text->char_data.data.length;
    }
    return (const char *) text->char_data.data.data;
}

bool document_base_url(PocDocument *document, const char *document_url,
                       char *output, size_t output_size)
{
    if (document == NULL || document->html == NULL || document_url == NULL
        || output == NULL || output_size == 0) return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    size_t visited = 0;
    while (node != NULL) {
        if (++visited > DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        if (document_element_name_is(node, "base")) {
            size_t href_length = 0;
            const char *href = document_attribute(node, "href", &href_length);
            bool present = href != NULL
                || lxb_dom_element_has_attribute(
                       lxb_dom_interface_element(node),
                       (const lxb_char_t *) "href", 4);
            if (present) {
                if (href == NULL) href = "";
                bool unchanged = document->base_element == node
                    && document->base_href_snapshot != NULL
                    && document->frozen_base_url != NULL
                    && document->base_href_snapshot_length == href_length
                    && memcmp(document->base_href_snapshot, href,
                              href_length) == 0;
                if (!unchanged) {
                    const char *calculated = document_url;
                    char reference[TILEFINCH_URL_SERIALIZED_LIMIT];
                    char resolved[TILEFINCH_URL_SERIALIZED_LIMIT];
                    if (href_length < sizeof(reference)) {
                        memcpy(reference, href, href_length);
                        reference[href_length] = '\0';
                        if (tilefinch_url_resolve(
                                document_url, reference, resolved,
                                sizeof(resolved))
                            && tilefinch_csp_allows_base_uri(
                                   &document->content_security_policy,
                                   resolved)) calculated = resolved;
                    }
                    size_t calculated_length = strlen(calculated);
                    if (href_length == SIZE_MAX
                        || calculated_length == SIZE_MAX) return false;
                    BudgetAllocationOwner previous =
                        document_allocation_owner_enter(document);
                    char *href_snapshot = budget_malloc(
                        document->budget, href_length + 1);
                    char *frozen = budget_malloc(
                        document->budget, calculated_length + 1);
                    document_allocation_owner_leave(document, previous);
                    if (href_snapshot == NULL || frozen == NULL) {
                        budget_free(document->budget, href_snapshot);
                        budget_free(document->budget, frozen);
                        return false;
                    }
                    memcpy(href_snapshot, href, href_length);
                    href_snapshot[href_length] = '\0';
                    memcpy(frozen, calculated, calculated_length + 1);
                    budget_free(document->budget,
                                document->base_href_snapshot);
                    budget_free(document->budget, document->frozen_base_url);
                    document->base_element = node;
                    document->base_href_snapshot = href_snapshot;
                    document->base_href_snapshot_length = href_length;
                    document->frozen_base_url = frozen;
                }
                size_t frozen_length = strlen(document->frozen_base_url);
                if (frozen_length >= output_size) return false;
                memcpy(output, document->frozen_base_url,
                       frozen_length + 1);
                return true;
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) break;
        node = node->next;
    }
    budget_free(document->budget, document->base_href_snapshot);
    budget_free(document->budget, document->frozen_base_url);
    document->base_element = NULL;
    document->base_href_snapshot = NULL;
    document->base_href_snapshot_length = 0;
    document->frozen_base_url = NULL;
    size_t fallback_length = strlen(document_url);
    if (fallback_length >= output_size) return false;
    memcpy(output, document_url, fallback_length + 1);
    return true;
}

static bool ascii_span_equal(const char *text, size_t length,
                             const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    if (text == NULL || length != wanted_length) return false;
    for (size_t i = 0; i < length; i++) {
        if (tolower((unsigned char) text[i])
            != tolower((unsigned char) wanted[i])) return false;
    }
    return true;
}

static bool ascii_span_contains_folded(const char *text, size_t length,
                                       const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    if (text == NULL || wanted_length == 0 || wanted_length > length) {
        return false;
    }
    for (size_t at = 0; at <= length - wanted_length; at++) {
        if (ascii_span_equal(text + at, wanted_length, wanted)) return true;
    }
    return false;
}

static const char *normalized_referrer_policy(const char *value,
                                              size_t length)
{
    if (value == NULL) return NULL;
    while (length != 0 && isspace((unsigned char) *value)) {
        value++;
        length--;
    }
    while (length != 0
           && isspace((unsigned char) value[length - 1])) length--;
    uint8_t code = tilefinch_referrer_policy_code(value, length, true);
    return code == 0 ? NULL : tilefinch_referrer_policy_name(code);
}

bool document_referrer_policy(const PocDocument *document,
                              const char *response_fallback,
                              char *output, size_t output_size)
{
    if (document == NULL || document->html == NULL
        || output == NULL || output_size == 0) return false;
    const char *selected = "";
    if (response_fallback != NULL) {
        const char *normalized = normalized_referrer_policy(
            response_fallback, strlen(response_fallback));
        if (normalized != NULL) selected = normalized;
    }
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    size_t visited = 0;
    while (node != NULL) {
        if (++visited > DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        if (document_element_name_is(node, "meta")) {
            size_t name_length = 0, content_length = 0;
            const char *name = document_attribute(
                node, "name", &name_length);
            const char *content = document_attribute(
                node, "content", &content_length);
            if (name != NULL
                && ascii_span_equal(name, name_length, "referrer")) {
                const char *normalized = normalized_referrer_policy(
                    content, content_length);
                if (normalized != NULL) selected = normalized;
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) break;
        node = node->next;
    }
    size_t length = strlen(selected);
    if (length >= output_size) return false;
    memcpy(output, selected, length + 1u);
    return true;
}

static bool find_viewport_meta(lxb_dom_node_t *node,
                               lxb_dom_node_t **result)
{
    if (result == NULL) return false;
    *result = NULL;
    if (node == NULL) return true;
    lxb_dom_node_t *boundary_parent = node->parent;
    size_t visited = 0;
    while (node != NULL && node != boundary_parent) {
        if (++visited > DOCUMENT_TRAVERSAL_NODE_LIMIT) return false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && document_element_name_is(node, "meta")) {
            size_t name_length = 0;
            const char *name = document_attribute(node, "name", &name_length);
            if (name != NULL
                && ascii_span_equal(name, name_length, "viewport")) {
                *result = node;
                return true;
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != boundary_parent
               && node->next == NULL) node = node->parent;
        if (node == NULL || node == boundary_parent) break;
        node = node->next;
    }
    return true;
}

static bool document_doctype_is_mobile(const PocDocument *document)
{
    if (document == NULL || document->html == NULL) return false;
    lxb_dom_document_type_t *doctype =
        document->html->dom_document.doctype;
    if (doctype == NULL) return false;
    size_t public_id_length = 0;
    const char *public_id = (const char *) lxb_dom_document_type_public_id(
        doctype, &public_id_length);
    /* XHTML Mobile Profile and XHTML Basic were explicit mobile-document
       contracts before meta viewport became ubiquitous. Treating them as a
       legacy 980px desktop page makes the server's deliberately compact
       markup microscopic. The public identifiers are immutable parser input,
       so this check adds no DOM walk or per-frame state. */
    return public_id != NULL
        && (ascii_span_contains_folded(public_id, public_id_length,
                                       "XHTML Mobile")
            || ascii_span_contains_folded(public_id, public_id_length,
                                          "XHTML Basic"));
}

bool document_mobile_viewport(const PocDocument *document, int device_width,
                              int legacy_width, MobileViewport *viewport)
{
    if (document == NULL || document->html == NULL || viewport == NULL
        || device_width <= 0 || legacy_width < device_width) return false;
    *viewport = (MobileViewport) {
        .layout_width = legacy_width,
        .scale_numerator = device_width,
        .scale_denominator = legacy_width
    };
    lxb_dom_node_t *meta = NULL;
    if (!find_viewport_meta(lxb_dom_interface_node(document->html),
                            &meta)) return false;
    if (meta == NULL) {
        if (document_doctype_is_mobile(document)) {
            viewport->device_width = true;
            viewport->layout_width = device_width;
            viewport->scale_numerator = 1;
            viewport->scale_denominator = 1;
        }
        return true;
    }
    viewport->declared = true;
    size_t content_length = 0;
    const char *content = document_attribute(meta, "content", &content_length);
    if (content == NULL) return true;
    int scaled_width = 0;
    for (size_t at = 0; at < content_length;) {
        while (at < content_length
               && (isspace((unsigned char) content[at])
                   || content[at] == ',' || content[at] == ';')) at++;
        size_t name_start = at;
        while (at < content_length && content[at] != '='
               && content[at] != ',' && content[at] != ';') at++;
        size_t name_end = at;
        while (name_end > name_start
               && isspace((unsigned char) content[name_end - 1])) name_end--;
        if (at >= content_length || content[at] != '=') {
            while (at < content_length && content[at] != ','
                   && content[at] != ';') at++;
            continue;
        }
        at++;
        while (at < content_length && isspace((unsigned char) content[at])) at++;
        size_t value_start = at;
        while (at < content_length && content[at] != ','
               && content[at] != ';') at++;
        size_t value_end = at;
        while (value_end > value_start
               && isspace((unsigned char) content[value_end - 1])) value_end--;
        bool initial_scale = ascii_span_equal(
            content + name_start, name_end - name_start, "initial-scale");
        if (!initial_scale
            && !ascii_span_equal(content + name_start, name_end - name_start,
                                 "width")) continue;
        if (initial_scale) {
            char number[32];
            size_t length = value_end - value_start;
            if (length == 0 || length >= sizeof(number)) continue;
            memcpy(number, content + value_start, length);
            number[length] = '\0';
            char *end = NULL;
            double scale = strtod(number, &end);
            /* Preserve the bounded mobile viewport policy. Only convert
               finite positive scales whose derived width fits that policy;
               compare before converting to int, including NaN/infinity. */
            if (end == number || !(scale >= 0.1 && scale <= 10.0)) continue;
            double width = device_width / scale;
            if (width >= 240.0 && width <= 1024.0) {
                scaled_width = (int) (width + 0.5);
            }
            continue;
        }
        if (ascii_span_equal(content + value_start, value_end - value_start,
                             "device-width")) {
            viewport->device_width = true;
            viewport->layout_width = device_width;
            viewport->scale_numerator = 1;
            viewport->scale_denominator = 1;
            return true;
        }
        char number[16];
        size_t number_length = value_end - value_start;
        if (number_length == 0 || number_length >= sizeof(number)) continue;
        memcpy(number, content + value_start, number_length);
        number[number_length] = '\0';
        char *end = NULL;
        long parsed = strtol(number, &end, 10);
        if (end == number || *end != '\0' || parsed < 240 || parsed > 1024) {
            continue;
        }
        viewport->layout_width = (int) parsed;
        viewport->fixed_width = true;
        viewport->scale_numerator = device_width;
        viewport->scale_denominator = (int) parsed;
        return true;
    }
    /* An initial scale supplies the width when no usable width was given.
       In particular initial-scale=1 must not take the 980px desktop path
       and shrink a responsive page to half-sized text and controls. */
    if (scaled_width != 0) {
        viewport->layout_width = scaled_width;
        viewport->scale_numerator = scaled_width == device_width
            ? 1 : device_width;
        viewport->scale_denominator = scaled_width == device_width
            ? 1 : scaled_width;
    }
    return true;
}

#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
size_t document_tokenizer_high_water(void)
{
    return document_tokenizer_capacity_high_water;
}

static size_t document_lexbor_mem_bytes(const lexbor_mem_t *mem,
                                        size_t *chunks, size_t *used)
{
    size_t bytes = 0;
    if (mem == NULL) return 0;
    bytes += budget_allocation_charge(mem, NULL);
    size_t visited = 0;
    for (const lexbor_mem_chunk_t *chunk = mem->chunk_first;
         chunk != NULL && visited++ < DOCUMENT_TRAVERSAL_NODE_LIMIT;
         chunk = chunk->next) {
        bytes += budget_allocation_charge(chunk, NULL)
            + budget_allocation_charge(chunk->data, NULL);
        if (chunks != NULL) (*chunks)++;
        if (used != NULL) *used += chunk->length;
    }
    return bytes;
}

static size_t document_lexbor_dobject_bytes(const lexbor_dobject_t *dobject);

/* Every mraw keeps a free-block tree whose entries come from a dobject of
   512 entries: a fixed cost per arena. */
static size_t document_lexbor_mraw_bytes(const lexbor_mraw_t *mraw,
                                         size_t *chunks, size_t *used)
{
    if (mraw == NULL) return 0;
    size_t bytes = budget_allocation_charge(mraw, NULL)
        + document_lexbor_mem_bytes(mraw->mem, chunks, used);
    if (mraw->cache != NULL)
        bytes += budget_allocation_charge(mraw->cache, NULL)
            + document_lexbor_dobject_bytes(mraw->cache->dobject);
    return bytes;
}

static size_t document_lexbor_hash_bytes(const lexbor_hash_t *hash)
{
    if (hash == NULL) return 0;
    size_t bytes = budget_allocation_charge(hash, NULL)
        + budget_allocation_charge(hash->table, NULL)
        + document_lexbor_mraw_bytes(hash->mraw, NULL, NULL);
    return bytes + document_lexbor_dobject_bytes(hash->entries);
}

static size_t document_lexbor_dobject_bytes(const lexbor_dobject_t *dobject)
{
    if (dobject == NULL) return 0;
    size_t bytes = budget_allocation_charge(dobject, NULL)
        + document_lexbor_mem_bytes(dobject->mem, NULL, NULL);
    if (dobject->cache != NULL)
        bytes += budget_allocation_charge(dobject->cache, NULL)
            + budget_allocation_charge(dobject->cache->list, NULL);
    return bytes;
}

static size_t document_lexbor_array_bytes(const lexbor_array_t *array)
{
    return array == NULL ? 0
        : budget_allocation_charge(array, NULL)
            + budget_allocation_charge(array->list, NULL);
}

static size_t document_lexbor_array_obj_bytes(const lexbor_array_obj_t *array)
{
    return array == NULL ? 0
        : budget_allocation_charge(array, NULL)
            + budget_allocation_charge(array->list, NULL);
}

static size_t document_lexbor_parser_bytes(const lxb_html_parser_t *parser)
{
    if (parser == NULL) return 0;
    size_t bytes = budget_allocation_charge(parser, NULL);
    const lxb_html_tokenizer_t *tkz = parser->tkz;
    if (tkz != NULL) {
        bytes += budget_allocation_charge(tkz, NULL)
            + budget_allocation_charge(tkz->start, NULL)
            + document_lexbor_dobject_bytes(tkz->dobj_token)
            + document_lexbor_dobject_bytes(tkz->dobj_token_attr)
            + document_lexbor_mraw_bytes(tkz->mraw, NULL, NULL)
            + document_lexbor_array_obj_bytes(tkz->parse_errors);
    }
    const lxb_html_tree_t *tree = parser->tree;
    if (tree != NULL) {
        bytes += budget_allocation_charge(tree, NULL)
            + document_lexbor_array_bytes(tree->open_elements)
            + document_lexbor_array_bytes(tree->active_formatting)
            + document_lexbor_array_obj_bytes(tree->template_insertion_modes)
            + document_lexbor_array_obj_bytes(tree->parse_errors);
    }
    return bytes;
}

static size_t document_dom_charge(const void *pointer)
{
    BudgetCategory category = BUDGET_CATEGORY_UNCATEGORIZED;
    size_t charge = budget_allocation_charge(pointer, &category);
    return category == BUDGET_CATEGORY_DOM ? charge : 0;
}

static void document_memory_note_text(size_t length, size_t *bytes,
                                       size_t *nodes, size_t *largest)
{
    *bytes += length;
    (*nodes)++;
    if (length > *largest) *largest = length;
}

bool document_memory_split(const PocDocument *document,
                           DocumentMemorySplit *split)
{
    if (split == NULL) return false;
    memset(split, 0, sizeof(*split));
    if (document == NULL || document->html == NULL) return false;
    lxb_dom_document_t *dom = lxb_dom_interface_document(document->html);
    split->node_arena_bytes = document_lexbor_mraw_bytes(
        dom->mraw, &split->node_arena_chunks, &split->node_arena_used);
    split->text_arena_bytes = document_lexbor_mraw_bytes(
        dom->text, &split->text_arena_chunks, &split->text_arena_used);
    split->hash_bytes = document_lexbor_hash_bytes(dom->tags)
        + document_lexbor_hash_bytes(dom->attrs)
        + document_lexbor_hash_bytes(dom->prefix)
        + document_lexbor_hash_bytes(dom->ns);
    lxb_html_parser_t *parser = document->html->dom_document.parser;
    if (parser != NULL && parser->tkz != NULL
        && parser->tkz->start != NULL
        && parser->tkz->end >= parser->tkz->start)
        split->tokenizer_capacity =
            (size_t) (parser->tkz->end - parser->tkz->start);
    split->lexbor_object_bytes =
        budget_allocation_charge(document->html, NULL)
        + document_lexbor_parser_bytes(parser);
    split->body_text_bytes = document_dom_charge(document->body_text);
    split->side_table_bytes = document_dom_charge(document->title)
        + document_dom_charge(document->base_href_snapshot)
        + document_dom_charge(document->frozen_base_url)
        + document_dom_charge(document->control_states)
        + document_dom_charge(document->declared_video_cache)
        + document_dom_charge(document->nonce_registry)
        + document_dom_charge(document->adopted_sheets)
        + document_dom_charge(document->registered_properties)
        + document_dom_charge(document->cssom_sheets);
    for (size_t i = 0; i < sizeof(document->media_json_responses)
                               / sizeof(document->media_json_responses[0]);
         i++)
        split->side_table_bytes +=
            document_dom_charge(document->media_json_responses[i]);
    lxb_dom_node_t *node = lxb_dom_interface_node(dom);
    size_t visited = 0;
    while (node != NULL) {
        if (++visited > DOCUMENT_TRAVERSAL_NODE_LIMIT) {
            split->truncated = true;
            break;
        }
        split->nodes++;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            split->elements++;
            for (lxb_dom_attr_t *attr =
                     lxb_dom_interface_element(node)->first_attr;
                 attr != NULL; attr = attr->next) {
                split->attributes++;
                if (attr->value != NULL)
                    split->attribute_value_bytes += attr->value->length;
            }
        } else if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            (void) document_text_data(node, &length);
            lxb_tag_id_t parent = node->parent == NULL
                ? LXB_TAG__UNDEF : node->parent->local_name;
            split->text_nodes++;
            if (parent == LXB_TAG_SCRIPT)
                document_memory_note_text(
                    length, &split->script_text_bytes,
                    &split->script_text_nodes, &split->script_text_largest);
            else if (parent == LXB_TAG_STYLE)
                document_memory_note_text(
                    length, &split->style_text_bytes,
                    &split->style_text_nodes, &split->style_text_largest);
            else
                split->other_text_bytes += length;
        } else if (node->type == LXB_DOM_NODE_TYPE_COMMENT) {
            split->comment_bytes +=
                lxb_dom_interface_character_data(node)->data.length;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node->next == NULL) node = node->parent;
        if (node != NULL) node = node->next;
    }
    return true;
}
#endif

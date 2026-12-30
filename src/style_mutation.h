#ifndef TILEFINCH_STYLE_MUTATION_H
#define TILEFINCH_STYLE_MUTATION_H

#include "tilefinch/js_runtime.h"
#include "tilefinch/layout.h"

/* Dependencies of the complete rule set. The layout pass folds these
   while building its keyed indexes; a script read before layout can
   obtain the same summary without building those indexes. */
enum {
    STYLE_READ_HAS = 1u,
    STYLE_READ_CUSTOM_HAS = 2u,
    STYLE_READ_ESCAPED_HAS = 4u,
    STYLE_READ_FOCUS = 8u,
    STYLE_READ_CONTROLS = 16u,
    STYLE_READ_STRUCTURE = 32u,
    STYLE_READ_SIBLING = 64u,
    STYLE_READ_EMPTY_SIBLING = 128u
};

uint8_t layout_style_dependencies(const Stylesheet *sheet, size_t *scans);
bool layout_reuse_reads_controls(const LayoutReuseCache *cache);

/* Shared by immediate script reads and delayed journal replay. Local
   changes still use each cache's own keyed sibling and :has() indexes. */
typedef enum {
    STYLE_REACH_LOCAL, STYLE_REACH_MEASUREMENTS, STYLE_REACH_CONTROLS
} StyleMutationReach;

/* `touches_controls`: a tree or text change involved a form control
   (ScriptMutationRecord.touches_controls). */
StyleMutationReach style_mutation_reach(
    const Stylesheet *sheet, bool reads_controls, bool touches_controls,
    uint16_t effects,
    const lxb_dom_node_t *node, const char *attribute, size_t length);
/* An element whose type, name, min, max, multiple or size is form state. */
bool style_node_is_control(const lxb_dom_node_t *node);
/* Whether a subtree, or with `children` only what is below its root, holds
   an element form state depends on; true past `limit` nodes. */
bool style_tree_holds_controls(const lxb_dom_node_t *node, bool children,
                               unsigned limit);
/* The element whose descendants can change form state with the child list of
   `parent`, or NULL: a select chooses among its options, and the first legend
   of a disabled fieldset spares what it holds. */
lxb_dom_node_t *style_choice_root(lxb_dom_node_t *parent);
/* The enclosing <select> when an attribute write on an <option> or <optgroup>
   can move which peer option matches :checked, or NULL. */
lxb_dom_node_t *style_choice_attribute_root(lxb_dom_node_t *node,
                                            const char *attribute,
                                            size_t length);
lxb_dom_node_t *style_direction_root(lxb_dom_node_t *node);

#endif

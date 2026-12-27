#ifndef TILEFINCH_STYLE_ANIMATIONS_H
#define TILEFINCH_STYLE_ANIMATIONS_H

/* CSS animations as a layer of the cascade (src/style_sheet/animations.c).
   Style resolution asks for the declarations an element's animations give
   it now; a page's clock moves them from one phase to the next. The page
   shows steps rather than frames: the first frame while a filled delay
   runs, the last one while the animation runs, then what its fill mode
   leaves. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/style.h"

typedef struct StyleAnimationEntry StyleAnimationEntry;

/* A document's animations; it lives in the document's node registry
   (document.c) and is all zero but for `budget` until one is found. */
typedef struct {
    Budget *budget;
    StyleAnimationEntry **buckets;
    size_t bucket_count;
    /* Oldest first, which is the order events leave in. */
    StyleAnimationEntry *first, *last;
    size_t count;
    /* The clock at the last pass. */
    double now;
    /* A script runtime drives the clock. Without one an animation counts
       as running, whatever its delay. */
    bool clocked;
    /* Styles are being read as they were before a change. */
    bool frozen;
    /* Entries stay allocated while a pass walks them. */
    bool busy;
} StyleAnimations;

/* The state for `node`'s document, or NULL (document.c). */
StyleAnimations *document_animations(const lxb_dom_node_t *node);

void style_animations_destroy(StyleAnimations *animations);
void style_animations_node_removed(StyleAnimations *animations,
                                   const lxb_dom_node_t *node);

/* Brings the animations of an element that declares some in step with its
   winning declarations and gives the text they add to the cascade, NULL
   for none. */
const char *style_animation_layer(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, PseudoElement pseudo,
                                  size_t *length);
/* The text as style_animation_layer last left it. */
/* The empty declarations that end the text of an animation shown at another
   frame than its last. */
#define STYLE_ANIMATION_STILL ";;"
const char *style_animation_text(const Stylesheet *sheet,
                                 const lxb_dom_node_t *node,
                                 PseudoElement pseudo, size_t *length);
/* Whether that text decides `property`, itself or by its shorthand. */
bool style_animation_decides(const Stylesheet *sheet,
                             const lxb_dom_node_t *node, const char *property,
                             size_t length);
/* The element declares no animation any more. */
void style_animation_drop(const lxb_dom_node_t *node, PseudoElement pseudo);

/* Writes the computed value of an animation property and gives its length,
   which is `size` or more when it did not fit. */
size_t style_animation_value(const Stylesheet *sheet, lxb_dom_node_t *node,
                           PseudoElement pseudo, StyleTransitionKind kind,
                           char *output, size_t size);

typedef enum {
    STYLE_ANIMATION_EVENT_CANCEL,
    STYLE_ANIMATION_EVENT_START,
    STYLE_ANIMATION_EVENT_ITERATION,
    STYLE_ANIMATION_EVENT_END
} StyleAnimationEventType;

typedef struct {
    StyleAnimationEventType type;
    lxb_dom_node_t *node;
    PseudoElement pseudo;
    const char *name;
    double elapsed;   /* seconds */
    double when;      /* when it was due, on the clock of `now` */
} StyleAnimationEvent;

typedef struct {
    double now;       /* milliseconds */
    /* Whether to report events, or only move the clocks. */
    bool deliver;
    /* Whether endless animations report their iterations. */
    bool iterations;
    void *context;
    /* Never 0; stays the same while no answer of `rendered` can change. */
    uint32_t generation;
    bool (*rendered)(void *context, lxb_dom_node_t *node);
    /* The declarations in `text` apply no longer, or apply from now on. */
    void (*changed)(void *context, lxb_dom_node_t *node, PseudoElement pseudo,
                    const char *text, size_t length);
    bool (*event)(void *context, const StyleAnimationEvent *event);
} StyleAnimationService;

/* One pass over the document's animations. Returns the milliseconds until
   the next is worth it, or a negative number when nothing is due. */
double style_animations_service(StyleAnimations *animations,
                                const Stylesheet *sheet,
                                const StyleAnimationService *service);

#endif

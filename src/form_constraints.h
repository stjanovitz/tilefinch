#ifndef TILEFINCH_FORM_CONSTRAINTS_H
#define TILEFINCH_FORM_CONSTRAINTS_H

#include "tilefinch/style.h"

/* Keep the low bits in sync with the ValidityState adapter in validation.js. */
enum {
    FORM_MISSING = 1, FORM_TYPE = 2, FORM_UNDER = 4, FORM_OVER = 8, FORM_STEP = 16,
    FORM_FAILURES = 31, FORM_HAS_RANGE = 32, FORM_BARRED = 64
};
unsigned form_constraints(const Stylesheet *sheet, lxb_dom_node_t *node, bool eligibility_only);
bool form_control_invalid(const Stylesheet *sheet, lxb_dom_node_t *node);
bool style_node_effectively_disabled(lxb_dom_node_t *node);

#endif

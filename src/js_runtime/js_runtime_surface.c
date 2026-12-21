/* Native Web surface installed after the bootstrap: the legacy Window and
   Document members, reflected content attributes, live NodeLists and the
   page dialogs. The fragments stay at their paths:
   src/bootstrap/global_owners.tsv names two of them.
   Part of the js_runtime owner (src/js_runtime/js_runtime_private.h). */

#include "js_runtime/js_runtime_private.h"

#include "js_runtime/legacy_surface.inc"
#include "js_runtime/reflected_attributes.inc"
#include "js_runtime/live_node_list.inc"
#include "js_runtime/page_dialogs.inc"

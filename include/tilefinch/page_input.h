#ifndef TILEFINCH_PAGE_INPUT_H
#define TILEFINCH_PAGE_INPUT_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/embed.h"

/* Common translation from a public input to engine work. The PSP supervises
   author callbacks and handles activation in its button loop; the library
   handles activation immediately. Neither path needs another frame or view.
   Keep constant events inline on the device. */
static inline bool tilefinch_dispatch_page_input(
    BrowserEngine *engine, TilefinchPageInput input, bool *activate, bool *changed)
{
    switch (input.kind) {
    case TILEFINCH_INPUT_POINTER:
        if ((unsigned)input.phase > TILEFINCH_POINTER_CANCEL) return false;
        return browser_engine_pointer_event(engine,
            (ControllerPointerPhase)(CONTROLLER_POINTER_MOVE + input.phase),
            input.x, input.y, activate, changed);
    case TILEFINCH_INPUT_FOCUS_AT:
        return browser_engine_focus_at(engine, input.x, input.y);
    case TILEFINCH_INPUT_NEXT:
    case TILEFINCH_INPUT_PREVIOUS:
        return browser_engine_focus_move(engine, input.kind == TILEFINCH_INPUT_NEXT);
    case TILEFINCH_INPUT_SPATIAL:
    case TILEFINCH_INPUT_ARROW:
        if ((unsigned)input.direction > TILEFINCH_RIGHT) return false;
        return input.kind == TILEFINCH_INPUT_ARROW
            ? browser_engine_press_arrow(engine, (ControllerFocusDirection)input.direction)
            : browser_engine_focus_direction(engine, (ControllerFocusDirection)input.direction);
    case TILEFINCH_INPUT_SCROLL:
        return browser_engine_scroll_by(engine, input.y);
    default:
        return false;
    }
}
#endif

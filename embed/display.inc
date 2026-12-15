#ifndef TILEFINCH_LIBRARY_DISPLAY
#error "library display builds only"
#endif
/* The view calls of tilefinch/display.h that need the engine. */
#include "tilefinch/display.h"
#include "../src/frame_damage.h"

_Static_assert(TILEFINCH_DAMAGE_RECT_LIMIT == TF_DAMAGE_RECT_LIMIT, "rectangle limit");

bool tilefinch_view_take_damage(TilefinchView *view, TilefinchDamage *damage,
    TilefinchRect *rects, unsigned capacity)
{
    if (!active(view) || !damage || damage->struct_size != sizeof(*damage) || !rects ||
        !capacity) return false;
    TfDamageRect taken[TF_DAMAGE_RECT_LIMIT];
    unsigned limit = capacity < TF_DAMAGE_RECT_LIMIT ? capacity : TF_DAMAGE_RECT_LIMIT;
    unsigned count = 0;
    bool full = false, merged = false;
    int width = 0, height = 0;
    if (!browser_engine_take_damage(view->engine, taken, limit, &count, &full, &merged,
                                    &width, &height)) return false;
    *damage = (TilefinchDamage){.struct_size = sizeof(*damage), .count = count, .full = full,
        .merged = merged, .width = width, .height = height};
    int left = width, top = height, right = 0, bottom = 0;
    for (unsigned i = 0; i < count; ++i) {
        const TfDamageRect *r = &taken[i];
        rects[i] = (TilefinchRect){r->x, r->y, r->width, r->height};
        if (r->x < left) left = r->x;
        if (r->y < top) top = r->y;
        if (r->x + r->width > right) right = r->x + r->width;
        if (r->y + r->height > bottom) bottom = r->y + r->height;
    }
    if (count) damage->bounds = (TilefinchRect){left, top, right - left, bottom - top};
    return true;
}

bool tilefinch_view_damage_all(TilefinchView *view)
{
    return active(view) && browser_engine_damage_all(view->engine);
}

bool tilefinch_view_hold_frame(TilefinchView *view)
{
    return active(view) && !draft_waiting(view) && browser_engine_hold_frame(view->engine);
}

bool tilefinch_view_release_frame(TilefinchView *view)
{
    return active(view) && browser_engine_release_frame(view->engine);
}

bool tilefinch_view_frame_status(const TilefinchView *view, TilefinchFrameStatus *status)
{
    if (!view || !active((TilefinchView *)view) || !status
        || status->struct_size != sizeof(*status)) return false;
    bool held = false, waiting = false, pending = false;
    if (!browser_engine_frame_status(view->engine, &held, &waiting, &pending)) return false;
    *status = (TilefinchFrameStatus){.struct_size = sizeof(*status), .held = held,
        .paint_waiting = waiting, .damage_pending = pending};
    return true;
}

#ifndef TILEFINCH_DISPLAY_DEVICE_H
#define TILEFINCH_DISPLAY_DEVICE_H

#include "tilefinch/embed.h"

/* Static device variant only. The startup frame is synchronous; once
   interactive, use the ordinary bounded tilefinch_view_paint() API. */
bool tilefinch_view_clear_display(TilefinchView *, uint16_t background);
bool tilefinch_view_render_initial(TilefinchView *);
struct CanvasGePresenter;
/* Return negative to refuse publication, zero for CPU copy, positive if
   the accelerated presenter wrote these rows. NULL view means no page. */
int tilefinch_view_publish_canvas(TilefinchView *, struct CanvasGePresenter *,
        const uint16_t *frame, uint16_t *back, size_t stride, unsigned width,
        unsigned top, unsigned end, bool owner);

#endif

#ifndef TILEFINCH_LIBRARY_DISPLAY
#error "library display builds only"
#endif
/* The engine's frame damage tracker (src/frame_damage.h). Included by
   src/browser_engine/browser_engine_render.c. */

/* For a cache that is about to compose into the engine framebuffer. */
static bool browser_engine_display_bind(BrowserEngine *engine, TileCache *cache)
{
    tf_damage_bind(&engine->damage, cache);
    return true;
}

static bool browser_engine_display_ready(const BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && engine->framebuffer != NULL;
}

bool browser_engine_take_damage(BrowserEngine *engine, TfDamageRect *rects, unsigned limit,
                                unsigned *count, bool *full, bool *merged,
                                int *width, int *height)
{
    if (!browser_engine_display_ready(engine) || rects == NULL || limit == 0
        || count == NULL || full == NULL || merged == NULL
        || width == NULL || height == NULL) return false;
    *width = engine->config.device.framebuffer_width;
    *height = engine->config.device.framebuffer_height;
    *count = tf_damage_take(&engine->damage, *width, *height, rects, limit,
                            full, merged);
    return true;
}

bool browser_engine_damage_all(BrowserEngine *engine)
{
    if (!browser_engine_display_ready(engine)) return false;
    tf_damage_reset(&engine->damage);
    /* Paint once, so that the whole frame goes out on a page that does not
       change too. A held frame paints after the release. Without a loaded
       page the next frame is the load's, which is whole anyway. */
    if (engine->frame_held) engine->held_repaint = true;
    else if (engine->render_ready && engine->navigation.page.loaded)
        engine->paint_requested = true;
    return true;
}

bool browser_engine_hold_frame(BrowserEngine *engine)
{
    /* Refuse while tiles are being prepared: scripts wait for that work in
       a budgeted turn, and it could not finish during the hold. */
    if (!browser_engine_display_ready(engine) || engine->frame_held
        || !engine->render_ready || !engine->render.presented_scroll_valid
        || browser_engine_render_frame_pending(engine)) return false;
    engine->frame_held = true;
    return true;
}

bool browser_engine_release_frame(BrowserEngine *engine)
{
    if (engine == NULL || !engine->frame_held) return false;
    engine->frame_held = false;
    if (engine->held_repaint) {
        tf_damage_reset(&engine->damage);
        if (engine->render_ready && engine->navigation.page.loaded)
            engine->paint_requested = true;
    }
    engine->held_repaint = false;
    engine->held_paint_waiting = false;
    return true;
}

bool browser_engine_frame_held(const BrowserEngine *engine)
{
    return engine != NULL && engine->frame_held;
}

bool browser_engine_frame_status(const BrowserEngine *engine, bool *held,
                                 bool *paint_waiting, bool *damage_pending)
{
    if (!browser_engine_display_ready(engine)) return false;
    *held = engine->frame_held;
    *paint_waiting = engine->frame_held
        && (engine->held_paint_waiting || engine->held_repaint || engine->paint_requested);
    *damage_pending = tf_damage_pending(&engine->damage);
    return true;
}

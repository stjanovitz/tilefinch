/* Native hosts route actions between input and navigation. Keep the form
   in caller storage (one per dispatch), never in the view or an event queue. */
TilefinchPreviewAction tilefinch_view_activate_preview(TilefinchView *v, bool point,
                                                     int x, int y, TilefinchAction *action)
{
    if (!active(v) || !action || draft_waiting(v) ||
        (point && (x < 0 || x >= v->display.width || y < 0 || y >= v->display.height)))
        return TILEFINCH_PREVIEW_NONE;
    return browser_engine_provisional_activate(v->engine, point, x, y, action);
}

bool tilefinch_view_take_activation(TilefinchView *v)
{
    return active(v) && !draft_waiting(v) && browser_engine_take_deferred_activation(v->engine);
}

bool tilefinch_view_take_press_frame(TilefinchView *v)
{
    return active(v) && browser_engine_take_press_preview(v->engine);
}

bool tilefinch_view_activate_action(TilefinchView *v, TilefinchAction *action)
{
    return active(v) && action && !request_blocks_input(v)
        && browser_engine_activate(v->engine, action);
}

TilefinchDeferredKind tilefinch_view_take_deferred(TilefinchView *v, TilefinchDeferred *next)
{
    if (!active(v) || !next || draft_waiting(v) || v->tabs.transition.pending ||
        browser_engine_navigation_pending(v->engine)) return TILEFINCH_DEFERRED_NONE;
    return browser_engine_take_deferred_navigation(v->engine, next);
}

bool tilefinch_view_run_action(TilefinchView *v, const TilefinchAction *action)
{
    if (!active(v) || !action || draft_waiting(v)) return false;
    if (!tilefinch_action_info(action).navigates)
        return browser_engine_execute_action(v->engine, action, v->load.document_limit, v->load.timeout_ms);
    return begin_host_load(v, (BrowserTurnRequest){.action = action,
        .maximum_bytes = v->load.document_limit, .timeout_ms = v->load.timeout_ms}) == TILEFINCH_NAV_LOADING;
}

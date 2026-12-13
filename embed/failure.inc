static TilefinchFailureCode public_failure(TilefinchDiagnosticCode code)
{
    switch (code) {
        case TILEFINCH_DIAGNOSTIC_INVALID_INPUT: return TILEFINCH_FAILURE_INVALID;
        case TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED: return TILEFINCH_FAILURE_MEMORY;
        case TILEFINCH_DIAGNOSTIC_LIMIT_REACHED: return TILEFINCH_FAILURE_LIMIT;
        case TILEFINCH_DIAGNOSTIC_TIMEOUT: return TILEFINCH_FAILURE_TIMEOUT;
        case TILEFINCH_DIAGNOSTIC_NETWORK_FAILED: return TILEFINCH_FAILURE_NETWORK;
        case TILEFINCH_DIAGNOSTIC_PARSE_FAILED: return TILEFINCH_FAILURE_PARSE;
        case TILEFINCH_DIAGNOSTIC_SCRIPT_FAILED: return TILEFINCH_FAILURE_SCRIPT;
        case TILEFINCH_DIAGNOSTIC_LAYOUT_FAILED: return TILEFINCH_FAILURE_LAYOUT;
        case TILEFINCH_DIAGNOSTIC_RENDER_FAILED: return TILEFINCH_FAILURE_RENDER;
        default: return TILEFINCH_FAILURE_OTHER;
    }
}

static bool view_failure(TilefinchView *view, TilefinchOperation operation,
                         TilefinchFailureCode code, const char *message)
{
    view->error = message;
    view->failure = (TilefinchFailure){.code = code, .operation = operation};
    return false;
}

static void clear_operation_error(TilefinchView *view)
{
    view->error = NULL;
    if (view->failure.operation != TILEFINCH_OPERATION_NAVIGATION)
        view->failure = (TilefinchFailure){0};
}

bool tilefinch_view_failure(const TilefinchView *view, TilefinchFailure *failure)
{
    if (!active(view) || !failure) return false;
    *failure = view->failure;
    failure->page_loaded = browser_engine_page_loaded(view->engine);
    failure->can_retry = tilefinch_view_can_retry(view);
    return failure->code != TILEFINCH_FAILURE_NONE;
}

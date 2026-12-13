#ifndef TILEFINCH_VIEW_INTERNAL_H
#define TILEFINCH_VIEW_INTERNAL_H

#include "tilefinch/advanced.h"
#include "tilefinch/preferences.h"
#include "tilefinch/browser_engine.h"

/* White-box tests and validation-only instrumentation. Never installed. */
BrowserEngine *tilefinch_view_engine(TilefinchView *view);

#endif

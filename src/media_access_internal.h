#ifndef TILEFINCH_MEDIA_ACCESS_INTERNAL_H
#define TILEFINCH_MEDIA_ACCESS_INTERNAL_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/media_access.h"

/* View-owned; the replay harness can exercise transport without a DOM. */
struct TilefinchMediaAccess {
    Budget *budget;
    BrowserSession *session;
    BrowserEngine *engine;
};

#endif

#ifndef TILEFINCH_PAGE_CAPTIONS_H
#define TILEFINCH_PAGE_CAPTIONS_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/media_access.h"

/* The HTML video element's tracks live with its route, not with a particular
   codec attempt. No DOM reference survives the activation. */
PageCaptions *page_captions_collect(BrowserEngine *engine, int64_t handle);

/* The consumer owns the parser and keeps it alive until completion/cancel.
   Every pump is bounded; a completed transfer releases its scheduler. */
uint64_t page_captions_start(PageCaptions *captions, BrowserSession *session,
    const char *document_url, const TilefinchContentSecurityPolicy *policy,
    WebVttBuilder *builder);

#endif

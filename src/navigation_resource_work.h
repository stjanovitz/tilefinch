#ifndef TILEFINCH_NAVIGATION_RESOURCE_WORK_H
#define TILEFINCH_NAVIGATION_RESOURCE_WORK_H

#include "tilefinch/navigation.h"

/* No-fail shell adoption after damage publication, before script notification. */
void navigation_commit_presentation(NavigationSession *, NavigationUserCssTransaction *,
                                    void (*adopt_shell)(void *), void *opaque);

#ifdef TILEFINCH_HOST_VIEWS
NavigationUserCssTransaction *navigation_resize_begin(NavigationSession *, int width, int height);
#endif
/* BrowserEngine joins the shared image worker when its final view closes.
   Discard only this view's navigation state. */
void navigation_destroy_managed(NavigationSession *session);

/* Owner-thread only. The choice is for immediate dispatch, not a queued
   pointer or a ticket that can survive a navigation. */
typedef enum {
    RESOURCE_NONE, RESOURCE_YIELD, RESOURCE_REPAIR, RESOURCE_PUBLISH,
    RESOURCE_WEB_FONT, RESOURCE_LOCAL_FONT, RESOURCE_DEFERRED_IMAGE,
    RESOURCE_VISUAL_BATCH, RESOURCE_IMAGE_SCAN, RESOURCE_VIEWPORT
} NavigationResourceWork;

NavigationResourceWork navigation_choose_resource(NavigationSession *session,
    bool local_font, bool images_only);
NavigationBackgroundWorkOutcome navigation_dispatch_resource(
    NavigationSession *session, NavigationResourceWork work);

#endif

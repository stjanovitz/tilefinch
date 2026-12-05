#ifndef TILEFINCH_VIEW_INTERNAL_H
#define TILEFINCH_VIEW_INTERNAL_H

#include "tilefinch/embed.h"
#include "tilefinch/browser_engine.h"

/* In-tree bridge for existing desktop profiles, native chrome and tests.
   Not part of the installed interface. */
TilefinchView *tilefinch_view_create_config(const BrowserConfig *config,
                                         char *error, size_t capacity);
BrowserEngine *tilefinch_view_engine(TilefinchView *view);
void tilefinch_view_note_user_input(TilefinchView *view);
const char *tilefinch_view_take_unsupported_media(TilefinchView *view);

#endif

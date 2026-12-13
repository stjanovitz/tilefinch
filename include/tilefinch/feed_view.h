#ifndef TILEFINCH_FEED_VIEW_H
#define TILEFINCH_FEED_VIEW_H

#include "tilefinch/document.h"
#include "tilefinch/url.h"

#include "tilefinch/page_snapshot.h"
#define FEED_VIEW_BYTES (512u * 1024u)

/* Discover only explicit alternates. Optional target receives the resolved
   address of one selection, not a persistent list of untrusted URLs. */
void feed_discover(PocDocument *document, const char *url, FeedChoices *choices,
                   size_t selection, char *target);

bool feed_content_type(const char *mime, bool include_xml);
bool feed_xml_root(const unsigned char *data, size_t length);
/* Returns inert, escaped markup owned by budget; no external resolution. */
char *feed_render(Budget *budget, const char *url, const unsigned char *data,
                  size_t length, int64_t now, bool automatic);

/* Ordinals count usable entries only. Zero next means the last batch. */
char *feed_render_page(Budget *budget, const char *url, const unsigned char *data,
                       size_t length, int64_t now, bool automatic,
                       uint16_t first, uint16_t *next);

#endif

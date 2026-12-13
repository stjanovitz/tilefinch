#ifndef TILEFINCH_DEVICE_VIEW_FIXTURE_H
#define TILEFINCH_DEVICE_VIEW_FIXTURE_H
/* White-box setup for synthetic test pages. Not available to the PSP. */
#include "../embed/view_internal.h"
#include "tilefinch/offline_download.h"

TilefinchView *tilefinch_device_create(const BrowserConfig *config, char *error, size_t capacity);
TilefinchView *offline_library_test_view(BrowserEngine *, Budget *, BrowserSession *, const char *);
OfflineDownloadManager *offline_library_test_worker(TilefinchView *);
#endif

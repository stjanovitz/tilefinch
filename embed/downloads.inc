_Static_assert(TILEFINCH_DOWNLOAD_NAME == FILE_DOWNLOAD_FILENAME_LIMIT &&
               TILEFINCH_DOWNLOAD_PATH == FILE_DOWNLOAD_PATH_LIMIT, "download limits");

bool tilefinch_download_preview(const char *url, TilefinchDownloadPreview *preview)
{
    if (!preview) return false;
    *preview = (TilefinchDownloadPreview){0};
    return url && strnlen(url, OFFLINE_LIBRARY_URL_LIMIT) < OFFLINE_LIBRARY_URL_LIMIT
        && file_download_url_supported(url)
        && file_download_filename(url, NULL, preview->name)
        && tilefinch_url_origin(url, preview->origin, sizeof(preview->origin));
}

#ifdef TILEFINCH_DEVICE_VIEW
/* Exactly one device view. Reserve the existing two fixed blocks here,
   not a second copy in the frontend or a new charge against page RAM. */
static OfflineDownloadManager device_downloads;
static OfflineLibrary device_library;

static bool open_queue(TilefinchView *v, Budget *budget, BrowserSession *session,
                       const char *directory)
{
    if (v->library.queue || device_downloads.library || !directory || !*directory
        || strnlen(directory, OFFLINE_LIBRARY_DIRECTORY_LIMIT) >= OFFLINE_LIBRARY_DIRECTORY_LIMIT)
        return false;
    offline_library_init(&device_library, budget, directory);
    offline_download_manager_init(&device_downloads, budget, session, &device_library);
    v->library.downloads = &device_library;
    v->library.queue = &device_downloads;
    return true;
}

bool tilefinch_view_open_downloads(TilefinchView *v, const char *directory)
{
    return active(v) && open_queue(v, browser_engine_budget(v->engine),
                                   browser_engine_session(v->engine), directory);
}

/* Native app/ZIP operations use the same index as the transfer service. */
OfflineLibrary *offline_library_attached(TilefinchView *v)
{
    if (!active(v) || !v->library.queue) return NULL;
    return v->library.downloads;
}

#ifdef TILEFINCH_HOST_VIEWS
/* Standalone storage tests supply a real session without a browser owner. */
TilefinchView *offline_library_test_view(BrowserEngine *engine, Budget *budget, BrowserSession *session, const char *dir)
{
    static TilefinchView storage;
    if (storage.library.queue) return NULL;
    memset(&storage, 0, sizeof(storage));
    storage.engine = engine;
    return open_queue(&storage, budget, session, dir) ? &storage : NULL;
}

OfflineDownloadManager *offline_library_test_worker(TilefinchView *v)
{
    return v->library.queue;
}
#endif

bool tilefinch_view_download_path(TilefinchView *v, uint32_t id, char *path, size_t capacity)
{
    if (!path || !capacity) return false;
    path[0] = 0;
    const OfflineLibraryItem *item = active(v) && v->library.downloads
        ? offline_library_find(v->library.downloads, id) : NULL;
    return item && item->type == OFFLINE_ITEM_FILE && item->state == OFFLINE_ITEM_READY &&
           file_download_path(v->library.downloads, id, path, capacity);
}
#else
bool tilefinch_view_open_downloads(TilefinchView *v, const char *dir)
{
    if (!active(v) || v->library.downloads || !v->handle_downloads || !dir || !*dir
        || strnlen(dir, OFFLINE_LIBRARY_DIRECTORY_LIMIT) >= OFFLINE_LIBRARY_DIRECTORY_LIMIT
        || !directory_available(NULL, dir))
        return false;
    Budget *budget = browser_engine_budget(v->engine);
    OfflineLibrary *library = budget_malloc_category(budget, BUDGET_CATEGORY_SESSION,
                                                      sizeof(*library));
    if (!library) return false;
    offline_library_init(library, budget, dir);
    if (!offline_library_load(library) ||
        !(v->library.transfer = file_download_create(budget, browser_engine_session(v->engine), library))) {
        budget_free(budget, library);
        return false;
    }
    v->library.downloads = library;
    v->library.changed = true;
    return true;
}

static const OfflineLibraryItem *download_item(TilefinchView *v, uint32_t id)
{
    if (!active(v) || !v->library.downloads) return NULL;
    const OfflineLibraryItem *item = offline_library_find(v->library.downloads, id);
    return item && item->type == OFFLINE_ITEM_FILE ? item : NULL;
}

size_t tilefinch_view_downloads(TilefinchView *v, TilefinchDownload *rows, size_t capacity)
{
    if (!active(v) || !v->library.downloads || (capacity && !rows)) return 0;
    size_t count = 0;
    for (size_t i = 0; i < v->library.downloads->count; i++) {
        const OfflineLibraryItem *item = &v->library.downloads->items[i];
        if (item->type != OFFLINE_ITEM_FILE || count++ >= capacity) continue;
        TilefinchDownload *row = rows + count - 1;
        *row = (TilefinchDownload){.id = item->id, .received = item->downloaded_bytes,
            .total = item->content_bytes};
        switch (item->state) {
        case OFFLINE_ITEM_QUEUED: row->state = TILEFINCH_DOWNLOAD_QUEUED; break;
        case OFFLINE_ITEM_DOWNLOADING: row->state = TILEFINCH_DOWNLOAD_ACTIVE; break;
        case OFFLINE_ITEM_PAUSED: row->state = TILEFINCH_DOWNLOAD_PAUSED; break;
        case OFFLINE_ITEM_READY: row->state = TILEFINCH_DOWNLOAD_READY; break;
        default: row->state = TILEFINCH_DOWNLOAD_FAILED; break;
        }
        snprintf(row->name, sizeof(row->name), "%s", item->title);
        snprintf(row->failure, sizeof(row->failure), "%s", item->failure_reason);
        uint64_t free_space;
        (void)file_download_progress(v->library.transfer, item->id, &row->total,
                                     &free_space, &row->bytes_per_second);
    }
    return count;
}

static bool queue_file(TilefinchView *v, uint64_t request, uint32_t *id, bool media)
{
    if (!id || !offered_request(v, request) || !v->library.downloads) return false;
    if (media) {
        if ((v->native.kind != TILEFINCH_EVENT_AUDIO && v->native.kind != TILEFINCH_EVENT_VIDEO)
            || v->native.command != TILEFINCH_MEDIA_PLAY) return false;
    } else if (v->native.kind != TILEFINCH_EVENT_DOWNLOAD) return false;
    if (!v->native.url || !file_download_enqueue(v->library.downloads, v->native.url, NULL, id, NULL, 0))
        return false;
    if (media) (void)tilefinch_view_answer_request(v, request, false);
    else forget_request(v);
    v->library.changed = true;
    return true;
}

bool tilefinch_view_queue_download(TilefinchView *v, uint64_t request, uint32_t *id)
{
    return queue_file(v, request, id, false);
}

bool tilefinch_view_queue_media_download(TilefinchView *v, uint64_t request, uint32_t *id)
{
    return queue_file(v, request, id, true);
}

#endif

uint32_t tilefinch_view_active_download(const TilefinchView *v)
{
    uint32_t id = 0;
    if (!active(v)) return 0;
#ifdef TILEFINCH_DEVICE_VIEW
    (void)offline_download_manager_active(v->library.queue, &id);
#else
    (void)file_download_active(v->library.transfer, &id);
#endif
    return id;
}

TilefinchTransfer tilefinch_view_pump_download(TilefinchView *v)
{
#ifdef TILEFINCH_DEVICE_VIEW
    return active(v) ? offline_download_manager_pump(v->library.queue) : (TilefinchTransfer){0};
#else
    uint32_t id = tilefinch_view_active_download(v);
    if (!id) return (TilefinchTransfer){0};
    const OfflineLibraryItem *item = download_item(v, id);
    uint64_t received = item ? item->downloaded_bytes : 0;
    bool changed = file_download_pump(v->library.transfer);
    if (!file_download_active(v->library.transfer, NULL)) {
        v->library.changed = true;
        return (TilefinchTransfer){item && item->state == OFFLINE_ITEM_READY
            ? TILEFINCH_TRANSFER_FILE : TILEFINCH_TRANSFER_STOPPED, id, 0};
    }
    if (changed || (item && item->downloaded_bytes != received)) v->library.changed = true;
    return (TilefinchTransfer){0};
#endif
}

bool tilefinch_view_start_download(TilefinchView *v, uint32_t id)
{
#ifdef TILEFINCH_DEVICE_VIEW
    return active(v) && v->library.queue && offline_download_manager_start(v->library.queue, id);
#else
    if (!download_item(v, id)) return false;
    v->library.changed = true;
    return file_download_start(v->library.transfer, id);
#endif
}

bool tilefinch_view_pause_download(TilefinchView *v, uint32_t id)
{
#ifdef TILEFINCH_DEVICE_VIEW
    return active(v) && v->library.queue && offline_download_manager_pause(v->library.queue, id);
#else
    if (!download_item(v, id) || !file_download_pause(v->library.transfer, id)) return false;
    v->library.changed = true;
    return true;
#endif
}

#ifndef TILEFINCH_DEVICE_VIEW
static bool remove_download(TilefinchView *v, uint32_t id, bool completed)
{
    const OfflineLibraryItem *item = download_item(v, id);
    if (!item || (item->state == OFFLINE_ITEM_READY) != completed) return false;
    uint32_t current;
    if (file_download_active(v->library.transfer, &current) && current == id &&
        !tilefinch_view_pause_download(v, id)) return false;
    if (!offline_library_remove(v->library.downloads, id)) return false;
    v->library.changed = true;
    return true;
}

bool tilefinch_view_cancel_download(TilefinchView *v, uint32_t id)
{
    return remove_download(v, id, false);
}

bool tilefinch_view_delete_download(TilefinchView *v, uint32_t id)
{
    return remove_download(v, id, true);
}

bool tilefinch_view_download_path(TilefinchView *v, uint32_t id, char *path, size_t capacity)
{
    if (!path || !capacity) return false;
    path[0] = 0;
    const OfflineLibraryItem *item = download_item(v, id);
    return item && item->state == OFFLINE_ITEM_READY &&
           file_download_path(v->library.downloads, id, path, capacity);
}
#endif

bool tilefinch_view_close_downloads(TilefinchView *v)
{
    if (!active(v) || !v->library.downloads) return false;
    tilefinch_view_discard_file(v);
    tilefinch_view_discard_app(v);
    v->library.opened_app_document_id = 0;
    v->library.opened_app_id = 0;
#ifdef TILEFINCH_DEVICE_VIEW
    offline_download_manager_destroy(v->library.queue);
    v->library.queue->library = NULL;
    v->library.queue = NULL;
#else
    file_download_destroy(v->library.transfer);
    budget_free(browser_engine_budget(v->engine), v->library.downloads);
    v->library.transfer = NULL;
    v->library.changed = true;
#endif
    v->library.downloads = NULL;
    return true;
}

bool tilefinch_view_download_policy(TilefinchView *v, int height,
                                    bool (*cancel)(void *), void *user)
{
#ifdef TILEFINCH_DEVICE_VIEW
    if (!active(v) || !v->library.queue) return false;
    offline_download_manager_set_cancel(v->library.queue, cancel, user);
    offline_download_manager_set_maximum_height(v->library.queue, height);
    return true;
#else
    (void)v; (void)height; (void)cancel; (void)user;
    return false;
#endif
}

const char *tilefinch_view_download_error(TilefinchView *v)
{
#ifdef TILEFINCH_DEVICE_VIEW
    if (active(v) && v->library.queue) return v->library.queue->error;
#else
    (void)v;
#endif
    return "";
}

TilefinchQueueResult tilefinch_view_download_file(TilefinchView *v, const char *url,
    const char *name, char *error, size_t capacity)
{
    uint32_t id;
    if (!active(v) || !v->library.downloads || !url ||
        !file_download_enqueue(v->library.downloads, url, name, &id, error, capacity))
        return TILEFINCH_QUEUE_REFUSED;
    v->library.changed = true;
    if (tilefinch_view_active_download(v)) return TILEFINCH_QUEUE_WAITING;
    return tilefinch_view_start_download(v, id) ? TILEFINCH_QUEUE_STARTED : TILEFINCH_QUEUE_RETRY;
}

bool tilefinch_view_download_progress(TilefinchView *v, uint32_t id,
                                      TilefinchDownloadProgress *out)
{
    if (!out) return false;
    *out = (TilefinchDownloadProgress){0};
#ifdef TILEFINCH_DEVICE_VIEW
    OfflineDownloadSnapshot snapshot;
    if (!active(v) || !offline_download_manager_snapshot(v->library.queue, id, &snapshot)) return false;
    *out = (TilefinchDownloadProgress){snapshot.downloaded_bytes, snapshot.total_bytes,
                                       snapshot.available_bytes, snapshot.bytes_per_second};
#else
    const OfflineLibraryItem *item = download_item(v, id);
    if (!item) return false;
    out->downloaded_bytes = item->downloaded_bytes;
    if (item->state == OFFLINE_ITEM_READY) out->total_bytes = item->content_bytes;
    else (void)file_download_progress(v->library.transfer, id, &out->total_bytes,
                                       &out->available_bytes, &out->bytes_per_second);
#endif
    return true;
}

uint32_t tilefinch_view_start_next_download(TilefinchView *v)
{
    if (!active(v) || !v->library.downloads) return 0;
#ifdef TILEFINCH_DEVICE_VIEW
    uint32_t id = 0;
    return offline_download_manager_start_next_queued(v->library.queue, &id) ? id : 0;
#else
    if (tilefinch_view_active_download(v)) return 0;
    for (size_t i = 0; i < v->library.downloads->count; ++i) {
        const OfflineLibraryItem *item = v->library.downloads->items + i;
        if (item->type == OFFLINE_ITEM_FILE && item->state == OFFLINE_ITEM_QUEUED)
            return tilefinch_view_start_download(v, item->id) ? item->id : 0;
    }
    return 0;
#endif
}

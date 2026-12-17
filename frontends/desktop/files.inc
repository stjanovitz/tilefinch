/* The native picker may complete on a worker, even after navigation.
   Never give it a pointer to the stack, view or renderer. One dialog at
   a time in this single-window application; service() consumes the copy. */
static struct {
    SDL_AtomicInt ready;
    uint64_t request;
    bool save;
    char path[4096];
} picker;

static void SDLCALL file_chosen(void *unused, const char *const *files, int filter)
{
    (void)unused;
    (void)filter;
    const char *path = files && files[0] ? files[0] : "";
    if (SDL_strlcpy(picker.path, path, sizeof(picker.path)) >= sizeof(picker.path))
        picker.path[0] = 0;
    SDL_SetAtomicInt(&picker.ready, 1);
}

static bool submit_file(Desktop *app, uint64_t request, const char *path)
{
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE ||
        info.size < 0 || info.size > TILEFINCH_FILE_LIMIT) return false;
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *sep = slash && backslash ? (slash > backslash ? slash : backslash)
                                         : (slash ? slash : backslash);
    const char *name = sep ? sep + 1 : path;
    SDL_IOStream *in = SDL_IOFromFile(path, "rb");
    if (!in) return false;
    size_t length = (size_t)info.size;
    unsigned char *data = SDL_malloc(length + 1);
    bool ok = data && SDL_ReadIO(in, data, length + 1) == length
        && SDL_GetIOStatus(in) == SDL_IO_STATUS_EOF;
    if (!SDL_CloseIO(in)) ok = false;
    if (ok) ok = tilefinch_view_answer_file(app->view, request, name, "", data, length);
    SDL_free(data);
    return ok;
}

static void finish_picker(Desktop *app)
{
    if (!picker.request || !SDL_GetAtomicInt(&picker.ready)) return;
    if (tilefinch_view_pending_request(app->view) == picker.request) {
        if (picker.save) {
            const void *data;
            size_t length;
            bool ok = false;
            if (picker.path[0] && tilefinch_view_request_bytes(app->view, picker.request, &data, &length)) {
                /* Never truncate a pre-existing file, even if the dialog
                   allowed replacement. Remove only our own partial write. */
                FILE *f = fopen(picker.path, "wbx");
                if (f) {
                    ok = fwrite(data, 1, length, f) == length;
                    if (fclose(f)) ok = false;
                    if (!ok) remove(picker.path);
                }
            }
            tilefinch_view_answer_request(app->view, picker.request, ok);
            app->notice = ok ? "Saved" : picker.path[0] ? "Cannot save; choose a new file" : NULL;
        } else if (!picker.path[0] || !submit_file(app, picker.request, picker.path)) {
            (void)tilefinch_view_answer_request(app->view, picker.request, false);
            app->notice = picker.path[0] ? "Cannot attach file (256 KiB maximum)" : NULL;
        } else app->notice = "File selected";
        app->display_dirty = true;
    }
    picker.request = 0;
    picker.save = false;
    picker.path[0] = 0;
    SDL_SetAtomicInt(&picker.ready, 0);
}

static bool accept_download(Desktop *app, uint64_t request, bool media)
{
    uint32_t id;
    bool queued = media ? tilefinch_view_queue_media_download(app->view, request, &id)
                        : tilefinch_view_queue_download(app->view, request, &id);
    if (!queued) return false;
    app->notice = tilefinch_view_start_download(app->view, id)
        ? "Downloading - see Tabs > Downloads" : "Queued - see Tabs > Downloads";
    app->display_dirty = true;
    return true;
}

/* Keep the command that was shown. A transfer can finish between the
   press and release; a stale Pause must never become Copy or Delete. */
static void transfer_action(Desktop *app, Command cmd, uint32_t id, bool remove)
{
    if (remove) {
        bool ready = cmd == COPY_PATH;
        ask(app, 0, ready ? DELETE_FILE : DISCARD_PARTIAL, id,
            ready ? "Keep file" : "Keep download",
            ready ? "Delete downloaded file" : "Discard partial download");
    } else if (cmd == COPY_PATH) {
        char path[2048];
        app->notice = tilefinch_view_download_path(app->view, id, path, sizeof(path))
            && SDL_SetClipboardText(path) ? "Download path copied" : "File unavailable";
    } else if (cmd == PAUSE_FILE) {
        app->notice = tilefinch_view_pause_download(app->view, id)
            ? "Download paused" : "Cannot pause download";
    } else app->notice = tilefinch_view_start_download(app->view, id)
            ? "Downloading" : "Cannot start download";
}

static void download_menu(Desktop *app)
{
    TilefinchDownload files[MENU_LIMIT];
    size_t n = tilefinch_view_downloads(app->view, files, MENU_LIMIT);
    if (n > MENU_LIMIT) n = MENU_LIMIT;
    app->display_dirty = true;
    if (!n) { app->notice = "No downloads"; return; }
    Menu *m = &app->menu;
    *m = (Menu){0};
    for (size_t i = 0; i < n; i++) {
        const TilefinchDownload *file = files + i;
        bool active = file->state == TILEFINCH_DOWNLOAD_ACTIVE;
        bool ready = file->state == TILEFINCH_DOWNLOAD_READY;
        char label[288];
        const char *done = "Copy path";
#ifdef DESKTOP_MEDIA
        done = "Copy path (P: play)";
#endif
        SDL_snprintf(label, sizeof(label), "%s   %llu KiB   %s", ready ? done :
            active ? "Pause" : file->state == TILEFINCH_DOWNLOAD_FAILED ? "Retry" : "Resume",
            (unsigned long long)(file->received / 1024), file->name);
        add_row(m, ready ? COPY_PATH : active ? PAUSE_FILE : START_FILE, file->id, label);
    }
    open_menu(app, WIDTH - MENU_WIDTH - 4, BAR);
}

/* Storage operations use fixed slots. The host's page filesystem is
   unrelated, and never receives calls for these objects. */
TilefinchContext *tilefinch_app_store_open(size_t bytes, const TilefinchHostServices *host,
    const TilefinchAppConfig *fallback, const TilefinchAppStore *s)
{
    if (!s || s->struct_size != sizeof(*s) || !s->acquire || !s->release ||
        !s->read || !s->move || !s->discard || !s->replace_state ||
        !s->acquire(s->user)) return NULL;
    TilefinchContext *ctx=tilefinch_app_context_create(bytes,host,fallback);
    if (!ctx) { s->release(s->user); return NULL; }
    ctx->store=*s;
    ctx->builtin=*fallback;
    return ctx;
}

bool tilefinch_app_update_policy(TilefinchContext *ctx, uint32_t contract, unsigned ms)
{
    if (!registered(ctx) || !ctx->builtin.count || ctx->runner.config.context ||
        ms>3600000) return false;
    ctx->contract=contract;
    ctx->probation_ms=ms;
    return true;
}

static const char *const slot_names[]={"pending.tfb","trial.tfb","active.tfb","state.tfs"};

static TilefinchAppStoreResult slot_error(void)
{
    return errno==ENOENT ? TILEFINCH_APP_STORE_MISSING : TILEFINCH_APP_STORE_ERROR;
}

static TilefinchAppStoreResult slot_read(TilefinchContext *ctx, TilefinchAppSlot slot,
                                       void *data, size_t *size)
{
    if (ctx->store.read) {
        size_t actual=0;
        TilefinchAppStoreResult r=ctx->store.read(ctx->store.user,slot,data,data ? *size : 0,&actual);
        if (r==TILEFINCH_APP_STORE_OK && data && actual!=*size) return TILEFINCH_APP_STORE_ERROR;
        if (r==TILEFINCH_APP_STORE_OK) *size=actual;
        return r;
    }
    int fd=openat(ctx->directory,slot_names[slot],O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
    if (fd<0) return slot_error();
    struct stat st;
    bool ok=!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size>=0 &&
            (uintmax_t)st.st_size<=SIZE_MAX;
    if (ok && data) {
        ok=(size_t)st.st_size==*size;
        size_t done=0;
        while (ok && done<*size) {
            ssize_t n=read(fd,(uint8_t *)data+done,*size-done);
            if (n<0 && errno==EINTR) continue;
            if (n<=0) break;
            done+=(size_t)n;
        }
        ok=ok && done==*size;
    }
    if (close(fd) || !ok) return TILEFINCH_APP_STORE_ERROR;
    *size=(size_t)st.st_size;
    return TILEFINCH_APP_STORE_OK;
}

static TilefinchAppStoreResult slot_discard_trial(TilefinchContext *ctx)
{
    if (ctx->store.discard) return ctx->store.discard(ctx->store.user,TILEFINCH_SLOT_TRIAL);
    if (unlinkat(ctx->directory,"trial.tfb",0)) return slot_error();
    return fsync(ctx->directory) ? TILEFINCH_APP_STORE_UNSYNCED : TILEFINCH_APP_STORE_OK;
}

static TilefinchAppStoreResult slot_move(TilefinchContext *ctx, TilefinchAppSlot from,
                                      TilefinchAppSlot to)
{
    if (ctx->store.move) return ctx->store.move(ctx->store.user,from,to);
    if (renameat(ctx->directory,slot_names[from],ctx->directory,slot_names[to]))
        return slot_error();
    return fsync(ctx->directory) ? TILEFINCH_APP_STORE_UNSYNCED : TILEFINCH_APP_STORE_OK;
}

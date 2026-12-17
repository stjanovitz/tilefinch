/* One bounded record per managed store. No page-supplied filenames.
   The file length determines the payload size. Checksum the version
   against accidental damage along with the payload before copying out. */
enum { STATE_HEADER = 8, STATE_DIGEST = 32, STATE_OVERHEAD = STATE_HEADER + STATE_DIGEST };

static TilefinchStateResult checkpoint_replace(int dir, const uint8_t *p, size_t bytes)
{
    /* The exclusive directory lock makes stale staging files unambiguous. */
    if (unlinkat(dir, "state.tmp", 0) && errno != ENOENT) return TILEFINCH_STATE_IO;
    int fd = openat(dir, "state.tmp", O_CREAT|O_WRONLY|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (fd < 0) return TILEFINCH_STATE_IO;
    size_t written = 0;
    while (written < bytes) {
        ssize_t n = write(fd, p + written, bytes - written);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        written += (size_t)n;
    }
    bool ok = written == bytes && !fsync(fd);
    if (close(fd) || !ok || renameat(dir, "state.tmp", dir, "state.tfs")) {
        unlinkat(dir, "state.tmp", 0);
        return TILEFINCH_STATE_IO;
    }
    return fsync(dir) ? TILEFINCH_STATE_UNSYNCED : TILEFINCH_STATE_OK;
}

TilefinchStateResult tilefinch_app_state_save(TilefinchApp *a, uint32_t version,
    const void *data, size_t bytes)
{
    if (!a || !a->config.context || !a->config.context->builtin.count ||
        a->status.phase != TILEFINCH_APP_RUNNING || a->watchdog_expired ||
        a->source == TILEFINCH_BUNDLE_TRIAL ||
        !data || !bytes || bytes > TILEFINCH_APP_STATE_MAX) return TILEFINCH_STATE_REFUSED;
    TilefinchContext *ctx = a->config.context;
    uint8_t *p = budget_malloc(&ctx->budget, bytes + STATE_OVERHEAD);
    if (!p) return TILEFINCH_STATE_REFUSED;
    memcpy(p, "TFS1", 4);
    for (unsigned i = 0; i < 4; ++i) p[4+i] = (uint8_t)(version >> (24 - i*8));
    memcpy(p + STATE_HEADER, data, bytes);
    TilefinchStateResult result = TILEFINCH_STATE_IO;
    if (tilefinch_sha256_digest(p, bytes + STATE_HEADER, p + bytes + STATE_HEADER)) {
        if (!ctx->store.replace_state)
            result = checkpoint_replace(ctx->directory, p, bytes + STATE_OVERHEAD);
        else {
            TilefinchAppStoreResult r=ctx->store.replace_state(ctx->store.user,p,bytes+STATE_OVERHEAD);
            if (r==TILEFINCH_APP_STORE_OK) result=TILEFINCH_STATE_OK;
            if (r==TILEFINCH_APP_STORE_UNSYNCED) result=TILEFINCH_STATE_UNSYNCED;
        }
    }
    budget_free(&ctx->budget, p);
    return result;
}

TilefinchStateResult tilefinch_app_state_load(TilefinchApp *a, uint32_t version,
    void *data, size_t capacity, size_t *bytes)
{
    if (!a || !a->config.context || !a->config.context->builtin.count ||
        !data || !capacity || !bytes) return TILEFINCH_STATE_REFUSED;
    TilefinchContext *ctx = a->config.context;
    size_t size=0;
    TilefinchAppStoreResult r=slot_read(ctx,TILEFINCH_SLOT_STATE,NULL,&size);
    if (r==TILEFINCH_APP_STORE_MISSING) return TILEFINCH_STATE_MISSING;
    if (r!=TILEFINCH_APP_STORE_OK) return TILEFINCH_STATE_IO;
    if (size<=STATE_OVERHEAD || size>TILEFINCH_APP_STATE_MAX+STATE_OVERHEAD)
        return TILEFINCH_STATE_INVALID;
    size_t payload=size-STATE_OVERHEAD;
    uint8_t *p=budget_malloc(&ctx->budget,size);
    if (!p) return TILEFINCH_STATE_REFUSED;
    uint8_t digest[STATE_DIGEST];
    TilefinchStateResult result;
    if (slot_read(ctx,TILEFINCH_SLOT_STATE,p,&size)!=TILEFINCH_APP_STORE_OK) result=TILEFINCH_STATE_IO;
    else if (memcmp(p, "TFS1", 4) ||
             !tilefinch_sha256_digest(p, size - STATE_DIGEST, digest) ||
             memcmp(digest, p + size - STATE_DIGEST, STATE_DIGEST)) result = TILEFINCH_STATE_INVALID;
    else if (bundle_u32(p + 4) != version) result = TILEFINCH_STATE_VERSION;
    else if (payload > capacity) result = TILEFINCH_STATE_REFUSED;
    else {
        memcpy(data, p + STATE_HEADER, payload);
        *bytes = payload;
        result = TILEFINCH_STATE_OK;
    }
    budget_free(&ctx->budget, p);
    return result;
}

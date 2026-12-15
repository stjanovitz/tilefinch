/* Managed, host-owned updates only. The page storage adapter must never
   select, write or remove the host's application packages. */
/* The runner owns exactly one immutable allocation across view restarts.
   The context still requires zero charges at final destruction. */
size_t tf_app_bundle_charge(const Budget *budget)
{
    return selected && &selected->budget == budget && selected->runner.bundle
        ? budget_allocation_charge(selected->runner.bundle, NULL) : 0;
}

TilefinchContext *tilefinch_app_store_create(size_t bytes, const TilefinchHostServices *host,
    const TilefinchAppConfig *fallback, const char *directory)
{
    if (!directory) return NULL;
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return NULL;
    int lock = openat(dir, ".tilefinch.lock", O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0) {
        TilefinchContext *ctx = tilefinch_app_context_create(bytes, host, fallback);
        if (ctx) {
            ctx->directory = dir;
            ctx->store_lock = lock;
            ctx->builtin = *fallback;
            return ctx;
        }
    }
    if (lock >= 0) close(lock);
    close(dir);
    return NULL;
}

TilefinchUpdateResult tilefinch_app_update_result(const TilefinchApp *a,
    TilefinchBundleSource *source, TilefinchAppFault *fault)
{
    if (source) *source = a ? a->source : TILEFINCH_BUNDLE_BUILTIN;
    if (fault) *fault = a ? a->rejected_fault : TILEFINCH_APP_OK;
    return a ? a->result : TILEFINCH_UPDATE_NONE;
}

static uint32_t bundle_u32(const uint8_t *p)
{
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}

static bool bundle_parse(TilefinchAppConfig *cfg, TilefinchAppAsset *assets,
                         const uint8_t *p, size_t bytes, uint32_t contract, TilefinchUpdateResult *error)
{
    uint8_t digest[32];
    if (bytes < 8 + sizeof digest) return false;
    bool versioned = !memcmp(p, "TFB2", 4);
    if (versioned ? bytes < 12 + sizeof digest : memcmp(p,"TFB1",4)!=0) return false;
    bytes -= sizeof digest;
    const uint8_t *end = p + bytes;
    if (!tilefinch_sha256_digest(p, bytes, digest) || memcmp(digest, end, sizeof digest))
        return false;
    size_t count = bundle_u32(p+4);
    if (!count || count > TILEFINCH_APP_MAX_ASSETS) return false;
    p += 8;
    if (versioned) {
        if (!contract || bundle_u32(p)!=contract) {
            *error=TILEFINCH_UPDATE_INCOMPATIBLE;
            return false;
        }
        p+=4;
    }
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *type = memchr(p, 0, (size_t)(end-p));
        if (!type) return false;
        ++type;
        const uint8_t *size = memchr(type, 0, (size_t)(end-type));
        if (!size || end-size < 5) return false;
        size_t n = bundle_u32(size+1);
        if (n > (size_t)(end-size-5)) return false;
        assets[i] = (TilefinchAppAsset){(const char *)p, (const char *)type, size+5, n};
        p = size + 5 + n;
    }
    cfg->assets = assets;
    cfg->count = count;
    return p == end && app_valid(cfg);
}

static void bundle_release(TilefinchApp *a)
{
    TilefinchContext *ctx = a->config.context;
    if (!ctx->builtin.count) return;
    ctx->app = ctx->builtin;
    budget_free(&ctx->budget, a->bundle);
    a->bundle = NULL;
    a->source = TILEFINCH_BUNDLE_BUILTIN;
}

static bool bundle_load(TilefinchApp *a, TilefinchBundleSource source)
{
    TilefinchContext *ctx = a->config.context;
    bool trial = source == TILEFINCH_BUNDLE_TRIAL;
    TilefinchAppSlot slot = trial ? TILEFINCH_SLOT_TRIAL : TILEFINCH_SLOT_ACTIVE;
    size_t n = 0;
    TilefinchAppStoreResult r = slot_read(ctx,slot,NULL,&n);
    if (r != TILEFINCH_APP_STORE_OK) {
        if (trial || r != TILEFINCH_APP_STORE_MISSING) a->result = TILEFINCH_UPDATE_IO;
        return false;
    }
    TilefinchUpdateResult error = TILEFINCH_UPDATE_INVALID;
    if (n >= 40 && n <= TILEFINCH_APP_MAX_BYTES + 356u*TILEFINCH_APP_MAX_ASSETS + 44u) {
        size_t table = TILEFINCH_APP_MAX_ASSETS * sizeof(*a->bundle);
        a->bundle = budget_malloc_category(&ctx->budget, BUDGET_CATEGORY_RESOURCE, table+n);
        if (!a->bundle) error = TILEFINCH_UPDATE_MEMORY;
        else {
            uint8_t *data = (uint8_t *)a->bundle + table;
            TilefinchAppConfig cfg = ctx->builtin;
            if (slot_read(ctx,slot,data,&n)!=TILEFINCH_APP_STORE_OK) error = TILEFINCH_UPDATE_IO;
            else if (bundle_parse(&cfg,a->bundle,data,n,ctx->contract,&error)) {
                ctx->app = cfg;
                a->source = source;
                return true;
            }
            bundle_release(a);
        }
    }
    if (a->result != TILEFINCH_UPDATE_IO) a->result = error;
    return false;
}

static void bundle_choose(TilefinchApp *a)
{
    TilefinchContext *ctx = a->config.context;
    if (!ctx->builtin.count) return;
    TilefinchAppStoreResult r=slot_discard_trial(ctx);
    if (r==TILEFINCH_APP_STORE_OK) a->result = TILEFINCH_UPDATE_INTERRUPTED;
    else if (r!=TILEFINCH_APP_STORE_MISSING) a->result = TILEFINCH_UPDATE_IO;
    if (a->result != TILEFINCH_UPDATE_IO) {
        r=slot_move(ctx,TILEFINCH_SLOT_PENDING,TILEFINCH_SLOT_TRIAL);
        if (r==TILEFINCH_APP_STORE_OK) {
            a->result = TILEFINCH_UPDATE_PENDING;
            if (bundle_load(a, TILEFINCH_BUNDLE_TRIAL)) return;
            if (slot_discard_trial(ctx)!=TILEFINCH_APP_STORE_OK) a->result = TILEFINCH_UPDATE_IO;
        } else if (r!=TILEFINCH_APP_STORE_MISSING) a->result = TILEFINCH_UPDATE_IO;
    }
    bundle_load(a, TILEFINCH_BUNDLE_ACTIVE);
}

static bool bundle_confirm(TilefinchApp *a)
{
    TilefinchAppStoreResult r=slot_move(a->config.context,TILEFINCH_SLOT_TRIAL,TILEFINCH_SLOT_ACTIVE);
    if (r!=TILEFINCH_APP_STORE_OK && r!=TILEFINCH_APP_STORE_UNSYNCED) {
        a->result = TILEFINCH_UPDATE_IO;
        return false;
    }
    a->source = TILEFINCH_BUNDLE_ACTIVE;
    a->result = r==TILEFINCH_APP_STORE_OK ? TILEFINCH_UPDATE_CONFIRMED : TILEFINCH_UPDATE_IO;
    return true;
}

static bool bundle_fallback(TilefinchApp *a)
{
    if (a->source == TILEFINCH_BUNDLE_BUILTIN || a->view) return false;
    bool trial = a->source == TILEFINCH_BUNDLE_TRIAL;
    if (a->status.fault && !(trial && a->result == TILEFINCH_UPDATE_IO)) {
        a->rejected_fault = a->status.fault;
        a->result = TILEFINCH_UPDATE_START_FAILED;
    }
    bundle_release(a);
    if (trial) {
        if (slot_discard_trial(a->config.context)!=TILEFINCH_APP_STORE_OK)
            a->result = TILEFINCH_UPDATE_IO;
        bundle_load(a, TILEFINCH_BUNDLE_ACTIVE);
    }
    return true;
}

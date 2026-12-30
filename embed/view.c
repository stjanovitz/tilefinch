#include "view_internal.h"
#ifdef TILEFINCH_LIBRARY
#include "../src/sdk_turn.h"
#endif
#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "../src/frame_damage.h"
#endif
#ifdef TILEFINCH_LIBRARY_BRIDGE
#include "../src/app_bridge.h"
#include "tilefinch/application.h"
#include "tilefinch/sha256.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
#ifdef TILEFINCH_DEVICE_VIEW
#include "tilefinch/offline_download.h"
#include "tilefinch/offline_library.h"
#else
#include "../src/host_scope.h"
#include <pthread.h>
#include "../src/store_io.h"
#include <sys/stat.h>
#endif
#include "tilefinch/page_services.h"
#include "../src/media_access_internal.h"
#include "tilefinch/view_tabs.h"
#include "tilefinch/runtime_services.h"
#include "tilefinch/page_input.h"
#include "tilefinch/browser_turn.h"
#include "tilefinch/frame_pumps.h"
#include "tilefinch/browser_tab_flow.h"
#include "tilefinch/browser_watchdog.h"
#include "tilefinch/file_download.h"
#include "tilefinch/downloads.h"
#include "tilefinch/storage.h"
#include "tilefinch/session_persistence.h"
#include "tilefinch/browser_profile.h"
#include "tilefinch/browser_policy.h"
#include "../src/page_captions.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/media_failure_message.h"
#include "tilefinch/url.h"
#include "tilefinch/fetch.h"
#include "tilefinch/omnibox.h"
#include "tilefinch/platform.h"
#include "tilefinch/text_encoding.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_INPUT_BYTES = 16 * 1024 };

_Static_assert(TILEFINCH_URL_CAPACITY == NAVIGATION_URL_LIMIT, "embedding URL limit mismatch");

unsigned tilefinch_api_version(void)
{
    return TILEFINCH_EMBED_API_VERSION;
}

/* Required prefixes end at complete fields. Keep these boundaries fixed
   when appending optional callbacks; never copy a partial function pointer. */
#define CONFIG_BASE (offsetof(TilefinchViewConfig, profile) + sizeof(const TilefinchProfile *))
#define HOST_BASE offsetof(TilefinchHostServices, http)
#define HOST_HTTP_END offsetof(TilefinchHostServices, storage)
#define STORAGE_BASE offsetof(TilefinchStorage, free_space)

static bool valid_config_size(size_t size)
{
    return size == CONFIG_BASE || size == offsetof(TilefinchViewConfig, multitouch)
        || size == offsetof(TilefinchViewConfig, handle_new_windows)
        || size == offsetof(TilefinchViewConfig, download_actions)
        || size == offsetof(TilefinchViewConfig, resolve_pages)
        || size == offsetof(TilefinchViewConfig, media_preferences)
        || size >= sizeof(TilefinchViewConfig);
}

static bool valid_services_size(size_t size)
{
    return size == HOST_BASE || size == HOST_HTTP_END || size >= sizeof(TilefinchHostServices);
}

bool tilefinch_check_api(unsigned version, unsigned required_features,
                         size_t config, size_t services, size_t step, size_t event)
{
    return version == TILEFINCH_EMBED_API_VERSION &&
        !(required_features & ~tilefinch_features()) &&
        valid_config_size(config) && valid_services_size(services) &&
        step == sizeof(TilefinchStep) && event == sizeof(TilefinchEvent);
}

unsigned tilefinch_features(void)
{
    unsigned features = 0;
#ifdef TILEFINCH_LIBRARY
    features |= TILEFINCH_FEATURE_SCHEDULING;
#endif
#ifdef TILEFINCH_LIBRARY_DISPLAY
    features |= TILEFINCH_FEATURE_DISPLAY;
#endif
#ifdef TILEFINCH_LIBRARY_BRIDGE
    features |= TILEFINCH_FEATURE_BRIDGE | TILEFINCH_FEATURE_APPLICATION |
                TILEFINCH_FEATURE_APP_LIFECYCLE;
#ifdef TILEFINCH_LIBRARY_STREAMS
    features |= TILEFINCH_FEATURE_STREAMS;
#endif
#endif
#ifdef TILEFINCH_HAVE_WAMR
    features |= TILEFINCH_FEATURE_WASM;
#endif
#ifndef TILEFINCH_DISABLE_WEBGL
    features |= TILEFINCH_FEATURE_WEBGL;
#endif
#ifndef TILEFINCH_DISABLE_MEDIA_CAPTURE
    features |= TILEFINCH_FEATURE_MEDIA_CAPTURE;
#endif
#ifndef TILEFINCH_DISABLE_GIF
    features |= TILEFINCH_FEATURE_GIF;
#endif
#if defined(TILEFINCH_LIBRARY) && !defined(TILEFINCH_DISABLE_WEBP)
    features |= TILEFINCH_FEATURE_WEBP;
#endif
#ifndef TILEFINCH_NO_FETCH_TRACE
    features |= TILEFINCH_FEATURE_REPLAY;
#endif
#ifndef TILEFINCH_NO_BUILTIN_HTTP
    features |= TILEFINCH_FEATURE_BUILTIN_HTTP;
#endif
#ifdef TILEFINCH_DRAG_AND_DROP
    features |= TILEFINCH_FEATURE_DRAG_AND_DROP;
#endif
#ifdef TILEFINCH_MULTITOUCH
    features |= TILEFINCH_FEATURE_MULTITOUCH;
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    features |= TILEFINCH_FEATURE_WINDOW_ACTIONS;
#endif
#ifdef TILEFINCH_LOCAL_PAYLOADS
    features |= TILEFINCH_FEATURE_LOCAL_PAYLOADS;
#endif
#ifdef TILEFINCH_EXTENDED_CANVAS
    features |= TILEFINCH_FEATURE_EXTENDED_CANVAS;
#endif
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    features |= TILEFINCH_FEATURE_LARGE_IMAGE_PRELOADS;
#endif
    return features;
}

typedef struct {
    char site_dir[BROWSER_SITE_STORAGE_DIRECTORY_LIMIT];
    char cache_dir[BROWSER_SCRIPT_DISK_DIRECTORY_LIMIT];
    bool write_cache;
} ProfilePaths;

static uint64_t next_request;

#ifndef TILEFINCH_DEVICE_VIEW
#ifdef TILEFINCH_LIBRARY_BRIDGE
/* The host handle survives a zero-balance page shutdown and retry. */
struct TilefinchApp {
    TilefinchViewConfig config;
    TilefinchBridgeConfig bridge;
    TilefinchAppStatus status;
    TilefinchView *view;
    unsigned timeout, remaining, background_ms;
    bool resume, ready_paint, throttle;
    bool starting;
    unsigned watchdog_ms;
    unsigned probation_left;
    bool watchdog_expired;
    TilefinchTurnReport last_turn;
    uint64_t turns, over_budget, worst_overrun_us;
    TilefinchBundleSource source;
    TilefinchUpdateResult result;
    TilefinchAppFault rejected_fault;
    TilefinchAppAsset *bundle;
};
#endif
struct TilefinchContext {
    Budget budget;
    TilefinchHostScope scope;
    void (*wake)(void *);
    TilefinchWaker waker;
    TilefinchView *members[2];
    TilefinchAssetReader read_asset;
#ifdef TILEFINCH_LIBRARY_BRIDGE
    TilefinchAppConfig app;
    TilefinchAppConfig builtin;
    int directory, store_lock;
    TilefinchAppStore store;
    uint32_t contract;
    unsigned probation_ms;
    TilefinchApp runner;
    TfAllowance reports[2]; /* logs, errors */
    uint64_t diagnostics[TILEFINCH_APP_LIMIT + 1];
    uint64_t report_clock; /* stepped milliseconds */
#endif
    unsigned views;
    bool replaying;
    BrowserSession *profile;
    unsigned scopes;
    bool defer_images, desktop;
    ProfilePaths paths;
};

/* The registry tracks live contexts, replay exclusivity and one
   writer per directory. No page or shared profile lives in it. */
static TilefinchContext **contexts;
static size_t context_count;
static size_t context_capacity;
/* Only publication, retirement and worker signals race. A signal never
   selects an engine or dereferences the caller's copy of a context. */
static pthread_mutex_t wake_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t last_waker;
static TilefinchContext *selected;
static bool standalone;

static bool registered(const TilefinchContext *context)
{
    if (!context) return false;
    for (size_t i = 0; i < context_count; ++i)
        if (contexts[i] == context) return true;
    return false;
}

static void select_context(TilefinchContext *context)
{
    if (context == selected) return;
    selected = context;
    tilefinch_host_select(context ? &context->scope : NULL);
}

TilefinchWaker tilefinch_context_waker(const TilefinchContext *context)
{
    return registered(context) ? context->waker : (TilefinchWaker){0};
}

bool tilefinch_wake(TilefinchWaker waker)
{
    if (!waker.id) return false;
    bool delivered = false;
    pthread_mutex_lock(&wake_lock);
    for (size_t i = 0; i < context_count; ++i) {
        TilefinchContext *c = contexts[i];
        if (c && c->waker.id == waker.id) {
            c->wake(c->scope.services.context);
            delivered = true;
            break;
        }
    }
    pthread_mutex_unlock(&wake_lock);
    return delivered;
}

/* Adapt the public size/query API to the engine's owned-buffer contract.
   Never let a host allocator or an oversized object escape the page budget. */
static bool read_host_asset(void *context, Budget *budget, const char *path,
                            size_t limit, unsigned char **data, size_t *length)
{
    TilefinchContext *owner = selected;
    if (!owner || budget != &owner->budget) return false;
    size_t bytes = 0, written = 0;
    if (!owner->read_asset(context, path, NULL, limit, &bytes) || !bytes || bytes > limit)
        return false;
    unsigned char *buffer = budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, bytes);
    if (!buffer) return false;
    if (!owner->read_asset(context, path, buffer, bytes, &written) || written != bytes) {
        budget_free(budget, buffer);
        return false;
    }
    *data = buffer;
    *length = bytes;
    return true;
}

TilefinchContext *tilefinch_context_create(size_t bytes, const TilefinchHostServices *host)
{
    TilefinchHostServices services = {0};
    if (host) {
        size_t n = host->struct_size;
        if (!valid_services_size(n)) return NULL;
        memcpy(&services, host, n < sizeof(*host) ? n : sizeof(*host));
        host = &services;
    }
    const TilefinchStorage *fs = host ? host->storage : NULL;
    if (fs && ((fs->struct_size < sizeof(*fs) && fs->struct_size != STORAGE_BASE) ||
               !fs->info || !fs->open || !fs->read || !fs->write || !fs->close ||
               !fs->make_directory || !fs->remove || !fs->rename || !fs->next)) return NULL;
    if (host && (host->http.open || host->http.read || host->http.close)
        && !(host->http.open && host->http.read && host->http.close)) return NULL;
    if (standalone || bytes < TILEFINCH_MIN_MIB * 1024u * 1024u ||
        bytes > TILEFINCH_MAX_MIB * 1024u * 1024u) return NULL;
    if (host && host->wake && last_waker == UINT64_MAX) return NULL;
    TilefinchContext *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    budget_init(&ctx->budget, bytes);
    if (host) {
        tilefinch_platform_apply_host(&ctx->scope.services, host);
        ctx->scope.http = host->http;
        ctx->scope.user = host->context;
        if (fs) {
            memcpy(&ctx->scope.storage, fs, fs->struct_size == STORAGE_BASE ? STORAGE_BASE : sizeof(*fs));
            ctx->scope.storage_budget = &ctx->budget;
        }
        ctx->wake = host->wake;
        if (ctx->wake) ctx->waker.id = ++last_waker;
        ctx->read_asset = host->read_asset;
        if (host->read_asset) ctx->scope.services.read_asset = read_host_asset;
    }
    pthread_mutex_lock(&wake_lock);
    if (context_count == context_capacity) {
        size_t next = context_capacity ? context_capacity * 2u : 4u;
        TilefinchContext **grown = next <= SIZE_MAX / sizeof(*contexts)
            ? realloc(contexts, next * sizeof(*contexts)) : NULL;
        if (!grown) {
            pthread_mutex_unlock(&wake_lock);
            free(ctx);
            return NULL;
        }
        contexts = grown;
        context_capacity = next;
    }
    contexts[context_count++] = ctx;
    pthread_mutex_unlock(&wake_lock);
    return ctx;
}

#ifdef TILEFINCH_LIBRARY
bool tilefinch_context_set_allocator(TilefinchContext *context, void *arena,
    void *(*resize)(void *, void *, size_t))
{
    if (!registered(context) || context->views || context->budget.allocation_count ||
        context->budget.current || !resize) return false;
    context->budget.arena = arena;
    context->budget.resize = resize;
    return true;
}
#endif

bool tilefinch_context_destroy(TilefinchContext *context)
{
    if (!registered(context) || context->views || context->budget.current ||
        context->scope.parser || context->scope.engine || context->scope.transport) return false;
#ifdef TILEFINCH_LIBRARY_BRIDGE
    if (context->runner.config.context) return false;
    if (context->store.release) context->store.release(context->store.user);
    else if (context->builtin.count) {
        close(context->store_lock);
        close(context->directory);
    }
#endif
    if (selected == context) select_context(NULL);
    image_decode_host_scope_release(&context->scope);
    pthread_mutex_lock(&wake_lock);
    for (size_t i = 0; i < context_count; ++i) {
        if (contexts[i] == context) {
            contexts[i] = contexts[--context_count];
            break;
        }
    }
    if (context_count == 0) {
        free(contexts);
        contexts = NULL;
        context_capacity = 0;
    }
    pthread_mutex_unlock(&wake_lock);
    free(context->profile);
    free(context);
    return true;
}

static bool profile_paths(ProfilePaths *paths, const TilefinchProfile *profile)
{
    const char *site = profile->site_directory, *cache = profile->script_cache_directory;
    if ((site && (!*site || strnlen(site, sizeof(paths->site_dir)) >= sizeof(paths->site_dir))) ||
        (cache && (!*cache || strnlen(cache, sizeof(paths->cache_dir)) >= sizeof(paths->cache_dir))) ||
        (!cache && profile->write_script_cache)) return false;
    paths->write_cache = profile->write_script_cache;
    strcpy(paths->site_dir, site ? site : "");
    strcpy(paths->cache_dir, cache ? cache : "");
    return true;
}

/* Resolve in the selected storage namespace, including for the first writer.
   A directory may have disappeared since the context was configured. */
static bool valid_directories(const ProfilePaths *paths)
{
    const char *site = paths->site_dir, *cache = paths->cache_dir;
    if (*site && *cache) return tilefinch_platform_distinct_directories(site, cache);
    struct stat s;
    return (!*site && !*cache) ||
        (store_stat(*site ? site : cache, &s) == 0 && S_ISDIR(s.st_mode));
}

bool tilefinch_context_set_profile(TilefinchContext *context, const TilefinchProfile *profile)
{
    ProfilePaths paths = {0};
    if (!registered(context) || !profile || context->views || context->budget.current
        || !profile_paths(&paths, profile)) return false;
    select_context(context);
    if (!valid_directories(&paths)) return false;
    /* Fixed owner like BrowserEngine. Session initialization reserves the
       table bytes exactly once; all variable state uses the shared budget. */
    BrowserSession *session = profile->shared ? calloc(1, sizeof(*session)) : NULL;
    if (profile->shared && !session) return false;
    free(context->profile);
    context->profile = session;
    context->paths = paths;
    return true;
}

bool tilefinch_context_memory(const TilefinchContext *context, TilefinchMemory *memory)
{
    if (!registered(context) || !memory) return false;
    *memory = (TilefinchMemory){ context->budget.current, context->budget.peak,
                                context->budget.limit, context->views };
    return true;
}

#endif

typedef struct DraftDeparture DraftDeparture;

/* One document-bound request. Only OFFERED may be answered. The ticket
   identifies the originating turn; kind selects the owned payload. */
typedef struct {
    BrowserNativeRequest ticket;
    TilefinchEventKind kind;
    enum { REQUEST_IDLE, REQUEST_HELD, REQUEST_OFFERED } stage;
    union {
        ControllerAction *link;
        DraftDeparture *draft;
        char *url;
    };
#ifdef TILEFINCH_LOCAL_PAYLOADS
    ScriptLocalPayload *local;
#endif
    int64_t target;
    TilefinchMediaCommand command;
    double seek;
} ViewRequest;

/* These are inline owners, not separately allocated services. Pointers to
   them are never exported or retained across view destruction. */
typedef struct {
    TilefinchMediaBackend backend;
    TilefinchMediaAccess access;
    const char *unavailable;
    char *player_source;
    int64_t player_target;
    uint64_t player, player_document;
    PageCaptions *tracks;
    WebVttBuilder *builder;
    WebVttDocument *captions;
    size_t cue;
    TilefinchCaptionState caption_state;
    bool captions_changed;
} ViewMedia;

typedef struct {
    BrowserNativeRequest inspection;
    BrowserPageTarget inspected;
    TilefinchHit hit;
    PageSelection *selection;
    uint64_t edit_doc, touch_doc;
#ifndef TILEFINCH_DEVICE_VIEW
    uint64_t pointer_doc;
#endif
#if defined(TILEFINCH_MULTITOUCH) && !defined(TILEFINCH_DEVICE_VIEW)
    struct {
        uint64_t document, ids[TILEFINCH_MAX_CONTACTS];
        unsigned mask;
        int x, y;
        bool multi, moved, claimed, scrolling;
    } contacts;
#endif
    int hit_x, hit_y, touch_y;
    unsigned edit_focus;
    bool composing, touch_down, dragging;
} ViewInput;

typedef struct {
    BrowserTabs *model;
    BrowserTabTransition transition;
    uint8_t temporary, origin;
    bool changed, save_blocked;
} ViewTabs;

typedef struct {
    TilefinchSettings *records;
    BrowserSessionPersistenceLoad *restore;
    BrowserRecoveryTracker recovery;
    ProfilePaths paths;
    unsigned scope;
} ViewStorage;

typedef struct {
    OfflineLibrary *downloads;
    struct AppPreparation *app_preparation;
    struct FileOffer *file_offer;
    size_t app_cache_limit;
    FileDownloadManager *transfer;
#ifdef TILEFINCH_DEVICE_VIEW
    OfflineDownloadManager *queue;
#endif
    uint64_t opened_app_document_id;
    uint32_t opened_app_id;
    bool changed;
} ViewLibrary;

typedef struct {
    BrowserWatchdog watchdog;
    BrowserSuspendedStyle suspended;
    TilefinchTabResolver tab_source;
    void *tab_user;
    uint64_t pumping_us, history_ticket, local_document;
    size_t document_limit;
    long timeout_ms;
    char retry_url[TILEFINCH_URL_CAPACITY];
    unsigned normal_zoom;
    BrowserDeferredKind refresh;
    TilefinchNavigation status;
    bool retry_record, changed, split_load;
#ifndef TILEFINCH_DEVICE_VIEW
    bool resolve_pages;
#endif
} ViewNavigation;

typedef struct {
    uint64_t reported_document;
    int width, height;
    char location[TILEFINCH_URL_CAPACITY], title[256];
    TilefinchViewState previous;
    uint32_t focus_serial;
    unsigned progress;
    TilefinchCursor cursor;
    TilefinchFailureCode reported_code;
    TilefinchOperation reported_operation;
    bool reported_error;
} ViewPresentation;

struct TilefinchView {
    TilefinchContext *context;
    BrowserEngine *engine;
    ViewRequest native;
    ViewNavigation load;
    ViewInput input;
    ViewPresentation display;
    ViewTabs tabs;
    ViewMedia media;
    ViewStorage storage;
    ViewLibrary library;
    BrowserOptionalMemoryReclaimJob reclaim;
    BrowserNativeRequest script_prompt;
    TilefinchReadingResolver reading_resolver;
    void *reading_user;
    TilefinchWorkLimits limits;
    const char *error;
    TilefinchFailure failure;
    bool closing, replaying, request_changed;
#ifdef TILEFINCH_LIBRARY
    unsigned service_due;
    bool page_first;
    uint64_t turn_frame;
#endif
#ifdef TILEFINCH_LIBRARY_BRIDGE
    /* Last bridge document the host knows of, and the page it was granted
       to. bridge_launch marks a host launch since the last step. */
    uint64_t bridge_document, bridge_page;
    bool bridge_launch;
#endif
    bool defer_links, handle_downloads, handle_media, handle_file_inputs;
    bool ask_large_scripts, defer_draft_loss;
#ifdef TILEFINCH_LOCAL_PAYLOADS
    bool handle_generated;
#endif
#ifndef TILEFINCH_DEVICE_VIEW
    bool desktop;
    unsigned media_preferences;
#endif
};

static bool active(const TilefinchView *view)
{
    if (!view || view->closing) return false;
#ifndef TILEFINCH_DEVICE_VIEW
    select_context(view->context);
    tilefinch_host_scope->media_preferences = view->media_preferences;
    /* Realm creation captures the scope. Each cooperative call selects
       its tab just as the PSP tab controller does. */
    if (view->storage.scope) view->context->profile->session_storage_scope = view->storage.scope;
#endif
    return true;
}

static void config_error(char *error, size_t capacity, const char *message)
{
    if (error != NULL && capacity != 0) snprintf(error, capacity, "%s", message);
}

bool tilefinch_view_config_init_sized(TilefinchViewConfig *config, size_t size)
{
    if (!config || !valid_config_size(size)) return false;
    TilefinchViewConfig defaults = {
        .struct_size = size < sizeof(*config) ? size : sizeof(*config),
        .width = TILEFINCH_DEFAULT_WIDTH, .height = TILEFINCH_DEFAULT_HEIGHT,
        .memory_bytes = TILEFINCH_DEFAULT_MIB * 1024u * 1024u, .javascript = true
    };
    memcpy(config, &defaults, defaults.struct_size);
    return true;
}

#ifndef TILEFINCH_DEVICE_VIEW
static bool manual_images(const void *context, const char *url)
{
    (void)context; (void)url;
    return false;
}
#endif
bool tilefinch_view_load_images(TilefinchView *view)
{
    return active(view) && browser_engine_load_page_images(view->engine);
}

bool tilefinch_view_persist_site(TilefinchView *view, const char *url, bool persist)
{
    return active(view) && url && *view->storage.paths.site_dir &&
        browser_session_site_storage_set_policy(browser_engine_session(view->engine), url,
            persist ? BROWSER_SITE_STORAGE_STICK : BROWSER_SITE_STORAGE_MEMORY_ONLY);
}

/* Each frontend owns one view, never a second engine or page budget.
   On device the boot profile already contains the native paths, services
   and quotas. Do not rebuild it from desktop defaults. */
static TilefinchView *open_view(const BrowserConfig *config, TilefinchContext *owner,
                                char *error, size_t capacity)
{
    if (!config) return NULL;
    TilefinchView *view = calloc(1, sizeof(*view));
    if (!view) {
        config_error(error, capacity, "could not allocate the embedding view");
        return NULL;
    }
#ifndef TILEFINCH_DEVICE_VIEW
    if (owner) {
        view->engine = owner->profile
            ? browser_engine_create_profiled(config, &owner->budget, owner->profile, error, capacity)
            : browser_engine_create_shared(config, &owner->budget, error, capacity);
    } else
#else
    (void)owner;
#endif
    {
        view->engine = browser_engine_create(config, error, capacity);
    }
    if (!view->engine) {
        free(view);
        return NULL;
    }
    tilefinch_work_limits_init(&view->limits);
    view->load.normal_zoom = 100u;
    view->display.width = config->device.framebuffer_width;
    view->display.height = config->device.framebuffer_height;
    view->load.document_limit = config->maximum_document_bytes;
    view->load.timeout_ms = config->navigation_timeout_ms;
    browser_engine_set_defer_script_navigation(view->engine, true);
    return view;
}

#ifdef TILEFINCH_DEVICE_VIEW
#include "device.inc"

#ifdef TILEFINCH_HOST_VIEWS
TilefinchView *tilefinch_device_create(const BrowserConfig *config, char *error, size_t capacity)
{
    return open_view(config, NULL, error, capacity);
}
#endif
#else
/* The context's live views own their directories until shutdown. A shared
   profile has one browser session, so attach to it once, but never let its
   downloads alias a profile writer or another view's offline index. */
static bool directory_available(const TilefinchContext *shared, const char *path)
{
    if (!*path) return true;
    for (size_t slot = 0; slot < context_count; ++slot) {
        const TilefinchContext *context = contexts[slot];
        if (!context) continue;
        if (context != selected && (context->scope.storage_budget ||
            (selected && selected->scope.storage_budget))) continue;
        for (unsigned i = 0; i < context->views; ++i) {
            const TilefinchView *v = context->members[i];
            if (v->library.downloads && !tilefinch_platform_distinct_directories(path, v->library.downloads->directory))
                return false;
            if (shared == context) continue;
            if ((*v->storage.paths.site_dir && !tilefinch_platform_distinct_directories(path, v->storage.paths.site_dir))
                || (*v->storage.paths.cache_dir && !tilefinch_platform_distinct_directories(path, v->storage.paths.cache_dir)))
                return false;
        }
    }
    return true;
}

TilefinchView *tilefinch_view_create(const TilefinchViewConfig *options,
                                   char *error, size_t capacity)
{
    if (!options || !valid_config_size(options->struct_size)) {
        config_error(error, capacity, "missing or truncated view configuration");
        return NULL;
    }
    /* Normalize older prefixes once. Extensions start beyond the previous
       structure's tail padding; omitted options retain zero defaults. */
    TilefinchViewConfig normalized = {0};
    if (options->struct_size < sizeof(normalized)) {
        memcpy(&normalized, options, options->struct_size);
        options = &normalized;
    }
    const size_t both = TILEFINCH_DOWNLOAD_NETWORK | TILEFINCH_DOWNLOAD_GENERATED;
    if (options->resolve_pages && !options->tab_source) {
        config_error(error, capacity, "page resolution requires a source resolver");
        return NULL;
    }
    if (options->download_actions & ~both) {
        config_error(error, capacity, "unknown download action");
        return NULL;
    }
    size_t downloads = options->download_actions ? options->download_actions
        : options->handle_downloads ? both : 0;
    const size_t prefs = options->media_preferences;
    if (prefs >= 2u * TILEFINCH_MEDIA_INVERTED_COLORS ||
        ((prefs & TILEFINCH_MEDIA_POINTER_NONE) &&
         (prefs & (TILEFINCH_MEDIA_POINTER_FINE | TILEFINCH_MEDIA_HOVER))) ||
        ((prefs & TILEFINCH_MEDIA_POINTER_NONE) &&
         (prefs & TILEFINCH_MEDIA_ADDITIONAL_HOVER) &&
         !(prefs & (TILEFINCH_MEDIA_ADDITIONAL_FINE | TILEFINCH_MEDIA_ADDITIONAL_COARSE))) ||
        ((prefs & TILEFINCH_MEDIA_CONTRAST_MORE) && (prefs & TILEFINCH_MEDIA_CONTRAST_LESS))) {
        config_error(error, capacity, "incompatible media preferences");
        return NULL;
    }
    TilefinchContext *owner = options->context;
    bool conflict = standalone || (owner && !registered(owner))
        || (owner && (owner->scope.http.open || owner->scope.storage_budget)
            && options->replay_directory);
#ifdef TILEFINCH_LIBRARY_BRIDGE
    if (!conflict && owner && owner->builtin.count && options != &owner->runner.config)
        conflict = true;
#endif
    for (size_t i = 0; !conflict && i < context_count; ++i) {
        const TilefinchContext *ctx = contexts[i];
        if (ctx) conflict = !owner || ctx->replaying || (options->replay_directory && ctx->views);
    }
    if (conflict || (owner && owner->views >= sizeof(owner->members) / sizeof(owner->members[0]))) {
        config_error(error, capacity, "missing config or incompatible view owner");
        return NULL;
    }
    select_context(owner);
    size_t bytes = owner ? owner->budget.limit : options->memory_bytes;
    size_t sizing = options->resource_budget_bytes;
    const size_t minimum = TILEFINCH_MIN_MIB * 1024u * 1024u;
    if (bytes < minimum || bytes > TILEFINCH_MAX_MIB * 1024u * 1024u ||
        (sizing && (sizing < minimum || sizing > bytes))) {
        config_error(error, capacity, "expected 16-512 MiB and resource sizing within that budget");
        return NULL;
    }
    size_t available = owner ? budget_remaining(&owner->budget) : bytes;
    if (!sizing || sizing > available) sizing = available;
    if (sizing < minimum) sizing = minimum;
    BrowserConfig config;
    if (!browser_config_init_view(&config, options->width, options->height,
                                  sizing, options->javascript, options->desktop)) {
        config_error(error, capacity,
            "expected a viewport up to 1920x1080 and a 16-512 MiB budget");
        return NULL;
    }
    if (options->multitouch) {
#ifdef TILEFINCH_MULTITOUCH
        config.javascript.multitouch = true;
#else
        config_error(error, capacity, "multitouch not built");
        return NULL;
#endif
    }
#ifndef TILEFINCH_WINDOW_ACTIONS
    if (options->handle_new_windows) {
        config_error(error, capacity, "window actions not built");
        return NULL;
    }
#endif
    /* Quotas are a snapshot. The allocator always uses the actual pool,
       and a joining view cannot resize the first view's session caches. */
    config.memory_limit = config.device.recommended_memory_limit = bytes;
    if (owner && owner->profile && owner->views) {
        const BrowserConfig *peer = browser_engine_config(owner->members[0]->engine);
        config.session_cache_limit = peer->session_cache_limit;
        config.module_bytecode_cache_limit = peer->module_bytecode_cache_limit;
        config.classic_bytecode_cache_limit = peer->classic_bytecode_cache_limit;
    }
    ProfilePaths paths = owner ? owner->paths : (ProfilePaths){0};
    if (options->timeout_ms > 120000) {
        config_error(error, capacity, "timeout exceeds 120000 ms");
        return NULL;
    }
    if ((options->profile && (!owner || owner->profile || options->profile->shared ||
                              !profile_paths(&paths, options->profile))) ||
        (owner && owner->views && owner->profile &&
            (options->defer_images != owner->defer_images || options->desktop != owner->desktop))) {
        config_error(error, capacity, "incompatible profile settings");
        return NULL;
    }
    if (!valid_directories(&paths)) {
        config_error(error, capacity, "profile directories must exist and be distinct");
        return NULL;
    }
    if (!directory_available(owner && owner->profile ? owner : NULL, paths.site_dir) ||
        !directory_available(owner && owner->profile ? owner : NULL, paths.cache_dir)) {
        config_error(error, capacity, "profile directory already in use");
        return NULL;
    }
    if (options->timeout_ms)
        config.navigation_timeout_ms = config.javascript.network_timeout_ms =
            config.resources.timeout_ms = (long)options->timeout_ms;
    if (options->disable_subresources) config.resources.enabled = false;
    if (options->disable_web_fonts) {
        config.resources.web_fonts_enabled = false;
        config.resources.web_font_mode = WEB_FONTS_OFF;
    }
    if ((options->sans_font_path || options->serif_font_path || options->sans_italic_font_path
         || options->sans_bold_font_path || options->serif_bold_font_path
         || options->metric_sans_font_path || options->metric_sans_bold_font_path)
        && !browser_config_set_font_paths(&config, options->sans_font_path,
            options->serif_font_path, options->sans_italic_font_path, options->sans_bold_font_path,
            options->serif_bold_font_path, options->metric_sans_font_path,
            options->metric_sans_bold_font_path, config.fonts.maximum_total_bytes)) {
        config_error(error, capacity, "invalid fallback font path");
        return NULL;
    }

    if (options->replay_directory && fetch_trace_active()) {
        config_error(error, capacity, "another trace is active");
        return NULL;
    }

    unsigned previous_prefs = tilefinch_host_scope->media_preferences;
    tilefinch_host_scope->media_preferences = (unsigned)prefs;
    TilefinchView *view = open_view(&config, owner, error, capacity);
    if (!view) {
        tilefinch_host_scope->media_preferences = previous_prefs;
        return NULL;
    }
    view->media_preferences = (unsigned)prefs;
    view->storage.paths = paths;
    if (owner && (!owner->profile || !owner->views)) {
        BrowserSession *session = browser_engine_session(view->engine);
        if ((*paths.site_dir && !browser_session_site_storage_configure(session, paths.site_dir)) ||
            (*paths.cache_dir && !browser_session_script_disk_configure(
                session, paths.cache_dir, paths.write_cache, 0))) {
            config_error(error, capacity, "could not configure profile directories");
            browser_engine_destroy(view->engine);
            free(view);
            tilefinch_host_scope->media_preferences = previous_prefs;
            return NULL;
        }
        owner->defer_images = options->defer_images;
        owner->desktop = options->desktop;
    }
    if (options->defer_images) browser_engine_set_image_policy(view->engine, manual_images, NULL);
    if (options->desktop && options->sans_font_path) {
        const FontFace *sans = browser_engine_font_face(view->engine, FONT_SANS);
        if (!sans || !sans->loaded || !font_face_has_codepoint(sans, 'e')) {
            config_error(error, capacity, "desktop font lacks basic Latin coverage");
            browser_engine_destroy(view->engine);
            free(view);
            tilefinch_host_scope->media_preferences = previous_prefs;
            return NULL;
        }
    }
    if (options->replay_directory) {
        if (!fetch_trace_replay_begin_response_keyed(
                options->replay_directory, error, capacity)) {
            browser_engine_destroy(view->engine);
            free(view);
            tilefinch_host_scope->media_preferences = previous_prefs;
            return NULL;
        }
        view->replaying = true;
    }
    view->defer_links = options->defer_links;
#ifdef TILEFINCH_LIBRARY_BRIDGE
    if (owner && owner->app.count) view->defer_links = true;
#endif
    view->load.tab_source = options->tab_source;
    view->load.tab_user = options->tab_user;
    view->load.resolve_pages = options->resolve_pages;
    view->desktop = options->desktop;
    view->handle_downloads = (downloads & TILEFINCH_DOWNLOAD_NETWORK) != 0;
#ifdef TILEFINCH_LOCAL_PAYLOADS
    view->handle_generated = (downloads & TILEFINCH_DOWNLOAD_GENERATED) != 0;
#endif
    view->handle_media = options->handle_media;
    browser_engine_navigation(view->engine)->script_execution_policy.media_disabled =
        !view->handle_media;
    view->handle_file_inputs = options->handle_file_inputs;
    view->ask_large_scripts = options->ask_large_scripts;
    view->defer_draft_loss = options->defer_draft_loss;
#ifdef TILEFINCH_WINDOW_ACTIONS
    browser_engine_navigation(view->engine)->offer_new_windows = options->handle_new_windows;
#endif
    if (view->ask_large_scripts)
        browser_engine_set_heavy_page_policy(view->engine, SCRIPT_HEAVY_POLICY_ASK);
    view->context = owner;
    if (owner) {
        if (owner->profile) {
            view->storage.scope = (owner->scopes & 1u) ? 2u : 1u;
            owner->scopes |= view->storage.scope;
        }
        owner->members[owner->views++] = view;
        owner->replaying = view->replaying;
    } else standalone = true;
    return view;
}

bool tilefinch_view_info_sized(const TilefinchView *view, TilefinchViewInfo *info, size_t size)
{
    if (!view || view->closing || !info || size < sizeof(*info)) return false;
    const BrowserConfig *c = browser_engine_config(view->engine);
    if (!c) return false;
    const BrowserResourceConfig *r = &c->resources;
    const BrowserJavaScriptConfig *js = &c->javascript;
    *info = (TilefinchViewInfo){
        .width = view->display.width, .height = view->display.height,
        .memory_bytes = c->memory_limit, .maximum_document_bytes = c->maximum_document_bytes,
        .maximum_images = r->maximum_images, .maximum_image_bytes = r->maximum_image_bytes,
        .maximum_decoded_image_bytes = r->maximum_decoded_image_bytes,
        .maximum_stylesheet_bytes = r->maximum_stylesheet_bytes,
        .maximum_font_bytes = r->maximum_font_bytes,
        .maximum_scripts = js->maximum_scripts, .maximum_script_bytes = js->maximum_total_bytes,
        .maximum_script_file_bytes = js->maximum_file_bytes,
        .canvas_width = c->canvas_2d.maximum_width, .canvas_height = c->canvas_2d.maximum_height,
        .canvas_surface_bytes = c->canvas_2d.maximum_surface_bytes,
        .canvas_publication_bytes = c->canvas_2d.maximum_publication_bytes,
        .desktop = view->desktop, .javascript = js->enabled,
        .subresources = r->enabled, .web_fonts = r->enabled && r->web_fonts_enabled,
        .download_actions = view->handle_downloads ? TILEFINCH_DOWNLOAD_NETWORK : 0,
        .confirm_departure = view->defer_draft_loss, .media = view->handle_media,
        .file_inputs = view->handle_file_inputs
    };
#ifdef TILEFINCH_MULTITOUCH
    if (js->enabled && js->multitouch) info->max_contacts = TILEFINCH_MAX_CONTACTS;
#endif
#ifdef TILEFINCH_DRAG_AND_DROP
    info->drag_and_drop = js->enabled;
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
    info->new_windows = js->enabled && browser_engine_navigation(view->engine)->offer_new_windows;
#endif
#ifdef TILEFINCH_LOCAL_PAYLOADS
    if (js->enabled && view->handle_generated) info->download_actions |= TILEFINCH_DOWNLOAD_GENERATED;
#endif
    return true;
}
#endif

#include "captions.inc"
#include "failure.inc"

static void forget_request(TilefinchView *view)
{
    if (view->failure.code == TILEFINCH_FAILURE_REQUEST_PENDING) clear_operation_error(view);
    ViewRequest *r = &view->native;
    if (r->stage == REQUEST_IDLE) return;
    if (r->stage == REQUEST_OFFERED) view->request_changed = true;
    Budget *budget = browser_engine_budget(view->engine);
    if (r->kind == TILEFINCH_EVENT_LINK) budget_free(budget, r->link);
    else if (r->kind == TILEFINCH_EVENT_DRAFT_LOSS) budget_free(budget, r->draft);
    else budget_free(budget, r->url);
#ifdef TILEFINCH_LOCAL_PAYLOADS
    budget_free(budget, r->local);
#endif
    *r = (ViewRequest){0};
}

bool tilefinch_view_destroy(TilefinchView *view)
{
    if (view == NULL) return true;
#ifdef TILEFINCH_DEVICE_VIEW
    if (view->library.queue) return false;
#else
    select_context(view->context);
#endif
#ifndef TILEFINCH_LIBRARY
    tilefinch_view_cancel_restore(view);
#endif
    tilefinch_view_selection_end(view);
    forget_request(view);
    forget_player(view);
    browser_tabs_destroy(view->tabs.model);
    view->tabs.model = NULL;
    if (view->storage.records) {
        BrowserSession *session = browser_engine_session(view->engine);
        if (session && session->image_policy_context == view->storage.records)
            browser_engine_set_image_policy(view->engine, NULL, NULL);
        browser_profile_destroy(view->storage.records);
    }
    view->storage.records = NULL;
    if (view->library.downloads) (void)tilefinch_view_close_downloads(view);
    browser_engine_finish_style(view->engine, &view->load.suspended);
    view->closing = true;
    view->error = NULL;
    if (!browser_engine_shutdown(view->engine)) return false;
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->storage.scope && view->context->views > 1)
        browser_session_storage_retire_scope(view->context->profile, view->storage.scope);
#endif
    browser_engine_destroy(view->engine);
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->replaying) fetch_trace_end();
    if (view->context) {
        view->context->scopes &= ~view->storage.scope;
        TilefinchContext *ctx = view->context;
        --ctx->views;
        if (ctx->members[0] == view) ctx->members[0] = ctx->members[ctx->views];
        ctx->members[ctx->views] = NULL;
        view->context->replaying = false;
        tilefinch_host_scope->media_preferences =
            ctx->views ? ctx->members[0]->media_preferences : 0u;
    } else {
        standalone = false;
        tilefinch_host_scope->media_preferences = 0u;
    }
#endif
    free(view);
    return true;
}

BrowserEngine *tilefinch_view_engine(TilefinchView *view)
{
    return active(view) ? view->engine : NULL;
}

const char *tilefinch_view_error(const TilefinchView *view)
{
    if (view == NULL) return "no embedding view";
    return view->error != NULL ? view->error
        : browser_engine_last_error(view->engine);
}


static bool draft_waiting(const TilefinchView *v)
{
    return v->native.ticket.id && v->native.kind == TILEFINCH_EVENT_DRAFT_LOSS;
}

static bool current_request(TilefinchView *view);

static bool request_blocks_input(TilefinchView *view)
{
    if (!current_request(view)) return false;
    view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_REQUEST_PENDING,
                 "answer or cancel the pending request first");
    return true;
}

static bool idle_navigation(TilefinchView *view)
{
    if (!active(view)) return false;
    if (draft_waiting(view) && request_blocks_input(view)) return false;
    if (view->tabs.transition.pending || view->load.status == TILEFINCH_NAV_LOADING
        || (view->load.status == TILEFINCH_NAV_CANCELLED && view->load.changed)) {
        return view_failure(view, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_BUSY,
                            "navigation is already in progress");
    }
    clear_operation_error(view);
    return true;
}

static void invalidate_page_handles(TilefinchView *view)
{
    view->input.inspection.id = 0;
    if (view->media.player && !current_player(view, view->media.player)) forget_player(view);
    tilefinch_view_selection_end(view);
    view->load.history_ticket = 0;
}

/* Admission errors must not change the pending job, its tab transaction
   or the handles on the still-displayed document. */
static TilefinchNavigation reject_load(TilefinchView *v, TilefinchFailureCode code,
                                       const char *message)
{
    view_failure(v, TILEFINCH_OPERATION_VIEW, code, message);
    return TILEFINCH_NAV_FAILED;
}

static void record_load_result(TilefinchView *view, TilefinchNavigation status,
                               BrowserViewOutcome outcome)
{
    view->error = NULL;
    view->failure = (TilefinchFailure){0};
    if (status == TILEFINCH_NAV_FAILED) {
        view_failure(view, TILEFINCH_OPERATION_NAVIGATION, public_failure(outcome.code), NULL);
        view->failure.retained_document = outcome.retained_document;
    }
}

static TilefinchNavigation begin_host_load(TilefinchView *view, BrowserTurnRequest request)
{
    /* A native tab switch stages its candidate before starting the load. */
    if (!active(view)) return TILEFINCH_NAV_FAILED;
    if (draft_waiting(view) || view->load.status == TILEFINCH_NAV_LOADING
        || browser_engine_navigation_pending(view->engine))
        return reject_load(view, TILEFINCH_FAILURE_BUSY, "navigation is already in progress");
    BrowserNavigationJobStatus result = browser_turn_begin(view->engine, request);
    if (result == BROWSER_NAVIGATION_JOB_PENDING) {
        invalidate_page_handles(view);
        forget_request(view);
        view->load.retry_url[0] = 0;
        view->load.split_load = true;
        view->load.changed = false;
        view->load.status = TILEFINCH_NAV_LOADING;
        view->error = NULL;
        view->failure = (TilefinchFailure){0};
    } else {
        record_load_result(view, result, browser_view_outcome(view->engine, result));
    }
    return result;
}

bool tilefinch_view_history_local(const TilefinchView *v, int delta)
{
    return active(v) && delta && browser_turn_history_local(v->engine, delta);
}

TilefinchNavigation tilefinch_view_begin_load(TilefinchView *v, TilefinchLoad load)
{
    if (!active(v)) return TILEFINCH_NAV_FAILED;
    if (!!load.url == !!load.history_delta || load.timeout_ms < 0 ||
        (load.history_delta && load.record_history))
        return reject_load(v, TILEFINCH_FAILURE_INVALID, "invalid load request");
    if (load.maximum_bytes > v->load.document_limit || load.timeout_ms > v->load.timeout_ms)
        return reject_load(v, TILEFINCH_FAILURE_LIMIT, "load exceeds view limits");
    return begin_host_load(v, (BrowserTurnRequest){
        .url = load.url, .history_delta = load.history_delta,
        .maximum_bytes = load.maximum_bytes ? load.maximum_bytes : v->load.document_limit,
        .timeout_ms = load.timeout_ms ? load.timeout_ms : v->load.timeout_ms,
        .record_history = load.record_history});
}

#include "page_services.inc"

static void navigation_status(TilefinchView *view, TilefinchNavigation status)
{
    invalidate_page_handles(view);
    if (status != TILEFINCH_NAV_LOADING)
        browser_engine_finish_style(view->engine, &view->load.suspended);
    forget_request(view);
    view->media.unavailable = NULL;
    view->load.refresh = BROWSER_DEFERRED_NONE;
    if (status != TILEFINCH_NAV_FAILED && status != TILEFINCH_NAV_LOADING)
        view->load.retry_url[0] = 0;
    view->load.status = status;
    view->load.changed = true;
}

bool tilefinch_view_resize(TilefinchView *view, int width, int height)
{
    if (!idle_navigation(view)) return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (browser_engine_frame_held(view->engine)) return false;
#endif
    if (view->display.width == width && view->display.height == height) return true;
#ifdef TILEFINCH_DEVICE_VIEW
    if (view->display.height != width || view->display.width != height ||
        !browser_engine_transpose_view(view->engine)) return false;
#else
    /* Cancel before the old layout and capture targets are replaced. */
    if (width > 0 && width <= TILEFINCH_MAX_WIDTH && height > 0 && height <= TILEFINCH_MAX_HEIGHT)
        tilefinch_view_cancel_input(view);
    if (!browser_engine_resize_view(view->engine, width, height)) {
        return view_failure(view, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_UNAVAILABLE,
                            "viewport resize refused");
    }
#endif
    view->display.width = width;
    view->display.height = height;
    (void)browser_engine_schedule_page_paint(view->engine, true, true);
    return true;
}

#include "page_tools.inc"

bool tilefinch_view_zoom(TilefinchView *view, unsigned percent)
{
    if (!idle_navigation(view) || tilefinch_view_mode(view) != TILEFINCH_PAGE_NORMAL
        || !browser_engine_apply_page_zoom(view->engine, percent))
        return false;
    view->load.normal_zoom = percent;
    (void)browser_engine_schedule_page_paint(view->engine, true, true);
    return true;
}

static void set_job_status(TilefinchView *view, BrowserNavigationJobStatus status)
{
    if (status == BROWSER_NAVIGATION_JOB_PENDING) {
        view->load.pumping_us = 0;
        browser_watchdog_start(&view->load.watchdog, 0, 0);
    } else {
        if (view->tabs.transition.pending) browser_engine_finish_style(view->engine, &view->load.suspended);
        /* Unselected tabs have snapshots. The live SDK tab is sampled only
           on departure or checkpoint, not on every successful navigation. */
        BrowserTabCompletion result = browser_tabs_settle(view->tabs.transition.pending ? view->tabs.model : NULL,
            view->engine, &view->tabs.transition, status, false, NULL);
        if (result.switching) {
            if (status == BROWSER_NAVIGATION_JOB_SUCCEEDED)
                (void)browser_engine_schedule_page_paint(view->engine, true, true);
            view->tabs.changed = true;
        }
        if (!result.outcome.explicit_retry) view->load.retry_url[0] = 0;
        record_load_result(view, status, result.outcome);
    }
    if (status == BROWSER_NAVIGATION_JOB_PENDING) view->failure = (TilefinchFailure){0};
    navigation_status(view, status == BROWSER_NAVIGATION_JOB_PENDING ? TILEFINCH_NAV_LOADING
        : status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        ? TILEFINCH_NAV_SUCCEEDED : status == BROWSER_NAVIGATION_JOB_CANCELLED
        ? TILEFINCH_NAV_CANCELLED : TILEFINCH_NAV_FAILED);
}

#include "draft.inc"

#ifndef TILEFINCH_DEVICE_VIEW
bool tilefinch_view_should_confirm_close(TilefinchView *view)
{
    return active(view) && view->defer_draft_loss && (draft_waiting(view) ||
        browser_engine_draft_at_risk(view->engine, NULL, 0, true));
}
#endif

static bool commit_local_history(TilefinchView *, int, const char *, const char *, size_t);
static bool check_html(TilefinchView *, const char *, size_t);
static bool commit_local(TilefinchView *, const char *, const char *, size_t, bool);
#include "page_source.inc"

static bool start_request(TilefinchView *view, const char *url, bool record,
                          const ControllerAction *action)
{
    view->error = NULL;
    if (view->defer_draft_loss && !view->tabs.transition.pending &&
        !(record && !action && url && navigation_url_is_same_document(
            browser_engine_navigation(view->engine), url)) &&
        browser_engine_draft_at_risk(view->engine, action, 0, !action && !record))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_REQUEST,
            .url = url, .record = record, .link = action});
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->load.resolve_pages && !view->tabs.transition.pending) {
        const char *target = url;
        if (action && action->type == CONTROLLER_ACTION_NAVIGATE &&
            action->navigation_source == CONTROLLER_NAVIGATION_USER &&
            !action->feed_more && !action->external_body && !action->body_length)
            target = action->url;
        if (target && !navigation_url_is_same_document(browser_engine_navigation(view->engine), target)) {
            PageResult resolved = resolve_page(view, target, 0, record || action != NULL);
            if (resolved != PAGE_NETWORK) return resolved == PAGE_OPENED;
        }
    }
#endif
    /* Reloading host HTML must not accidentally fetch it from the network
       when the host stops supplying its source. */
    if (!record && !action && !view->tabs.transition.pending &&
        view->load.local_document && view->load.local_document == browser_engine_document_id(view->engine))
        return false;
    if (!url) view->load.retry_url[0] = 0;
    else if (url != view->load.retry_url) {
        if (strlen(url) >= sizeof(view->load.retry_url)) return false;
        strcpy(view->load.retry_url, url);
    }
    view->load.retry_record = record;
    browser_engine_suspend_style(view->engine, &view->load.suspended, view->load.normal_zoom);
    set_job_status(view, browser_turn_begin(view->engine, (BrowserTurnRequest){
        .url = url, .action = action, .record_history = record,
        .maximum_bytes = view->load.document_limit, .timeout_ms = view->load.timeout_ms}));
    return view->load.status == TILEFINCH_NAV_LOADING;
}

bool tilefinch_view_reload(TilefinchView *view)
{
    char url[TILEFINCH_URL_CAPACITY];
#ifdef TILEFINCH_LIBRARY_BRIDGE
    /* A reload can't carry the grant. The host relaunches instead. */
    if (active(view) && view->bridge_page &&
        view->bridge_page == browser_engine_document_id(view->engine)) return false;
#endif
    if (!idle_navigation(view) || !tilefinch_view_location(view, url, sizeof(url))) return false;
    if (view->load.local_document == browser_engine_document_id(view->engine)) {
#ifdef TILEFINCH_DEVICE_VIEW
        return false;
#else
        if (!view->load.resolve_pages) return false;
#endif
    }
    return start_request(view, url, false, NULL);
}

bool tilefinch_view_can_retry(const TilefinchView *view)
{
    return active(view) && !draft_waiting(view)
        && view->load.status == TILEFINCH_NAV_FAILED && *view->load.retry_url;
}

bool tilefinch_view_retry(TilefinchView *view)
{
    return tilefinch_view_can_retry(view) &&
        start_request(view, view->load.retry_url, view->load.retry_record, NULL);
}

bool tilefinch_view_navigate(TilefinchView *view, const char *url)
{
    if (!idle_navigation(view)) return false;
    TilefinchUrl parsed;
    if (!url || strnlen(url, sizeof(view->load.retry_url)) >= sizeof(view->load.retry_url) ||
        !tilefinch_url_parse(url, &parsed)) {
        view_failure(view, TILEFINCH_OPERATION_NAVIGATION, TILEFINCH_FAILURE_INVALID,
                     "an absolute HTTP or HTTPS address is required");
        view->failure.retained_document = browser_engine_page_loaded(view->engine);
        return false;
    }
    if (request_blocks_input(view)) return false;
    return start_request(view, url, true, NULL);
}

bool tilefinch_view_cancel(TilefinchView *view)
{
    if (!active(view)) return false;
    if (view->native.ticket.id) {
        if (view->native.stage == REQUEST_OFFERED) return tilefinch_view_answer_request(view, view->native.ticket.id, false);
        if (draft_waiting(view)) return decline_departure(view);
        forget_request(view);
        return true;
    }
    if (!browser_engine_navigation_pending(view->engine)
        && (view->load.status != TILEFINCH_NAV_LOADING
            || browser_engine_navigation_status(view->engine) != BROWSER_NAVIGATION_JOB_CANCELLED))
        return false;
    return tilefinch_view_stop_navigation(view, NULL) == TILEFINCH_NAV_CANCELLED;
}

static bool check_html(TilefinchView *view, const char *html, size_t length)
{
    if (html != NULL && length <= view->load.document_limit) return true;
    return view_failure(view, TILEFINCH_OPERATION_LOCAL,
        html ? TILEFINCH_FAILURE_LIMIT : TILEFINCH_FAILURE_INVALID,
        "local HTML exceeds the document limit or is missing");
}

bool tilefinch_view_load_html(TilefinchView *view, const char *url,
                             const char *html, size_t length)
{
    if (!idle_navigation(view) || !check_html(view, html, length)) return false;
    if (url && view->defer_draft_loss && browser_engine_draft_at_risk(view->engine, NULL, 0, false))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_HTML,
            .url = url, .html = html, .length = length});
    return commit_local(view, url, html, length, true);
}

static bool commit_local(TilefinchView *view, const char *url, const char *html,
                         size_t length, bool record)
{
    browser_engine_suspend_style(view->engine, &view->load.suspended, view->load.normal_zoom);
    bool loaded = browser_engine_commit_html(view->engine, url, html, length, record);
    browser_engine_finish_style(view->engine, &view->load.suspended);
    if (!loaded) return view_failure(view, TILEFINCH_OPERATION_LOCAL,
        public_failure(browser_engine_navigation_failure_code(view->engine)), NULL);
    view->failure = (TilefinchFailure){0};
    (void) browser_engine_schedule_page_paint(view->engine, true, true);
    view->load.local_document = browser_engine_document_id(view->engine);
    navigation_status(view, TILEFINCH_NAV_SUCCEEDED);
    return true;
}

#ifdef TILEFINCH_LIBRARY_BRIDGE
static void *offline_open(void *user, const TilefinchHttpRequest *request)
{
    (void)user; (void)request;
    return NULL;
}

static TilefinchHttpState offline_read(void *user, void *handle, void *data,
    size_t capacity, size_t *written, unsigned *status, unsigned wait)
{
    (void)user; (void)handle; (void)data; (void)capacity;
    (void)written; (void)status; (void)wait;
    return TILEFINCH_HTTP_ERROR;
}

static void offline_close(void *user, void *handle) { (void)user; (void)handle; }

TilefinchContext *tilefinch_bridge_context_create(size_t bytes, const TilefinchHostServices *host)
{
    TilefinchHostServices services = {0};
    if (host) {
        size_t n = host->struct_size;
        if (!valid_services_size(n)) return NULL;
        memcpy(&services, host, n < sizeof(services) ? n : sizeof(services));
        if (services.http.open || services.http.read || services.http.close) return NULL;
    }
    services.struct_size = sizeof(services);
    services.http = (TilefinchHttpTransport){offline_open, offline_read, offline_close};
    return tilefinch_context_create(bytes, &services);
}

struct AppBridge *tf_bridge_for_view(TilefinchView *view)
{
    return active(view) ? tf_bridge_get(browser_engine_navigation(view->engine)->page.runtime) : NULL;
}

static bool launch_html(TilefinchView *v, const char *url, const char *html,
                        size_t size, const TilefinchBridgeConfig *config)
{
    if (!idle_navigation(v) || !url || !*url || !check_html(v, html, size) ||
        (v->defer_draft_loss && browser_engine_draft_at_risk(v->engine, NULL, 0, false)))
        return false;
    NavigationSession *ns = browser_engine_navigation(v->engine);
    if (config && (!tf_bridge_valid(config) || !ns->scripts_enabled ||
                   !ns->document_scripts_enabled)) return false;
    struct BridgeLoad load = {.config=config, .waker=tilefinch_context_waker(v->context)};
    if (config) ns->pending_bridge = &load;
    bool ok = commit_local(v, url, html, size, true);
    ns->pending_bridge = NULL;
    /* The host knows about its own launch: no BRIDGE change or report. */
    v->bridge_launch = true;
    v->bridge_document = tilefinch_bridge_document(v);
    if (!ok || (config && !v->bridge_document)) return false;
    if (config) v->bridge_page = browser_engine_document_id(v->engine);
    return true;
}

/* Raise BRIDGE on the step in which the bridge document ends or changes.
   Packaged apps also report an ending that no host launch caused. */
static void bridge_watch(TilefinchView *v, TilefinchStep *step)
{
    uint64_t now = tilefinch_bridge_document(v);
    bool launched = v->bridge_launch;
    v->bridge_launch = false;
    if (now == v->bridge_document) return;
    step->changes |= TILEFINCH_CHANGE_BRIDGE;
    if (now) v->bridge_page = browser_engine_document_id(v->engine);
    else if (!launched && v->bridge_document)
        tf_app_report(TILEFINCH_APP_ERROR,
            browser_engine_navigation_view(v->engine)->page.script_memory_limited
            ? "app script stopped at its memory limit; host API ended"
            : "app left its launched document; host API ended");
    v->bridge_document = now;
}

bool tilefinch_view_load_app_html(TilefinchView *v, const char *url, const char *html,
                                  size_t size, const TilefinchBridgeConfig *config)
{
    return config && active(v) && v->context && v->context->scope.http.open == offline_open &&
           launch_html(v, url, html, size, config);
}

#include "application.inc"
#include "app_store.inc"
#include "bundle.inc"
#include "checkpoint.inc"
#endif

static bool history_by(TilefinchView *view, int delta)
{
    if (!delta || !idle_navigation(view)) return false;
    if (view->defer_draft_loss && browser_engine_draft_at_risk(view->engine, NULL, delta, false))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_HISTORY, .delta = delta});
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->load.resolve_pages) {
        const char *target = browser_turn_history_url(view->engine, delta);
        if (target) {
            PageResult resolved = resolve_page(view, target, delta, false);
            if (resolved != PAGE_NETWORK) return resolved == PAGE_OPENED;
        }
    }
#endif
    view->load.retry_url[0] = 0;
    browser_engine_suspend_style(view->engine, &view->load.suspended, view->load.normal_zoom);
    set_job_status(view, browser_turn_begin(view->engine, (BrowserTurnRequest){
        .history_delta = delta, .maximum_bytes = view->load.document_limit, .timeout_ms = view->load.timeout_ms}));
    return view->load.status == TILEFINCH_NAV_LOADING;
}

bool tilefinch_view_history(TilefinchView *view, bool forward)
{
    return history_by(view, forward ? 1 : -1);
}

bool tilefinch_view_history_target(const TilefinchView *view, bool forward,
                                  char *url, size_t capacity)
{
    return active(view) && view->load.status != TILEFINCH_NAV_LOADING
        && browser_engine_history_peek(view->engine, forward, url, capacity);
}

static bool history_html_by(TilefinchView *view, int delta,
                            const char *expected_url, const char *html, size_t length)
{
    if (!delta || !idle_navigation(view) || !check_html(view, html, length)) return false;
    if (view->defer_draft_loss && browser_engine_draft_at_risk(view->engine, NULL, delta, false))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_HTML, .delta = delta,
            .url = expected_url, .html = html, .length = length});
    return commit_local_history(view, delta, expected_url, html, length);
}

static bool commit_local_history(TilefinchView *view, int delta, const char *expected_url,
                                 const char *html, size_t length)
{
    browser_engine_suspend_style(view->engine, &view->load.suspended, view->load.normal_zoom);
    BrowserHistoryOutcome result = browser_engine_open_history_html_by(
        view->engine, delta, expected_url, html, length);
    browser_engine_finish_style(view->engine, &view->load.suspended);
    if (result != BROWSER_HISTORY_OPENED) {
        if (result == BROWSER_HISTORY_DECLINED) {
            view->failure = (TilefinchFailure){0};
            navigation_status(view, TILEFINCH_NAV_CANCELLED);
        }
        if (result == BROWSER_HISTORY_UNAVAILABLE)
            return view_failure(view, TILEFINCH_OPERATION_LOCAL, TILEFINCH_FAILURE_INVALID,
                                "local history target no longer matches");
        if (result == BROWSER_HISTORY_OPEN_FAILED)
            return view_failure(view, TILEFINCH_OPERATION_LOCAL,
                public_failure(browser_engine_navigation_failure_code(view->engine)), NULL);
        return false;
    }
    view->failure = (TilefinchFailure){0};
    (void) browser_engine_schedule_page_paint(view->engine, true, true);
    view->load.local_document = browser_engine_document_id(view->engine);
    navigation_status(view, TILEFINCH_NAV_SUCCEEDED);
    return true;
}

bool tilefinch_view_history_html(TilefinchView *view, bool forward,
                                const char *expected_url, const char *html, size_t length)
{
    return history_html_by(view, forward ? 1 : -1, expected_url, html, length);
}

#include "reading.inc"
#include "tabs.inc"
#include "view_tabs.inc"
#include "runtime_services.inc"
#include "profile.inc"
#include "storage.inc"
static bool load_file(TilefinchView *view, const char *url, const char *path,
                      const bool *forward)
{
    if (!idle_navigation(view)) return false;
    Budget *budget = browser_engine_budget(view->engine);
    unsigned char *html = NULL;
    size_t length = 0;
    if (!path || !tilefinch_platform_read_asset(budget, path, view->load.document_limit, &html, &length)) {
        view_failure(view, TILEFINCH_OPERATION_LOCAL, TILEFINCH_FAILURE_UNAVAILABLE,
                     "cannot read local HTML within the document budget");
        return false;
    }
    bool ok = forward
        ? tilefinch_view_history_html(view, *forward, url, (const char *) html, length)
        : tilefinch_view_load_html(view, url, (const char *) html, length);
    budget_free(budget, html);
    return ok;
}

bool tilefinch_view_load_html_file(TilefinchView *view, const char *url, const char *path)
{
    return load_file(view, url, path, NULL);
}

bool tilefinch_view_history_html_file(TilefinchView *view, bool forward,
                                     const char *expected_url, const char *path)
{
    return load_file(view, expected_url, path, &forward);
}

bool tilefinch_resolve_address(const char *input, bool allow_search,
                               char *url, size_t capacity)
{
    return browser_omnibox_resolve_web(input, allow_search, BROWSER_SEARCH_DUCKDUCKGO,
                                       NULL, url, capacity);
}

bool tilefinch_view_title(const TilefinchView *view, char *title, size_t capacity)
{
    if (!title || !capacity) return false;
    title[0] = 0;
    BrowserViewSnapshot snapshot;
    if (!active(view) || !browser_engine_view_snapshot(view->engine, &snapshot)) return false;
    size_t n = strlen(snapshot.title);
    if (n >= capacity) return false;
    memcpy(title, snapshot.title, n + 1);
    return true;
}

bool tilefinch_view_focused_link(const TilefinchView *view, char *url, size_t capacity)
{
    if (!url || !capacity) return false;
    url[0] = 0;
    BrowserPageTarget target;
    return active(view) && browser_engine_target(view->engine, BROWSER_TARGET_LINK,
                                                false, 0, 0, &target)
        && browser_engine_target_url(view->engine, &target, url, capacity) != 0;
}

bool tilefinch_view_location(const TilefinchView *view, char *url, size_t capacity)
{
    if (url == NULL || capacity == 0) return false;
    url[0] = '\0';
    return active(view) && browser_engine_committed_location(view->engine, url, capacity);
}

bool tilefinch_view_state(const TilefinchView *view, TilefinchViewState *state)
{
    if (state == NULL) return false;
    *state = (TilefinchViewState) {0};
    if (!active(view)) return false;
    ControllerTextInputInfo field;
    state->page_loaded = browser_engine_page_loaded(view->engine);
    state->editable = browser_engine_text_input_info(view->engine, &field) && field.editable;
    state->can_back = tilefinch_view_history_target(view, false, NULL, 0);
    state->can_forward = tilefinch_view_history_target(view, true, NULL, 0);
    (void) browser_engine_current_entry(view->engine, NULL, 0, &state->scroll_y);
    return true;
}

static unsigned view_progress(const TilefinchView *view, size_t *units)
{
    if (view->load.status == TILEFINCH_NAV_SUCCEEDED) return 1000;
    BrowserNavigationJobMetrics metrics;
    if (view->load.status != TILEFINCH_NAV_LOADING ||
        !browser_engine_navigation_job_metrics(view->engine, &metrics)) return 0;
    if (units) *units = metrics.load.progress_units + metrics.load.parser_progress_units;
    return (unsigned)metrics.completion_per_mille;
}

bool tilefinch_view_snapshot(const TilefinchView *view, TilefinchSnapshot *out)
{
    if (!out) return false;
    *out = (TilefinchSnapshot){0};
    BrowserViewSnapshot now;
    if (!tilefinch_view_state(view, &out->state) ||
        !browser_engine_view_snapshot(view->engine, &now)) return false;
    out->document = browser_engine_document_id(view->engine);
    out->navigation = view->load.status;
    out->progress_per_mille = view_progress(view, NULL);
    out->mode = tilefinch_view_mode(view);
    out->zoom_percent = tilefinch_view_zoom_percent(view);
    out->maximum_scroll_y = now.maximum_scroll_y;
    out->has_focus = now.has_focus;
    out->focused_link = now.focus_is_link;
    out->focus = (TilefinchRect){now.focus_x, now.focus_y, now.focus_width, now.focus_height};
    out->can_cancel = now.loading || browser_native_current(view->engine, &view->native.ticket);
    out->can_retry = tilefinch_view_can_retry(view);
    (void)tilefinch_view_failure(view, &out->failure);
    (void)tilefinch_view_location(view, out->location, sizeof(out->location));
    const char *pending = browser_engine_pending_navigation_url(view->engine);
    if (pending) snprintf(out->pending_url, sizeof(out->pending_url), "%s", pending);
    memcpy(out->title, now.title, sizeof(out->title));
    memcpy(out->focus_label, now.focus_label, sizeof(out->focus_label));
    return true;
}

static const FontFace *ui_face(TilefinchView *view, const char *text,
                               size_t length, unsigned size_px)
{
    if (!active(view) || !text || length > MAX_INPUT_BYTES || !size_px || size_px > 128)
        return NULL;
    return browser_engine_font_face(view->engine, FONT_SANS);
}

int tilefinch_view_text_width(TilefinchView *view, const char *text,
                              size_t length, unsigned size_px)
{
    const FontFace *face = ui_face(view, text, length, size_px);
    int width = face ? font_text_width(face, text, length, (int) size_px, false) : 0;
    return width > 0 ? width : 0;
}

bool tilefinch_view_draw_text(TilefinchView *view, TilefinchSurface surface,
                              int x, int baseline, uint16_t color,
                              const char *text, size_t length, unsigned size_px)
{
    const FontFace *face = ui_face(view, text, length, size_px);
    if (!face || !surface.pixels || surface.width <= 0 || surface.height <= 0
        || surface.stride_pixels < (size_t) surface.width
        || surface.stride_pixels > SIZE_MAX / sizeof(uint16_t) / (size_t) surface.height)
        return false;
    int64_t pen = (int64_t) x * 64;
    unsigned last = 0;
    unsigned fr = color >> 11, fg = (color >> 5) & 63, fb = color & 31;
    while (length && pen / 64 < (int64_t) surface.width + size_px) {
        unsigned cp;
        size_t used = font_utf8_next(text, length, &cp);
        if (!used) return false;
        text += used;
        length -= used;
        if (font_codepoint_default_ignorable(cp)) continue;
        if (last) pen += font_kerning_fixed(face, last, cp, (int) size_px);
        last = cp;
        FontGlyph glyph = {0};
        if (!font_glyph_load(face, cp, (int) size_px, false, &glyph)) continue;
        /* Round to the same pixel even when the clip moves x below zero. */
        int64_t left = (pen >= -32 ? (pen + 32) / 64 : -((31 - pen) / 64))
                     + glyph.x_offset;
        int64_t top = (int64_t) baseline + glyph.y_offset;
        pen += glyph.advance_fixed;
        for (int gy = 0; gy < glyph.height && glyph.pixels; gy++) {
            int64_t dy = top + gy;
            if (dy < 0 || dy >= surface.height) continue;
            for (int gx = 0; gx < glyph.width; gx++) {
                int64_t dx = left + gx;
                if (dx < 0 || dx >= surface.width) continue;
                unsigned a = glyph.pixels[(size_t) gy * glyph.width + gx];
                uint16_t *out = &surface.pixels[(size_t) dy * surface.stride_pixels + (size_t) dx];
                unsigned bg = *out;
                unsigned r = ((bg >> 11) * (255 - a) + fr * a + 127) / 255;
                unsigned g = (((bg >> 5) & 63) * (255 - a) + fg * a + 127) / 255;
                unsigned b = ((bg & 31) * (255 - a) + fb * a + 127) / 255;
                *out = (uint16_t) ((r << 11) | (g << 5) | b);
            }
        }
        font_glyph_destroy(face, &glyph);
    }
    return true;
}

#include "requests.inc"
#include "activation.inc"
#include "downloads.inc"
#include "installed_apps.inc"

void tilefinch_view_note_user_input(TilefinchView *view)
{
    if (active(view)) browser_engine_note_user_input(view->engine);
}

static bool activate(TilefinchView *view)
{
    long file = view->handle_file_inputs ? browser_engine_file_target(view->engine) : 0;
    ControllerAction action;
    bool handled = tilefinch_view_activate_action(view, &action);
    if (handled && file && action.type == CONTROLLER_ACTION_CONTROL
        && action.activation_outcome == CONTROLLER_ACTIVATION_DELIVERED
        && file == browser_engine_file_target(view->engine))
        handled = hold_request(view, TILEFINCH_EVENT_FILE_INPUT, NULL, file);
    else if (handled) handled = dispatch_action(view, &action);
    (void) browser_engine_adopt_script_text_focus(view->engine);
    (void) browser_engine_schedule_page_paint(view->engine, true, true);
    return handled;
}

bool tilefinch_view_activate(TilefinchView *view)
{
    if (!active(view)) return false;
    clear_operation_error(view);
    tilefinch_view_note_user_input(view);
    return activate(view);
}

bool tilefinch_view_dispatch_input(TilefinchView *view, const TilefinchPageInput *event,
                                   bool *fire, bool *changed)
{
    if (!active(view) || !event) return false;
    TilefinchPageInput input = *event;
    bool pointer = input.kind == TILEFINCH_INPUT_POINTER;
    /* The draft prompt itself may take focus. Let the host release capture
       without allowing a click through the outstanding decision. */
    bool cancel = pointer && input.phase == TILEFINCH_POINTER_CANCEL;
    if (!cancel && (draft_waiting(view) || (pointer && input.phase == TILEFINCH_POINTER_DOWN))
        && request_blocks_input(view)) return false;
    if (pointer || input.kind == TILEFINCH_INPUT_FOCUS_AT) {
        if (input.x < 0 || input.x >= view->display.width || input.y < 0 || input.y >= view->display.height) {
            if (!pointer || (input.phase != TILEFINCH_POINTER_UP &&
                             input.phase != TILEFINCH_POINTER_CANCEL)) return false;
            input.phase = TILEFINCH_POINTER_CANCEL;
        }
    }
    if (!pointer || input.phase == TILEFINCH_POINTER_DOWN) tilefinch_view_note_user_input(view);
    if (pointer && input.phase != TILEFINCH_POINTER_MOVE) clear_operation_error(view);
#ifndef TILEFINCH_DEVICE_VIEW
    uint64_t doc = pointer && input.phase != TILEFINCH_POINTER_MOVE
        ? browser_engine_document_id(view->engine) : 0;
    if (pointer && (input.phase == TILEFINCH_POINTER_UP || input.phase == TILEFINCH_POINTER_CANCEL)) {
        bool current = doc && view->input.pointer_doc == doc;
        view->input.pointer_doc = 0;
        if (!current) return false;
    }
#endif
    bool dispatched = tilefinch_dispatch_page_input(view->engine, input, fire, changed);
#ifndef TILEFINCH_DEVICE_VIEW
    if (pointer && input.phase == TILEFINCH_POINTER_DOWN)
        view->input.pointer_doc = dispatched ? doc : 0;
#endif
    return dispatched;
}

bool tilefinch_view_input(TilefinchView *view, const TilefinchPageInput *event)
{
    bool fire = false, changed = false;
    if (!tilefinch_view_dispatch_input(view, event, &fire, &changed)) return false;
    if (fire) (void)activate(view);
    else if (event->kind != TILEFINCH_INPUT_POINTER || changed || event->phase != TILEFINCH_POINTER_MOVE)
        (void)browser_engine_schedule_page_paint(view->engine, true, true);
    return true;
}

bool tilefinch_view_pointer(TilefinchView *view, TilefinchPointer phase, int x, int y)
{
    return tilefinch_view_input(view, &(TilefinchPageInput){
        .kind = TILEFINCH_INPUT_POINTER, .phase = phase, .x = x, .y = y});
}

bool tilefinch_view_scroll(TilefinchView *view, int dy)
{
    return tilefinch_view_input(view, &(TilefinchPageInput){
        .kind = TILEFINCH_INPUT_SCROLL, .y = dy});
}

bool tilefinch_view_focus(TilefinchView *view, bool forward)
{
    return tilefinch_view_input(view, &(TilefinchPageInput){
        .kind = forward ? TILEFINCH_INPUT_NEXT : TILEFINCH_INPUT_PREVIOUS});
}

#ifndef TILEFINCH_DEVICE_VIEW
#include "input.inc"
#endif

bool tilefinch_view_insert_text(TilefinchView *view, const char *text, size_t length)
{
    if (!active(view) || draft_waiting(view) || view->input.composing || !text || length > MAX_INPUT_BYTES)
        return false;
    bool changed = browser_engine_insert_text(view->engine, text, length);
#ifndef TILEFINCH_DEVICE_VIEW
    if (!changed) return field_inserted(view, text, length, false);
#endif
    if (changed) (void) browser_engine_schedule_page_paint(view->engine, true, true);
    return changed;
}

bool tilefinch_view_backspace(TilefinchView *view)
{
    if (!active(view) || draft_waiting(view) || view->input.composing) return false;
    bool changed = browser_engine_backspace(view->engine);
    if (changed) (void) browser_engine_schedule_page_paint(view->engine, true, true);
    return changed;
}

#include "presentation.inc"

void tilefinch_work_limits_init(TilefinchWorkLimits *limits)
{
    if (limits) *limits = (TilefinchWorkLimits){
        .fetch_bytes = 32768, .parser_bytes = 32768, .callbacks = 4,
        .paint_tiles = 4, .network_us = 2000, .paint_us = 3500};
}

bool tilefinch_view_set_work_limits(TilefinchView *view, const TilefinchWorkLimits *v)
{
    TilefinchWorkLimits max;
    tilefinch_work_limits_init(&max);
    if (!active(view) || !v || !v->fetch_bytes || v->fetch_bytes > max.fetch_bytes ||
        !v->parser_bytes || v->parser_bytes > max.parser_bytes ||
        !v->callbacks || v->callbacks > max.callbacks ||
        !v->paint_tiles || v->paint_tiles > max.paint_tiles ||
        !v->network_us || v->network_us > max.network_us ||
        !v->paint_us || v->paint_us > max.paint_us) return false;
    view->limits = *v;
    return true;
}

#include "turn.inc"

#ifdef TILEFINCH_LIBRARY
#include "scheduling.inc"
#endif
#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "display.inc"
#endif
#ifdef TILEFINCH_LIBRARY_BRIDGE
#include "lifecycle.inc"
#endif

TilefinchStep tilefinch_view_step(TilefinchView *view, unsigned elapsed_ms)
{
    TilefinchStep result = {.next_wakeup_ms = TILEFINCH_MAX_STEP_MS};
    if (elapsed_ms > TILEFINCH_MAX_STEP_MS) elapsed_ms = TILEFINCH_MAX_STEP_MS;
    if (!active(view)) return result;
    /* Only the host's pump can retire a split job. In particular a regular
       tick cannot take ownership of a host-staged tab switch. */
    if (view->load.split_load) {
        result.navigation = TILEFINCH_NAV_LOADING;
        return result;
    }
    BrowserEngine *engine = view->engine;
    const TilefinchWorkLimits *v = &view->limits;
    BrowserNavigationJobQuota quota = navigation_quota(v);
    bool loading = view->load.status == TILEFINCH_NAV_LOADING;
#ifdef TILEFINCH_LIBRARY
    unsigned serviced = 0;
    if (tf_turn && !view->page_first && view->service_due) {
        serviced = view->service_due;
        view->service_due = 0;
        turn_service(view, serviced);
    }
    view->page_first = serviced != 0;
#endif
#ifdef TILEFINCH_LIBRARY_BRIDGE
    if (view->context) view->context->report_clock += elapsed_ms;
    if (!draft_waiting(view) && !view->tabs.transition.pending)
        tf_bridge_tick(tf_bridge_get(browser_engine_navigation(engine)->page.runtime), elapsed_ms);
#endif
    /* Restore the incoming tab's history and scroll before scripting or
       publishing the first frame. A terminal tab step schedules a repaint. */
    /* Keep the exact history target and draft still while the host
       decides. Independent downloads and media are pumped below. */
    BrowserTurnResult turn = draft_waiting(view)
        ? (BrowserTurnResult){.navigation = BROWSER_NAVIGATION_JOB_IDLE}
        : view->tabs.transition.pending
        ? (BrowserTurnResult){.navigation = browser_turn_pump(engine, &quota, NULL)}
        : browser_turn_run(engine, loading, view->load.changed,
        view->load.document_limit, view->load.timeout_ms, elapsed_ms,
        v->callbacks, &quota, (BrowserPaintSlice){
            .time_us = v->paint_us, .tiles = v->paint_tiles,
            .canvas_time_us = v->paint_us, .canvas_tiles = v->paint_tiles},
        &view->load.suspended, view->load.normal_zoom);
    /* Use active event-loop time, not time spent suspended in a host dialog. */
    if (loading && turn.navigation == BROWSER_NAVIGATION_JOB_PENDING) {
        size_t units = 0;
        result.progress_per_mille = view_progress(view, &units);
        view->load.pumping_us += elapsed_ms * 1000u;
        turn.navigation = browser_turn_supervise(engine, turn.navigation,
            &view->load.watchdog, view->load.pumping_us, units);
        if (turn.navigation == BROWSER_NAVIGATION_JOB_FAILED ||
            turn.navigation == BROWSER_NAVIGATION_JOB_CANCELLED) {
            result.progress_per_mille = 0;
            turn.painted = false;
        }
    }
    if (turn.navigation != BROWSER_NAVIGATION_JOB_IDLE &&
        (!loading || turn.navigation != BROWSER_NAVIGATION_JOB_PENDING)) {
        if (!loading) view->load.retry_url[0] = 0;
        view->error = NULL;
        set_job_status(view, turn.navigation);
    }
    if (turn.runtime_failed && !browser_engine_page_loaded(engine))
        result.paint = TILEFINCH_PAINT_FAILED;
    if (turn.notice) view->load.refresh = turn.notice;
    if (turn.painted) {
        result.paint = paint_result(view, turn.paint, &result.frame);
        if (result.paint == TILEFINCH_PAINT_CANCELLED) result.paint = TILEFINCH_PAINT_FAILED;
    }
    if (view->load.status != TILEFINCH_NAV_FAILED) {
        if (result.paint == TILEFINCH_PAINT_FAILED)
            view_failure(view, TILEFINCH_OPERATION_PAINT, TILEFINCH_FAILURE_RENDER, NULL);
        else if (turn.runtime_failed)
            view_failure(view, TILEFINCH_OPERATION_SCRIPT, TILEFINCH_FAILURE_SCRIPT, NULL);
        else if (view->failure.operation == TILEFINCH_OPERATION_PAINT &&
                 result.paint == TILEFINCH_PAINT_READY)
            view->failure = (TilefinchFailure){0};
    }
    result.navigation = view->load.status;
    result.navigation_changed = view->load.changed;
    view->load.changed = false;
    if (view->media.player && !current_player(view, view->media.player)) forget_player(view);
#ifdef TILEFINCH_LIBRARY
    if (tf_turn) {
        if (serviced != TURN_CAPTIONS) turn_service(view, TURN_CAPTIONS);
        if (serviced != TURN_TRANSFER) turn_service(view, TURN_TRANSFER);
    } else
#endif
    {
        if (view->media.builder) pump_captions(view);
#ifndef TILEFINCH_DEVICE_VIEW
        (void)tilefinch_view_pump_download(view);
#endif
    }
    if (view->media.captions_changed) result.changes |= TILEFINCH_CHANGE_CAPTIONS;
    view->media.captions_changed = false;
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->library.changed) result.changes |= TILEFINCH_CHANGE_DOWNLOAD;
    view->library.changed = false;
#endif
#ifdef TILEFINCH_LIBRARY
    if (tf_turn) turn_sample(TILEFINCH_PHASE_REPORT);
#endif
    report_changes(view, &result);
    result.next_wakeup_ms = draft_waiting(view) ? TILEFINCH_MAX_STEP_MS
                                               : next_wakeup(view, &result, turn.idle_work);
#ifdef TILEFINCH_LIBRARY_BRIDGE
    if (!draft_waiting(view))
        tf_bridge_schedule(tf_bridge_get(browser_engine_navigation(engine)->page.runtime), &result);
    bridge_watch(view, &result);
#endif
    if ((view->media.builder || file_download_active(view->library.transfer, NULL))
        && result.next_wakeup_ms > ACTIVE_WAKE_MS)
        result.next_wakeup_ms = ACTIVE_WAKE_MS;
    return result;
}

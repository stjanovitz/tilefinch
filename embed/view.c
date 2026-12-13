#include "view_internal.h"
#ifdef TILEFINCH_DEVICE_VIEW
#include "tilefinch/offline_download.h"
#include "tilefinch/offline_library.h"
#else
#include "../src/host_scope.h"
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

_Static_assert(TILEFINCH_URL_CAPACITY == NAVIGATION_URL_LIMIT &&
               TILEFINCH_DEFAULT_WIDTH == BROWSER_VIEW_DEFAULT_WIDTH &&
               TILEFINCH_DEFAULT_HEIGHT == BROWSER_VIEW_DEFAULT_HEIGHT &&
               TILEFINCH_MIN_MIB == BROWSER_VIEW_MIN_MIB &&
               TILEFINCH_DEFAULT_MIB == BROWSER_VIEW_DEFAULT_MIB &&
               TILEFINCH_MAX_MIB == BROWSER_VIEW_MAX_MIB, "embedding profile mismatch");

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

bool tilefinch_check_api(unsigned version, unsigned required_features,
                         size_t config, size_t services, size_t step, size_t event)
{
    return version == TILEFINCH_EMBED_API_VERSION &&
        !(required_features & ~tilefinch_features()) &&
        config >= CONFIG_BASE && services >= HOST_BASE &&
        step == sizeof(TilefinchStep) && event == sizeof(TilefinchEvent);
}

unsigned tilefinch_features(void)
{
    unsigned features = 0;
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
#ifndef TILEFINCH_NO_FETCH_TRACE
    features |= TILEFINCH_FEATURE_REPLAY;
#endif
#ifndef TILEFINCH_NO_BUILTIN_HTTP
    features |= TILEFINCH_FEATURE_BUILTIN_HTTP;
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
struct TilefinchContext {
    Budget budget;
    TilefinchHostScope scope;
    TilefinchPlatformServices services;
    void (*wake)(void *);
    TilefinchView *members[2];
    TilefinchAssetReader read_asset;
    unsigned views;
    bool replaying;
    BrowserSession *profile;
    unsigned scopes;
    bool defer_images, desktop;
    ProfilePaths paths;
};

/* The registry enforces the host limit, replay exclusivity and one
   writer per directory. No page or shared profile lives in it. */
static TilefinchContext *contexts[TILEFINCH_HOST_CONTEXT_LIMIT];
static TilefinchContext *selected;
static bool standalone;
_Static_assert((int)TILEFINCH_HOST_CONTEXT_LIMIT == (int)TILEFINCH_HOST_CONTEXTS,
               "host context limit mismatch");

static bool registered(const TilefinchContext *context)
{
    if (!context) return false;
    for (unsigned i = 0; i < TILEFINCH_HOST_CONTEXT_LIMIT; ++i)
        if (contexts[i] == context) return true;
    return false;
}

static void select_context(TilefinchContext *context)
{
    if (context == selected) return;
    selected = context;
    tilefinch_host_select(context ? &context->scope : NULL);
    tilefinch_platform_set_services(context ? &context->services : NULL);
    tilefinch_platform_set_wake(context ? context->wake : NULL,
                               context ? context->services.context : NULL);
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
        if (n < HOST_BASE || (n < sizeof(*host) && n != HOST_BASE && n != HOST_HTTP_END))
            return NULL;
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
    unsigned slot = 0;
    while (slot < TILEFINCH_HOST_CONTEXT_LIMIT && contexts[slot]) ++slot;
    if (slot == TILEFINCH_HOST_CONTEXT_LIMIT) return NULL;
    TilefinchContext *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    budget_init(&ctx->budget, bytes);
    ctx->scope.slot = slot;
    if (host) {
        tilefinch_platform_apply_host(&ctx->services, host);
        ctx->scope.http = host->http;
        ctx->scope.user = host->context;
        if (fs) {
            memcpy(&ctx->scope.storage, fs, fs->struct_size == STORAGE_BASE ? STORAGE_BASE : sizeof(*fs));
            ctx->scope.storage_budget = &ctx->budget;
        }
        ctx->wake = host->wake;
        ctx->read_asset = host->read_asset;
        if (host->read_asset) ctx->services.read_asset = read_host_asset;
    }
    contexts[slot] = ctx;
    return ctx;
}

bool tilefinch_context_destroy(TilefinchContext *context)
{
    if (!registered(context) || context->views || context->budget.current ||
        context->scope.parser || context->scope.engine || context->scope.transport) return false;
    if (selected == context) select_context(NULL);
    contexts[context->scope.slot] = NULL;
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

struct TilefinchView {
    TilefinchContext *context;
    ProfilePaths paths;
    unsigned scope;
    bool defer_links, offered;
    bool handle_downloads, handle_media, handle_file_inputs, ask_large_scripts, defer_draft_loss;
    TilefinchEventKind kind;
    void *payload;
    int64_t target, player_target;
    uint64_t player, player_document;
    TilefinchMediaBackend backend;
    char *player_source;
    TilefinchMediaCommand command;
    double seek;
    PageCaptions *tracks;
    WebVttBuilder *builder;
    WebVttDocument *captions;
    size_t cue;
    TilefinchCaptionState caption_state;
    bool captions_changed;
    BrowserNativeRequest request;
    BrowserNativeRequest inspection;
    BrowserOptionalMemoryReclaimJob reclaim;
    BrowserNativeRequest script_prompt;
    TilefinchReadingResolver reading_resolver;
    void *reading_user;
    BrowserPageTarget inspected;
    TilefinchHit hit;
    int hit_x, hit_y;
    BrowserTabs *tabs;
    TilefinchSettings *records;

    TilefinchMediaAccess media_access;
    BrowserTabTransition tab;
    uint8_t temporary_tab, originating_tab;
    BrowserWatchdog watchdog;
    uint64_t pumping_us;
    bool tabs_changed, tab_save_blocked;
    TilefinchTabResolver tab_source;
    void *tab_user;
    OfflineLibrary *downloads;
    struct AppPreparation *app_preparation;
    struct FileOffer *file_offer;
    size_t app_cache_limit;
    BrowserSessionPersistenceLoad *restore;
    BrowserRecoveryTracker recovery;
    uint64_t opened_app_document_id;
    uint32_t opened_app_id;
    FileDownloadManager *transfer;
#ifdef TILEFINCH_DEVICE_VIEW
    OfflineDownloadManager *queue;
#endif
    bool download_changed;
    BrowserEngine *engine;
    const char *error;
    PageSelection *selection;
    uint64_t history_ticket;
    size_t document_limit;
    long timeout_ms;
    int width, height;
    TilefinchWorkLimits limits;
    BrowserSuspendedStyle suspended;
    unsigned normal_zoom;
    char retry_url[TILEFINCH_URL_CAPACITY];
    bool retry_record;
    uint64_t local_document;
    BrowserDeferredKind refresh;
    TilefinchNavigation navigation;
    bool navigation_changed, split_load, closing, replaying;
    const char *media_unavailable;
    char location[TILEFINCH_URL_CAPACITY], title[256];
    TilefinchViewState previous;
    uint32_t focus_serial;
    unsigned progress;
    TilefinchCursor cursor;
    TilefinchFailure failure;
    TilefinchFailureCode reported_code;
    TilefinchOperation reported_operation;
    uint64_t reported_document;
    bool request_changed;
    bool reported_error;
    unsigned edit_focus;
    uint64_t edit_doc, touch_doc;
    size_t anchor, caret;
    bool editing, composing, touch_down, dragging;
    int touch_y;
};

static bool active(const TilefinchView *view)
{
    if (!view || view->closing) return false;
#ifndef TILEFINCH_DEVICE_VIEW
    select_context(view->context);
    /* Realm creation captures the scope. Each cooperative call selects
       its tab just as the PSP tab controller does. */
    if (view->scope) view->context->profile->session_storage_scope = view->scope;
#endif
    return true;
}

static void config_error(char *error, size_t capacity, const char *message)
{
    if (error != NULL && capacity != 0) snprintf(error, capacity, "%s", message);
}

bool tilefinch_view_config_init_sized(TilefinchViewConfig *config, size_t size)
{
    if (!config || size < CONFIG_BASE) return false;
    TilefinchViewConfig defaults = {
        .struct_size = size < sizeof(*config) ? size : sizeof(*config),
        .width = BROWSER_VIEW_DEFAULT_WIDTH, .height = BROWSER_VIEW_DEFAULT_HEIGHT,
        .memory_bytes = BROWSER_VIEW_DEFAULT_MIB * 1024u * 1024u, .javascript = true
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
    return active(view) && url && *view->paths.site_dir &&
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
    view->normal_zoom = 100u;
    view->width = config->device.framebuffer_width;
    view->height = config->device.framebuffer_height;
    view->document_limit = config->maximum_document_bytes;
    view->timeout_ms = config->navigation_timeout_ms;
    browser_engine_set_defer_script_navigation(view->engine, true);
    return view;
}

#ifdef TILEFINCH_DEVICE_VIEW
#include "device.inc"

#ifndef __PSP__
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
    for (unsigned slot = 0; slot < TILEFINCH_HOST_CONTEXT_LIMIT; ++slot) {
        const TilefinchContext *context = contexts[slot];
        if (!context) continue;
        if (context != selected && (context->scope.storage_budget ||
            (selected && selected->scope.storage_budget))) continue;
        for (unsigned i = 0; i < context->views; ++i) {
            const TilefinchView *v = context->members[i];
            if (v->downloads && !tilefinch_platform_distinct_directories(path, v->downloads->directory))
                return false;
            if (shared == context) continue;
            if ((*v->paths.site_dir && !tilefinch_platform_distinct_directories(path, v->paths.site_dir))
                || (*v->paths.cache_dir && !tilefinch_platform_distinct_directories(path, v->paths.cache_dir)))
                return false;
        }
    }
    return true;
}

TilefinchView *tilefinch_view_create(const TilefinchViewConfig *options,
                                   char *error, size_t capacity)
{
    if (!options || options->struct_size < CONFIG_BASE) {
        config_error(error, capacity, "missing or truncated view configuration");
        return NULL;
    }
    TilefinchContext *owner = options->context;
    bool conflict = standalone || (owner && !registered(owner))
        || (owner && (owner->scope.http.open || owner->scope.storage_budget)
            && options->replay_directory);
    for (unsigned i = 0; !conflict && i < TILEFINCH_HOST_CONTEXT_LIMIT; ++i) {
        const TilefinchContext *ctx = contexts[i];
        if (ctx) conflict = !owner || ctx->replaying || (options->replay_directory && ctx->views);
    }
    if (conflict || (owner && owner->views >= sizeof(owner->members) / sizeof(owner->members[0]))) {
        config_error(error, capacity, "missing config or incompatible view owner");
        return NULL;
    }
    select_context(owner);
    size_t bytes = owner ? owner->budget.limit : options->memory_bytes;
    BrowserConfig config;
    if (options->desktop) {
        if (options->width != TILEFINCH_DEFAULT_WIDTH || options->height != TILEFINCH_DEFAULT_HEIGHT
            || !browser_config_init_desktop(&config, bytes)) {
            config_error(error, capacity, "desktop requires 800x480 and a 16-512 MiB budget");
            return NULL;
        }
        config.javascript.enabled = config.javascript.document_scripts_enabled = options->javascript;
    } else if (!browser_config_init_embedded(&config, options->width,
            options->height, bytes, options->javascript)) {
        config_error(error, capacity,
            "expected a viewport up to 1920x1080 and a 16-512 MiB budget");
        return NULL;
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

    TilefinchView *view = open_view(&config, owner, error, capacity);
    if (!view) return NULL;
    view->paths = paths;
    if (owner && (!owner->profile || !owner->views)) {
        BrowserSession *session = browser_engine_session(view->engine);
        if ((*paths.site_dir && !browser_session_site_storage_configure(session, paths.site_dir)) ||
            (*paths.cache_dir && !browser_session_script_disk_configure(
                session, paths.cache_dir, paths.write_cache, 0))) {
            config_error(error, capacity, "could not configure profile directories");
            browser_engine_destroy(view->engine);
            free(view);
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
            return NULL;
        }
    }
    if (options->replay_directory) {
        if (!fetch_trace_replay_begin_response_keyed(
                options->replay_directory, error, capacity)) {
            browser_engine_destroy(view->engine);
            free(view);
            return NULL;
        }
        view->replaying = true;
    }
    view->defer_links = options->defer_links;
    view->tab_source = options->tab_source;
    view->tab_user = options->tab_user;
    view->handle_downloads = options->handle_downloads;
    view->handle_media = options->handle_media;
    view->handle_file_inputs = options->handle_file_inputs;
    view->ask_large_scripts = options->ask_large_scripts;
    view->defer_draft_loss = options->defer_draft_loss;
    if (view->ask_large_scripts)
        browser_engine_set_heavy_page_policy(view->engine, SCRIPT_HEAVY_POLICY_ASK);
    view->context = owner;
    if (owner) {
        if (owner->profile) {
            view->scope = (owner->scopes & 1u) ? 2u : 1u;
            owner->scopes |= view->scope;
        }
        owner->members[owner->views++] = view;
        owner->replaying = view->replaying;
    } else standalone = true;
    return view;
}
#endif

#include "captions.inc"
#include "failure.inc"

static void forget_request(TilefinchView *view)
{
    if (view->failure.code == TILEFINCH_FAILURE_REQUEST_PENDING) clear_operation_error(view);
    if (view->offered) view->request_changed = true;
    if (view->payload) budget_free(browser_engine_budget(view->engine), view->payload);
    view->payload = NULL;
    view->request = (BrowserNativeRequest){0};
    view->offered = false;
}

bool tilefinch_view_destroy(TilefinchView *view)
{
    if (view == NULL) return true;
#ifdef TILEFINCH_DEVICE_VIEW
    if (view->queue) return false;
#else
    select_context(view->context);
#endif
    tilefinch_view_cancel_restore(view);
    tilefinch_view_selection_end(view);
    forget_request(view);
    forget_player(view);
    browser_tabs_destroy(view->tabs);
    view->tabs = NULL;
    if (view->records) {
        BrowserSession *session = browser_engine_session(view->engine);
        if (session && session->image_policy_context == view->records)
            browser_engine_set_image_policy(view->engine, NULL, NULL);
        browser_profile_destroy(view->records);
    }
    view->records = NULL;
    if (view->downloads) (void)tilefinch_view_close_downloads(view);
    browser_engine_finish_style(view->engine, &view->suspended);
    view->closing = true;
    view->error = NULL;
    if (!browser_engine_shutdown(view->engine)) return false;
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->scope && view->context->views > 1)
        browser_session_storage_retire_scope(view->context->profile, view->scope);
#endif
    browser_engine_destroy(view->engine);
#ifndef TILEFINCH_DEVICE_VIEW
    if (view->replaying) fetch_trace_end();
    if (view->context) {
        view->context->scopes &= ~view->scope;
        TilefinchContext *ctx = view->context;
        --ctx->views;
        if (ctx->members[0] == view) ctx->members[0] = ctx->members[ctx->views];
        ctx->members[ctx->views] = NULL;
        view->context->replaying = false;
    } else standalone = false;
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
    return v->request.id && v->kind == TILEFINCH_EVENT_DRAFT_LOSS;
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
    if (view->tab.pending || view->navigation == TILEFINCH_NAV_LOADING
        || (view->navigation == TILEFINCH_NAV_CANCELLED && view->navigation_changed)) {
        return view_failure(view, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_BUSY,
                            "navigation is already in progress");
    }
    clear_operation_error(view);
    return true;
}

static void invalidate_page_handles(TilefinchView *view)
{
    view->inspection.id = 0;
    if (view->player && !current_player(view, view->player)) forget_player(view);
    tilefinch_view_selection_end(view);
    view->history_ticket = 0;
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
    if (draft_waiting(view) || view->navigation == TILEFINCH_NAV_LOADING
        || browser_engine_navigation_pending(view->engine))
        return reject_load(view, TILEFINCH_FAILURE_BUSY, "navigation is already in progress");
    BrowserNavigationJobStatus result = browser_turn_begin(view->engine, request);
    if (result == BROWSER_NAVIGATION_JOB_PENDING) {
        invalidate_page_handles(view);
        forget_request(view);
        view->retry_url[0] = 0;
        view->split_load = true;
        view->navigation_changed = false;
        view->navigation = TILEFINCH_NAV_LOADING;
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
    if (load.maximum_bytes > v->document_limit || load.timeout_ms > v->timeout_ms)
        return reject_load(v, TILEFINCH_FAILURE_LIMIT, "load exceeds view limits");
    return begin_host_load(v, (BrowserTurnRequest){
        .url = load.url, .history_delta = load.history_delta,
        .maximum_bytes = load.maximum_bytes ? load.maximum_bytes : v->document_limit,
        .timeout_ms = load.timeout_ms ? load.timeout_ms : v->timeout_ms,
        .record_history = load.record_history});
}

#include "page_services.inc"

static void navigation_status(TilefinchView *view, TilefinchNavigation status)
{
    invalidate_page_handles(view);
    if (status != TILEFINCH_NAV_LOADING)
        browser_engine_finish_style(view->engine, &view->suspended);
    forget_request(view);
    view->media_unavailable = NULL;
    view->refresh = BROWSER_DEFERRED_NONE;
    if (status != TILEFINCH_NAV_FAILED && status != TILEFINCH_NAV_LOADING)
        view->retry_url[0] = 0;
    view->navigation = status;
    view->navigation_changed = true;
}

#ifndef TILEFINCH_DEVICE_VIEW
bool tilefinch_view_resize(TilefinchView *view, int width, int height)
{
    if (!idle_navigation(view)) return false;
    if (view->width == width && view->height == height) return true;
    if (!browser_engine_resize_view(view->engine, width, height)) {
        return view_failure(view, TILEFINCH_OPERATION_VIEW, TILEFINCH_FAILURE_UNAVAILABLE,
                            "viewport resize refused");
    }
    view->width = width;
    view->height = height;
    (void)browser_engine_schedule_page_paint(view->engine, true, true);
    return true;
}

#endif

#include "page_tools.inc"

bool tilefinch_view_zoom(TilefinchView *view, unsigned percent)
{
    if (!idle_navigation(view) || tilefinch_view_mode(view) != TILEFINCH_PAGE_NORMAL
        || !browser_engine_apply_page_zoom(view->engine, percent))
        return false;
    view->normal_zoom = percent;
    (void)browser_engine_schedule_page_paint(view->engine, true, true);
    return true;
}

static void set_job_status(TilefinchView *view, BrowserNavigationJobStatus status)
{
    if (status == BROWSER_NAVIGATION_JOB_PENDING) {
        view->pumping_us = 0;
        browser_watchdog_start(&view->watchdog, 0, 0);
    } else {
        if (view->tab.pending) browser_engine_finish_style(view->engine, &view->suspended);
        /* Unselected tabs have snapshots. The live SDK tab is sampled only
           on departure or checkpoint, not on every successful navigation. */
        BrowserTabCompletion result = browser_tabs_settle(view->tab.pending ? view->tabs : NULL,
            view->engine, &view->tab, status, false, NULL);
        if (result.switching) {
            if (status == BROWSER_NAVIGATION_JOB_SUCCEEDED)
                (void)browser_engine_schedule_page_paint(view->engine, true, true);
            view->tabs_changed = true;
        }
        if (!result.outcome.explicit_retry) view->retry_url[0] = 0;
        record_load_result(view, status, result.outcome);
    }
    if (status == BROWSER_NAVIGATION_JOB_PENDING) view->failure = (TilefinchFailure){0};
    navigation_status(view, status == BROWSER_NAVIGATION_JOB_PENDING ? TILEFINCH_NAV_LOADING
        : status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        ? TILEFINCH_NAV_SUCCEEDED : status == BROWSER_NAVIGATION_JOB_CANCELLED
        ? TILEFINCH_NAV_CANCELLED : TILEFINCH_NAV_FAILED);
}

#include "draft.inc"

static bool start_request(TilefinchView *view, const char *url, bool record,
                          const ControllerAction *action)
{
    view->error = NULL;
    if (view->defer_draft_loss && !view->tab.pending &&
        browser_engine_draft_at_risk(view->engine, action, 0, !action && !record))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_REQUEST,
            .url = url, .record = record, .link = action});
    if (!url) view->retry_url[0] = 0;
    else if (url != view->retry_url) {
        if (strlen(url) >= sizeof(view->retry_url)) return false;
        strcpy(view->retry_url, url);
    }
    view->retry_record = record;
    browser_engine_suspend_style(view->engine, &view->suspended, view->normal_zoom);
    set_job_status(view, browser_turn_begin(view->engine, (BrowserTurnRequest){
        .url = url, .action = action, .record_history = record,
        .maximum_bytes = view->document_limit, .timeout_ms = view->timeout_ms}));
    return view->navigation == TILEFINCH_NAV_LOADING;
}

bool tilefinch_view_reload(TilefinchView *view)
{
    char url[TILEFINCH_URL_CAPACITY];
    return idle_navigation(view) && tilefinch_view_location(view, url, sizeof(url)) &&
        view->local_document != browser_engine_document_id(view->engine) &&
        start_request(view, url, false, NULL);
}

bool tilefinch_view_can_retry(const TilefinchView *view)
{
    return active(view) && !draft_waiting(view)
        && view->navigation == TILEFINCH_NAV_FAILED && *view->retry_url;
}

bool tilefinch_view_retry(TilefinchView *view)
{
    return tilefinch_view_can_retry(view) &&
        start_request(view, view->retry_url, view->retry_record, NULL);
}

bool tilefinch_view_navigate(TilefinchView *view, const char *url)
{
    if (!idle_navigation(view)) return false;
    TilefinchUrl parsed;
    if (!url || strnlen(url, sizeof(view->retry_url)) >= sizeof(view->retry_url) ||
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
    if (view->request.id) {
        if (view->offered) return tilefinch_view_answer_request(view, view->request.id, false);
        if (draft_waiting(view)) return decline_departure(view);
        forget_request(view);
        return true;
    }
    if (!browser_engine_navigation_pending(view->engine)
        && (view->navigation != TILEFINCH_NAV_LOADING
            || browser_engine_navigation_status(view->engine) != BROWSER_NAVIGATION_JOB_CANCELLED))
        return false;
    return tilefinch_view_stop_navigation(view, NULL) == TILEFINCH_NAV_CANCELLED;
}

static bool check_html(TilefinchView *view, const char *html, size_t length)
{
    if (html != NULL && length <= view->document_limit) return true;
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
    browser_engine_suspend_style(view->engine, &view->suspended, view->normal_zoom);
    bool loaded = browser_engine_commit_html(view->engine, url, html, length, true);
    browser_engine_finish_style(view->engine, &view->suspended);
    if (!loaded) return view_failure(view, TILEFINCH_OPERATION_LOCAL,
        public_failure(browser_engine_navigation_failure_code(view->engine)), NULL);
    view->failure = (TilefinchFailure){0};
    (void) browser_engine_schedule_page_paint(view->engine, true, true);
    view->local_document = browser_engine_document_id(view->engine);
    navigation_status(view, TILEFINCH_NAV_SUCCEEDED);
    return true;
}

static bool history_by(TilefinchView *view, int delta)
{
    if (!delta || !idle_navigation(view)) return false;
    if (view->defer_draft_loss && browser_engine_draft_at_risk(view->engine, NULL, delta, false))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_HISTORY, .delta = delta});
    view->retry_url[0] = 0;
    browser_engine_suspend_style(view->engine, &view->suspended, view->normal_zoom);
    set_job_status(view, browser_turn_begin(view->engine, (BrowserTurnRequest){
        .history_delta = delta, .maximum_bytes = view->document_limit, .timeout_ms = view->timeout_ms}));
    return view->navigation == TILEFINCH_NAV_LOADING;
}

bool tilefinch_view_history(TilefinchView *view, bool forward)
{
    return history_by(view, forward ? 1 : -1);
}

bool tilefinch_view_history_target(const TilefinchView *view, bool forward,
                                  char *url, size_t capacity)
{
    return active(view) && view->navigation != TILEFINCH_NAV_LOADING
        && browser_engine_history_peek(view->engine, forward, url, capacity);
}

static bool history_html_by(TilefinchView *view, int delta,
                                const char *expected_url,
                                const char *html, size_t length)
{
    if (!delta || !idle_navigation(view) || !check_html(view, html, length)) return false;
    if (view->defer_draft_loss && browser_engine_draft_at_risk(view->engine, NULL, delta, false))
        return hold_departure(view, (DraftDeparture){.kind = DRAFT_HTML, .delta = delta,
            .url = expected_url, .html = html, .length = length});
    browser_engine_suspend_style(view->engine, &view->suspended, view->normal_zoom);
    BrowserHistoryOutcome result = browser_engine_open_history_html_by(
        view->engine, delta, expected_url, html, length);
    browser_engine_finish_style(view->engine, &view->suspended);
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
    view->local_document = browser_engine_document_id(view->engine);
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
    if (!path || !tilefinch_platform_read_asset(budget, path, view->document_limit, &html, &length)) {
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
    if (view->navigation == TILEFINCH_NAV_SUCCEEDED) return 1000;
    BrowserNavigationJobMetrics metrics;
    if (view->navigation != TILEFINCH_NAV_LOADING ||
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
    out->navigation = view->navigation;
    out->progress_per_mille = view_progress(view, NULL);
    out->mode = tilefinch_view_mode(view);
    out->zoom_percent = tilefinch_view_zoom_percent(view);
    out->maximum_scroll_y = now.maximum_scroll_y;
    out->has_focus = now.has_focus;
    out->focused_link = now.focus_is_link;
    out->focus = (TilefinchRect){now.focus_x, now.focus_y, now.focus_width, now.focus_height};
    out->can_cancel = now.loading || browser_native_current(view->engine, &view->request);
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
    if ((draft_waiting(view) || (pointer && input.phase == TILEFINCH_POINTER_DOWN))
        && request_blocks_input(view)) return false;
    if (pointer || input.kind == TILEFINCH_INPUT_FOCUS_AT) {
        if (input.x < 0 || input.x >= view->width || input.y < 0 || input.y >= view->height) {
            if (!pointer || (input.phase != TILEFINCH_POINTER_UP &&
                             input.phase != TILEFINCH_POINTER_CANCEL)) return false;
            input.phase = TILEFINCH_POINTER_CANCEL;
        }
    }
    if (pointer && input.phase == TILEFINCH_POINTER_DOWN) view->editing = false;
    if (!pointer || input.phase == TILEFINCH_POINTER_DOWN) tilefinch_view_note_user_input(view);
    if (pointer && input.phase != TILEFINCH_POINTER_MOVE) clear_operation_error(view);
    return tilefinch_dispatch_page_input(view->engine, input, fire, changed);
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
    if (!active(view) || draft_waiting(view) || view->composing || !text || length > MAX_INPUT_BYTES)
        return false;
#ifndef TILEFINCH_DEVICE_VIEW
    if (editing(view)) return splice_field(view, text, length, false);
#endif
    bool changed = browser_engine_insert_text(view->engine, text, length);
    if (changed) (void) browser_engine_schedule_page_paint(view->engine, true, true);
    return changed;
}

bool tilefinch_view_backspace(TilefinchView *view)
{
    if (!active(view) || draft_waiting(view) || view->composing) return false;
#ifndef TILEFINCH_DEVICE_VIEW
    if (editing(view)) return erase_field(view, true);
#endif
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

TilefinchStep tilefinch_view_step(TilefinchView *view, unsigned elapsed_ms)
{
    TilefinchStep result = {.next_wakeup_ms = 100};
    if (!active(view)) return result;
    /* Only the host's pump can retire a split job. In particular a regular
       tick cannot take ownership of a host-staged tab switch. */
    if (view->split_load) {
        result.navigation = TILEFINCH_NAV_LOADING;
        return result;
    }
    BrowserEngine *engine = view->engine;
    const TilefinchWorkLimits *v = &view->limits;
    BrowserNavigationJobQuota quota = navigation_quota(v);
    bool loading = view->navigation == TILEFINCH_NAV_LOADING;
    /* Restore the incoming tab's history and scroll before scripting or
       publishing the first frame. A terminal tab step schedules a repaint. */
    /* Keep the exact history target and draft still while the host
       decides. Independent downloads and media are pumped below. */
    BrowserTurnResult turn = draft_waiting(view)
        ? (BrowserTurnResult){.navigation = BROWSER_NAVIGATION_JOB_IDLE}
        : view->tab.pending
        ? (BrowserTurnResult){.navigation = browser_turn_pump(engine, &quota, NULL)}
        : browser_turn_run(engine, loading, view->navigation_changed,
        view->document_limit, view->timeout_ms, elapsed_ms > 100 ? 100 : elapsed_ms,
        v->callbacks, &quota, (BrowserPaintSlice){
            .time_us = v->paint_us, .tiles = v->paint_tiles,
            .canvas_time_us = v->paint_us, .canvas_tiles = v->paint_tiles},
        &view->suspended, view->normal_zoom);
    /* Use active event-loop time, not time spent suspended in a host dialog. */
    if (loading && turn.navigation == BROWSER_NAVIGATION_JOB_PENDING) {
        size_t units = 0;
        result.progress_per_mille = view_progress(view, &units);
        view->pumping_us += (elapsed_ms > 100u ? 100u : elapsed_ms) * 1000u;
        turn.navigation = browser_turn_supervise(engine, turn.navigation,
            &view->watchdog, view->pumping_us, units);
        if (turn.navigation == BROWSER_NAVIGATION_JOB_FAILED ||
            turn.navigation == BROWSER_NAVIGATION_JOB_CANCELLED) {
            result.progress_per_mille = 0;
            turn.painted = false;
        }
    }
    if (turn.navigation != BROWSER_NAVIGATION_JOB_IDLE &&
        (!loading || turn.navigation != BROWSER_NAVIGATION_JOB_PENDING)) {
        if (!loading) view->retry_url[0] = 0;
        view->error = NULL;
        set_job_status(view, turn.navigation);
    }
    if (turn.runtime_failed && !browser_engine_page_loaded(engine))
        result.paint = TILEFINCH_PAINT_FAILED;
    if (turn.notice) view->refresh = turn.notice;
    if (turn.painted) {
        result.paint = paint_result(view, turn.paint, &result.frame);
        if (result.paint == TILEFINCH_PAINT_CANCELLED) result.paint = TILEFINCH_PAINT_FAILED;
    }
    if (view->navigation != TILEFINCH_NAV_FAILED) {
        if (result.paint == TILEFINCH_PAINT_FAILED)
            view_failure(view, TILEFINCH_OPERATION_PAINT, TILEFINCH_FAILURE_RENDER, NULL);
        else if (turn.runtime_failed)
            view_failure(view, TILEFINCH_OPERATION_SCRIPT, TILEFINCH_FAILURE_SCRIPT, NULL);
        else if (view->failure.operation == TILEFINCH_OPERATION_PAINT &&
                 result.paint == TILEFINCH_PAINT_READY)
            view->failure = (TilefinchFailure){0};
    }
    result.navigation = view->navigation;
    result.navigation_changed = view->navigation_changed;
    view->navigation_changed = false;
    if (view->player && !current_player(view, view->player)) forget_player(view);
    if (view->builder) pump_captions(view);
    if (view->captions_changed) result.changes |= TILEFINCH_CHANGE_CAPTIONS;
    view->captions_changed = false;
#ifndef TILEFINCH_DEVICE_VIEW
    (void)tilefinch_view_pump_download(view);
    if (view->download_changed) result.changes |= TILEFINCH_CHANGE_DOWNLOAD;
    view->download_changed = false;
#endif
    report_changes(view, &result);
    result.next_wakeup_ms = draft_waiting(view) ? 100 : next_wakeup(view, &result, turn.idle_work);
    if ((view->builder || file_download_active(view->transfer, NULL)) && result.next_wakeup_ms > 16)
        result.next_wakeup_ms = 16;
    return result;
}

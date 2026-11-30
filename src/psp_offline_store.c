#include "tilefinch/psp_offline_store.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "tilefinch/web_app_manifest.h"
#include "tilefinch/file_download.h"
#include "tilefinch/url.h"
#include "tilefinch/resources.h"
#include "tilefinch/platform.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/request_context.h"
#include "image_decode_internal.h"

#define OFFLINE_ICON_DOWNLOAD_LIMIT (256u * 1024u)

#define OFFLINE_ROOT "https://tilefinch.local/offline"
#define INTERNAL_ORIGIN "https://tilefinch.local"

struct PspOfflineAppPreparation {
    PspUiOfflineAppPreview view;
    TilefinchWebAppManifest manifest;
    char source_url[OFFLINE_LIBRARY_URL_LIMIT];
    unsigned char icon[OFFLINE_LIBRARY_APP_ICON_LIMIT];
    size_t icon_length;
};

struct PspFileDownloadOffer {
    PspUiFileDownloadPreview view;
    char url[OFFLINE_LIBRARY_URL_LIMIT];
};

static bool offline_internal_url(const char *url)
{
    size_t origin_length = sizeof(INTERNAL_ORIGIN) - 1u;
    return url != NULL
        && strncmp(url, INTERNAL_ORIGIN, origin_length) == 0
        && (url[origin_length] == '\0' || url[origin_length] == '/');
}

static void offline_status(PspOfflineStore *store, const char *text)
{
    if (store == NULL) return;
    snprintf(store->status, sizeof(store->status), "%s",
             text == NULL ? "OFFLINE LIBRARY ERROR" : text);
}

static void offline_unavailable(PspOfflineStore *store)
{
    offline_status(store, store != NULL && store->library.newer_format
        ? "OFFLINE LIBRARY UNAVAILABLE - UPDATE TILEFINCH"
        : "OFFLINE LIBRARY UNAVAILABLE");
}

static const char offline_homebrew_route[] = OFFLINE_ROOT "/homebrew";
static const char offline_remove_homebrew_prefix[] =
    OFFLINE_ROOT "/remove-homebrew?name=";

static bool offline_route_id(
    const char *url, const char *route, uint32_t *id)
{
    if (url == NULL || route == NULL || id == NULL) return false;
    char prefix[128];
    int written = snprintf(prefix, sizeof(prefix), "%s/%s?id=", OFFLINE_ROOT,
                           route);
    if (written < 0 || (size_t) written >= sizeof(prefix)
        || strncmp(url, prefix, (size_t) written) != 0) return false;
    const unsigned char *at = (const unsigned char *) url + written;
    if (!isdigit(*at)) return false;
    uint32_t parsed = 0;
    while (isdigit(*at)) {
        unsigned digit = *at++ - '0';
        if (parsed > (UINT32_MAX - digit) / 10u) return false;
        parsed = parsed * 10u + digit;
    }
    if (*at != 0 || parsed == 0) return false;
    *id = parsed;
    return true;
}

static bool offline_commit(
    BrowserEngine *engine, const char *url, char *html, size_t length,
    bool record_history)
{
    if (engine == NULL || url == NULL || html == NULL) return false;
    /* Offline routes bypass the ordinary network-navigation entrance, which
       normally completes the regular/metric sans baseline before layout.
       Do the same local-file-only preparation here. Without it, a fast launch
       can commit against the uppercase-only emergency bitmap face and an
       immediately animating app may never yield the idle slice that repairs
       its lowercase text. Font loss remains fail-soft: a missing local face
       still leaves the existing bounded fallback available. */
    (void) browser_engine_prepare_navigation_fonts(engine, "GET", url);
    (void) browser_engine_set_user_css(engine, "", 0);
    /* Library content is local even when it commits at an app's https
       source URL: its scheduler starts deferred, so opening it never
       starts the transport (which needs secure random first). One-shot. */
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_arm_next_commit_local(navigation, true);
    bool loaded = record_history
        ? browser_engine_commit_html(engine, url, html, length, true)
        : browser_engine_commit_history_html(engine, url, html, length);
    navigation_arm_next_commit_local(navigation, false);
    budget_free(browser_engine_budget(engine), html);
    if (!loaded || !browser_engine_refresh_shell(engine)) return false;
    if (navigation != NULL
        && navigation->page.document.autofocus_attribute_present) {
        /* HTML autofocus is advisory. A hidden, disabled, or malformed target
           must not turn a successfully restored offline document into a load
           failure. */
        (void) browser_engine_restore_autofocus(engine);
    }
    return browser_engine_render_frame(engine, NULL);
}

static void offline_store_progress(void *context, unsigned done,
                                   unsigned total)
{
    PspOfflineStore *store = context;
    snprintf(store->status, sizeof(store->status),
             "PREPARING %u OF %u SCRIPTS  O STOP", done, total);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-offline-app-progress: status=\"%s\"\n", store->status);
#endif
    if (store->show_progress != NULL)
        store->show_progress(store->show_progress_context, store->status);
}

void psp_offline_store_init(
    PspOfflineStore *store, Budget *budget, BrowserSession *session,
    const char *directory)
{
    if (store == NULL) return;
    memset(store, 0, sizeof(*store));
    offline_library_init(&store->library, budget, directory);
    store->library.progress = offline_store_progress;
    store->library.progress_context = store;
    store->session = session;
#ifdef __PSP__
    store->game_directory = !strncmp(store->library.directory, "ef0:", 4)
        ? "ef0:/PSP/GAME" : "ms0:/PSP/GAME";
#endif
    offline_download_manager_init(
        &store->download, budget, session, &store->library);
}

static bool offline_fetch_page_resource(
    PspOfflineStore *store, NavigationSession *navigation,
    const char *page_url, const char *url,
    TilefinchRequestDestination destination, size_t maximum,
    const char *accept, FetchResult *result)
{
    FetchPageSecurityContext security = {
        .document_url = page_url, .top_level_url = page_url,
        .referrer_source_url = page_url,
        .referrer_policy = navigation->page.referrer_policy,
        .session = store->session,
        .content_security_policy =
            &navigation->page.document.content_security_policy
    };
    FetchPageRequestDescriptor descriptor = {
        .target_url = url, .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .destination = destination,
        .transport = {.accept = accept, .allow_http_errors = true}
    };
    FetchPreparedPageRequest prepared;
    if (!fetch_prepare_page_request(&security, &descriptor, &prepared, NULL))
        return false;
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    return request != NULL && navigation->page.resource_scheduler != NULL
        && fetch_scheduler_request(navigation->page.resource_scheduler, url,
                                   request, maximum, 15000, result)
        && result->status_code >= 200 && result->status_code < 300;
}

/* A supervised UI copy may still show the preview being freed (AU-05). */
static void offline_release_view(const PspOfflineStore *store,
                                 const void *view)
{
    if (store->release_view != NULL) store->release_view(view);
}

void psp_offline_store_discard_app_preparation(PspOfflineStore *store)
{
    if (store == NULL) return;
    if (store->app_cache_limit != 0)
        (void) browser_session_cache_set_maximum_bytes(
            store->session, store->app_cache_limit);
    store->app_cache_limit = 0;
    offline_library_discard_staged(&store->library);
    if (store->app_preparation == NULL) return;
    offline_release_view(store, &store->app_preparation->view);
    budget_free(store->library.budget, store->app_preparation);
    store->app_preparation = NULL;
}

const PspUiOfflineAppPreview *psp_offline_store_app_preview(
    const PspOfflineStore *store)
{
    return store == NULL || store->app_preparation == NULL
        ? NULL : &store->app_preparation->view;
}

static uint16_t offline_known_unavailable_resources(
    const NavigationPage *page)
{
    if (page == NULL) return 0;
    size_t count = page->external_stylesheets.failed
        + page->external_stylesheets.skipped_limit
        + page->external_stylesheets.skipped_pressure
        + page->images.stats.failed
        + page->images.stats.unsupported
        + page->images.stats.skipped_limit
        + page->external_fonts.failed
        + page->external_fonts.unsupported
        + page->external_fonts.skipped_limit;
    return count > UINT16_MAX ? UINT16_MAX : (uint16_t) count;
}

/* Download `url` again as the page requested it and leave it in the
   session cache with the same authority the page's own response had, so
   the capture (and the installed app's launch) treats it like that one.
   The cache limit is raised, never past the Budget, so the response does
   not evict another file of the app; the preparation restores it. */
static bool offline_refetch_source(
    PspOfflineStore *store, NavigationSession *navigation,
    const char *page_url, const char *url, lxb_dom_node_t *node,
    TilefinchRequestDestination destination, size_t maximum)
{
    TilefinchCorsSettings settings = document_cors_settings(node);
    bool cors = settings != TILEFINCH_CORS_SETTINGS_NONE;
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = page_url,
        .top_level_url = page_url, .method = "GET",
        .mode = cors ? TILEFINCH_REQUEST_MODE_CORS
                     : TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = tilefinch_cors_settings_credentials(settings, cors),
        .destination = destination
    };
    FetchRequest transport = {
        .allow_http_errors = true,
        .accept = destination == TILEFINCH_DESTINATION_STYLE
            ? "text/css,*/*;q=0.1" : "*/*"
    };
    FetchPreparedPageRequest prepared;
    BrowserSession *session = store->session;
    FetchResult *fetch = fetch_result_create(session->budget);
    char policy[FETCH_REFERRER_POLICY_LIMIT];
    char cache_control[256] = {0}, vary[128] = {0};
    bool present = false;
    bool okay = fetch != NULL && navigation->page.resource_scheduler != NULL
        && fetch_prepare_page_request_context(
               &context, page_url, navigation->page.referrer_policy,
               session, &navigation->page.document.content_security_policy,
               NULL, &transport, &prepared, NULL)
        && fetch_scheduler_request(
               navigation->page.resource_scheduler, url,
               fetch_prepared_page_request(&prepared), maximum, 15000, fetch)
        && fetch->status_code >= 200 && fetch->status_code < 300
        && fetch->length != 0
        && fetch_response_referrer_policy(fetch, &present, policy);
    if (okay && fetch->effective_url[0] == '\0')
        snprintf(fetch->effective_url, sizeof(fetch->effective_url), "%s",
                 url);
    TilefinchResourceGrant grant;
    okay = okay && fetch_resource_grant_create(
        fetch, &context, cors,
        destination == TILEFINCH_DESTINATION_STYLE
            ? strncasecmp(fetch->content_type, "text/css", 8) == 0
            : script_module_mime_type_allowed(fetch->content_type),
        false, &grant, NULL)
        && fetch_result_share_body(fetch);
    if (okay) {
        (void) fetch_response_header_value(fetch, "cache-control",
                                           cache_control,
                                           sizeof(cache_control));
        (void) fetch_response_header_value(fetch, "vary", vary,
                                           sizeof(vary));
        size_t limit = session->maximum_cache_bytes;
        if (fetch->length <= SIZE_MAX - session->cache_bytes
            && session->cache_bytes + fetch->length > limit
            && browser_session_cache_ensure_maximum_bytes(
                   session, session->cache_bytes + fetch->length)
            && store->app_cache_limit == 0)
            store->app_cache_limit = limit;
        okay = browser_session_cache_put_http_shared_resource(
                   session, url, fetch->shared_body, fetch->etag,
                   fetch->last_modified, fetch->content_type, cache_control,
                   vary, tilefinch_platform_monotonic_time_ns(), &context,
                   &grant)
            && browser_session_cache_set_resource_response_provenance(
                   session, url, &context, fetch->effective_url, policy);
    }
    fetch_result_free(fetch);
    return okay;
}

/* Same-origin external scripts and stylesheets the document declares that
   an install would not capture. The page compiled its scripts and let their
   sources go, so only the Memory cache keeps them, and it may have evicted
   them. With `total` nonzero (the count a pass without it returned in
   `fetchable`), each missing classic script and stylesheet is downloaded
   again first, within the package's bounds; a module script is counted
   but not fetched (its graph is not in the document). */
static unsigned offline_app_missing_sources(
    PspOfflineStore *store, NavigationSession *navigation,
    const char *page_url, unsigned total, unsigned *fetchable,
    bool *cancelled)
{
    PocDocument *document = &navigation->page.document;
    const char *base = navigation->page.resource_base_url[0] == '\0'
        ? page_url : navigation->page.resource_base_url;
    size_t bytes = 0, records = 0;
    (void) browser_session_cache_offline_holds(
        store->session, page_url, NULL, &bytes, &records);
    unsigned missing = 0, fetched = 0;
    lxb_dom_node_t *root = document->html == NULL
        ? NULL : lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 16384u; visited++) {
        bool script = document_element_name_is(node, "script");
        bool module = false;
        size_t length = 0;
        const char *value = NULL;
        if (script) {
            const char *type = document_attribute(node, "type", &length);
            if (script_type_attribute_classify(type, length, &module)
                && (module || document_attribute(node, "nomodule", NULL)
                                  == NULL))
                value = document_attribute(node, "src", &length);
        } else if (document_element_name_is(node, "link")) {
            const char *rel = document_attribute(node, "rel", &length);
            char tokens[64];
            snprintf(tokens, sizeof(tokens), " %.*s ",
                     rel == NULL || length > 60u ? 0 : (int) length,
                     rel == NULL ? "" : rel);
            for (char *at = tokens; *at != '\0'; at++)
                *at = (char) tolower((unsigned char) *at);
            if (strstr(tokens, " stylesheet ") != NULL
                && strstr(tokens, " alternate ") == NULL)
                value = document_attribute(node, "href", &length);
        }
        /* The reference, then the request key resolved through `resolved`. */
        char key[OFFLINE_LIBRARY_URL_LIMIT];
        char resolved[OFFLINE_LIBRARY_URL_LIMIT];
        if (value != NULL && length != 0 && length < sizeof(key)) {
            memcpy(key, value, length);
            key[length] = '\0';
            if (fetch_resolve_url(base, key, resolved, sizeof(resolved))
                && tilefinch_url_request_key(resolved, key, sizeof(key))
                && tilefinch_url_same_origin(page_url, key)
                && !browser_session_cache_offline_holds(
                       store->session, page_url, key, NULL, NULL)) {
                bool recovered = false;
                if (!module && fetchable != NULL) (*fetchable)++;
                if (total != 0 && !module && !*cancelled) {
                    snprintf(store->status, sizeof(store->status),
                             "DOWNLOADING %u OF %u APP FILES  O STOP",
                             ++fetched, total);
                    if (store->show_progress != NULL)
                        store->show_progress(store->show_progress_context,
                                             store->status);
                    *cancelled = !tilefinch_platform_cooperate(
                        "offline-app-fetch", fetched);
                    recovered = !*cancelled
                        && records < BROWSER_OFFLINE_CACHE_ENTRY_LIMIT
                        && bytes < OFFLINE_LIBRARY_APP_RESOURCE_LIMIT
                        && offline_refetch_source(
                               store, navigation, page_url, key, node,
                               script ? TILEFINCH_DESTINATION_SCRIPT
                                      : TILEFINCH_DESTINATION_STYLE,
                               OFFLINE_LIBRARY_APP_RESOURCE_LIMIT - bytes);
                    if (recovered)
                        (void) browser_session_cache_offline_holds(
                            store->session, page_url, NULL, &bytes,
                            &records);
                }
                if (!recovered) missing++;
            }
        }
        if (!script && node->first_child != NULL) node = node->first_child;
        else {
            while (node != root && node->next == NULL) node = node->parent;
            node = node == root ? NULL : node->next;
        }
    }
    return missing;
}

/* The library entry the current document was opened from, if this is
   still that document: its stored manifest metadata and icon stand in for
   a network fetch when the running app is installed again. */
static const OfflineLibraryItem *offline_opened_app(
    const PspOfflineStore *store, const NavigationSession *navigation,
    const char *url)
{
    if (store->opened_app_url[0] == '\0' || navigation == NULL
        || navigation->generation != store->opened_app_generation
        || strcmp(store->opened_app_url, url) != 0) return NULL;
    const OfflineLibraryItem *found = NULL;
    for (size_t at = 0; at < store->library.count; at++) {
        const OfflineLibraryItem *item = &store->library.items[at];
        if (item->type == OFFLINE_ITEM_WEB_APP
            && strcmp(item->source_url, url) == 0) found = item;
    }
    return found;
}

bool psp_offline_store_prepare_current_app(
    PspOfflineStore *store, BrowserEngine *engine)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    if (store == NULL || store->session == NULL || navigation == NULL
        || !navigation->page.loaded || entry == NULL || entry->url == NULL
        || strncmp(entry->url, "https://", 8u) != 0
        || offline_internal_url(entry->url)) {
        offline_status(store, "THIS PAGE CANNOT BE INSTALLED");
        return false;
    }
    psp_offline_store_discard_app_preparation(store);
    TilefinchWebAppManifest manifest;
    char error[160] = {0};
    unsigned char thumbnail[OFFLINE_LIBRARY_APP_ICON_LIMIT];
    size_t thumbnail_length = 0;
    const OfflineLibraryItem *opened =
        offline_opened_app(store, navigation, entry->url);
    if (opened != NULL) {
        /* Opened from the library: everything the install consumes from
           the manifest (name, theme, display mode) and the decoded icon
           is already in the entry, so no request is made. */
        memset(&manifest, 0, sizeof(manifest));
        snprintf(manifest.name, sizeof(manifest.name), "%s", opened->title);
        snprintf(manifest.short_name, sizeof(manifest.short_name), "%s",
                 opened->title);
        snprintf(manifest.start_url, sizeof(manifest.start_url), "%s",
                 opened->source_url);
        manifest.theme_color = opened->app_theme_color;
        manifest.theme_alpha = opened->app_theme_alpha;
        manifest.theme_color_valid = opened->app_theme_color_valid;
        manifest.display_mode =
            (TilefinchWebAppDisplayMode) opened->app_display_mode;
        if (opened->icon_bytes != 0
            && offline_library_read_web_app_icon(
                   &store->library, opened->id, thumbnail))
            thumbnail_length = sizeof(thumbnail);
        goto preview;
    }
    size_t href_length = 0;
    const char *href = document_web_app_manifest_href(
        &navigation->page.document, &href_length);
    char href_copy[OFFLINE_LIBRARY_URL_LIMIT];
    if (href != NULL && href_length < sizeof(href_copy)) {
        memcpy(href_copy, href, href_length);
        href_copy[href_length] = '\0';
    } else href = NULL;
    char manifest_url[OFFLINE_LIBRARY_URL_LIMIT];
    if (href == NULL || !fetch_resolve_url(
            navigation->page.resource_base_url[0] == '\0' ? entry->url
                : navigation->page.resource_base_url,
            href == NULL ? "" : href_copy, manifest_url,
            sizeof(manifest_url))) {
        offline_status(store, "THIS PAGE HAS NO WEB APP MANIFEST");
        return false;
    }
    FetchResult *manifest_result = fetch_result_create(
        browser_engine_budget(engine));
    if (manifest_result == NULL) return false;
    bool fetched = offline_fetch_page_resource(
        store, navigation, entry->url, manifest_url,
        TILEFINCH_DESTINATION_FETCH, TILEFINCH_WEB_APP_MANIFEST_LIMIT,
        "application/manifest+json,application/json;q=0.9,*/*;q=0.1",
        manifest_result);
    bool parsed = fetched && tilefinch_web_app_manifest_parse(
        manifest_result->data, manifest_result->length, manifest_url,
        entry->url, &manifest, error, sizeof(error));
    fetch_result_free(manifest_result);
    if (!parsed) {
        offline_status(store, error[0] == '\0'
                       ? "WEB APP MANIFEST COULD NOT BE LOADED" : error);
        return false;
    }
    unsigned char *icon = NULL;
    size_t icon_length = 0;
    if (manifest.icon_url[0] != '\0') {
        FetchResult *icon_result = fetch_result_create(
            browser_engine_budget(engine));
        if (icon_result != NULL
            && offline_fetch_page_resource(
                store, navigation, entry->url, manifest.icon_url,
                TILEFINCH_DESTINATION_IMAGE, OFFLINE_ICON_DOWNLOAD_LIMIT,
                "image/avif,image/webp,image/png,image/jpeg,*/*;q=0.1",
                icon_result)) {
            icon = budget_malloc_category(
                browser_engine_budget(engine), BUDGET_CATEGORY_SESSION,
                icon_result->length);
            if (icon != NULL) {
                memcpy(icon, icon_result->data, icon_result->length);
                icon_length = icon_result->length;
            }
        }
        fetch_result_free(icon_result);
    }
    if (icon != NULL) {
        int width = 0, height = 0, components = 0;
        bool raster = image_decode_probe_info(
                browser_engine_budget(engine), icon, icon_length,
                &width, &height, &components, NULL)
                == IMAGE_DECODE_PROBE_SUPPORTED
            && width > 0 && height > 0;
        /* Anything else is tried as SVG markup, rasterized at the icon's
           size (bytes that are not SVG fail to parse). */
        ImageResource source = {
            .encoded = icon, .encoded_length = icon_length,
            .source_width = width, .source_height = height,
            .width = OFFLINE_LIBRARY_APP_ICON_EDGE,
            .height = OFFLINE_LIBRARY_APP_ICON_EDGE,
            .retarget_flags = raster ? 0u : IMAGE_RETARGET_VECTOR
        };
        unsigned char *pixels = NULL;
        if (image_resource_decode_checked(
                &source, browser_engine_budget(engine), &pixels)
                == IMAGE_DECODE_SUCCEEDED) {
            memcpy(thumbnail, pixels, sizeof(thumbnail));
            thumbnail_length = sizeof(thumbnail);
            image_resource_free_decoded(browser_engine_budget(engine),
                                         pixels);
        }
    }
    budget_free(browser_engine_budget(engine), icon);
    icon = NULL;
preview: ;
    /* Files the page loaded that the Memory cache no longer holds are
       downloaded again (the user is online to install); what still cannot
       be captured is reported with the preview's unavailable count. */
    bool cancelled = false;
    unsigned fetchable = 0;
    unsigned missing = offline_app_missing_sources(
        store, navigation, entry->url, 0, &fetchable, &cancelled);
    if (fetchable != 0) {
        (void) offline_app_missing_sources(
            store, navigation, entry->url, fetchable, NULL, &cancelled);
        missing = offline_app_missing_sources(
            store, navigation, entry->url, 0, NULL, &cancelled);
    }
    if (cancelled) {
        offline_status(store, "APP PREVIEW STOPPED");
        return false;
    }
    PspOfflineAppPreparation *preparation = budget_calloc_category(
        browser_engine_budget(engine), BUDGET_CATEGORY_SESSION,
        1u, sizeof(*preparation));
    OfflineWebAppPreview preview = {0};
    bool prepared = preparation != NULL
        && offline_library_preview_web_app(
            &store->library, &navigation->page.document, store->session,
            entry->url, &manifest,
            thumbnail_length == 0 ? NULL : thumbnail, thumbnail_length,
            &preview, error, sizeof(error));
    if (prepared) {
        preparation->manifest = manifest;
        snprintf(preparation->source_url, sizeof(preparation->source_url),
                 "%s", entry->url);
        preparation->icon_length = thumbnail_length;
        if (thumbnail_length != 0)
            memcpy(preparation->icon, thumbnail, thumbnail_length);
        const char *name = manifest.short_name[0] != '\0'
            ? manifest.short_name : manifest.name;
        snprintf(preparation->view.name, sizeof(preparation->view.name),
                 "%s", name[0] == '\0'
                    ? (navigation->page.document.title == NULL
                           ? "Offline app" : navigation->page.document.title)
                    : name);
        preparation->view.estimated_bytes = preview.estimated_bytes;
        preparation->view.captured_resources =
            preview.resource_count > UINT16_MAX
                ? UINT16_MAX : (uint16_t) preview.resource_count;
        size_t unavailable = (size_t) offline_known_unavailable_resources(
            &navigation->page) + missing;
        preparation->view.unavailable_resources = unavailable > UINT16_MAX
            ? UINT16_MAX : (uint16_t) unavailable;
        preparation->view.theme_color = manifest.theme_color;
        preparation->view.theme_alpha = manifest.theme_alpha;
        preparation->view.theme_color_valid = manifest.theme_color_valid;
        preparation->view.display_mode = (uint8_t) manifest.display_mode;
        preparation->view.operation = (uint8_t) preview.operation;
        store->app_preparation = preparation;
    } else {
        budget_free(browser_engine_budget(engine), preparation);
    }
    offline_status(store, prepared ? "OFFLINE APP PREVIEW READY"
                                   : (error[0] == '\0'
                                      ? "OFFLINE APP COULD NOT BE PREPARED"
                                      : error));
    return prepared;
}

bool psp_offline_store_install_current_app(
    PspOfflineStore *store, BrowserEngine *engine)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    if (store == NULL || store->app_preparation == NULL
        || navigation == NULL || !navigation->page.loaded || entry == NULL
        || entry->url == NULL
        || strcmp(entry->url, store->app_preparation->source_url) != 0) {
        offline_status(store, "INSTALL PREVIEW EXPIRED - TRY AGAIN");
        psp_offline_store_discard_app_preparation(store);
        return false;
    }
    PspOfflineAppPreparation *preparation = store->app_preparation;
    uint8_t operation = preparation->view.operation;
    char error[160] = {0};
    uint32_t id = 0;
    bool saved = offline_library_save_web_app(
        &store->library, &navigation->page.document, store->session,
        preparation->source_url, &preparation->manifest,
        preparation->icon_length == 0 ? NULL : preparation->icon,
        preparation->icon_length, &id, error, sizeof(error));
    if (saved)
        for (size_t at = 0; at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
            if (store->app_icon_ids[at] == id)
                store->app_icon_ids[at] = 0;
    psp_offline_store_discard_app_preparation(store);
    offline_status(store, saved
                                ? (operation == OFFLINE_WEB_APP_UPDATE
                                       ? "OFFLINE APP UPDATED"
                                       : operation == OFFLINE_WEB_APP_REINSTALL
                                             ? "OFFLINE APP REINSTALLED"
                                             : "OFFLINE APP INSTALLED")
                                : (error[0] == '\0'
                                   ? "OFFLINE APP COULD NOT BE INSTALLED"
                                   : error));
    return saved;
}

const unsigned char *psp_offline_store_app_icon(
    PspOfflineStore *store, uint32_t id)
{
    if (store == NULL || id == 0) return NULL;
    if (store->app_icon_cache == NULL) {
        store->app_icon_cache = budget_calloc_category(
            store->library.budget, BUDGET_CATEGORY_SESSION,
            OFFLINE_LIBRARY_ITEM_LIMIT, OFFLINE_LIBRARY_APP_ICON_LIMIT);
        if (store->app_icon_cache == NULL) return NULL;
    }
    for (size_t at = 0; at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
        if (store->app_icon_ids[at] == id)
            return store->app_icon_cache
                + at * OFFLINE_LIBRARY_APP_ICON_LIMIT;
    size_t slot = 0;
    while (slot < OFFLINE_LIBRARY_ITEM_LIMIT
           && store->app_icon_ids[slot] != 0) slot++;
    /* All taken: reuse the slot of an app no longer in the Library. A
       listed app's slot may already back a row of the list being built, so
       overwriting it would show this icon on that row too. With one slot
       per item, one such slot exists whenever `id` itself is listed. */
    for (size_t at = 0; slot == OFFLINE_LIBRARY_ITEM_LIMIT
             && at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
        if (offline_library_find(&store->library,
                                 store->app_icon_ids[at]) == NULL)
            slot = at;
    if (slot == OFFLINE_LIBRARY_ITEM_LIMIT) slot = id % OFFLINE_LIBRARY_ITEM_LIMIT;
    unsigned char *pixels = store->app_icon_cache
        + slot * OFFLINE_LIBRARY_APP_ICON_LIMIT;
    /* A short/torn read may have overwritten part of an evicted cache line.
       Retire its old identity before I/O so it can never be returned as a
       valid but corrupted icon after the failed fill. */
    store->app_icon_ids[slot] = 0;
    if (!offline_library_read_web_app_icon(&store->library, id, pixels))
        return NULL;
    store->app_icon_ids[slot] = id;
    return pixels;
}

bool psp_offline_store_offer_recompile(PspOfflineStore *store, uint32_t id)
{
    unsigned scripts = 0;
    if (store == NULL) return false;
    if (store->open_anyway_id == id && id != 0) {
        store->open_anyway_id = 0;
        return false;
    }
    const OfflineLibraryItem *item = offline_library_find(&store->library, id);
    if (item == NULL || !offline_library_app_needs_recompile(
            &store->library, id, &scripts)) return false;
    psp_offline_store_discard_app_preparation(store);
    PspOfflineAppPreparation *preparation = budget_calloc_category(
        store->library.budget, BUDGET_CATEGORY_SESSION, 1u,
        sizeof(*preparation));
    if (preparation == NULL) return false;
    PspUiOfflineAppPreview *view = &preparation->view;
    snprintf(view->name, sizeof(view->name), "%s", item->title);
    view->estimated_bytes =
        item->content_bytes + item->audio_bytes + item->icon_bytes;
    view->captured_resources = (uint16_t) scripts;
    view->theme_color = item->app_theme_color;
    view->theme_alpha = item->app_theme_alpha;
    view->theme_color_valid = item->app_theme_color_valid;
    view->display_mode = item->app_display_mode;
    view->operation = PSP_UI_OFFLINE_APP_RECOMPILE;
    store->app_preparation = preparation;
    store->recompile_offer_id = id;
    return true;
}

uint32_t psp_offline_store_take_offer(PspOfflineStore *store,
                                      bool open_anyway)
{
    if (store == NULL) return 0;
    uint32_t id = store->recompile_offer_id;
    store->recompile_offer_id = 0;
    psp_offline_store_discard_app_preparation(store);
    if (open_anyway) store->open_anyway_id = id;
    return id;
}

bool psp_offline_store_recompile_app(PspOfflineStore *store, uint32_t id,
                                     uint32_t *new_id)
{
    if (new_id != NULL) *new_id = 0;
    if (store == NULL) return false;
    char error[160] = {0};
    uint32_t fresh = 0;
    bool recompiled = offline_library_recompile_web_app(
        &store->library, id, &fresh, error, sizeof(error));
    if (recompiled)
        for (size_t at = 0; at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
            if (store->app_icon_ids[at] == id) store->app_icon_ids[at] = 0;
    offline_status(store, recompiled ? "OFFLINE APP RECOMPILED"
                   : (error[0] == '\0' ? "OFFLINE APP COULD NOT BE RECOMPILED"
                                       : error));
    if (new_id != NULL) *new_id = fresh;
    return recompiled;
}

bool psp_offline_store_save_current(
    PspOfflineStore *store, BrowserEngine *engine)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    if (store == NULL || navigation == NULL || !navigation->page.loaded
        || entry == NULL || entry->url == NULL
        || offline_internal_url(entry->url)) {
        offline_status(store, "THIS PAGE CANNOT BE SAVED");
        return false;
    }
    uint32_t id = 0;
    char error[160] = {0};
    bool saved = offline_library_save_article(
        &store->library, &navigation->page.document, entry->url,
        &id, error, sizeof(error));
    offline_status(store, saved ? "ARTICLE SAVED FOR LATER" : error);
    return saved;
}

bool psp_offline_store_offer_file(PspOfflineStore *store,
                                 BrowserEngine *engine, const char *url)
{
    if (store == NULL || engine == NULL || !file_download_url_supported(url)
        || strlen(url) >= OFFLINE_LIBRARY_URL_LIMIT) return false;
    Budget *budget = store->library.budget;
    PspFileDownloadOffer *offer = budget_calloc_category(budget, BUDGET_CATEGORY_SESSION, 1, sizeof(*offer));
    if (offer == NULL) return false;
    strcpy(offer->url, url);
    if (!file_download_filename(url, NULL, offer->view.name)
        || !tilefinch_url_origin(url, offer->view.origin, sizeof(offer->view.origin))) {
        budget_free(budget, offer); return false;
    }
    psp_offline_store_discard_file(store);
    store->file_offer = offer;
    return true;
}

const PspUiFileDownloadPreview *psp_offline_store_file_preview(const PspOfflineStore *store)
{
    return store == NULL || store->file_offer == NULL ? NULL : &store->file_offer->view;
}

bool psp_offline_store_take_download_offer(PspOfflineStore *store, BrowserEngine *engine)
{
    char url[NAVIGATION_URL_LIMIT], name[FILE_DOWNLOAD_FILENAME_LIMIT];
    if (!browser_engine_take_download_offer(engine, url, sizeof(url), name, sizeof(name))
        || !psp_offline_store_offer_file(store, engine, url)) return false;
    snprintf(store->file_offer->view.name, sizeof(store->file_offer->view.name), "%s", name);
    return true;
}

void psp_offline_store_discard_file(PspOfflineStore *store)
{
    if (store == NULL) return;
    if (store->file_offer != NULL)
        offline_release_view(store, &store->file_offer->view);
    budget_free(store->library.budget, store->file_offer);
    store->file_offer = NULL;
}

bool psp_offline_store_accept_file(PspOfflineStore *store)
{
    if (store == NULL || store->file_offer == NULL) return false;
    uint32_t id = 0;
    char error[128] = {0};
    bool queued = file_download_enqueue(&store->library, store->file_offer->url,
        store->file_offer->view.name, &id, error, sizeof(error));
    psp_offline_store_discard_file(store);
    if (!queued) { offline_status(store, error); return false; }
    bool busy = offline_download_manager_active(&store->download, NULL);
    bool started = !busy && offline_download_manager_start(&store->download, id);
    offline_status(store, started ? "FILE DOWNLOAD STARTED" : busy
        ? "FILE ADDED TO DOWNLOAD QUEUE" : "FILE QUEUED - OPEN DOWNLOADS TO RETRY");
    return true;
}

void psp_offline_store_discard_zip(PspOfflineStore *store)
{
    if (store == NULL) return;
    /* Before the destroy, whose cleanup touches the Memory Stick. */
    if (store->zip_install != NULL)
        offline_release_view(store, zip_install_preview(store->zip_install));
    zip_install_destroy(store->zip_install);
    store->zip_install = NULL;
}

bool psp_offline_store_install_prepared_zip(PspOfflineStore *store)
{
    if (store == NULL || store->zip_install == NULL) return false;
    bool removing = zip_install_preview(store->zip_install)->removing;
    bool okay = zip_install_begin(store->zip_install);
    ZipInstallStatus status = okay ? ZIP_INSTALL_PENDING : ZIP_INSTALL_FAILED;
    for (size_t turns = 0; okay && status == ZIP_INSTALL_PENDING && turns < 131072u; turns++) {
        status = zip_install_pump(store->zip_install);
        if (status == ZIP_INSTALL_PENDING
            && !tilefinch_platform_cooperate("zip-install", turns+1)) {
            zip_install_cancel(store->zip_install);
            status = ZIP_INSTALL_CANCELLED;
        }
    }
    if (status == ZIP_INSTALL_PENDING) {
        zip_install_cancel(store->zip_install);
        status = ZIP_INSTALL_CANCELLED;
    }
    okay = status == ZIP_INSTALL_DONE;
    offline_status(store, okay ? (removing ? "HOMEBREW REMOVED - DOWNLOADS UNCHANGED" : "INSTALLED TO PSP/GAME - ARCHIVE KEPT")
        : status == ZIP_INSTALL_CANCELLED ? (removing ? "REMOVAL STOPPED - RETRY TO FINISH" : "INSTALLATION CANCELLED - ARCHIVE KEPT")
        : zip_install_error(store->zip_install));
    psp_offline_store_discard_zip(store);
    return okay;
}

bool psp_offline_store_remove_item(PspOfflineStore *store, uint32_t id)
{
    if (store == NULL || id == 0) return false;
    uint32_t active = 0;
    if (offline_download_manager_active(&store->download, &active)
        && active == id) {
        /* Pause detaches the request before saving its progress. Even if
           that save fails, only the active lane can still write its files. */
        (void) offline_download_manager_pause(&store->download, id);
        if (offline_download_manager_active(&store->download, &active)
            && active == id) return false;
        if (store->last_active_id == id) store->last_active_id = 0;
    }
    return offline_library_remove(&store->library, id);
}

bool psp_offline_store_open_library(
    PspOfflineStore *store, BrowserEngine *engine, bool record_history)
{
    if (store == NULL || engine == NULL
        || !offline_library_load(&store->library)) {
        offline_unavailable(store);
        return false;
    }
    for (size_t at = 0; at < store->library.count; at++)
        (void) offline_library_app_needs_recompile(
            &store->library, store->library.items[at].id, NULL);
    char *html = NULL;
    size_t length = 0;
    if (!offline_library_build_page(
            &store->library, browser_engine_budget(engine),
            &html, &length)) {
        offline_status(store, "OFFLINE LIBRARY UNAVAILABLE");
        return false;
    }
    bool opened = offline_commit(
        engine, OFFLINE_ROOT, html, length, record_history);
    offline_status(store, opened ? "OFFLINE LIBRARY" : "LIBRARY PAGE FAILED");
    return opened;
}

static bool offline_open_article(
    PspOfflineStore *store, BrowserEngine *engine, uint32_t id,
    bool record_history)
{
    char *html = NULL;
    size_t length = 0;
    char error[160] = {0};
    if (!offline_library_read_article(
            &store->library, browser_engine_budget(engine), id,
            &html, &length, error, sizeof(error))) {
        offline_status(store, error);
        return false;
    }
    char url[96];
    snprintf(url, sizeof(url), OFFLINE_ROOT "/article?id=%u", (unsigned) id);
    bool opened = offline_commit(
        engine, url, html, length, record_history);
    offline_status(store, opened ? "SAVED ARTICLE" : "ARTICLE PAGE FAILED");
    return opened;
}

static bool offline_open_app(
    PspOfflineStore *store, BrowserEngine *engine,
    const BrowserProfile *profile, uint32_t id, bool record_history)
{
    const OfflineLibraryItem *item = offline_library_find(&store->library, id);
    char *html = NULL;
    size_t length = 0;
    char error[160] = {0};
    if (item == NULL || !offline_library_read_web_app(
            &store->library, browser_engine_budget(engine), store->session,
            id, &html, &length, error, sizeof(error))) {
        offline_status(store, error);
        return false;
    }
    /* Native Home intentionally boots without JavaScript. An installed app
       must not inherit that transient engine state: apply the user's policy
       for the app's original origin before committing its retained document. */
    if (!browser_engine_set_javascript_enabled(
            engine, browser_profile_javascript_allowed_for_url(
                        profile, item->source_url))) {
        budget_free(browser_engine_budget(engine), html);
        offline_status(store, "OFFLINE APP POLICY FAILED");
        return false;
    }
    /* A full-screen game page has little DOM, style or layout, so its realm
       gets the installed-app heap floor (carved from the same page Budget).
       It is one-shot: leaving the app returns to the ordinary heap. */
    browser_engine_arm_installed_app_heap(engine, true);
    bool opened = offline_commit(
        engine, item->source_url, html, length, record_history);
    browser_engine_arm_installed_app_heap(engine, false);
    store->opened_app_url[0] = '\0';
    if (opened) {
        NavigationSession *navigation = browser_engine_navigation(engine);
        snprintf(store->opened_app_url, sizeof(store->opened_app_url),
                 "%s", item->source_url);
        store->opened_app_generation =
            navigation == NULL ? 0u : navigation->generation;
    }
    /* read_web_app has already authenticated the package and restored every
       indexed response before the document reaches this point.  A zero
       script_loaded count at commit is not evidence of an incomplete app:
       an app may intentionally insert all of its external scripts after the
       first paint.  Actual missing responses fail through the ordinary
       script/resource diagnostics when they are requested. */
    offline_status(store,
        opened ? item->title : "SAVED GAME COULD NOT OPEN");
    return opened;
}

static bool offline_open_video_page(
    PspOfflineStore *store, BrowserEngine *engine, uint32_t id,
    bool record_history)
{
    const OfflineLibraryItem *item = offline_library_find(&store->library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE
        || item->state != OFFLINE_ITEM_READY) {
        offline_status(store, "SAVED VIDEO IS NOT READY");
        return false;
    }
    char *html = budget_malloc_category(
        browser_engine_budget(engine), BUDGET_CATEGORY_SESSION, 1024u);
    if (html == NULL) return false;
    int length = snprintf(
        html, 1024u,
        "<!doctype html><meta name=viewport content=\"width=device-width\">"
        "<style>body{font:17px/1.5 sans-serif;padding:18px;background:#111;"
        "color:#eee}</style><h1>Saved video</h1>"
        "<p>The native player is opening the verified local copy.</p>");
    if (length < 0 || length >= 1024) {
        budget_free(browser_engine_budget(engine), html);
        return false;
    }
    char url[96];
    snprintf(url, sizeof(url), OFFLINE_ROOT "/video?id=%u", (unsigned) id);
    bool opened = offline_commit(
        engine, url, html, (size_t) length, record_history);
    offline_status(store, opened ? "OPENING SAVED VIDEO"
                                 : "SAVED VIDEO PAGE FAILED");
    return opened;
}

static PspOfflineRouteResult offline_enqueue_video(
    PspOfflineStore *store, BrowserEngine *engine,
    const char *video_id, const char *title, bool record_history)
{
    char watch_url[128];
    int length = snprintf(
        watch_url, sizeof(watch_url),
        "https://www.youtube.com/watch?v=%s", video_id);
    uint32_t id = 0;
    char error[160] = {0};
    if (length < 0 || (size_t) length >= sizeof(watch_url)
        || !youtube_watch_url_supported(watch_url)
        || !offline_library_enqueue_youtube(
            &store->library, watch_url, title, &id, error, sizeof(error))) {
        offline_status(store, error[0] == 0 ? "VIDEO CANNOT BE SAVED" : error);
        return PSP_OFFLINE_ROUTE_ERROR;
    }
    const OfflineLibraryItem *item = offline_library_find(&store->library, id);
    bool ready = item != NULL && item->state == OFFLINE_ITEM_READY;
    uint32_t active_id = 0;
    bool another_active = offline_download_manager_active(
        &store->download, &active_id) && active_id != id;
    if (!ready && !another_active
        && !offline_download_manager_start(&store->download, id)) {
        offline_status(store, "VIDEO DOWNLOAD COULD NOT START");
        return PSP_OFFLINE_ROUTE_ERROR;
    }
    store->last_active_id = ready ? 0 : id;
    (void) psp_offline_store_open_library(
        store, engine, record_history);
    offline_status(store, ready ? "VIDEO IS ALREADY SAVED"
        : (another_active ? "VIDEO ADDED TO DOWNLOAD QUEUE"
                          : "VIDEO DOWNLOAD STARTED"));
    return PSP_OFFLINE_ROUTE_STATE_CHANGED;
}

const char *psp_offline_store_route_cancel_status(const char *url)
{
    uint32_t id;
    if (url == NULL) return NULL;
    if (!strcmp(url, offline_homebrew_route)) return "STOPPING...";
    if (!strncmp(url, offline_remove_homebrew_prefix,
                 sizeof(offline_remove_homebrew_prefix) - 1u)
        || offline_route_id(url, "extract", &id))
        return "STOPPING ZIP CHECK...";
    return NULL;
}

PspOfflineRouteResult psp_offline_store_handle_url(
    PspOfflineStore *store, BrowserEngine *engine,
    const BrowserProfile *profile, const char *url, const char *source_title,
    bool record_history)
{
    size_t root_length = strlen(OFFLINE_ROOT);
    /* Each route reports its own outcome; none inherits the last one. */
    if (store != NULL) store->status[0] = '\0';
    if (store == NULL || engine == NULL || url == NULL
        || strncmp(url, OFFLINE_ROOT, root_length) != 0
        || (url[root_length] != '\0' && url[root_length] != '/'))
        return PSP_OFFLINE_ROUTE_NONE;
    if (!offline_library_load(&store->library)) {
        offline_unavailable(store);
        return PSP_OFFLINE_ROUTE_ERROR;
    }
    if (strcmp(url, OFFLINE_ROOT) == 0)
        return psp_offline_store_open_library(
            store, engine, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (strcmp(url, OFFLINE_ROOT "/start-queue") == 0) {
        uint32_t id = 0;
        bool started = offline_download_manager_start_next_queued(
            &store->download, &id);
        store->last_active_id = started ? id : 0;
        (void) psp_offline_store_open_library(
            store, engine, record_history);
        offline_status(store, started ? "DOWNLOAD QUEUE STARTED"
                                      : "NO QUEUED DOWNLOADS");
        return started ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                       : PSP_OFFLINE_ROUTE_PAGE;
    }
    static const char youtube_prefix[] = OFFLINE_ROOT "/youtube?id=";
    if (strncmp(url, youtube_prefix, sizeof(youtube_prefix) - 1u) == 0) {
        const char *video_id = url + sizeof(youtube_prefix) - 1u;
        return offline_enqueue_video(
            store, engine, video_id, source_title, record_history);
    }
    uint32_t id = 0;
    if (!strcmp(url, offline_homebrew_route)) {
        char *html = NULL; size_t length = 0;
        bool okay = offline_library_build_homebrew_page(browser_engine_budget(engine), store->game_directory, &html, &length)
            && offline_commit(engine, url, html, length, record_history);
        offline_status(store, okay ? "INSTALLED HOMEBREW" : "HOMEBREW LIST UNAVAILABLE OR TOO LARGE");
        return okay ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (!strncmp(url, offline_remove_homebrew_prefix,
                 sizeof(offline_remove_homebrew_prefix) - 1u)) {
        char name[ZIP_INSTALL_FOLDER_NAME_LIMIT];
        if (!zip_install_decode_folder_name(url + sizeof(offline_remove_homebrew_prefix) - 1u, name))
            return PSP_OFFLINE_ROUTE_ERROR;
        psp_offline_store_discard_zip(store);
        char error[128] = {0};
        store->zip_install = zip_install_prepare_removal(store->library.budget,
            store->game_directory, name, error, sizeof(error));
        if (!store->zip_install) { offline_status(store, error); return PSP_OFFLINE_ROUTE_ERROR; }
        return PSP_OFFLINE_ROUTE_ZIP_PREVIEW;
    }
    if (offline_route_id(url, "extract", &id)) {
        const OfflineLibraryItem *item = offline_library_find(&store->library, id);
        char path[FILE_DOWNLOAD_PATH_LIMIT];
        psp_offline_store_discard_zip(store);
        if (item == NULL || item->state != OFFLINE_ITEM_READY || store->game_directory == NULL
            || !file_download_path(&store->library, id, path, sizeof(path))) {
            offline_status(store, "COMPLETED ZIP OR INSTALL DIRECTORY UNAVAILABLE");
            return PSP_OFFLINE_ROUTE_ERROR;
        }
        /* A ZIP with EBOOT.PBP at its top level installs to a folder named
           after the download (zip_install_prepare). */
        char error[128] = {0};
        store->zip_install = zip_install_prepare(store->library.budget, path,
            store->game_directory, item->title, id, error, sizeof(error));
        if (!store->zip_install) { offline_status(store, error); return PSP_OFFLINE_ROUTE_ERROR; }
        return PSP_OFFLINE_ROUTE_ZIP_PREVIEW;
    }
    if (offline_route_id(url, "file", &id)) {
        char *html = NULL;
        size_t length = 0;
        return offline_library_build_file_page(&store->library,
                browser_engine_budget(engine), id, &html, &length)
            && offline_commit(engine, url, html, length, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (offline_route_id(url, "article", &id))
        return offline_open_article(store, engine, id, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (offline_route_id(url, "app", &id))
        return offline_open_app(store, engine, profile, id, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (offline_route_id(url, "recompile", &id)) {
        bool recompiled = psp_offline_store_recompile_app(store, id, NULL);
        char status[sizeof(store->status)];
        snprintf(status, sizeof(status), "%s", store->status);
        (void) psp_offline_store_open_library(store, engine, record_history);
        offline_status(store, status);
        return recompiled ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                          : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (offline_route_id(url, "video", &id))
        return offline_open_video_page(store, engine, id, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (offline_route_id(url, "delete", &id)) {
        bool removed = psp_offline_store_remove_item(store, id);
        (void) psp_offline_store_open_library(
            store, engine, record_history);
        offline_status(store, removed ? "SAVED ITEM DELETED"
                                      : "ITEM COULD NOT BE DELETED");
        return removed ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                       : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (offline_route_id(url, "resume", &id)) {
        uint32_t active = 0;
        bool is_active = offline_download_manager_active(
            &store->download, &active) && active == id;
        bool changed = is_active
            ? offline_download_manager_pause(&store->download, id)
            : offline_download_manager_start(&store->download, id);
        store->last_active_id = is_active ? 0 : id;
        (void) psp_offline_store_open_library(
            store, engine, record_history);
        offline_status(store, changed
            ? (is_active ? "DOWNLOAD PAUSED" : "DOWNLOAD RESUMED")
            : "DOWNLOAD STATE DID NOT CHANGE");
        return changed ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                       : PSP_OFFLINE_ROUTE_ERROR;
    }
    offline_status(store, "OFFLINE LINK IS INVALID");
    return PSP_OFFLINE_ROUTE_ERROR;
}

bool psp_offline_store_resolve_media(
    void *context, const char *url, PspMediaOfflineSource *source)
{
    PspOfflineStore *store = context;
    uint32_t id = 0;
    if (store == NULL || source == NULL
        || !offline_library_load(&store->library)
        || !offline_route_id(url, "video", &id)) return false;
    const OfflineLibraryItem *item = offline_library_find(&store->library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE
        || item->state != OFFLINE_ITEM_READY
        || !offline_library_item_path(
               &store->library, id, ".video.mp4",
               source->video_path, sizeof(source->video_path))
        || (item->split_streams
            && !offline_library_item_path(
                   &store->library, id, ".audio.mp4",
                   source->audio_path, sizeof(source->audio_path)))) return false;
    source->stream = (YoutubeStream) {
        .itag = item->itag,
        .audio_itag = item->audio_itag,
        .width = item->width,
        .height = item->height,
        .duration_ms = item->duration_ms,
        .content_length = item->content_bytes,
        .audio_content_length = item->audio_bytes,
        .split_streams = item->split_streams,
        .player_status = 200
    };
    snprintf(source->stream.video_id, sizeof(source->stream.video_id), "%s",
             item->video_id);
    snprintf(source->stream.title, sizeof(source->stream.title), "%s",
             item->title);
    snprintf(source->stream.mime_type, sizeof(source->stream.mime_type),
             "video/mp4; codecs=avc1");
    snprintf(source->stream.audio_mime_type,
             sizeof(source->stream.audio_mime_type),
             "audio/mp4; codecs=mp4a");
    snprintf(source->stream.client_name,
             sizeof(source->stream.client_name), "OFFLINE");
    return true;
}

bool psp_offline_store_pump(PspOfflineStore *store)
{
    if (store == NULL) return false;
    uint32_t before = 0;
    bool active_before = offline_download_manager_active(
        &store->download, &before);
    (void) offline_download_manager_pump(&store->download);
    uint32_t after = 0;
    bool active_after = offline_download_manager_active(
        &store->download, &after);
    if (active_before && !active_after) {
        const OfflineLibraryItem *item = offline_library_find(
            &store->library, before);
        offline_status(store,
            item != NULL && item->state == OFFLINE_ITEM_READY
                ? (item->type == OFFLINE_ITEM_FILE ? "FILE SAVED" : "VIDEO SAVED OFFLINE")
                : (store->download.error[0] != 0
                    ? store->download.error : "DOWNLOAD PAUSED"));
        uint32_t next_id = 0;
        bool started_next = item != NULL
            && item->state == OFFLINE_ITEM_READY
            && offline_download_manager_start_next_queued(
                   &store->download, &next_id);
        store->last_active_id = started_next ? next_id : 0;
        if (started_next)
            offline_status(store, "SAVED - NEXT DOWNLOAD STARTED");
        return true;
    }
    return false;
}

void psp_offline_store_destroy(PspOfflineStore *store)
{
    if (store == NULL) return;
    psp_offline_store_discard_app_preparation(store);
    psp_offline_store_discard_file(store);
    psp_offline_store_discard_zip(store);
    offline_download_manager_destroy(&store->download);
    budget_free(store->library.budget, store->app_icon_cache);
    store->app_icon_cache = NULL;
}

const char *psp_offline_store_status(const PspOfflineStore *store)
{
    return store == NULL || store->status[0] == 0
        ? "OFFLINE LIBRARY" : store->status;
}

const char *psp_offline_store_route_toast(const PspOfflineStore *store,
                                          PspOfflineRouteResult result)
{
    if (store != NULL && store->status[0] != 0) return store->status;
    return result == PSP_OFFLINE_ROUTE_ERROR
        ? psp_offline_store_status(store) : NULL;
}

PspOfflineRouteResult psp_offline_store_history_unavailable(
    PspOfflineStore *store)
{
    offline_status(store, "PAGE UNAVAILABLE");
    return PSP_OFFLINE_ROUTE_ERROR;
}

/* Installed content and file-confirmation ownership. Native UI sees only
   previews, durable IDs and bounded status strings, never an engine/session. */
#include <ctype.h>
#include "../src/image_decode_internal.h"
#include "tilefinch/request_context.h"
#include "tilefinch/web_app_manifest.h"
#include "tilefinch/resources.h"
#define OFFLINE_ICON_DOWNLOAD_LIMIT (256u * 1024u)
#define INTERNAL_ORIGIN "https://tilefinch.local"

typedef struct AppPreparation {
    TilefinchAppPreview view;
    TilefinchWebAppManifest manifest;
    char source_url[OFFLINE_LIBRARY_URL_LIMIT];
    unsigned char icon[OFFLINE_LIBRARY_APP_ICON_LIMIT];
    size_t icon_length;
    uint64_t document;
} AppPreparation;

static bool offline_internal_url(const char *url)
{
    size_t origin_length = sizeof(INTERNAL_ORIGIN) - 1u;
    return url != NULL
        && strncmp(url, INTERNAL_ORIGIN, origin_length) == 0
        && (url[origin_length] == '\0' || url[origin_length] == '/');
}


static void app_status(char *out, size_t capacity, const char *text)
{
    if (out && capacity) snprintf(out, capacity, "%s", text);
}

static bool commit_library_document(
    TilefinchView *v, const char *url, char *html, size_t length,
    bool record_history, bool installed_app)
{
    if (!active(v) || !v->library.downloads || !html) return false;
    BrowserEngine *engine = v->engine;
    if (!engine || !url) {
        budget_free(v->library.downloads->budget, html);
        return false;
    }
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
    bool loaded = !installed_app
        ? browser_engine_commit_generated_html(engine, url, html, length, record_history)
        : record_history
        ? browser_engine_commit_html(engine, url, html, length, true)
        : browser_engine_commit_history_html(engine, url, html, length);
    navigation_arm_next_commit_local(navigation, false);
    budget_free(v->library.downloads->budget, html);
    if (loaded) invalidate_page_handles(v);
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

bool offline_library_commit(TilefinchView *v, const char *url, char *html,
                            size_t length, bool record_history)
{
    return commit_library_document(v, url, html, length, record_history, false);
}

void tilefinch_view_discard_app(TilefinchView *v)
{
    if (!active(v) || !v->library.downloads) return;
    if (v->library.app_cache_limit)
        (void)browser_session_cache_set_maximum_bytes(browser_engine_session(v->engine),
                                                       v->library.app_cache_limit);
    v->library.app_cache_limit = 0;
    offline_library_discard_staged(v->library.downloads);
    budget_free(v->library.downloads->budget, v->library.app_preparation);
    v->library.app_preparation = NULL;
}

const TilefinchAppPreview *tilefinch_view_app_preview(TilefinchView *v)
{
    return active(v) && v->library.app_preparation ? &v->library.app_preparation->view : NULL;
}

static bool offline_fetch_page_resource(
    TilefinchView *store, NavigationSession *navigation,
    const char *page_url, const char *url,
    TilefinchRequestDestination destination, size_t maximum,
    const char *accept, FetchResult *result)
{
    FetchPageSecurityContext security = {
        .document_url = page_url, .top_level_url = page_url,
        .referrer_source_url = page_url,
        .referrer_policy = navigation->page.referrer_policy,
        .session = browser_engine_session(store->engine),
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
    TilefinchView *store, NavigationSession *navigation,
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
    BrowserSession *session = browser_engine_session(store->engine);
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
            && store->library.app_cache_limit == 0)
            store->library.app_cache_limit = limit;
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
    TilefinchView *store, NavigationSession *navigation,
    const char *page_url, unsigned total, unsigned *fetchable,
    bool *cancelled, TilefinchAppProgress progress, void *user)
{
    PocDocument *document = &navigation->page.document;
    const char *base = navigation->page.resource_base_url[0] == '\0'
        ? page_url : navigation->page.resource_base_url;
    size_t bytes = 0, records = 0;
    (void) browser_session_cache_offline_holds(
        browser_engine_session(store->engine), page_url, NULL, &bytes, &records);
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
                       browser_engine_session(store->engine), page_url, key, NULL, NULL)) {
                bool recovered = false;
                if (!module && fetchable != NULL) (*fetchable)++;
                if (total != 0 && !module && !*cancelled) {
                    ++fetched;
                    if (progress) progress(user, fetched, total);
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
                            browser_engine_session(store->engine), page_url, NULL, &bytes,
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
    const TilefinchView *store, const NavigationSession *navigation,
    const char *url)
{
    if (!store->library.opened_app_document_id || navigation == NULL
        || !navigation->page.loaded
        || navigation->page.instance_id != store->library.opened_app_document_id) return NULL;
    /* Same-document history can reach another installed app's URL. Bind
       metadata to the item that supplied this document, not any URL match. */
    const OfflineLibraryItem *item = offline_library_find(store->library.downloads, store->library.opened_app_id);
    return item && item->type == OFFLINE_ITEM_WEB_APP && !strcmp(item->source_url, url)
        ? item : NULL;
}

static bool prepare_current_app(TilefinchView *store, TilefinchAppProgress progress,
                                void *user, char *status, size_t capacity)
{
    BrowserEngine *engine = store != NULL ? store->engine : NULL;
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    if (store == NULL || browser_engine_session(engine) == NULL || navigation == NULL
        || !navigation->page.loaded || entry == NULL || entry->url == NULL
        || strncmp(entry->url, "https://", 8u) != 0
        || offline_internal_url(entry->url)) {
        app_status(status, capacity, "THIS PAGE CANNOT BE INSTALLED");
        return false;
    }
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
                   store->library.downloads, opened->id, thumbnail))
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
        app_status(status, capacity, "THIS PAGE HAS NO WEB APP MANIFEST");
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
        app_status(status, capacity, error[0] == '\0'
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
        store, navigation, entry->url, 0, &fetchable, &cancelled, progress, user);
    if (fetchable != 0) {
        (void) offline_app_missing_sources(
            store, navigation, entry->url, fetchable, NULL, &cancelled, progress, user);
        missing = offline_app_missing_sources(
            store, navigation, entry->url, 0, NULL, &cancelled, progress, user);
    }
    if (cancelled) {
        app_status(status, capacity, "APP PREVIEW STOPPED");
        return false;
    }
    AppPreparation *preparation = budget_calloc_category(
        browser_engine_budget(engine), BUDGET_CATEGORY_SESSION,
        1u, sizeof(*preparation));
    OfflineWebAppPreview preview = {0};
    bool prepared = preparation != NULL
        && offline_library_preview_web_app(
            store->library.downloads, &navigation->page.document, browser_engine_session(store->engine),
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
        preparation->document = navigation->page.instance_id;
        store->library.app_preparation = preparation;
    } else {
        budget_free(browser_engine_budget(engine), preparation);
    }
    app_status(status, capacity, prepared ? "OFFLINE APP PREVIEW READY"
                                   : (error[0] == '\0'
                                      ? "OFFLINE APP COULD NOT BE PREPARED"
                                      : error));
    return prepared;
}

uint32_t tilefinch_view_install_app(TilefinchView *store, char *status, size_t capacity)
{
    if (!active(store) || !store->engine || !store->library.downloads) return 0;
    BrowserEngine *engine = store->engine;
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    if (store == NULL || store->library.app_preparation == NULL
        || navigation == NULL || !navigation->page.loaded || entry == NULL
        || entry->url == NULL
        || navigation->page.instance_id != store->library.app_preparation->document
        || strcmp(entry->url, store->library.app_preparation->source_url) != 0) {
        app_status(status, capacity, "INSTALL PREVIEW EXPIRED - TRY AGAIN");
        tilefinch_view_discard_app(store);
        return false;
    }
    AppPreparation *preparation = store->library.app_preparation;
    uint8_t operation = preparation->view.operation;
    bool reinstall = offline_opened_app(store, navigation, entry->url) != NULL;
    char error[160] = {0};
    uint32_t id = 0;
    bool saved = offline_library_save_web_app(
        store->library.downloads, &navigation->page.document, browser_engine_session(store->engine),
        preparation->source_url, &preparation->manifest,
        preparation->icon_length == 0 ? NULL : preparation->icon,
        preparation->icon_length, &id, error, sizeof(error));
    if (saved && reinstall) store->library.opened_app_id = id;
    tilefinch_view_discard_app(store);
    app_status(status, capacity, saved
                                ? (operation == OFFLINE_WEB_APP_UPDATE
                                       ? "OFFLINE APP UPDATED"
                                       : operation == OFFLINE_WEB_APP_REINSTALL
                                             ? "OFFLINE APP REINSTALLED"
                                             : "OFFLINE APP INSTALLED")
                                : (error[0] == '\0'
                                   ? "OFFLINE APP COULD NOT BE INSTALLED"
                                   : error));
    return saved ? id : 0;
}

bool tilefinch_view_save_article(TilefinchView *store, char *status, size_t capacity)
{
    if (!active(store) || !store->engine || !store->library.downloads) return false;
    BrowserEngine *engine = store->engine;
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    if (store == NULL || navigation == NULL || !navigation->page.loaded
        || entry == NULL || entry->url == NULL
        || offline_internal_url(entry->url)) {
        app_status(status, capacity, "THIS PAGE CANNOT BE SAVED");
        return false;
    }
    uint32_t id = 0;
    char error[160] = {0};
    bool saved = offline_library_save_article(
        store->library.downloads, &navigation->page.document, entry->url,
        &id, error, sizeof(error));
    app_status(status, capacity, saved ? "ARTICLE SAVED FOR LATER" : error);
    return saved;
}

bool tilefinch_view_open_app(TilefinchView *store, const TilefinchSettings *profile,
                             uint32_t id, bool record_history, char *status, size_t capacity)
{
    if (!active(store) || !store->engine || !store->library.downloads) return false;
    BrowserEngine *engine = store->engine;
    const OfflineLibraryItem *item = offline_library_find(store->library.downloads, id);
    char *html = NULL;
    size_t length = 0;
    char error[160] = {0};
    if (item == NULL || !offline_library_read_web_app(
            store->library.downloads, browser_engine_budget(engine), browser_engine_session(store->engine),
            id, &html, &length, error, sizeof(error))) {
        app_status(status, capacity, error);
        return false;
    }
    /* Native Home intentionally boots without JavaScript. An installed app
       must not inherit that transient engine state: apply the user's policy
       for the app's original origin before committing its retained document. */
    if (!browser_engine_set_javascript_enabled(
            engine, tilefinch_settings_javascript_allowed_for_url(
                        profile, item->source_url))) {
        budget_free(browser_engine_budget(engine), html);
        app_status(status, capacity, "OFFLINE APP POLICY FAILED");
        return false;
    }
    /* A full-screen game page has little DOM, style or layout, so its realm
       gets the installed-app heap floor (carved from the same page Budget)
       and installed-app multiplayer eligibility. Both are one-shot: leaving
       the app returns to ordinary page policy. */
    NavigationSession *navigation = browser_engine_navigation(engine);
    browser_engine_arm_installed_app_heap(engine, true);
    navigation_arm_next_commit_installed_app(navigation, true);
    bool opened = commit_library_document(
        store, item->source_url, html, length, record_history, true);
    navigation_arm_next_commit_installed_app(navigation, false);
    browser_engine_arm_installed_app_heap(engine, false);
    if (opened) {
        store->library.opened_app_id = id;
        store->library.opened_app_document_id = browser_engine_document_id(engine);
    }
    /* read_web_app has already authenticated the package and restored every
       indexed response before the document reaches this point.  A zero
       script_loaded count at commit is not evidence of an incomplete app:
       an app may intentionally insert all of its external scripts after the
       first paint.  Actual missing responses fail through the ordinary
       script/resource diagnostics when they are requested. */
    app_status(status, capacity,
        opened ? item->title : "SAVED GAME COULD NOT OPEN");
    return opened;
}


bool tilefinch_view_prepare_app(TilefinchView *v, TilefinchAppProgress progress,
                                void *user, char *status, size_t capacity)
{
    if (!active(v) || !v->engine || !v->library.downloads || v->library.app_preparation) return false;
    if (prepare_current_app(v, progress, user, status, capacity)) return true;
    tilefinch_view_discard_app(v);
    return false;
}

struct FileOffer {
    TilefinchDownloadPreview preview;
    BrowserNativeRequest request;
    char url[OFFLINE_LIBRARY_URL_LIMIT];
};

void tilefinch_view_discard_file(TilefinchView *v)
{
    if (!active(v) || !v->library.file_offer) return;
    budget_free(v->library.downloads->budget, v->library.file_offer);
    v->library.file_offer = NULL;
}

bool tilefinch_view_has_file_offer(TilefinchView *v)
{
    return active(v) && v->library.downloads && !v->library.file_offer && browser_engine_download_offer(v->engine);
}

const TilefinchDownloadPreview *tilefinch_view_offer_file(TilefinchView *v, const char *url)
{
    if (!active(v) || !v->library.downloads || !v->engine || v->library.file_offer) return NULL;
    const char *address = url ? url : browser_engine_download_offer(v->engine);
    if (!address) return NULL;
    struct FileOffer *offer = budget_calloc_category(v->library.downloads->budget,
        BUDGET_CATEGORY_SESSION, 1, sizeof(*offer));
    if (!offer) return NULL;
    offer->request = browser_native_request(v->engine, 1);
    /* Consume a response only when we can actually show its prompt. */
    if (!offer->request.id || !tilefinch_download_preview(address, &offer->preview)
        || (!url && !browser_engine_take_download_offer(v->engine, offer->url,
            sizeof(offer->url), offer->preview.name, sizeof(offer->preview.name)))) {
        budget_free(v->library.downloads->budget, offer);
        return NULL;
    }
    if (url) strcpy(offer->url, url);
    v->library.file_offer = offer;
    return &offer->preview;
}

TilefinchQueueResult tilefinch_view_accept_file(TilefinchView *v, char *error, size_t capacity)
{
    if (!active(v) || !v->library.file_offer) return TILEFINCH_QUEUE_REFUSED;
    struct FileOffer *offer = v->library.file_offer;
    TilefinchQueueResult result = TILEFINCH_QUEUE_REFUSED;
    if (browser_native_consume(v->engine, &offer->request, 1))
        result = tilefinch_view_download_file(v, offer->url, offer->preview.name, error, capacity);
    tilefinch_view_discard_file(v);
    return result;
}

#include "tilefinch/web_app_manifest.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "tilefinch/fetch.h"
#include "tilefinch/json_scan.h"
#include "tilefinch/style.h"
#include "tilefinch/url.h"

/* How deep a skipped member value may nest (tilefinch/json_scan.h). */
#define MANIFEST_JSON_DEPTH_LIMIT 16u

static void manifest_error(char *out, size_t size, const char *message)
{
    if (out != NULL && size != 0)
        snprintf(out, size, "%s", message == NULL
                 ? "invalid web app manifest" : message);
}

const char *tilefinch_web_app_display_mode_name(
    TilefinchWebAppDisplayMode mode)
{
    switch (mode) {
        case TILEFINCH_WEB_APP_DISPLAY_MINIMAL_UI: return "Minimal UI";
        case TILEFINCH_WEB_APP_DISPLAY_STANDALONE: return "Standalone";
        case TILEFINCH_WEB_APP_DISPLAY_FULLSCREEN: return "Fullscreen";
        case TILEFINCH_WEB_APP_DISPLAY_BROWSER:
        default: return "Browser";
    }
}

static TilefinchWebAppDisplayMode manifest_display_mode(const char *value)
{
    if (strcmp(value, "minimal-ui") == 0)
        return TILEFINCH_WEB_APP_DISPLAY_MINIMAL_UI;
    if (strcmp(value, "standalone") == 0)
        return TILEFINCH_WEB_APP_DISPLAY_STANDALONE;
    if (strcmp(value, "fullscreen") == 0)
        return TILEFINCH_WEB_APP_DISPLAY_FULLSCREEN;
    return TILEFINCH_WEB_APP_DISPLAY_BROWSER;
}

static unsigned icon_declared_size(const char *sizes)
{
    unsigned best = 0;
    for (const char *at = sizes == NULL ? "" : sizes; *at != '\0';) {
        while (*at == ' ') at++;
        unsigned width = 0, height = 0;
        while (isdigit((unsigned char) *at)) {
            if (width <= 4096u) width = width * 10u + (unsigned) (*at - '0');
            at++;
        }
        if ((*at == 'x' || *at == 'X') && width != 0) {
            at++;
            while (isdigit((unsigned char) *at)) {
                if (height <= 4096u) height = height * 10u + (unsigned) (*at - '0');
                at++;
            }
            if (width == height && width <= 4096u && width > best) best = width;
        }
        while (*at != '\0' && *at != ' ') at++;
    }
    return best;
}

static bool manifest_scan_key(JsonCursor *json, char key[32])
{
    bool truncated = false;
    if (!json_scan_string_copy(json, key, 32u, JSON_SCAN_TRUNCATE, &truncated))
        return false;
    if (truncated) key[0] = '\0';
    return true;
}

static bool manifest_read_optional_string(
    JsonCursor *json, char *output, size_t output_size, bool *present)
{
    if (present != NULL) *present = false;
    json_scan_space(json);
    if (json->at < json->end && *json->at == 'n')
        return json_scan_skip_value(json, 1u);
    if (!json_scan_string(json, output, output_size)) return false;
    if (present != NULL) *present = true;
    return true;
}

static bool parse_icon_object(JsonCursor *json, char src[1024],
                              char type[64], unsigned *size)
{
    src[0] = type[0] = '\0';
    *size = 0;
    char sizes[128] = {0};
    json_scan_space(json);
    if (json->at >= json->end || *json->at++ != '{') return false;
    json_scan_space(json);
    if (json->at < json->end && *json->at == '}') {
        json->at++;
        return true;
    }
    for (;;) {
        char key[32];
        if (!manifest_scan_key(json, key)) return false;
        json_scan_space(json);
        if (json->at >= json->end || *json->at++ != ':') return false;
        if (strcmp(key, "src") == 0) {
            if (!manifest_read_optional_string(json, src, 1024, NULL))
                return false;
        } else if (strcmp(key, "type") == 0) {
            if (!manifest_read_optional_string(json, type, 64, NULL))
                return false;
        } else if (strcmp(key, "sizes") == 0) {
            if (!manifest_read_optional_string(json, sizes, sizeof(sizes), NULL))
                return false;
        } else if (!json_scan_skip_value(
                       json, MANIFEST_JSON_DEPTH_LIMIT - 1u)) return false;
        json_scan_space(json);
        if (json->at >= json->end) return false;
        char separator = *json->at++;
        if (separator == '}') break;
        if (separator != ',') return false;
    }
    *size = icon_declared_size(sizes);
    return true;
}

static unsigned icon_score(unsigned size)
{
    if (size == 0) return 1u;
    return size >= 32u ? 8192u - (size > 256u ? 256u : size) : size;
}

static bool parse_icons(JsonCursor *json, const char *manifest_url,
                        const char *page_origin,
                        TilefinchWebAppManifest *manifest)
{
    json_scan_space(json);
    if (json->at < json->end && *json->at == 'n')
        return json_scan_skip_value(json, 1u);
    if (json->at >= json->end || *json->at++ != '[') return false;
    json_scan_space(json);
    if (json->at < json->end && *json->at == ']') {
        json->at++;
        return true;
    }
    unsigned inspected = 0;
    while (json->at < json->end) {
        char src[1024] = {0}, type[64] = {0};
        unsigned size = 0;
        json_scan_space(json);
        if (inspected < 16u && json->at < json->end && *json->at == '{') {
            inspected++;
            if (!parse_icon_object(json, src, type, &size)) return false;
            char resolved[1024];
            char icon_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
            bool supported = type[0] == '\0'
                || strcasecmp(type, "image/png") == 0
                || strcasecmp(type, "image/jpeg") == 0
#ifndef TILEFINCH_DISABLE_WEBP
                || strcasecmp(type, "image/webp") == 0
#endif
                || strcasecmp(type, "image/svg+xml") == 0;
            if (src[0] != '\0' && supported
                && fetch_resolve_url(manifest_url, src, resolved,
                                     sizeof(resolved))
                && page_origin[0] != '\0'
                && tilefinch_url_origin(resolved, icon_origin,
                                        sizeof(icon_origin))
                && strcmp(icon_origin, page_origin) == 0
                && (manifest->icon_url[0] == '\0'
                    || icon_score(size) > icon_score(manifest->icon_size))) {
                snprintf(manifest->icon_url, sizeof(manifest->icon_url),
                         "%s", resolved);
                snprintf(manifest->icon_type, sizeof(manifest->icon_type),
                         "%s", type);
                manifest->icon_size = size;
            }
        } else if (!json_scan_skip_value(
                       json, MANIFEST_JSON_DEPTH_LIMIT - 1u)) return false;
        json_scan_space(json);
        if (json->at >= json->end) return false;
        char separator = *json->at++;
        if (separator == ']') return true;
        if (separator != ',') return false;
    }
    return false;
}

bool tilefinch_web_app_manifest_parse(
    const char *bytes, size_t length, const char *manifest_url,
    const char *document_url, TilefinchWebAppManifest *manifest,
    char *error, size_t error_size)
{
    if (error != NULL && error_size != 0) error[0] = '\0';
    if (bytes == NULL || length == 0 || length > TILEFINCH_WEB_APP_MANIFEST_LIMIT
        || manifest_url == NULL || document_url == NULL || manifest == NULL) {
        manifest_error(error, error_size, "web app manifest is unavailable");
        return false;
    }
    *manifest = (TilefinchWebAppManifest) {0};
    char page_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = {0};
    bool page_origin_valid = tilefinch_url_origin(
        document_url, page_origin, sizeof(page_origin));
    JsonCursor json = {.at = bytes, .end = bytes + length};
    json_scan_space(&json);
    if (json.at >= json.end || *json.at++ != '{') goto malformed;
    json_scan_space(&json);
    if (json.at < json.end && *json.at == '}') json.at++;
    while (json.at < json.end && *json.at != '}') {
        char key[32];
        if (!manifest_scan_key(&json, key)) goto malformed;
        json_scan_space(&json);
        if (json.at >= json.end || *json.at++ != ':') goto malformed;
        if (strcmp(key, "name") == 0) {
            if (!manifest_read_optional_string(&json, manifest->name,
                                               sizeof(manifest->name), NULL))
                goto malformed;
        } else if (strcmp(key, "short_name") == 0) {
            if (!manifest_read_optional_string(
                    &json, manifest->short_name,
                    sizeof(manifest->short_name), NULL)) goto malformed;
        } else if (strcmp(key, "start_url") == 0
                   || strcmp(key, "scope") == 0) {
            char relative[1024], *out = strcmp(key, "scope") == 0
                ? manifest->scope : manifest->start_url;
            bool present = false;
            if (!manifest_read_optional_string(&json, relative,
                                               sizeof(relative), &present))
                goto malformed;
            if (present && !fetch_resolve_url(manifest_url, relative, out,
                                              TILEFINCH_WEB_APP_URL_LIMIT))
                goto malformed;
        } else if (strcmp(key, "icons") == 0) {
            if (!parse_icons(&json, manifest_url, page_origin, manifest))
                goto malformed;
        } else if (strcmp(key, "theme_color") == 0) {
            char value[64];
            bool present = false;
            if (!manifest_read_optional_string(&json, value,
                                               sizeof(value), &present))
                goto malformed;
            uint32_t color = 0;
            uint8_t alpha = 0;
            if (present && style_color_parse(
                    value, strlen(value), &color, &alpha)) {
                manifest->theme_color = color;
                manifest->theme_alpha = alpha;
                manifest->theme_color_valid = true;
            }
        } else if (strcmp(key, "display") == 0) {
            char value[32];
            bool present = false;
            if (!manifest_read_optional_string(&json, value,
                                               sizeof(value), &present))
                goto malformed;
            if (present) manifest->display_mode = manifest_display_mode(value);
        } else if (!json_scan_skip_value(&json, MANIFEST_JSON_DEPTH_LIMIT))
            goto malformed;
        json_scan_space(&json);
        if (json.at >= json.end) goto malformed;
        char separator = *json.at++;
        if (separator == '}') break;
        if (separator != ',') goto malformed;
        json_scan_space(&json);
    }
    json_scan_space(&json);
    if (json.at != json.end) goto malformed;
    char manifest_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    if (!page_origin_valid
        || !tilefinch_url_origin(manifest_url, manifest_origin,
                                 sizeof(manifest_origin))
        || strcmp(page_origin, manifest_origin) != 0) {
        manifest_error(error, error_size, "manifest must share the page origin");
        return false;
    }
    char *urls[] = {manifest->start_url, manifest->scope, manifest->icon_url};
    for (size_t at = 0; at < sizeof(urls) / sizeof(urls[0]); at++) {
        if (urls[at][0] == '\0') continue;
        char origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
        if (!tilefinch_url_origin(urls[at], origin, sizeof(origin))
            || strcmp(origin, page_origin) != 0) {
            if (at == 2u) {
                manifest->icon_url[0] = '\0';
                manifest->icon_type[0] = '\0';
                manifest->icon_size = 0;
            } else {
                manifest_error(error, error_size,
                               "app start and scope must share the page origin");
                return false;
            }
        }
    }
    return true;

malformed:
    manifest_error(error, error_size,
                   "web app manifest is malformed or too complex");
    return false;
}

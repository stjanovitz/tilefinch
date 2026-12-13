/* Inspection lives on the browser owner. A frontend may keep a token
   across input frames but cannot submit a stale DOM pointer for resolution. */
#include "tilefinch/file_download.h"

static bool word(const char *text, size_t length, const char *wanted)
{
    size_t matched = 0;
    if (length > 256) length = 256;
    for (size_t i = 0; text && i <= length; ++i) {
        unsigned c = i == length ? 0u : (unsigned char) text[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c >= 'a' && c <= 'z') {
            if (matched != SIZE_MAX)
                matched = c == (unsigned) wanted[matched] ? matched + 1 : SIZE_MAX;
        } else {
            if (matched != SIZE_MAX && !wanted[matched]) return true;
            matched = 0;
        }
    }
    return false;
}

/* Suggest only substantial images on L/R. A deliberate hold may still
   inspect a logo. Keep attribute scanning out of ordinary Cross presses. */
static bool suggest(const ImageResource *image)
{
    int w = image_resource_intrinsic_width(image), h = image_resource_intrinsic_height(image);
    if (w < 48 || h < 48 || (w < 80 && h < 80)) return false;
    static const char *const names[] = {"class", "id", "alt", "src"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        size_t n = 0;
        const char *s = document_attribute(image->node, names[i], &n);
        if (word(s, n, "logo") || word(s, n, "icon") || word(s, n, "avatar"))
            return false;
    }
    return true;
}

static void collect_images(BrowserImageGallery *gallery, const DrawCommand *commands,
                           size_t count, const ImageResource *selected)
{
    gallery->index = gallery->count = 0;
    if (!commands || !selected) return;
    const unsigned limit = sizeof(gallery->indices) / sizeof(*gallery->indices);
    bool found = false;
    for (size_t i = 0; i < count; ++i) {
        const ImageResource *image = controller_inspectable_image(&commands[i]);
        if (!image || (image != selected && !suggest(image))) continue;
        unsigned j = 0;
        while (j < gallery->count && commands[gallery->indices[j]].image != image) j++;
        if (j != gallery->count) continue;
        /* Keep neighbours of the held image rather than jumping to the
           beginning of a long feed. Advance a half-window at a time. */
        if (gallery->count == limit) {
            if (found && gallery->index < limit / 2u) break;
            gallery->count -= limit / 2u;
            memmove(gallery->indices, gallery->indices + limit / 2u,
                    gallery->count * sizeof(*gallery->indices));
            if (found) gallery->index -= limit / 2u;
        }
        if (image == selected) {
            found = true;
            gallery->index = gallery->count;
        }
        gallery->indices[gallery->count++] = i;
    }
    if (!found) gallery->count = 0;
}

static bool resolve_image_url(const BrowserEngine *engine,
                              const ImageResource *image, char *url, size_t capacity)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!url || !capacity) return false;
    url[0] = 0;
    if (!nav || !nav->page.loaded || !image || !image->node || image->request_replaced)
        return false;
    size_t length = 0;
    const char *source = image_select_source(&nav->page.stylesheet, image->node, &length);
    if (!source || !length || length >= NAVIGATION_URL_LIMIT || memchr(source, 0, length)
        || image_source_hash(source, length) != image->source_hash) return false;
    char raw[NAVIGATION_URL_LIMIT];
    memcpy(raw, source, length);
    raw[length] = 0;
    return tilefinch_url_resolve(nav->page.resource_base_url, raw, url, capacity);
}

unsigned tilefinch_address_actions(TilefinchTargetKind kind, const char *url)
{
    static const char local[] = "tilefinch.local";
    TilefinchUrl parsed;
    if (!tilefinch_url_parse(url, &parsed)) return 0;
    const char *host = url + parsed.host_offset;
    size_t length = parsed.host_length;
    while (length && host[length - 1u] == '.') length--;
    if (tilefinch_host_within(host, length, local, sizeof(local) - 1u)) return 0;
    if (kind == BROWSER_TARGET_PAGE) return BROWSER_ACTION_SHARE;
    if (kind != BROWSER_TARGET_LINK && kind != BROWSER_TARGET_IMAGE) return 0;
    return BROWSER_ACTION_SHARE | BROWSER_ACTION_COPY | BROWSER_ACTION_OPEN_TAB
        | (kind == BROWSER_TARGET_LINK ? BROWSER_ACTION_BOOKMARK : 0)
        | (file_download_url_supported(url) ? BROWSER_ACTION_SAVE : 0);
}

static const ImageResource *image_token(const BrowserEngine *engine, size_t index,
                                        BrowserPageTarget *out)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav || !out || index >= nav->page.layout.count || !nav->page.loaded
        || browser_engine_navigation_pending(engine)) return NULL;
    const ImageResource *image = controller_inspectable_image(&nav->page.layout.commands[index]);
    if (image) *out = (BrowserPageTarget){nav->page.instance_id, image->source_hash,
        (uintptr_t) image->node, index, BROWSER_TARGET_IMAGE};
    return image;
}

/* A pointed link retains its one-based region number. Zero means that the
   menu belongs to the focused link and must follow focus validation. */
static const LinkRegion *target_link(const BrowserEngine *engine, size_t region)
{
    const BrowserController *c = browser_engine_controller_view(engine);
    if (!c || !c->navigation || (!region && c->focus_kind != CONTROLLER_FOCUS_LINK)) return NULL;
    const LayoutDocument *layout = &c->navigation->page.layout;
    size_t index = region ? region - 1 : c->focus_index;
    return index < layout->link_count ? &layout->links[index] : NULL;
}

static bool link_token(const BrowserEngine *engine, size_t region, BrowserPageTarget *out)
{
    const LinkRegion *link = target_link(engine, region);
    if (!link || !link->node || !link->url || !*link->url) return false;
    *out = (BrowserPageTarget){browser_engine_document_id(engine),
        image_source_hash(link->url, strlen(link->url)), (uintptr_t)link->node,
        region, BROWSER_TARGET_LINK};
    return true;
}

static bool current_link(const BrowserEngine *engine, const BrowserPageTarget *target)
{
    BrowserPageTarget now;
    return target && target->kind == BROWSER_TARGET_LINK
        && !browser_engine_navigation_pending(engine) && link_token(engine, target->index, &now)
        && now.document == target->document && now.identity == target->identity
        && now.source == target->source;
}

bool browser_engine_target(const BrowserEngine *engine, BrowserTargetKind kind,
    bool pointing, int x, int y, BrowserPageTarget *out)
{
    if (!out) return false;
    *out = (BrowserPageTarget){0};
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav || !nav->page.loaded || browser_engine_navigation_pending(engine)) return false;
    const BrowserController *controller = browser_engine_controller_view(engine);
    if (kind == BROWSER_TARGET_IMAGE)
        return image_token(engine, controller_image_target(controller, pointing, x, y), out) != NULL;
    const char *url;
    if (kind == BROWSER_TARGET_LINK) return link_token(engine, 0, out);
    if (kind == BROWSER_TARGET_PAGE) {
        const NavigationEntry *entry = navigation_current(nav);
        url = entry ? entry->url : NULL;
    } else return false;
    if (!url || !*url) return false;
    out->document = nav->page.instance_id;
    out->source = image_source_hash(url, strlen(url));
    out->kind = kind;
    return true;
}

static const ImageResource *target_preview(const BrowserEngine *engine,
                                          const BrowserPageTarget *target)
{
    BrowserPageTarget current;
    if (!target || target->kind != BROWSER_TARGET_IMAGE) return NULL;
    const ImageResource *image = image_token(engine, target->index, &current);
    return image && current.document == target->document && current.source == target->source
        && current.identity == target->identity ? image : NULL;
}

unsigned browser_engine_target_url(const BrowserEngine *engine,
    const BrowserPageTarget *target, char *url, size_t capacity)
{
    if (!url || !capacity) return 0;
    url[0] = 0;
    if (!target) return 0;
    bool ok;
    if (target->kind == BROWSER_TARGET_IMAGE) {
        const ImageResource *image = target_preview(engine, target);
        ok = image && resolve_image_url(engine, image, url, capacity);
    } else if (target->kind == BROWSER_TARGET_LINK) {
        const BrowserController *c = browser_engine_controller_view(engine);
        ok = current_link(engine, target) && controller_link_url_at(c,
            target->index ? target->index - 1 : c->focus_index, url, capacity);
    } else {
        BrowserPageTarget current;
        ok = target->kind == BROWSER_TARGET_PAGE
            && browser_engine_target(engine, target->kind, false, 0, 0, &current)
            && current.document == target->document && current.source == target->source
            && current.identity == target->identity
            && browser_engine_current_entry(engine, url, capacity, NULL);
    }
    unsigned actions = ok ? tilefinch_address_actions(target->kind, url) : 0;
    if (!actions) url[0] = 0;
    return actions;
}

bool browser_engine_image_gallery(const BrowserEngine *engine,
    const BrowserPageTarget *selected, BrowserImageGallery *out)
{
    if (!out) return false;
    out->count = out->index = 0;
    const ImageResource *image = target_preview(engine, selected);
    if (!image) return false;
    const LayoutDocument *layout = &browser_engine_navigation_view(engine)->page.layout;
    out->document = selected->document;
    collect_images(out, layout->commands, layout->count, image);
    return out->count != 0;
}

const ImageResource *browser_engine_gallery_preview(const BrowserEngine *engine,
    const BrowserImageGallery *gallery, unsigned index, BrowserPageTarget *target)
{
    if (!gallery || index >= gallery->count || index >= 64
        || gallery->document != browser_engine_document_id(engine)) return NULL;
    return image_token(engine, gallery->indices[index], target);
}

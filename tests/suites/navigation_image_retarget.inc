/* Display retargeting: decoded rasters follow the committed layout's painted
   size. The image is a PNG generated here (a 400x200 gradient), loaded as a
   data: URL so no fixture or network is involved. */

static char *retarget_png_data_url(int width, int height, int seed)
{
    size_t row = (size_t) width * 3u + 1u;
    size_t raw_length = row * (size_t) height;
    unsigned char *raw = malloc(raw_length);
    if (raw == NULL) return NULL;
    for (int y = 0; y < height; y++) {
        unsigned char *line = raw + (size_t) y * row;
        line[0] = 0;
        for (int x = 0; x < width; x++) {
            line[1 + x * 3] = (unsigned char) (x * 255 / width);
            line[2 + x * 3] = (unsigned char) (y * 255 / height);
            line[3 + x * 3] = (unsigned char) ((x / 50 + y / 50 + seed) % 2 ? 200 : 40);
        }
    }
    uLongf packed_length = compressBound(raw_length);
    unsigned char *packed = malloc(packed_length);
    if (packed == NULL
        || compress2(packed, &packed_length, raw, raw_length, 6) != Z_OK) {
        free(raw);
        free(packed);
        return NULL;
    }
    free(raw);
    size_t png_length = 8u + 25u + 12u + packed_length + 12u;
    unsigned char *png = malloc(png_length);
    if (png == NULL) {
        free(packed);
        return NULL;
    }
    size_t at = 0;
    static const unsigned char signature[8] = {
        137, 80, 78, 71, 13, 10, 26, 10
    };
    memcpy(png, signature, 8);
    at = 8;
    const struct {
        const char *type;
        const unsigned char *data;
        size_t length;
    } chunks[3] = {
        {"IHDR", (const unsigned char[13]) {
            (unsigned char) (width >> 24), (unsigned char) (width >> 16),
            (unsigned char) (width >> 8), (unsigned char) width,
            (unsigned char) (height >> 24), (unsigned char) (height >> 16),
            (unsigned char) (height >> 8), (unsigned char) height,
            8, 2, 0, 0, 0}, 13},
        {"IDAT", packed, packed_length},
        {"IEND", NULL, 0}
    };
    for (int i = 0; i < 3; i++) {
        size_t length = chunks[i].length;
        png[at++] = (unsigned char) (length >> 24);
        png[at++] = (unsigned char) (length >> 16);
        png[at++] = (unsigned char) (length >> 8);
        png[at++] = (unsigned char) length;
        memcpy(png + at, chunks[i].type, 4);
        if (length != 0) memcpy(png + at + 4, chunks[i].data, length);
        uLong crc = crc32(0, png + at, (uInt) (length + 4u));
        at += 4u + length;
        png[at++] = (unsigned char) (crc >> 24);
        png[at++] = (unsigned char) (crc >> 16);
        png[at++] = (unsigned char) (crc >> 8);
        png[at++] = (unsigned char) crc;
    }
    free(packed);
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char prefix[] = "data:image/png;base64,";
    size_t encoded_length = (at + 2u) / 3u * 4u;
    char *url = malloc(sizeof(prefix) + encoded_length);
    if (url == NULL) {
        free(png);
        return NULL;
    }
    memcpy(url, prefix, sizeof(prefix) - 1u);
    char *out = url + sizeof(prefix) - 1u;
    for (size_t i = 0; i < at; i += 3) {
        uint32_t value = (uint32_t) png[i] << 16;
        if (i + 1 < at) value |= (uint32_t) png[i + 1] << 8;
        if (i + 2 < at) value |= png[i + 2];
        *out++ = alphabet[(value >> 18) & 63];
        *out++ = alphabet[(value >> 12) & 63];
        *out++ = i + 1 < at ? alphabet[(value >> 6) & 63] : '=';
        *out++ = i + 2 < at ? alphabet[value & 63] : '=';
    }
    *out = '\0';
    free(png);
    return url;
}

static void retarget_pump(NavigationSession *navigation)
{
    for (size_t pumps = 0;
         navigation_background_resources_pending(navigation) && pumps < 64;
         pumps++) {
        if (!navigation_run_background_resources(navigation)) break;
    }
    for (size_t steps = 0;
         navigation_image_retarget_pending(navigation) && steps < 64;
         steps++) {
        (void) navigation_run_image_retarget_work(navigation);
    }
}

static void retarget_dump(NavigationSession *navigation, const char *stage)
{
    if (getenv("RETARGET_TEST_TRACE") == NULL) return;
    fprintf(stderr, "stage %s viewport css=%d device=%d scale=%d/%d\n", stage,
            navigation->page.layout.viewport.css_width,
            navigation->page.layout.viewport.device_width,
            navigation->page.layout.viewport.scale_numerator,
            navigation->page.layout.viewport.scale_denominator);
    for (size_t c = 0; c < navigation->page.layout.count; c++) {
        const DrawCommand *command = &navigation->page.layout.commands[c];
        if (command->type == DRAW_IMAGE)
            fprintf(stderr, "  command %dx%d\n", command->width, command->height);
    }
    for (size_t i = 0; i < navigation->page.images.count; i++) {
        const ImageResource *item = &navigation->page.images.items[i];
        fprintf(stderr, "  image %zu: %dx%d pixels=%d flags=%u\n", i,
                item->width, item->height, item->pixels != NULL,
                (unsigned) item->retarget_flags);
    }
}

static bool retarget_relayout_at(NavigationSession *navigation, int width)
{
    if (!viewport_context_init(&navigation->viewport, width, 272,
                               width, 272)) return false;
    bool ok = navigation_relayout(navigation);
    retarget_pump(navigation);
    retarget_dump(navigation, "relayout");
    return ok;
}

static const ImageResource *retarget_image(NavigationSession *navigation,
                                           const char *id)
{
    lxb_dom_node_t *root =
        lxb_dom_interface_node(navigation->page.document.html);
    lxb_dom_node_t *node = root == NULL ? NULL : test_find_id(root, id);
    return node == NULL ? NULL
        : images_find_node(&navigation->page.images, node);
}

static bool retarget_set_id(NavigationSession *navigation, const char *from,
                            const char *to)
{
    lxb_dom_node_t *root =
        lxb_dom_interface_node(navigation->page.document.html);
    lxb_dom_node_t *node = root == NULL ? NULL : test_find_id(root, from);
    return node != NULL
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(node), (const lxb_char_t *) "id", 2,
               (const lxb_char_t *) to, strlen(to)) != NULL;
}

/* Two 400x200 images (plus a shared-source alias) laid out 96px wide have no height before they load,
   so they are decoded at source size; once layout paints them at 96x48 the
   surfaces are reduced to that. Hiding one releases it to its encoded bytes.
   Painting the other at 240x120 decodes it again at full size from its kept
   encoded bytes, after which alternating sizes never reduce or decode it
   again. Showing the hidden one decodes it at its painted size, and pinning
   it for page script restores and keeps the full decode. Teardown leaves no
   bytes behind. */
/* A cache hit owns a distinct lease even when another resource already
   shows the same pixels. Plain in-table aliases do not own such a lease. */
static bool test_retarget_releases_each_cached_pixel_lease(void)
{
    for (unsigned painted = 0; painted < 2; painted++) {
        Budget budget;
        budget_init(&budget, MIB);
        ImageResources images = {.budget = &budget};
        images.items = budget_calloc(&budget, 3, sizeof(*images.items));
        images.capacity = images.count = images.items == NULL ? 0 : 3;
        unsigned char *pixels = budget_malloc_category(
            &budget, BUDGET_CATEGORY_RESOURCE, 24u * 24u * 4u);
        unsigned char *encoded = budget_malloc(&budget, 1);
        BrowserSharedBody *body = browser_shared_body_take(
            &budget, pixels, 24u * 24u * 4u);
        if (images.items == NULL || encoded == NULL || body == NULL) {
            if (body != NULL) browser_shared_body_release(body);
            else budget_free(&budget, pixels);
            budget_free(&budget, encoded);
            images_destroy(&images);
            return false;
        }
        memset(pixels, 0x5a, 24u * 24u * 4u);
        /* Two independently acquired cache leases plus an observer lease. */
        browser_shared_body_retain(body);
        browser_shared_body_retain(body);
        for (size_t i = 0; i < 3; i++) {
            images.items[i] = (ImageResource) {
                .pixels = pixels, .pixel_body = body,
                .width = 24, .height = 24,
                .source_width = 24, .source_height = 24,
                .encoded = encoded, .encoded_length = 1,
                .owns_pixels = i != 1, .owns_encoded = i == 2
            };
        }
        DrawCommand commands[2] = {
            {.type = DRAW_IMAGE, .image = &images.items[0],
             .width = 8, .height = 8,
             .image_fit = LAYOUT_IMAGE_FIT_STRETCH},
            {.type = DRAW_IMAGE, .image = &images.items[2],
             .width = 8, .height = 8,
             .image_fit = LAYOUT_IMAGE_FIT_STRETCH}
        };
        LayoutDocument layout = {
            .commands = commands, .count = painted ? 2 : 0
        };
        bool changed = images_retarget_display_step(
            &images, &layout, NULL, 1, NULL) == IMAGE_RETARGET_CHANGED;
        bool leases_released = body->references == 1;
        bool surface_matches = true;
        for (size_t i = 0; i < 3; i++) {
            surface_matches &= painted
                ? images.items[i].pixels != NULL
                    && images.items[i].width == 8
                    && images.items[i].height == 8
                    && images.items[i].pixels[0] == 0x5a
                : images.items[i].pixels == NULL;
        }
        browser_shared_body_release(body);
        images_destroy(&images);
        if (!changed || !leases_released || !surface_matches
            || budget.current != 0) {
            fprintf(stderr, "retarget cached leases painted=%u changed=%d "
                    "released=%d pixels=%d retained=%zu\n", painted,
                    changed, leases_released, surface_matches, budget.current);
            return false;
        }
    }
    return true;
}

static bool test_display_retarget_follows_painted_size(void)
{
    char *data_url = retarget_png_data_url(400, 200, 0);
    char *other_url = retarget_png_data_url(400, 200, 1);
    size_t html_capacity = data_url == NULL || other_url == NULL ? 0
        : 2u * strlen(data_url) + strlen(other_url) + 512;
    char *html = html_capacity == 0 ? NULL : malloc(html_capacity);
    int written = html == NULL ? -1 : snprintf(
        html, html_capacity,
        "<!doctype html><title>Retarget</title>"
        "<meta name=viewport content=\"width=device-width\">"
        "<style>html,body{margin:0}img{display:block;width:96px}"
        "#big{width:240px}#hidden{display:none}</style>"
        "<img id=shown src=\"%s\"><img id=toggle src=\"%s\">"
        "<img id=alias src=\"%s\">",
        data_url, other_url, data_url);
    free(data_url);
    free(other_url);
    if (written <= 0 || (size_t) written >= html_capacity) {
        fprintf(stderr, "display-retarget: page build failed\n");
        free(html);
        return false;
    }
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            4, 512 * 1024, 256 * 1024, 4 * MIB, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://retarget.test/page",
        html, (size_t) written, 480, NULL, NULL, true);
    if (committed) retarget_pump(&navigation);
    if (committed) retarget_dump(&navigation, "load");
    const ImageResource *shown = committed
        ? retarget_image(&navigation, "shown") : NULL;
    const ImageResource *toggle = committed
        ? retarget_image(&navigation, "toggle") : NULL;
    bool reduced = shown != NULL && toggle != NULL
        && shown->pixels != NULL && toggle->pixels != NULL
        && shown->width == 96 && shown->height == 48
        && toggle->width == 96 && toggle->height == 48
        && shown->source_width == 400 && shown->full_width == 400
        && (shown->retarget_flags & IMAGE_RETARGET_SHRUNK) != 0
        && navigation.page.images.stats.decoded_bytes
               == 2u * 96u * 48u * 4u;
    /* Both surfaces and the alias must share one command scan, not one per resize plus
       another when the plan settles. A later relayout starts a new plan. */
    reduced = reduced && navigation.page.images.retarget.scans == 1;

    bool dropped = committed && retarget_set_id(&navigation, "toggle", "hidden")
        && retarget_relayout_at(&navigation, 480);
    const ImageResource *hidden = dropped
        ? retarget_image(&navigation, "hidden") : NULL;
    dropped = hidden != NULL && hidden->pixels == NULL
        && image_resource_available(hidden)
        && (hidden->retarget_flags & IMAGE_RETARGET_DROPPED) != 0
        && navigation.page.images.stats.decoded_bytes == 96u * 48u * 4u;
    size_t shrinks = navigation.page.images.retarget.shrinks;

    bool grown = committed && retarget_set_id(&navigation, "shown", "big")
        && retarget_relayout_at(&navigation, 480);
    shown = grown ? retarget_image(&navigation, "big") : NULL;
    grown = shown != NULL && shown->width == 400 && shown->height == 200
        && (shown->retarget_flags & IMAGE_RETARGET_GROWN) != 0
        && navigation.page.images.retarget.grows == 1;
    bool stable = grown;
    for (int round = 0; stable && round < 3; round++) {
        stable = retarget_set_id(&navigation, "big", "shown")
            && retarget_relayout_at(&navigation, 480)
            && retarget_set_id(&navigation, "shown", "big")
            && retarget_relayout_at(&navigation, 480);
    }
    shown = stable ? retarget_image(&navigation, "big") : NULL;
    stable = shown != NULL && shown->width == 400
        && navigation.page.images.retarget.shrinks == shrinks
        && navigation.page.images.retarget.grows == 1;

    bool restored = committed && retarget_set_id(&navigation, "hidden", "toggle")
        && retarget_relayout_at(&navigation, 480);
    toggle = restored ? retarget_image(&navigation, "toggle") : NULL;
    restored = toggle != NULL && toggle->pixels != NULL
        && toggle->width == 96 && toggle->height == 48
        && navigation.page.images.retarget.grows == 2;

    /* Page script reading the pixels (canvas drawImage) gets the full
       decode, which no later layout reduces. */
    bool pinned = toggle != NULL && images_retarget_pin_full(
        &navigation.page.images,
        (size_t) (toggle - navigation.page.images.items),
        navigation.browser_session)
        && retarget_relayout_at(&navigation, 480);
    toggle = pinned ? retarget_image(&navigation, "toggle") : NULL;
    pinned = toggle != NULL && toggle->width == 400 && toggle->height == 200
        && (toggle->retarget_flags & IMAGE_RETARGET_PINNED) != 0;

    /* A required rebuild must not compete with reproducible pixels. The
       pinned image remains untouched; an unpinned alias group restores the
       identical full pixels after workspace pressure has passed. */
    shown = pinned ? retarget_image(&navigation, "big") : NULL;
    size_t reference_bytes = shown == NULL ? 0
        : (size_t) shown->width * (size_t) shown->height * 4u;
    unsigned char *reference = reference_bytes == 0 ? NULL : malloc(reference_bytes);
    if (reference != NULL) memcpy(reference, shown->pixels, reference_bytes);
    size_t old_limit = budget.limit;
    size_t old_drops = navigation.page.images.retarget.drops;
    budget.limit = budget.current;
    size_t failures = budget.failure_count;
    budget_inject_failure_after(&budget, 0u);
    size_t reclaimed = reference == NULL ? 0
        : images_reclaim_rebuildable_rasters(&navigation.page.images,
            navigation.browser_session, reference_bytes, SIZE_MAX);
    bool pressure_layout = reclaimed >= reference_bytes
        && budget.failure_count == failures;
    bool restore_refused = images_retarget_display_step(
        &navigation.page.images, &navigation.page.layout,
        navigation.browser_session, navigation.incremental_relayouts, NULL)
        == IMAGE_RETARGET_RETRY;
    budget_clear_failure_injection(&budget);
    budget.limit = old_limit;
    bool pressure_dropped = pressure_layout
        && navigation.page.images.retarget.drops > old_drops;
    navigation.page.image_retarget.settled = false;
    retarget_pump(&navigation);
    shown = pressure_layout ? retarget_image(&navigation, "big") : NULL;
    toggle = pressure_layout ? retarget_image(&navigation, "toggle") : NULL;
    const ImageResource *alias = pressure_layout
        ? retarget_image(&navigation, "alias") : NULL;
    bool pressure_restored = shown != NULL && shown->pixels != NULL
        && shown->width == 400 && shown->height == 200
        && alias != NULL && alias->pixels == shown->pixels
        && memcmp(reference, shown->pixels, reference_bytes) == 0
        && toggle != NULL && toggle->pixels != NULL
        && (toggle->retarget_flags & IMAGE_RETARGET_PINNED) != 0;
    free(reference);
    bool ok = committed && reduced && dropped && grown && stable && restored
        && pinned && pressure_dropped && pressure_restored && restore_refused;
    if (!ok) {
        fprintf(stderr,
                "display-retarget committed=%d reduced=%d dropped=%d "
                "grown=%d stable=%d restored=%d pinned=%d decoded=%zu "
                "shrinks=%zu grows=%zu drops=%zu error=\"%s\"\n",
                committed, reduced, dropped, grown, stable, restored, pinned,
                navigation.page.images.stats.decoded_bytes,
                navigation.page.images.retarget.shrinks,
                navigation.page.images.retarget.grows,
                navigation.page.images.retarget.drops,
                navigation.last_error);
        fprintf(stderr, "pressure layout=%d dropped=%d restored=%d\n",
                pressure_layout, pressure_dropped, pressure_restored);
        for (size_t i = 0; i < navigation.page.images.count; i++) {
            const ImageResource *item = &navigation.page.images.items[i];
            fprintf(stderr, "  image %zu: %dx%d full %dx%d pixels=%d "
                    "flags=%u\n", i, item->width, item->height,
                    item->full_width, item->full_height,
                    item->pixels != NULL, (unsigned) item->retarget_flags);
        }
    }
    if (installed) navigation_destroy(&navigation);
    free(html);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (!clean) fprintf(stderr, "display-retarget: %zu bytes after teardown\n",
                        budget.current);
    return ok && clean;
}

/* Applies the session's newest generation to a render shell the way the
   engine's frame does (browser_engine_apply_layout_damage). */
static bool retarget_apply_generation(NavigationSession *navigation,
                                      TileCache *cache, size_t *applied)
{
    if (*applied == navigation->incremental_relayouts) return true;
    bool preserve = navigation->incremental_relayouts != 0u
        && *applied == navigation->incremental_relayouts - 1u
        && navigation->fixed_paint_relayout_generation
            == navigation->incremental_relayouts;
    bool damaged = navigation->relayout_damage_valid;
    int left = damaged ? navigation->relayout_damage_left : 0;
    int top = damaged ? navigation->relayout_damage_top : 0;
    int right = damaged ? navigation->relayout_damage_right : 0;
    int bottom = damaged ? navigation->relayout_damage_bottom : 0;
    *applied = navigation->incremental_relayouts;
    return preserve
        ? tile_cache_replace_layout_damage_preserving_fixed(
              cache, &navigation->page.layout, left, top, right, bottom)
        : tile_cache_replace_layout_damage(
              cache, &navigation->page.layout, left, top, right, bottom);
}

/* Whether two frames differ only within rows top..bottom and columns
   left..right. */
static bool retarget_frames_differ_within(const uint16_t *a, const uint16_t *b,
                                          int left, int top, int right,
                                          int bottom)
{
    for (int i = 0; i < 480 * 272; i++) {
        int x = i % 480, y = i / 480;
        if (a[i] != b[i] && (x < left || x >= right || y < top || y >= bottom))
            return false;
    }
    return true;
}

/* A retarget step damages only the picture whose averaged pixels look better
   than the ones painted, not the rest of the page, and keeps the fixed
   header's raster, even right after a relayout that damaged everything. */
static bool test_retarget_generation_keeps_tiles_and_fixed_layer(void)
{
    char *data_url = retarget_png_data_url(400, 200, 0);
    char *other_url = retarget_png_data_url(400, 200, 1);
    size_t html_capacity = data_url == NULL || other_url == NULL ? 0
        : strlen(data_url) + strlen(other_url) + 512;
    char *html = html_capacity == 0 ? NULL : malloc(html_capacity);
    int written = html == NULL ? -1 : snprintf(
        html, html_capacity,
        "<!doctype html><title>Retarget damage</title>"
        "<meta name=viewport content=\"width=device-width\">"
        "<style>html,body{margin:0}img{display:block;width:100px}"
        "#bar{position:fixed;top:0;left:0;width:480px;height:24px;"
        "background:#246;box-shadow:0 2px 6px #000}"
        "#long{height:2000px}#grow{height:120px}</style>"
        "<div id=bar>Header</div><p id=text style='margin-top:40px'>Text</p>"
        "<img id=a src=\"%s\"><img id=b src=\"%s\"><div id=long></div>",
        data_url, other_url);
    free(data_url);
    free(other_url);
    if (written <= 0 || (size_t) written >= html_capacity) {
        free(html);
        return false;
    }
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool installed = budget_install_lexbor(&budget);
    static NavigationSession navigation;
    memset(&navigation, 0, sizeof(navigation));
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            4, 512 * 1024, 256 * 1024, 4 * MIB, 1000);
    }
    bool committed = ready && navigation_commit_static_html(
        &navigation, navigation_begin(&navigation),
        "https://retarget.test/damage", html, (size_t) written, 480,
        NULL, NULL, true);
    for (size_t pumps = 0; committed && pumps < 64
         && navigation_background_resources_pending(&navigation); pumps++)
        if (!navigation_run_background_resources(&navigation)) break;
    static uint16_t frame[480 * 272], before[480 * 272];
    TileCache cache;
    bool cached = committed
        && tile_cache_init(&cache, &budget, &navigation.page.layout, 24)
        && tile_cache_set_frame(&cache, frame, 480 * 272);
    size_t applied = navigation.incremental_relayouts;
    /* A relayout that damages most of the screen, applied and painted. */
    bool relaid = cached && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
        && retarget_set_id(&navigation, "text", "grow")
        && navigation_relayout(&navigation)
        && navigation.relayout_damage_valid
        && navigation.relayout_damage_bottom > navigation.relayout_damage_top
        && retarget_apply_generation(&navigation, &cache, &applied)
        && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
        && cache.fixed_ready;
    memcpy(before, frame, sizeof(before));
    size_t invalidations = cached ? cache.invalidations : 0;
    size_t rasterized = cached ? cache.rasterized : 0;
    size_t fixed_builds = cached ? cache.fixed_cache_builds : 0;
    size_t steps = 0, generations = navigation.incremental_relayouts;
    bool stale_rect = false;
    for (; relaid && steps < 64
         && navigation_image_retarget_pending(&navigation); steps++) {
        bool changed = navigation_run_image_retarget_work(&navigation);
        if (changed && navigation.relayout_damage_right
                > navigation.relayout_damage_left
            && (navigation.relayout_damage_right > 100
                || navigation.relayout_damage_bottom
                       - navigation.relayout_damage_top != 50))
            stale_rect = true;
        if (!retarget_apply_generation(&navigation, &cache, &applied)
            || !tile_cache_render_frame(&cache, 0, 480, 272, NULL)) {
            relaid = false;
            break;
        }
    }
    const ImageResource *a = relaid ? retarget_image(&navigation, "a") : NULL;
    bool reduced = a != NULL && a->width == 100
        && navigation.incremental_relayouts == generations + 2u;
    const LayoutNodeBox *first = a == NULL ? NULL
        : layout_box_for_node(&navigation.page.layout, a->node);
    /* The source's 50px squares alternate between 40 and 200; an edge falls
       inside a pixel of the reduced row, which averages both. */
    bool averaged = false;
    for (int x = 0; reduced && a->pixels != NULL && x < 100; x++) {
        unsigned char blue = a->pixels[x * 4 + 2];
        averaged |= blue > 60 && blue < 180;
    }
    bool kept = relaid && !stale_rect && first != NULL && averaged
        && cache.fixed_cache_builds == fixed_builds
        && retarget_frames_differ_within(frame, before, 0, first->y, 100,
                                         first->y + 100);
    if (!relaid || !reduced || !kept)
        fprintf(stderr, "retarget damage: relaid=%d reduced=%d steps=%zu "
                "generations +%zu stale=%d invalidations %zu->%zu "
                "rasterized %zu->%zu fixed builds %zu->%zu averaged=%d\n",
                relaid, reduced, steps,
                navigation.incremental_relayouts - generations, stale_rect,
                invalidations, cached ? cache.invalidations : 0,
                rasterized, cached ? cache.rasterized : 0,
                fixed_builds, cached ? cache.fixed_cache_builds : 0,
                averaged);
    if (cached) tile_cache_destroy(&cache);
    if (installed) navigation_destroy(&navigation);
    free(html);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return relaid && reduced && kept && clean;
}

/* A picture much wider than the screen that covers a box of its own height is
   decoded with all its rows, not cut to the screen's width, which would leave
   the box a third of them. */
static bool test_wide_picture_covers_its_box_sharply(void)
{
    char *wide = retarget_png_data_url(1600, 64, 0);
    size_t capacity = wide == NULL ? 0 : strlen(wide) + 64;
    char *html = capacity == 0 ? NULL : malloc(capacity);
    int written = html == NULL ? -1 : snprintf(html, capacity,
        "<!doctype html><img id=wide src=\"%s\">", wide);
    free(wide);
    Budget budget;
    budget_init(&budget, 24 * MIB);
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool installed = budget_install_lexbor(&budget);
    bool ready = installed && written > 0 && (size_t) written < capacity
        && document_parse(&document, &budget, html, (size_t) written, 17)
        && stylesheet_build(&stylesheet, &budget, &document, 480);
    ImagePriorityTarget target = {
        .node = ready ? test_find_id(
            lxb_dom_interface_node(document.html), "wide") : NULL,
        .display_width = 480, .display_height = 64,
        .kind = IMAGE_PRIORITY_KIND_DOCUMENT
    };
    ready = ready && target.node != NULL
        && images_load_external_priority_targets(
            &document, &stylesheet, &images, &target, 1, &budget,
            "https://retarget.test/", "https://retarget.test/", NULL, 4,
            512 * 1024, 256 * 1024, 4 * MIB, 1000, NULL, NULL);
    const ImageResource *image = ready
        ? images_find_node(&images, target.node) : NULL;
    bool sharp = image != NULL && image->width == 1600 && image->height == 64;
    if (!sharp) fprintf(stderr, "covering picture: %dx%d\n",
                        image == NULL ? 0 : image->width,
                        image == NULL ? 0 : image->height);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    free(html);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return sharp && clean;
}

/* A page with more pictures than its limit loads the rest as the reader
   reaches them, including those that show alternative text or nothing and so
   have no size, and backgrounds. */
static bool test_late_pictures_load_past_the_limit(void)
{
    enum { EARLY = 6 };
    char *html = malloc(256 * 1024);
    size_t used = 0;
    bool built = html != NULL;
    if (built)
        used = (size_t) snprintf(html, 1024,
            "<!doctype html><meta name=viewport content=\"width=device-width\">"
            "<style>body{margin:0}p{height:1500px}div{height:40px}</style>");
    for (int i = 0; built && i < EARLY + 3; i++) {
        char *url = retarget_png_data_url(100 + i, 50, 0);
        int length = url == NULL ? -1 : snprintf(html + used,
            256 * 1024 - used,
            i == EARLY + 2
                ? "%s<div id=i%d style=\"%sbackground:url(%s)\"></div>"
                : "%s<img id=i%d %s src=\"%s\">",
            i == EARLY ? "<p></p>" : "", i,
            i == EARLY ? "alt='A picture'" : "", url);
        free(url);
        built = length > 0 && (size_t) length < 256 * 1024 - used - 128;
        if (built) used += (size_t) length;
    }
    if (built) used += (size_t) snprintf(html + used, 128,
                                         "<script>var ready</script>");
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool installed = budget_install_lexbor(&budget);
    static NavigationSession navigation;
    memset(&navigation, 0, sizeof(navigation));
    BrowserSession browser = {0};
    bool session = installed && browser_session_init(&browser, &budget,
                                                     64 * 1024);
    bool ready = built && session && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4u * MIB, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            4, 512 * 1024, 256 * 1024, 4 * MIB, 1000);
        ready = navigation_commit_html(
            &navigation, navigation_begin(&navigation),
            "https://retarget.test/late", html, used, 480, NULL, NULL, true);
    }
    if (ready) retarget_pump(&navigation);
    if (!ready) fprintf(stderr, "late pictures: built=%d bytes=%zu \"%s\"\n",
                        built, used, navigation.last_error);
    bool pass = ready && navigation_set_scroll(&navigation, 1400);
    if (pass) retarget_pump(&navigation);
    static const char *const late[] = {"i6", "i7"};
    const ImageResources *images = &navigation.page.images;
    bool shown = pass;
    for (size_t i = 0; shown && i < sizeof(late) / sizeof(*late); i++)
        shown = image_resource_available(retarget_image(&navigation, late[i]));
    shown = shown && images->stats.backgrounds_loaded == 1u;
    if (pass && !shown)
        fprintf(stderr, "late pictures did not load: held=%zu attempted=%zu "
                "backgrounds=%zu\n", images->count,
                (size_t) images->stats.attempted,
                (size_t) images->stats.backgrounds_loaded);
    pass = shown;
    if (session) navigation_destroy(&navigation);
    if (session) browser_session_destroy(&browser);
    free(html);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return pass && clean;
}

#include "tilefinch/internal_url.h"

/* Page tools. Keep labels, not DOM references. Even a preview may disappear
   between displaying the menu and receiving Confirm. */
static bool outline_attr(lxb_dom_node_t *node, const char *name, const char *value)
{
    size_t n = 0;
    const char *s = document_attribute(node, name, &n);
    return s && n == strlen(value) && !strncasecmp(s, value, n);
}

static unsigned outline_level(lxb_dom_node_t *node)
{
    if (!node || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return 0;
    if (node->local_name >= LXB_TAG_H1 && node->local_name <= LXB_TAG_H6)
        return 1u + (unsigned)(node->local_name - LXB_TAG_H1);
    if (!outline_attr(node, "role", "heading")) return 0;
    size_t n = 0;
    const char *s = document_attribute(node, "aria-level", &n);
    return s && n == 1 && *s >= '1' && *s <= '6' ? (unsigned)(*s - '0') : 2;
}

static bool outline_skip(lxb_dom_node_t *node)
{
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    switch (node->local_name) {
        case LXB_TAG_SCRIPT: case LXB_TAG_STYLE: case LXB_TAG_TEMPLATE:
        case LXB_TAG_NAV: case LXB_TAG_FOOTER: case LXB_TAG_NOSCRIPT:
            return true;
        default: break;
    }
    size_t n = 0;
    return document_attribute(node, "hidden", &n) != NULL
        || outline_attr(node, "aria-hidden", "true")
        || outline_attr(node, "role", "navigation");
}

static lxb_dom_node_t *outline_next(lxb_dom_node_t *root, lxb_dom_node_t *node, bool skip)
{
    if (!skip && node->first_child) return node->first_child;
    while (node && node != root && !node->next) node = node->parent;
    return node && node != root ? node->next : NULL;
}

static bool outline_label(lxb_dom_node_t *heading, PageHeading *row)
{
    size_t used = 0, bytes = 0;
    bool space = false;
    lxb_dom_node_t *node = heading;
    for (unsigned count = 0; node && count < 128 && bytes < 1024; count++) {
        bool skip = node != heading && outline_skip(node);
        size_t length = 0;
        const char *s = NULL;
        if (node == heading) {
            s = document_attribute(node, "aria-label", &length);
            skip = s && length;
        } else if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            s = document_text_data(node, &length);
        } else if (!skip && document_node_is_tag(node, LXB_TAG_IMG)) {
            s = document_attribute(node, "alt", &length);
        }
        for (size_t i = 0; s && i < length && bytes++ < 1024; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c <= 32) { space = used != 0; continue; }
            if (used + space + 1 >= sizeof(row->text)) goto done;
            if (space) row->text[used++] = ' ';
            space = false;
            row->text[used++] = (char)c;
        }
        node = outline_next(heading, node, skip);
    }
done:
    if (used) {
        size_t at = used - 1;
        while (at && ((unsigned char)row->text[at] & 192) == 128) at--;
        unsigned char c = (unsigned char)row->text[at];
        if (used - at < (c >= 240 ? 4u : c >= 224 ? 3u : c >= 192 ? 2u : 1u))
            used = at;
    }
    row->text[used] = 0;
    return used != 0;
}

static bool outline_append(BrowserEngine *engine, PageOutline **list, PageHeading row)
{
    unsigned n = *list ? (*list)->count : 0;
    if (n == PAGE_OUTLINE_LIMIT) return false;
    if (!(n % 8)) {
        PageOutline *next = budget_realloc_category(ENGINE_MEMORY(engine),
            BUDGET_CATEGORY_NAVIGATION, *list, sizeof(*next) + (n + 8) * sizeof(row));
        if (!next) return false;
        if (!n) memset(next, 0, sizeof(*next));
        *list = next;
    }
    (*list)->rows[n] = row;
    (*list)->count++;
    return true;
}

/* Read nodes only while the parser lends them to the paint callback. */
static void outline_capture_preview(BrowserEngine *engine, const LayoutDocument *layout)
{
    engine->preview_revision++;
    budget_free(ENGINE_MEMORY(engine), engine->preview_headings);
    engine->preview_headings = NULL;
    for (size_t i = 0; i < layout->node_box_count && i < 4096; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (!box->node || box->height <= 0 || box->width <= 0) continue;
        unsigned level = outline_level(box->node);
        if (!level) continue;
        bool skip = false;
        unsigned depth = 0;
        for (lxb_dom_node_t *p = box->node; p && depth++ < 128; p = p->parent)
            if (outline_skip(p)) { skip = true; break; }
        PageHeading row = {.level = level, .y = box->y};
        if (!skip && outline_label(box->node, &row)
            && !outline_append(engine, &engine->preview_headings, row)) break;
    }
}

void browser_engine_release_outline(BrowserEngine *engine)
{
    if (!engine) return;
    budget_free(ENGINE_MEMORY(engine), engine->outline);
    engine->outline = NULL;
    budget_free(ENGINE_MEMORY(engine), engine->tab_history);
    engine->tab_history = NULL;
    engine->page_tools = (PageToolsView){0};
    engine->outline_preview = 0;
}

/* The extracted tree and original article may both be connected. Index
   only the active one, including headings beyond a partial layout. */
static lxb_dom_node_t *outline_walk(BrowserEngine *engine, const PageHeading *target)
{
    NavigationPage *page = &engine->navigation.page;
    lxb_dom_node_t *body = document_body_node(&page->document);
    if (!body) return NULL;
    lxb_dom_node_t *clone = page->reader_root_kind == READER_PAGE_RAW ? NULL
        : browser_engine_resolve_reader_root(page, page->reader_root_kind);
    /* The native root and marker survive leaving Reader. Author CSS can
       even override hidden, so the presence of a box is not proof either. */
    bool active = clone && (page->basic_presentation
        || engine->reader_view_owner == page->instance_id);
    lxb_dom_node_t *root = active ? clone : body;
    lxb_dom_node_t *node = root;
    unsigned ordinal = 0;
    while (node && ++ordinal <= 65536) {
        if (target && target->ordinal == ordinal) {
            PageHeading check = {0};
            return outline_level(node) == target->level && outline_label(node, &check)
                && !strcmp(target->text, check.text) ? node : NULL;
        }
        /* The native extraction root deliberately carries hidden so the
           ordinary page ignores it; presentation CSS reveals it. */
        bool skip = (!active && node == clone) || (node != root && outline_skip(node));
        unsigned level = skip || target ? 0 : outline_level(node);
        if (level) {
            const LayoutNodeBox *box = layout_box_for_node(&page->layout, node);
            if ((box && box->width > 0 && box->height > 0)
                || (!box && page->layout_provisional)) {
                PageHeading row = {.level = level, .ordinal = ordinal,
                                   .y = box ? box->y : -1};
                if (outline_label(node, &row)
                    && !outline_append(engine, &engine->outline, row)) break;
            }
        }
        node = outline_next(root, node, skip);
    }
    if (node && engine->outline) engine->outline->partial = true;
    return NULL;
}

static int outline_header(const LayoutDocument *layout, int y)
{
    int top, bottom;
    controller_page_obstructions(layout, y, layout->viewport.css_width,
                                  layout->viewport.css_height, &top, &bottom);
    return top;
}

const PageOutline *browser_engine_page_outline(BrowserEngine *engine)
{
    if (!engine) return NULL;
    browser_engine_release_outline(engine);
    int y;
    if (engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING) {
        PageOutline *preview = engine->preview_headings;
        if (!preview || !browser_preview_view_live(engine->provisional_view)) return NULL;
        for (unsigned i = 0; i < preview->count; i++)
            if (!outline_append(engine, &engine->outline, preview->rows[i])) break;
        if (engine->outline) engine->outline->partial = true;
        engine->outline_preview = engine->preview_revision;
        y = engine->provisional_scroll_y;
    } else {
        if (!browser_engine_input_ready(engine)) return NULL;
        const NavigationEntry *entry = navigation_current(&engine->navigation);
        if (!entry) return NULL;
        y = entry->scroll_y;
        engine->outline_owner = engine->navigation.page.instance_id;
        engine->outline_generation = engine->navigation.page.document.content_generation;
        outline_walk(engine, NULL);
    }
    PageOutline *list = engine->outline;
    if (!list) return NULL;
    const LayoutDocument *layout = engine->outline_preview
        ? engine->provisional_layout : &engine->navigation.page.layout;
    int64_t top = (int64_t)y + outline_header(layout, y);
    for (unsigned i = 0; i < list->count; i++)
        if (list->rows[i].y >= 0 && list->rows[i].y <= top)
            list->current = i;
    return list;
}

/* A script can replace an entry or prune the Forward list under an open
   menu. Validate the whole resident window, including duplicate URLs. */
static uint64_t history_signature(const NavigationSession *nav)
{
    uint64_t h = nav->page.instance_id;
    for (size_t i = 0; i < nav->history_count; ++i) {
        const NavigationEntry *entry = &nav->history[i];
        h ^= entry->history_document_id;
        h = (h ^ entry->script_history_position) * UINT64_C(1099511628211);
        const char *s = navigation_entry_effective_url(entry);
        if (!s) return 0;
        do h = (h ^ (unsigned char)*s) * UINT64_C(1099511628211); while (*s++);
    }
    return h;
}

const PageOutline *browser_engine_tab_history(BrowserEngine *engine)
{
    if (!engine) return NULL;
    budget_free(ENGINE_MEMORY(engine), engine->tab_history);
    engine->tab_history = NULL;
    engine->page_tools.history = NULL;
    engine->page_tools.history_signature = 0;
    const NavigationSession *nav = &engine->navigation;
    if (browser_engine_navigation_pending(engine) || !navigation_current(nav)
        || nav->history_count < 2) return NULL;
    for (size_t i = 0; i < nav->history_count; i++) {
        const NavigationEntry *entry = &nav->history[i];
        const char *title = entry->title;
        if (!title || !title[0]) title = navigation_entry_effective_url(entry);
        PageHeading row = {.level = 1};
        if (!title) break;
        size_t n = strlen(title);
        if (n >= sizeof(row.text)) {
            n = sizeof(row.text) - 1;
            while (n && ((unsigned char)title[n] & 192) == 128) n--;
        }
        memcpy(row.text, title, n);
        if (!outline_append(engine, &engine->tab_history, row)) break;
    }
    PageOutline *list = engine->tab_history;
    if (list && list->count == nav->history_count) {
        list->current = (unsigned)nav->history_index;
        list->partial = nav->page.earlier || nav->page.later;
        engine->page_tools.history = list;
        engine->page_tools.history_signature = history_signature(nav);
    } else {
        budget_free(ENGINE_MEMORY(engine), engine->tab_history);
        engine->tab_history = NULL;
    }
    return engine->page_tools.history;
}

int browser_engine_history_pick(const BrowserEngine *engine, unsigned row,
                                char *url, size_t capacity, bool *same_document)
{
    if (same_document) *same_document = false;
    if (!engine || !url || !capacity || browser_engine_navigation_pending(engine)) return 0;
    const PageOutline *list = engine->page_tools.history;
    const NavigationSession *nav = &engine->navigation;
    if (!list || row >= list->count || list->count != nav->history_count
        || list->current != nav->history_index || list->current == row
        || engine->page_tools.history_signature != history_signature(nav)) return 0;
    int delta = (int)row - (int)list->current;
    const char *target = history_destination(nav, delta);
    if (!target || !browser_engine_copy_entry_text(url, capacity, target)) return 0;
    if (same_document)
        *same_document = navigation_entry_is_same_document(nav, &nav->history[row]);
    return delta;
}

const PageToolsView *browser_engine_page_tools(BrowserEngine *engine, bool feeds)
{
    if (!engine) return NULL;
    const PageOutline *outline = browser_engine_page_outline(engine);
    engine->page_tools = (PageToolsView){
        .outline = outline, .feeds = feeds ? browser_engine_feed_choices(engine) : NULL
    };
    browser_engine_tab_history(engine);
    return &engine->page_tools;
}

static void remember_reading_jump(BrowserEngine *engine, int before, int after)
{
    const NavigationSession *nav = &engine->navigation;
    if (before == after) return;
    engine->heading_return_owner = nav->page.instance_id;
    engine->heading_return_position = navigation_current(nav)->script_history_position;
    engine->heading_return_y = before;
    engine->heading_return_basic = nav->page.basic_presentation;
    engine->heading_return_reader = engine->reader_view_owner == nav->page.instance_id;
}

bool browser_engine_jump_to_heading(BrowserEngine *engine, unsigned index)
{
    if (!engine || !engine->outline || index >= engine->outline->count) return false;
    PageHeading row = engine->outline->rows[index];
    if (engine->outline_preview) {
        if (!browser_preview_view_live(engine->provisional_view)
            || engine->preview_revision != engine->outline_preview) return false;
        int top = outline_header(engine->provisional_layout, row.y);
        int y = row.y > top ? row.y - top : 0;
        return y == engine->provisional_scroll_y
            || browser_engine_scroll_provisional_by(engine, y - engine->provisional_scroll_y);
    }
    NavigationSession *nav = &engine->navigation;
    if (!browser_engine_input_ready(engine)
        || engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING
        || engine->outline_owner != nav->page.instance_id
        || engine->outline_generation != nav->page.document.content_generation) return false;
    browser_engine_cancel_idle_work(engine);
    lxb_dom_node_t *target = outline_walk(engine, &row);
    if (target && nav->page.layout_provisional) {
        (void)navigation_complete_layout_through(nav, target);
        target = outline_walk(engine, &row);
    }
    const LayoutNodeBox *box = target ? layout_box_for_node(&nav->page.layout, target) : NULL;
    const NavigationEntry *entry = navigation_current(nav);
    if (!box || box->height <= 0 || !entry) return false;
    int old = entry->scroll_y;
    int max = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    int top = outline_header(&nav->page.layout, box->y);
    int y = box->y > top ? box->y - top : 0;
    if (y > max) y = max;
    if (!navigation_set_scroll(nav, y)) return false;
    navigation_note_layout_jump(nav, target);
    remember_reading_jump(engine, old, y);
    return browser_engine_finish_input(engine, true);
}

ReadingPosition browser_engine_reading_position(const BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine) || browser_engine_navigation_pending(engine))
        return (ReadingPosition){0};
    const NavigationSession *nav = &engine->navigation;
    const NavigationEntry *entry = navigation_current(nav);
    const char *url = navigation_active_document_url(nav);
    if (!entry || !navigation_entry_is_same_document(nav, entry) || entry->feed_view
        || !url || browser_internal_url(url)
        || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)))
        return (ReadingPosition){0};
    unsigned mode = nav->page.basic_presentation ? 1 :
        engine->reader_view_owner == nav->page.instance_id ? 2 : 0;
    uint64_t key = UINT64_C(14695981039346656037) ^ mode;
    for (size_t i = 0; i < NAVIGATION_URL_LIMIT && url[i] && url[i] != '#'; ++i)
        key = (key ^ (unsigned char)url[i]) * UINT64_C(1099511628211);
    int max = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    return (ReadingPosition){key, entry->scroll_y, nav->page.layout_provisional ? 0 : max};
}

bool browser_engine_resume_reading(BrowserEngine *engine, ReadingPosition saved)
{
    if (!saved.key || saved.y <= 0 || saved.maximum <= saved.y
        || browser_engine_reading_position(engine).key != saved.key) return false;
    browser_engine_cancel_idle_work(engine);
    NavigationSession *nav = &engine->navigation;
    if (nav->page.layout_provisional && !navigation_complete_layout_sync(nav)) return false;
    ReadingPosition now = browser_engine_reading_position(engine);
    if (now.key != saved.key || now.maximum <= 0) return false;
    int y = (int)(((int64_t)saved.y * now.maximum + saved.maximum / 2) / saved.maximum);
    if (!navigation_set_scroll(nav, y)) return false;
    remember_reading_jump(engine, now.y, y);
    return browser_engine_finish_input(engine, true);
}

bool browser_engine_outline_can_back(const BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine) || !engine->heading_return_owner
        || engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING) return false;
    const NavigationEntry *entry = navigation_current(&engine->navigation);
    return entry && engine->heading_return_owner == engine->navigation.page.instance_id
        && engine->heading_return_position == entry->script_history_position
        && engine->heading_return_reader == (engine->reader_view_owner == engine->heading_return_owner)
        && engine->heading_return_basic == engine->navigation.page.basic_presentation;
}

bool browser_engine_outline_back(BrowserEngine *engine)
{
    if (!browser_engine_outline_can_back(engine)) return false;
    engine->heading_return_owner = 0;
    return browser_engine_finish_input(engine,
        navigation_set_scroll(&engine->navigation, engine->heading_return_y));
}

void browser_engine_set_image_policy(BrowserEngine *engine,
    bool (*automatic)(const void *, const char *), const void *context)
{
    if (!engine) return;
    ENGINE_SESSION(engine)->automatic_images = automatic;
    ENGINE_SESSION(engine)->image_policy_context = context;
}

bool browser_engine_images_on_demand(const BrowserEngine *engine)
{
    return browser_engine_input_ready(engine) && !engine->navigation.page.images.load_requested
        && ENGINE_SESSION(engine)->automatic_images && !ENGINE_SESSION(engine)->automatic_images(
            ENGINE_SESSION(engine)->image_policy_context, engine->navigation.page.document_url);
}

bool browser_engine_load_page_images(BrowserEngine *engine)
{
    if (!browser_engine_input_ready(engine)
        || engine->navigation_work.status == BROWSER_NAVIGATION_JOB_PENDING) return false;
    NavigationPage *page = &engine->navigation.page;
    page->images.load_requested = ENGINE_SESSION(engine)->automatic_images
        && !ENGINE_SESSION(engine)->automatic_images(ENGINE_SESSION(engine)->image_policy_context,
                                              page->document_url);
    page->viewport_images_pending = true;
    page->viewport_images_moved = true;
    page->image_reveal_look = true;
    return true;
}

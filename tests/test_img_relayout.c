/* One image changing on a large page costs work proportional to that image:
   no document walk, no table rebuild, no cascade reset, and one relayout for
   several changes arriving together. Each shortcut keeps its slow path: a box
   that can change is laid out, a revealed or newly styled image is found. */
#include "tilefinch/budget.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/layout.h"
#include "tilefinch/navigation.h"
#include "tilefinch/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIB (1024u * 1024u)
#define GIF "data:image/gif;base64," \
    "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw=="
/* The same pixels at another address. */
#define GIF_AT(n) "data:image/gif;v=" #n ";base64," \
    "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw=="
#define BROKEN "data:image/gif;base64,AAAA"
/* A document walk visits every element below; these pages have thousands. */
#define LOCAL_VISITS 200u

#define CHECK(condition) do {                                              \
    if (!(condition)) {                                                    \
        fprintf(stderr, "CHECK failed at %s:%d: %s\n",                    \
                __FILE__, __LINE__, #condition);                           \
        return false;                                                      \
    }                                                                      \
} while (0)

static Budget budget;
static NavigationSession navigation;
static char html[1024 * 1024];

/* The browser's own rules (ad hiding, font choice) on the next page. */
static const char *page_user_css;

static bool open_page(const char *head, const char *body, size_t filler,
                      const char *tail)
{
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{display:block;height:1px}"
        "%s</style><body>%s", head, body);
    for (size_t i = 0; i < filler && used + 16u < sizeof(html); i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used, "<b></b> ");
    used += (size_t) snprintf(html + used, sizeof(html) - used, "%s", tail);
    if (used + 1u >= sizeof(html) || !navigation_init(&navigation, &budget, 2))
        return false;
    if (page_user_css != NULL
        && !navigation_set_user_css(&navigation, page_user_css,
                                    strlen(page_user_css))) return false;
    /* These count relayouts; how long one took must not change their kind. */
    navigation.relayout_preview_threshold_us = UINT64_MAX;
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024,
        64, 64 * 1024, 32 * 1024, 64 * 1024, 1000);
    uint64_t generation = navigation_begin(&navigation);
    return navigation_commit_html(
               &navigation, generation, "https://img-relayout.test/", html,
               used, 480, NULL, NULL, true)
        && navigation_complete_layout_sync(&navigation);
}

static bool evaluate(const char *script)
{
    return script_runtime_evaluate_diagnostic(
        navigation.page.runtime, script, "<img-relayout>",
        &navigation.page.script_result);
}

/* Runs the script and the relayout it asks for. */
static bool step(const char *script)
{
    return evaluate(script)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && navigation_complete_layout_sync(&navigation);
}

static size_t image_visits(void)
{
    const ExternalImageStats *stats = &navigation.page.images.stats;
    return stats->node_style_cache_hits + stats->node_style_cache_misses;
}

static lxb_dom_node_t *find_id_below(lxb_dom_node_t *node, const char *id)
{
    for (lxb_dom_node_t *at = node; at != NULL; at = at->next) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            size_t length = 0;
            const lxb_char_t *value = lxb_dom_element_id(
                lxb_dom_interface_element(at), &length);
            if (value != NULL && strlen(id) == length
                && memcmp(value, id, length) == 0) return at;
        }
        lxb_dom_node_t *found = find_id_below(at->first_child, id);
        if (found != NULL) return found;
    }
    return NULL;
}

static lxb_dom_node_t *by_id(const char *id)
{
    return find_id_below(
        lxb_dom_interface_node(navigation.page.document.html), id);
}

static bool close_page(void)
{
    navigation_destroy(&navigation);
    return budget.current == 0;
}

/* An image with no entry yet is examined by itself. */
static bool test_new_source_examines_one_image(void)
{
    CHECK(open_page("", "<img id=late width=8 height=8>", 3000, ""));
    size_t visits = image_visits();
    CHECK(step("document.getElementById('late').src='" GIF "'"));
    CHECK(images_find_node(&navigation.page.images, by_id("late")) != NULL);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    return close_page();
}

/* The refresh still follows an ancestor's change to a revealed image. */
static bool test_revealed_image_is_found(void)
{
    CHECK(open_page(".off{display:none}",
                    "<div id=box class=off><img id=hid src='" GIF "'></div>",
                    2000, ""));
    CHECK(images_find_node(&navigation.page.images, by_id("hid")) == NULL);
    size_t visits = image_visits();
    CHECK(step("document.getElementById('box').className=''"));
    CHECK(images_find_node(&navigation.page.images, by_id("hid")) != NULL);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    return close_page();
}

/* One that failed stays failed until its source changes. */
static bool test_failed_image_waits_for_new_source(void)
{
    CHECK(open_page(".on{display:block}",
                    "<div id=box><img id=bad src='" BROKEN "'></div>",
                    2000, ""));
    lxb_dom_node_t *bad = by_id("bad");
    CHECK(images_find_node(&navigation.page.images, bad) == NULL);
    CHECK(images_node_failed(&navigation.page.images, bad));
    size_t visits = image_visits();
    CHECK(step("document.getElementById('box').className='on'"));
    CHECK(image_visits() == visits);
    CHECK(step("document.getElementById('bad').src='" GIF "'"));
    CHECK(images_find_node(&navigation.page.images, bad) != NULL);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    return close_page();
}

/* Nor does a rebuild of the whole table ask for it again; the page setting
   the same source again does. */
static bool test_rebuild_leaves_failed_image(void)
{
    CHECK(open_page("", "<img id=bad src='" BROKEN "'><img id=good src='" GIF
                    "'>", 3000, ""));
    const ImageResources *images = &navigation.page.images;
    lxb_dom_node_t *bad = by_id("bad");
    CHECK(images_node_failed(images, bad));
    navigation.style_rebuild_required = true;
    CHECK(step("document.body.className='on'"));
    CHECK(images_node_failed(images, bad));
    CHECK(images_find_node(images, by_id("good")) != NULL);
    CHECK(images->stats.unsupported == 0 && images->stats.failed == 1);
    navigation.style_rebuild_required = true;
    CHECK(step("document.getElementById('bad').src='" BROKEN "'"));
    CHECK(images_node_failed(images, bad));
    CHECK(images->stats.unsupported == 1);
    return close_page();
}

/* Insertions are walked by themselves, CSS images in them included, and a
   hidden parent still hides what is put in it. */
static bool test_inserted_subtrees_are_walked(void)
{
    CHECK(open_page(".art{height:9px;background-image:url('" GIF "')}"
                    "#hide{display:none}",
                    "<div id=host></div><div id=hide></div>", 3000, ""));
    size_t visits = image_visits();
    CHECK(step("(()=>{const d=document.createElement('div');"
               "d.innerHTML='<p id=art class=art></p><img id=put src=\"" GIF
               "\">';document.getElementById('host').append(d);"
               "const h=document.createElement('img');h.id='no';h.src='" GIF
               "';document.getElementById('hide').append(h)})()"));
    CHECK(images_find_background_node(&navigation.page.images, by_id("art"))
          != NULL);
    CHECK(images_find_node(&navigation.page.images, by_id("put")) != NULL);
    CHECK(images_find_node(&navigation.page.images, by_id("no")) == NULL);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    return close_page();
}

/* An insertion also moves what selectors see outside the inserted subtree: the
   siblings around it, and through :has() the elements above it. */
static bool test_insertion_styles_relatives(void)
{
    CHECK(open_page(".a+.b,.a~.far{height:9px;background-image:url('" GIF "')}"
                    "u:not(:last-child){display:block;height:9px;"
                    "background-image:url('" GIF_AT(2) "')}",
                    "<div id=host><p id=b class=b></p><p id=f class=far></p>"
                    "</div><div id=list><u id=u></u></div>", 3000, ""));
    CHECK(images_find_background_node(&navigation.page.images, by_id("b"))
          == NULL);
    size_t visits = image_visits();
    CHECK(step("document.getElementById('b').insertAdjacentElement("
               "'beforebegin',(()=>{const d=document.createElement('div');"
               "d.className='a';d.innerHTML='<img src=\"" GIF_AT(3) "\">';"
               "return d})())"));
    CHECK(images_find_background_node(&navigation.page.images, by_id("b"))
          != NULL);
    CHECK(images_find_background_node(&navigation.page.images, by_id("f"))
          != NULL);
    CHECK(step("document.getElementById('list').append((()=>{"
               "const d=document.createElement('div');"
               "d.innerHTML='<img src=\"" GIF_AT(4) "\">';return d})())"));
    CHECK(images_find_background_node(&navigation.page.images, by_id("u"))
          != NULL);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    CHECK(close_page());
    CHECK(open_page(".w:has(.x){height:9px;background-image:url('" GIF "')}",
                    "<div id=w class=w></div>", 10, ""));
    CHECK(step("document.getElementById('w').append((()=>{"
               "const d=document.createElement('div');d.className='x';"
               "d.innerHTML='<img src=\"" GIF_AT(3) "\">';return d})())"));
    CHECK(images_find_background_node(&navigation.page.images, by_id("w"))
          != NULL);
    return close_page();
}

/* A sheet that arrives can style anything, so that one still walks it all. */
static bool test_new_sheet_still_walks_document(void)
{
    CHECK(open_page("", "<p id=far class=far style='height:9px'></p>", 500,
                    ""));
    CHECK(step("(()=>{const s=document.createElement('style');s.textContent="
               "\".far{background-image:url('" GIF "')}\";"
               "document.head.append(s)})()"));
    CHECK(images_find_background_node(&navigation.page.images, by_id("far"))
          != NULL);
    return close_page();
}

/* Moving or sizing a box above many images leaves the image table alone. A
   style that hid or shows them is not geometry, in either direction. */
static bool test_geometry_write_keeps_table(void)
{
    enum { IMAGES = 300 };
    static char body[64 * 1024];
    size_t used = (size_t) snprintf(body, sizeof(body),
                                    "<div id=top><img id=in src='" GIF "'>");
    for (unsigned i = 0; i < IMAGES; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used,
            "<svg width=4 height=4><path d='M0 0h4v4H0z'/></svg>");
    snprintf(body + used, sizeof(body) - used, "</div>");
    CHECK(open_page("", body, 10, ""));
    size_t rebuilds = navigation.performance.mutation_image_rebuilds;
    size_t scans = navigation.performance.mutation_image_resource_scans;
    CHECK(step("document.getElementById('top').setAttribute('style',"
               "'height:900px;margin-top:2px;left:0')"));
    CHECK(navigation.performance.mutation_image_rebuilds == rebuilds);
    CHECK(navigation.performance.mutation_image_resource_scans == scans);
    CHECK(step("document.getElementById('top').style.minHeight='901px'"));
    CHECK(navigation.performance.mutation_image_rebuilds == rebuilds);
    CHECK(navigation.performance.mutation_image_resource_scans == scans);
    /* Hide, and show again through a geometry-only value: the old text is
       what makes this one count. */
    CHECK(step("document.getElementById('top').setAttribute('style',"
               "'display:none')"));
    CHECK(step("document.getElementById('in').src='" GIF_AT(2) "'"));
    CHECK(step("document.getElementById('top').setAttribute('style',"
               "'height:900px')"));
    CHECK(navigation.performance.mutation_image_rebuilds
              + navigation.performance.mutation_image_resource_scans
          > rebuilds + scans);
    CHECK(images_find_node(&navigation.page.images, by_id("in")) != NULL);
    return close_page();
}

/* A sheet adopted by one more root restyles that root, not the page, even
   past the old order-walk limit (16384 nodes refused style append). */
static bool test_adoption_keeps_other_styles(void)
{
    static char comments[8 * 12000 + 1];
    for (size_t i = 0; i < 12000; i++) memcpy(comments + i * 8, "<!-- -->", 8);
    CHECK(open_page("", "<x-host id=one></x-host><x-host id=two></x-host>",
                    3000, comments));
    CHECK(navigation.page.document.node_count > 16384u);
    CHECK(step("(()=>{const sheet=new CSSStyleSheet();"
               "sheet.replaceSync('.shared{color:#0000ff}');"
               "globalThis.sharedSheet=sheet;"
               "const r=document.getElementById('one')"
               ".attachShadow({mode:'open'});"
               "r.innerHTML='<p class=shared>one</p>';"
               "r.adoptedStyleSheets=[sheet]})()"));
    LayoutReuseStats before = {0}, after = {0};
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    CHECK(step("(()=>{const r=document.getElementById('two')"
               ".attachShadow({mode:'open'});"
               "r.innerHTML='<p class=shared>two</p>';"
               "r.adoptedStyleSheets=[sharedSheet]})()"));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    CHECK(after.full_resets == before.full_resets);
    CHECK(after.style_misses - before.style_misses < 1000u);
    return close_page();
}

/* The image layers a sheet adopted mid-turn gives an element. */
static size_t image_layers(void)
{
    size_t count = 0;
    for (size_t i = 0; i < navigation.page.layout.count; i++)
        if (navigation.page.layout.commands[i].type == DRAW_IMAGE
            && navigation.page.layout.commands[i].image != NULL) count++;
    return count;
}

/* A sheet a shadow root adopts, read in the same turn, gives an element a
   background image: the read installs the sheet (so it sees 8px), and the
   relayout still finds and loads the image, as it does when nothing read
   in between. */
static bool test_read_sheet_still_finds_images(void)
{
    static const char change[] =
        "const s=new CSSStyleSheet();s.replaceSync('.pic{display:block;"
        "width:8px;height:8px;background-image:url(" GIF ")}');"
        "const r=document.getElementById('host').attachShadow({mode:'open'});"
        "r.innerHTML='<i class=pic></i>';r.adoptedStyleSheets=[s];";
    size_t layers[2] = {0}, tracked[2] = {0};
    for (int read = 0; read < 2; read++) {
        CHECK(open_page("", "<div id=host></div>", 1000, ""));
        size_t before = image_layers();
        size_t read_appends = navigation.performance.mutation_style_read_appends;
        char script[1024];
        snprintf(script, sizeof(script), "%s%s", change,
                 read ? "globalThis.pocSummary=String("
                        "r.querySelector('.pic').offsetHeight)" : "");
        CHECK(step(script));
        CHECK(navigation.performance.mutation_style_read_appends
              == read_appends + (size_t) read);
        if (read)
            CHECK(strcmp(navigation.page.script_result.summary, "8") == 0);
        layers[read] = image_layers() - before;
        tracked[read] = navigation.page.images.count;
        CHECK(close_page());
    }
    if (layers[0] != layers[1] || tracked[0] != tracked[1] || layers[0] == 0)
        fprintf(stderr, "read sheet images: layers=%zu/%zu tracked=%zu/%zu\n",
                layers[0], layers[1], tracked[0], tracked[1]);
    CHECK(layers[0] == 1 && layers[1] == 1 && tracked[0] == tracked[1]);
    return true;
}

static uint32_t text_color(const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; i < navigation.page.layout.count; i++) {
        const DrawCommand *command = &navigation.page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text_length == length
            && memcmp(command->text, text, length) == 0) return command->color;
    }
    return UINT32_MAX;
}

static uint64_t layout_digest(void)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < navigation.page.layout.count; i++) {
        const DrawCommand *command = &navigation.page.layout.commands[i];
        int64_t fields[] = {
            command->type, command->x, command->y, command->width,
            command->height, (int64_t) command->color,
            command->type == DRAW_IMAGE && command->image != NULL
        };
        const unsigned char *bytes = (const unsigned char *) fields;
        for (size_t b = 0; b < sizeof(fields); b++)
            hash = (hash ^ bytes[b]) * UINT64_C(1099511628211);
    }
    return hash;
}

/* A whole-sheet rebuild of the same DOM draws what the in-place change
   drew, with the same image table. */
static bool matches_rebuild(void)
{
    uint64_t changed = layout_digest();
    size_t images = navigation.page.images.count;
    size_t full = navigation.performance.full_relayouts;
    navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&navigation)
          && navigation_complete_layout_sync(&navigation));
    CHECK(navigation.performance.full_relayouts == full + 1);
    CHECK(navigation.page.images.count == images);
    CHECK(layout_digest() == changed);
    return true;
}

/* One turn removes image elements in ways the journal records only as
   "replaced" (innerHTML), and inserts a <style>. The sheet change is
   appended in place and the image table rebuilt alone (no whole-sheet
   rebuild), as a rebuild of the same DOM would leave both. With `adopted`
   the turn also drops a constructed sheet the page sheet holds; with
   `read` a style read in the turn tries to install the change first. */
static bool unaccounted_images_case(bool adopted, bool read)
{
    CHECK(open_page("",
                    "<div id=box><img id=gone src='" GIF "'></div>"
                    "<div id=list><i><img id=drop src='" GIF_AT(2) "'></i></div>"
                    "<img id=stay src='" GIF_AT(3) "'>"
                    "<p id=pa>Alpha</p><p id=probe>Probe</p>", 200, ""));
    if (adopted) {
        CHECK(step("globalThis.a=new CSSStyleSheet();"
                   "a.replaceSync('#pa{color:#111111}');"
                   "globalThis.b=new CSSStyleSheet();"
                   "b.replaceSync('#probe{height:12px}');"
                   "document.adoptedStyleSheets=[a,b]"));
        CHECK(text_color("Alpha") == 0x111111);
    }
    CHECK(navigation.page.images.count == 3);
    size_t full = navigation.performance.full_relayouts;
    size_t appends = navigation.performance.mutation_style_appends;
    size_t read_appends = navigation.performance.mutation_style_read_appends;
    size_t rebuilds = navigation.performance.mutation_image_rebuilds;
    char script[1024];
    snprintf(script, sizeof(script),
             "(()=>{%sdocument.getElementById('box').innerHTML="
             "'<p id=fresh>Fresh</p>';"
             "document.getElementById('list').innerHTML='';"
             "const s=document.createElement('style');"
             "s.textContent='#probe{color:#123456}';"
             "document.head.append(s);%s})()",
             adopted ? "document.adoptedStyleSheets=[b];" : "",
             read ? "globalThis.pocSummary=getComputedStyle("
                    "document.getElementById('fresh')).display;" : "");
    CHECK(step(script));
    if (full != navigation.performance.full_relayouts
        || appends + 1 != navigation.performance.mutation_style_appends)
        fprintf(stderr, "unaccounted images (adopted=%d read=%d): "
                "full=%zu->%zu appends=%zu->%zu\n", (int) adopted, (int) read,
                full, navigation.performance.full_relayouts, appends,
                navigation.performance.mutation_style_appends);
    CHECK(navigation.performance.full_relayouts == full);
    CHECK(navigation.performance.mutation_style_appends == appends + 1);
    /* A script read cannot rebuild the image table: it leaves the change
       to the relayout. */
    CHECK(navigation.performance.mutation_style_read_appends == read_appends);
    CHECK(navigation.performance.mutation_image_rebuilds == rebuilds + 1);
    CHECK(navigation.page.images.count == 1);
    CHECK(images_find_node(&navigation.page.images, by_id("stay")) != NULL);
    CHECK(text_color("Probe") == 0x123456);
    if (adopted) CHECK(text_color("Alpha") != 0x111111);
    CHECK(matches_rebuild());
    return close_page();
}

static bool test_unaccounted_images_rebuild_table(void)
{
    return unaccounted_images_case(false, false);
}

static bool test_unaccounted_images_with_dropped_sheet(void)
{
    return unaccounted_images_case(true, false);
}

static bool test_unaccounted_images_after_read(void)
{
    return unaccounted_images_case(false, true);
}

/* The read refuses before it takes the dropped sheet out: a read that left
   the sheet changed would leave the relayout a sheet it cannot append to. */
static bool test_unaccounted_images_after_read_dropped_sheet(void)
{
    return unaccounted_images_case(true, true);
}

/* Fills the page with `count` <style> elements, for a sheet near the most
   sources it records. */
static const char *many_styles(size_t count)
{
    static char styles[12288];
    size_t used = 0;
    for (size_t i = 0; i < count && used + 32u < sizeof(styles); i++)
        used += (size_t) snprintf(styles + used, sizeof(styles) - used,
                                  "<style>.m%zu{top:0}</style>", i);
    return styles;
}

/* What one script adds so that the append gives up part way: more <style>
   elements than the sheet can record beside the sources that stay. */
#define OVERFLOW_STYLES \
    "globalThis.over=[];for(let i=0;i<6;i++){const s=document.createElement('style');" \
    "s.textContent='.o'+i+'{top:0}';document.head.append(s);" \
    "over.push(s)}"

/* A read in the turn installs an inserted <style>. Then the turn drops an
   adopted sheet and inserts more <style> elements than the sheet can
   record. The relayout's own append takes the adopted source out, then
   refuses: it failed part way, so the whole sheet is rebuilt, not kept as
   the read installed it. */
static bool test_read_then_part_way_append_rebuilds(void)
{
    static char body[16384];
    snprintf(body, sizeof(body), "<p id=pa>Alpha</p><p id=probe>Probe</p>"
             "<div id=host></div><style>#pa{color:#222222}</style>%s",
             many_styles(STYLE_SOURCE_NODE_LIMIT - 6u));
    CHECK(open_page("", body, 10, ""));
    CHECK(step("globalThis.a=new CSSStyleSheet();"
               "a.replaceSync('#probe{height:12px}');"
               "document.adoptedStyleSheets=[a];"
               "globalThis.x=new CSSStyleSheet();"
               "x.replaceSync('p{color:#333333}');"
               "const r=document.getElementById('host')"
               ".attachShadow({mode:'open'});"
               "r.innerHTML='<p>Shadow</p>';r.adoptedStyleSheets=[x]"));
    CHECK(text_color("Alpha") == 0x222222);
    CHECK(text_color("Shadow") == 0x333333);
    size_t full = navigation.performance.full_relayouts;
    size_t read_appends = navigation.performance.mutation_style_read_appends;
    size_t fallbacks = navigation.performance.mutation_style_append_fallbacks;
    CHECK(step("const s=document.createElement('style');"
               "s.textContent='#probe{color:#123456}';"
               "document.body.append(s);"
               "globalThis.pocSummary=getComputedStyle("
               "document.getElementById('probe')).color;"
               "document.getElementById('host').remove();"
               OVERFLOW_STYLES));
    if (navigation.performance.full_relayouts != full + 1
        || navigation.performance.mutation_style_read_appends
               != read_appends + 1
        || navigation.performance.mutation_style_append_fallbacks
               != fallbacks + 1)
        fprintf(stderr, "read then part-way append: full=%zu->%zu "
                "read appends=%zu->%zu fallbacks=%zu->%zu\n", full,
                navigation.performance.full_relayouts, read_appends,
                navigation.performance.mutation_style_read_appends, fallbacks,
                navigation.performance.mutation_style_append_fallbacks);
    CHECK(navigation.performance.mutation_style_read_appends
          == read_appends + 1);
    CHECK(navigation.performance.mutation_style_append_fallbacks
          == fallbacks + 1);
    CHECK(navigation.performance.full_relayouts == full + 1);
    CHECK(!navigation.style_rebuild_required);
    CHECK(text_color("Probe") == 0x123456);
    CHECK(text_color("Alpha") == 0x222222);
    CHECK(text_color("Shadow") == UINT32_MAX);
    CHECK(matches_rebuild());
    return close_page();
}

/* A read installs a sheet change by the in-place append. When that append
   takes an adopted source out and then gives up (here the same turn inserts
   more <style> elements than the sheet can record), the sources that remain have moved down a
   place in the adopted tier. The read still answers in that turn: each
   root's rules must be the ones it adopts, not its neighbour's. */
static bool test_read_after_part_way_append_keeps_scopes(void)
{
    static char body[16384];
    snprintf(body, sizeof(body), "<div id=h0></div><div id=h1></div>"
             "<p id=light>Light</p>%s",
             many_styles(STYLE_SOURCE_NODE_LIMIT - 6u));
    CHECK(open_page("", body, 10, ""));
    CHECK(step("globalThis.s0=new CSSStyleSheet();"
               "s0.replaceSync('p{color:#aa0000}');"
               "globalThis.s1=new CSSStyleSheet();"
               "s1.replaceSync('p{color:#0000aa}');"
               "globalThis.r0=document.getElementById('h0')"
               ".attachShadow({mode:'open'});"
               "r0.innerHTML='<p>Zero</p>';r0.adoptedStyleSheets=[s0];"
               "globalThis.r1=document.getElementById('h1')"
               ".attachShadow({mode:'open'});"
               "r1.innerHTML='<p>One</p>';r1.adoptedStyleSheets=[s1]"));
    CHECK(text_color("Zero") == 0xaa0000);
    CHECK(text_color("One") == 0x0000aa);
    size_t fallbacks = navigation.performance.mutation_style_append_fallbacks;
    CHECK(step(OVERFLOW_STYLES
               "r0.adoptedStyleSheets=[];"
               "const c=(n)=>getComputedStyle(n).color;"
               "globalThis.pocSummary=[c(r0.querySelector('p')),"
               "c(r1.querySelector('p')),"
               "c(document.getElementById('light'))].join('|');"
               /* The rebuild has room for the sheet that stays adopted. */
               "over.forEach(s=>s.remove())"));
    if (navigation.performance.mutation_style_append_fallbacks
            != fallbacks + 1
        || strcmp(navigation.page.script_result.summary,
                  "rgb(0, 0, 0)|rgb(0, 0, 170)|rgb(0, 0, 0)") != 0)
        fprintf(stderr, "read after part-way append: fallbacks=%zu->%zu "
                "colors=%s\n", fallbacks,
                navigation.performance.mutation_style_append_fallbacks,
                navigation.page.script_result.summary);
    /* The route under test: the append removed a source and then gave up. */
    CHECK(navigation.performance.mutation_style_append_fallbacks
          == fallbacks + 1);
    CHECK(strcmp(navigation.page.script_result.summary,
                 "rgb(0, 0, 0)|rgb(0, 0, 170)|rgb(0, 0, 0)") == 0);
    CHECK(!navigation.style_rebuild_required);
    CHECK(text_color("Zero") == 0x000000);
    CHECK(text_color("One") == 0x0000aa);
    CHECK(text_color("Light") == 0x000000);
    CHECK(matches_rebuild());
    return close_page();
}

/* A <style> that leaves, is replaced, changes or is switched off takes its
   rules out of the sheet in place: a read in that turn no longer sees them,
   the relayout does not rebuild the sheet, and the page is drawn as a
   rebuild draws it. */
static bool test_style_leaves_in_place(void)
{
    static const struct { const char *name, *change, *color; } cases[] = {
        {"removed", "t.remove()", "rgb(9, 9, 9)"},
        {"container removed", "w.remove()", "rgb(9, 9, 9)"},
        {"container emptied", "w.innerHTML=''", "rgb(9, 9, 9)"},
        {"container text", "w.textContent='x'", "rgb(9, 9, 9)"},
        {"replaced", "w.innerHTML='<style>#t{color:rgb(4,5,6)}</style>'",
         "rgb(4, 5, 6)"},
        {"text", "t.textContent='#t{color:rgb(4,5,6)}'", "rgb(4, 5, 6)"},
        {"media", "t.media='print'", "rgb(9, 9, 9)"},
        {"disabled", "t.sheet.disabled=true", "rgb(9, 9, 9)"},
        {"rule", "t.sheet.deleteRule(0)", "rgb(1, 2, 3)"},
        {"moved first", "document.head.prepend(t)", "rgb(9, 9, 9)"},
        {"two", "t.remove();u.remove()", "rgb(0, 0, 0)"},
        {"shadow", "r.querySelector('style').remove()", "rgb(1, 2, 3)"},
        {"shadow replaced", "r.innerHTML='<b style=\"height:4px\"></b>'",
         "rgb(1, 2, 3)"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (int read = 0; read < 2; read++) {
            CHECK(open_page("",
                "<style id=u>:root{--c:rgb(9,9,9)}#t{color:var(--c)}</style>"
                "<div id=w><style id=s>:root{--c:rgb(1,2,3)}"
                "#t{color:rgb(1,2,3)}#t{height:22px}</style></div>"
                "<div id=t>Text</div><div id=h></div><p id=after>After</p>",
                20, "<style>#after{color:rgb(7,7,7)}</style>"));
            CHECK(step("globalThis.w=document.getElementById('w');"
                       "globalThis.t=document.getElementById('s');"
                       "globalThis.u=document.getElementById('u');"
                       "globalThis.r=document.getElementById('h')"
                       ".attachShadow({mode:'open'});"
                       "r.innerHTML='<style>b{height:9px}</style><b></b>'"));
            CHECK(text_color("After") == 0x070707);
            size_t full = navigation.performance.full_relayouts;
            char script[512];
            snprintf(script, sizeof(script), "%s;%s", cases[i].change,
                     read ? "globalThis.pocSummary=getComputedStyle("
                            "document.getElementById('t')).color" : "");
            CHECK(step(script));
            bool seen = !read || strcmp(navigation.page.script_result.summary,
                                        cases[i].color) == 0;
            bool in_place = navigation.performance.full_relayouts == full;
            if (!seen || !in_place)
                fprintf(stderr, "style leaves (%s, read=%d): %s full=%zu->%zu\n",
                        cases[i].name, read,
                        navigation.page.script_result.summary, full,
                        navigation.performance.full_relayouts);
            CHECK(seen && in_place);
            CHECK(text_color("After") == 0x070707);
            CHECK(matches_rebuild());
            CHECK(close_page());
        }
    }
    return true;
}

/* Frameworks write a style element again with the text it had. The sheet, and
   the images its rules found, are not taken apart for it. */
static bool test_rewritten_style_kept(void)
{
    for (int read = 0; read < 2; read++) {
        CHECK(open_page("",
            "<style id=s>#t{height:20px;background-image:url(" GIF ")}</style>"
            "<div id=t>Text</div><p id=after>After</p>", 20, ""));
        size_t full = navigation.performance.full_relayouts;
        size_t appends = navigation.performance.mutation_style_appends;
        CHECK(step(read
            ? "var s=document.getElementById('s');s.textContent=s.textContent;"
              "getComputedStyle(document.getElementById('t')).height"
            : "var s=document.getElementById('s');"
              "s.textContent=s.textContent"));
        CHECK(navigation.performance.full_relayouts == full);
        CHECK(navigation.performance.mutation_style_appends == appends);
        CHECK(matches_rebuild());
        CHECK(close_page());
    }
    return true;
}

/* The user rules follow the styles the page was built with and precede one
   added later. Whichever leaves, they stay. */
static bool test_user_rules_outlive_styles(void)
{
    static const char *const changes[] = {
        "s.remove()", "s.textContent='#t{color:rgb(4,5,6)}'", "l.remove()",
        "s.remove();l.remove()", "f.remove();s.remove()"
    };
    page_user_css = "#ad{display:none!important}#after{color:rgb(8,8,8)!important}";
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
        CHECK(open_page("", "<style id=f>#t{height:20px}</style>"
            "<style id=s>#t{color:rgb(1,2,3)}#ad{height:50px}</style>"
            "<div id=t>Text</div><div id=ad>Advert</div>"
            "<p id=after>After</p>", 20, ""));
        CHECK(step("globalThis.f=document.getElementById('f');"
                   "globalThis.s=document.getElementById('s');"
                   "globalThis.l=document.createElement('style');"
                   "l.textContent='#t{width:90px}';"
                   "document.body.appendChild(l)"));
        size_t full = navigation.performance.full_relayouts;
        CHECK(step(changes[i]));
        CHECK(navigation.performance.full_relayouts == full);
        CHECK(text_color("After") == 0x080808);
        CHECK(text_color("Advert") == UINT32_MAX);
        CHECK(matches_rebuild());
        CHECK(close_page());
    }
    page_user_css = NULL;
    return true;
}

/* A <style> replaced by a new element with the same text, while the page
   loads or later, alone or among more changes than the journal holds: the
   sheet then follows the new one, so a later insertion keeps its rules. */
static bool test_equal_style_replacement(void)
{
    static const char *const changes[] = {
        "const n=document.createElement('style');n.id='s';"
        "n.textContent=s.textContent;s.replaceWith(n)",
        "w.innerHTML=w.innerHTML",
    };
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
        for (int when = 0; when < 3; when++) {
        char script[512], tail[640];
        snprintf(script, sizeof(script), "{const w=document.head,"
                 "s=document.getElementById('s');%s;%s}", changes[i],
                 when != 2 ? "" : "for(let i=0;i<900;i++)document.body.append("
                                  "document.createElement('b'))");
        snprintf(tail, sizeof(tail), "<script>%s</script>",
                 when == 0 ? script : "");
        CHECK(open_page("</style><style id=s>#t{color:rgb(1,2,3)}",
                        "<p id=t>Text</p><p id=u>Other</p>", 10, tail));
        CHECK(when == 0 || step(script));
        CHECK(text_color("Text") == 0x010203);
        CHECK(step("{const s=document.createElement('style');"
                   "s.textContent='#u{color:rgb(4,5,6)}';"
                   "document.head.append(s)}"));
        CHECK(text_color("Other") == 0x040506);
        CHECK(text_color("Text") == 0x010203);
        CHECK(matches_rebuild());
        CHECK(close_page());
        }
    }
    return true;
}

static bool animated(const char *opacity)
{
    return evaluate("pocSummary=getComputedStyle("
                    "document.getElementById('t')).opacity")
        && strcmp(navigation.page.script_result.summary, opacity) == 0;
}

/* The keyframes and animation rules of a <style> that leaves no longer
   animate anything. */
static bool test_motion_leaves_with_style(void)
{
    CHECK(open_page("", "<style id=k>@keyframes g{to{opacity:.5}}</style>"
                    "<style id=a>#t{animation:g 9s}</style>"
                    "<style id=h>@keyframes h{to{opacity:.4}}</style>"
                    "<p id=t>Text</p>", 10, ""));
    const Stylesheet *sheet = &navigation.page.stylesheet;
    CHECK(sheet->has_motion_keyframes && animated("0.5"));
    size_t full = navigation.performance.full_relayouts;
    CHECK(step("document.getElementById('k').remove()"));
    CHECK(sheet->has_motion_keyframes && animated("1"));
    /* A framework that rewrites a <style> does not add its text again. */
    CHECK(step("document.getElementById('a').textContent="
               "'#t{animation:h 8s}p{color:red}'"));
    CHECK(sheet->has_motion_keyframes && animated("0.4"));
    CHECK(step("document.getElementById('a').remove()"));
    CHECK(sheet->has_motion_keyframes && animated("1"));
    CHECK(step("document.getElementById('h').remove()"));
    CHECK(!sheet->has_motion_keyframes);
    /* Removing the last <style> with @keyframes also clears
       has_motion_keyframes when a keyframes-free adopted sheet remains. */
    CHECK(step("const s=new CSSStyleSheet();s.replaceSync('p{color:blue}');"
               "document.adoptedStyleSheets=[s];"
               "const st=document.createElement('style');st.id='k2';"
               "st.textContent='@keyframes m{from{opacity:.2}}';"
               "document.head.append(st)"));
    CHECK(sheet->has_motion_keyframes);
    CHECK(step("document.getElementById('k2').remove()"));
    CHECK(!sheet->has_motion_keyframes);
    CHECK(navigation.performance.full_relayouts == full);
    CHECK(matches_rebuild());
    return close_page();
}

/* What script reads, as Chromium answers it. */
static bool test_script_reads(void)
{
    static const struct { const char *name, *body, *script, *want; } cases[] = {
        {"undisplayed box in a scroller",
         "<div id=a style='overflow:auto;height:60px'><div style='height:300px'>"
         "<div id=b style='display:none'>x</div></div></div>",
         "a.scrollTop=40;R=b.getBoundingClientRect().y", "0"},
        {"lh of the parent",
         "<div style='line-height:30px'><p id=a style='line-height:2lh'>a</p>"
         "<p id=b style='font-size:.5lh'>b</p></div>",
         "R=S(a).lineHeight+S(b).fontSize", "60px15px"},
        {"percentage vertical-align in a rule",
         "<style>i{vertical-align:50%;display:inline-block;width:9px;"
         "height:9px}i+i{vertical-align:30px}</style>"
         "<div style='line-height:60px'>x<i id=a></i><i id=b></i></div>",
         "R=a.getBoundingClientRect().y-b.getBoundingClientRect().y", "0"},
        {"important declarations around inline all",
         "<style>#b{width:100px!important}</style>"
         "<div id=a style='width:80px!important;all:unset;display:block'>a</div>"
         "<div style='display:grid;width:70px'>"
         "<div id=b style='all:unset!important'>b</div></div>",
         "R=a.offsetWidth+'|'+b.offsetWidth", "80|70"},
        {"all inside a value",
         "<div id=a style=\"width:90px;--x:'; all: unset; '\">a</div>",
         "R=S(a).width", "90px"},
        {"all after a deferred declaration",
         "<style>#a{margin-left:2em;all:initial}"
         "#b{all:initial;margin-left:32px}</style><p id=a>a</p><p id=b>b</p>",
         "R=S(a).marginLeft+S(b).marginLeft", "0px32px"},
        {"inherit before an invalid value",
         "<style>#w{margin-left:30px;border:4px solid red}"
         "#a{margin-left:inherit;margin-left:bogus}"
         "#b{border:4px solid;border-color:inherit;border-top-color:blue}"
         "</style><div id=w><div id=a>a</div><div id=b>b</div></div>",
         "R=S(a).marginLeft+S(b).borderTopColor+S(b).borderLeftColor",
         "30pxrgb(0, 0, 255)rgb(255, 0, 0)"},
        {"percentage margin of a generated box",
         "<style>#a::before{content:'x';display:block;margin-left:10%;"
         "margin-top:calc(10% + 5px)}</style>"
         "<div id=a style='width:200px'>a</div>",
         "const s=S(a,'::before');R=s.marginLeft+s.marginTop", "20px25px"},
        {"nested rule past a scope limit",
         "<style>@scope(#w)to(.stop){.box{p{color:rgb(1,2,3)}}}</style>"
         "<div id=w><div class=box><p id=a>a</p><div class=stop><div class=box>"
         "<p id=b>b</p></div></div></div></div>",
         "R=S(a).color+S(b).color", "rgb(1, 2, 3)rgb(0, 0, 0)"},
        {"implicit scope selects descendants, explicit scope selects the root",
         "<style>@scope(.card){.card{color:rgb(1,2,3)}"
         ":scope{padding-left:7px}}</style>"
         "<div id=a class=card><div id=b class=card>in</div></div>"
         "<p id=c>out</p>",
         "R=S(a).color+S(b).color+S(a).paddingLeft+S(c).paddingLeft",
         "rgb(0, 0, 0)rgb(1, 2, 3)7px0px"},
        {"review-12-24 css syntax, var normalization, layer/revert-layer, animations, file url, dsd",
         "<style>"
         ":root{--ov:HIDDEN}"
         "#ov{overflow:var(--ov)}"
         "#badnum{width:40px;width:0x10px;background-position:left 0 top 0}"
         "@property --len{syntax:'<length>';inherits:true;initial-value:0px}"
         "@layer a{#rl{color:rgb(0,128,0)}}"
         "@layer b{#rl{color:rgb(255,0,0);--len:2em;margin-top:var(--len)}"
         "#rl.x{color:revert-layer}}"
         "@layer c{#anim{animation:a 1s!important}}"
         "#anim2{animation:spin 1s}"
         "#tl{animation-timeline:--a, --b}"
         "@container (width > 10px) or (unknown-feat: 1){#cq{color:rgb(1,2,3)}}"
         "</style>"
         "<div id=ov></div><div id=badnum></div>"
         "<div id=rl class=x></div>"
         "<div id=anim style='animation:b 2s!important'></div>"
         "<div id=anim2 style='animation:1s 2s 3s'></div>"
         "<div id=tl></div>"
         "<div style='container-type:inline-size;width:200px'><p id=cq>c</p></div>"
         "<div id=dsd><template shadowrootmode=open>"
         "<svg><template></template></svg><p id=after>ok</p></template></div>",
         "const u=new URL('file:///a');u.host='localhost:80';"
         "R=[S(ov).overflowX,S(badnum).width,S(rl).color,"
         "S(anim).animationName,S(anim2).animationName,S(tl).animationTimeline,"
         "S(cq).color,CSS.supports('color','rgb(255, 0, 0) garbage'),"
         "CSS.supports('(color: red) and (display: block) (margin: 0)'),"
         "u.href,dsd.children.length,dsd.shadowRoot.mode,dsd.shadowRoot.children.length,"
         "dsd.shadowRoot.querySelector('#after').textContent].join('|')",
         "hidden|40px|rgb(0, 128, 0)|b|spin|--a, --b|rgb(0, 0, 0)|false|false|file:///a|0|open|2|ok"},
        {"slotted rule of a host inside a shadow tree",
         "<div id=a></div>",
         "const s=new CSSStyleSheet();s.replaceSync('::slotted(p)"
         "{color:rgb(1,2,3)}');document.adoptedStyleSheets=[s];"
         "const r=a.attachShadow({mode:'open'});"
         "r.innerHTML='<div><p>x</p></div>';"
         "const q=r.firstChild.attachShadow({mode:'open'});"
         "q.adoptedStyleSheets=[s];q.innerHTML='<slot></slot>';"
         "R=S(r.querySelector('p')).color", "rgb(1, 2, 3)"},
        {"dual-adopted host and slotted respect shadow boundaries",
         "<div id=a><p id=unadopted>u</p></div><div id=b></div>",
         "const s=new CSSStyleSheet();s.replaceSync(':host{color:rgb(1,2,3)}"
         "::slotted(*){color:rgb(4,5,6)}');document.adoptedStyleSheets=[s];"
         "a.attachShadow({mode:'open'}).innerHTML='<slot></slot>';"
         "const r=b.attachShadow({mode:'open'});"
         "r.innerHTML='<div><p>in</p><span>off</span></div>';"
         "const q=r.firstChild.attachShadow({mode:'open'});"
         "q.adoptedStyleSheets=[s];q.innerHTML='<slot name=none></slot>';"
         "R=[S(a).color,S(unadopted).color,S(r.firstChild).color,"
         "S(r.querySelector('span')).color].join('|')",
         "rgb(0, 0, 0)|rgb(0, 0, 0)|rgb(1, 2, 3)|rgb(1, 2, 3)"},
        {"slotted box in an aligned shadow tree",
         "<div id=w style='display:flex;height:100px;align-items:center'>"
         "<div id=a><b id=b style='width:50px;height:20px'></b></div></div>",
         "a.attachShadow({mode:'open'}).innerHTML='<div style=\"padding:20px\">"
         "<slot></slot></div>';R=b.getBoundingClientRect().y"
         "-w.getBoundingClientRect().y", "40"},
        {"hit test through a shadow clip",
         "<div id=a><b id=b style='width:150px;height:100px'></b></div>",
         "a.attachShadow({mode:'open'}).innerHTML='<div style=\""
         "overflow:hidden;height:30px;width:120px\"><slot></slot></div>';"
         "const h=(x,y)=>document.elementFromPoint(x,y).tagName;"
         "R=h(20,20)+h(140,20)+h(20,250)", "BDIVHTML"},
        {"link inside a turned box",
         "<div style='margin:60px;width:100px;height:20px;"
         "background:#ccc;transform:rotate(90.5deg)'><a id=a href='#x' style='display:block;"
         "background:red;width:40px;height:20px'></a></div>",
         "const q=a.getBoundingClientRect();"
         "R=q.width<24&&q.height>38&&q.height<44&&q.y<22", "true"},
        {"percentage edges of a slotted flex item",
         "<div id=a><div id=b style='display:flex'><p id=c style='"
         "position:absolute;margin:0 0 0 10%'>c</p></div></div>",
         "a.attachShadow({mode:'open'}).innerHTML='<div style=\""
         "position:relative;width:200px;height:50px\"><section><slot></slot>"
         "</section></div>';R=c.getBoundingClientRect().x", "20"},
        {"id that is no selector in a fragment", "",
         "const d=document.implementation.createHTMLDocument(''),"
         "f=d.createDocumentFragment(),e=d.createElement('b'),"
         "z=d.createElement('i');e.id='1a.b';z.setAttribute('id','');"
         "f.append(z,e);f.querySelector=()=>{throw new Error('patched')};"
         "R=f.getElementById('1a.b')===e&&f.getElementById('')===null;"
         "d.body.append(f);d.querySelector=()=>{throw new Error('patched')};"
         "R=R&&d.getElementById('1a.b')===e&&d.getElementById('')===null",
         "true"},
        {"escaped combinators and numbers in names",
         "<style>.a\\+b{width:50px}.\\31 2x>i{display:block;width:40px}"
         ".c .d\\>e{width:30px}</style><div id=a></div>"
         "<div class=12x><i id=b></i></div><div class=c><p id=c></p></div>",
         "a.className='a+b';c.className='d>e';"
         "R=[a,b,c].map(e=>e.offsetWidth)+'|'+(document.querySelector("
         "'.'+CSS.escape('12x')+' > i')===b&&a.matches('.a\\\\+b'))",
         "50,40,30|true"},
        {"hole in a locale list", "",
         "R=JSON.stringify(Intl.Collator.supportedLocalesOf([,'fr']))",
         "[\"fr\"]"},
    };
    bool okay = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CHECK(open_page("", cases[i].body, 4, ""));
        char script[1024];
        int length = snprintf(script, sizeof(script),
            "{let R;const S=getComputedStyle,$=i=>document.getElementById(i),"
            "a=$('a'),b=$('b'),c=$('c'),w=$('w');%s;"
            "globalThis.pocSummary=String(R)}", cases[i].script);
        CHECK(length > 0 && (size_t) length < sizeof(script));
        bool ran = evaluate(script);
        const ScriptResult *result = &navigation.page.script_result;
        if (!ran || strcmp(result->summary, cases[i].want) != 0) {
            fprintf(stderr, "script read (%s): %s, want %s %s\n",
                    cases[i].name, result->summary, cases[i].want,
                    ran ? "" : result->error);
            okay = false;
        }
        CHECK(close_page());
    }
    return okay;
}

/* A layout script already forced is adopted when the refresh had nothing to
   change: not built a second time. */
static bool test_forced_layout_adopted_when_table_unchanged(void)
{
    CHECK(open_page("",
                    "<div id=box><img id=bad src='" BROKEN "'></div>", 400, ""));
    LayoutReuseStats before = {0}, after = {0};
    /* A div already displays as block. If the cache can prove its box is
       unchanged, that read legitimately skips the build; there is then
       nothing to adopt. Whether it can prove it varies from run to run:
       the proof needs the committed layout to be covered by the style
       table, and the table is keyed by element address, so whether the
       commit's build evicted a style it used (and lost coverage) depends
       on where the allocator put the nodes. Require a different measured
       height as well, so the read builds on either path. */
    size_t builds = navigation.page.script_result.geometry_snapshot_builds;
    CHECK(evaluate("(()=>{const b=document.getElementById('box');"
                   "b.style.cssText='display:block;height:29px';"
                   "globalThis.pocSummary=String(b.offsetHeight)})()"));
    CHECK(strcmp(navigation.page.script_result.summary, "29") == 0
          && navigation.page.script_result.geometry_snapshot_builds == builds + 1);
    CHECK(script_runtime_consume_relayout(navigation.page.runtime));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    CHECK(navigation_relayout(&navigation));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    CHECK(after.style_hits - before.style_hits < 100u);
    return close_page();
}

/* Text changing in one of many siblings restyles none of them unless the
   sheet has a sibling or position test, which keeps restyling them. */
static bool test_long_sibling_list_keeps_styles(void)
{
    CHECK(open_page("", "<div id=first>a</div>", 1000, ""));
    /* The style table is keyed by element address, so how many entries
       collide, and are evicted and resolved again, changes from run to run
       with where the allocator put the nodes. Each eviction costs at most
       one later miss: allow those since the page opened on top of the
       restyles. Restyling the siblings would miss about a thousand. */
    LayoutReuseStats opened = {0}, before = {0}, after = {0};
    layout_reuse_cache_stats(navigation.page.layout_reuse, &opened);
    CHECK(step("document.getElementById('first').textContent='b'"));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    CHECK(step("document.getElementById('first').textContent='c'"));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    CHECK(after.style_misses - before.style_misses
          < 20u + (after.style_evictions - opened.style_evictions));
    CHECK(close_page());

    CHECK(open_page("div:first-child+p{height:50px}",
                    "<div id=first>a</div><p id=next></p>", 1000, ""));
    CHECK(step("document.getElementById('first').textContent='b'"));
    const LayoutNodeBox *box =
        layout_box_for_node(&navigation.page.layout, by_id("next"));
    CHECK(box != NULL && box->height == 50);
    CHECK(step("document.getElementById('first').before("
               "document.createElement('i'))"));
    box = layout_box_for_node(&navigation.page.layout, by_id("next"));
    CHECK(box == NULL || box->height != 50);
    return close_page();
}

/* A script's first frees reach the layout cache as they happen: the cache
   must not keep a freed node until the first relayout binds anything. */
static bool test_first_free_leaves_layout_cache(void)
{
    /* The sibling test sends the relayout's invalidation through every entry
       the cache holds, which reads each entry's node. */
    CHECK(open_page("p:first-child+p{height:50px}",
                    "<div id=first>a</div><p></p>", 1000, ""));
    CHECK(navigation.page.layout_reuse != NULL);
    LayoutReuseStats before = {0}, after = {0};
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    CHECK(evaluate("document.getElementById('first').textContent='b'"));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    CHECK(after.retired_subtrees > before.retired_subtrees);
    CHECK(script_runtime_consume_relayout(navigation.page.runtime)
          && navigation_relayout(&navigation)
          && navigation_complete_layout_sync(&navigation));
    return close_page();
}

/* A shell too small for a cache at commit, then filled by script: its first
   frees after the cache appears are reported like any others. */
static bool test_grown_page_free_leaves_layout_cache(void)
{
    CHECK(open_page("", "<div id=first>a</div><div id=box></div>", 0, ""));
    CHECK(navigation.page.layout_reuse == NULL);
    CHECK(step("document.getElementById('box').innerHTML="
               "'<p>row</p>'.repeat(600)"));
    CHECK(navigation.page.layout_reuse != NULL);
    LayoutReuseStats before = {0}, after = {0};
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    CHECK(evaluate("document.getElementById('first').textContent='b'"));
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    CHECK(after.retired_subtrees > before.retired_subtrees);
    return close_page();
}

/* The next runtime turn's relayout, with a source written far below. These
   tests count the wait in `elapsed_ms`, so this turn's real time must not end
   it early or lengthen it: the wait's real-time limit starts over, and it
   scales as if the last relayout were fast. Under a loaded machine, or after a
   shadow root has made this process's relayouts slower, it would otherwise
   outlast the elapsed time these tests give it. */
static bool advance(unsigned elapsed_ms)
{
    navigation.image_hold_relayout_us = 0;
    navigation.image_hold_started_us = tilefinch_platform_monotonic_time_us();
    return navigation_advance_runtime(&navigation, elapsed_ms, 8);
}

static bool test_far_image_changes_gather(void)
{
    /* The filler puts #far well past the viewport; intrinsic sizes keep this
       a change that can move what follows. */
    CHECK(open_page("img{display:block;width:10px;min-height:2px}",
                    "<img id=near width=8 height=8>", 3000,
                    "<img id=far><img id=far2><p id=end>end</p>"));
    lxb_dom_node_t *far = by_id("far"), *far2 = by_id("far2");
    CHECK(layout_box_for_node(&navigation.page.layout, far) != NULL);
    size_t relayouts = navigation.incremental_relayouts;

    /* Nothing else is on its way: nothing to gather with, so no wait. */
    navigation.page.image_continuation_pending = false;
    CHECK(evaluate("document.getElementById('far').src='" GIF "'"));
    CHECK(advance(16));
    CHECK(navigation.incremental_relayouts == relayouts + 1u);
    CHECK(images_find_node(&navigation.page.images, far) != NULL);
    relayouts = navigation.incremental_relayouts;

    /* More is coming: changes gather until the bound. */
    navigation.page.image_continuation_pending = true;
    CHECK(evaluate("document.getElementById('far2').src='" GIF "'"));
    CHECK(advance(400) && advance(400));
    CHECK(navigation.incremental_relayouts == relayouts);
    CHECK(images_find_node(&navigation.page.images, far2) == NULL);
    CHECK(script_runtime_has_pending_mutations(navigation.page.runtime));
    CHECK(evaluate("document.getElementById('far').src='" GIF_AT(2) "'"));
    CHECK(advance(100));
    CHECK(navigation.incremental_relayouts == relayouts);
    CHECK(advance(200));
    CHECK(navigation.incremental_relayouts == relayouts + 1u);
    CHECK(images_find_node(&navigation.page.images, far2) != NULL);
    CHECK(!script_runtime_has_pending_mutations(navigation.page.runtime));
    relayouts = navigation.incremental_relayouts;

    /* Reaching it ends the longer wait at the next turn. */
    CHECK(evaluate("document.getElementById('far2').src='" GIF_AT(3) "'"));
    CHECK(advance(100));
    CHECK(navigation.incremental_relayouts == relayouts);
    navigation_set_scroll(&navigation, navigation.page.layout.height);
    CHECK(advance(200));
    CHECK(navigation.incremental_relayouts == relayouts + 1u);
    relayouts = navigation.incremental_relayouts;
    navigation_set_scroll(&navigation, 0);

    /* Anything but an image source does not wait. */
    CHECK(evaluate("document.getElementById('far').src='" GIF_AT(4) "';"
                   "document.getElementById('end').textContent='changed'"));
    CHECK(advance(16));
    CHECK(navigation.incremental_relayouts == relayouts + 1u);
    relayouts = navigation.incremental_relayouts;

    /* Near the viewport the wait is short. */
    CHECK(evaluate("document.getElementById('near').src='" GIF "'"));
    CHECK(advance(100));
    CHECK(navigation.incremental_relayouts == relayouts);
    CHECK(advance(150));
    CHECK(navigation.incremental_relayouts == relayouts + 1u);
    CHECK(images_find_node(&navigation.page.images, by_id("near")) != NULL);
    relayouts = navigation.incremental_relayouts;

    /* Too many together are laid out rather than walked for. */
    CHECK(evaluate("(()=>{const f=document.getElementById('end');"
                   "for(let i=0;i<20;i++){const m=document.createElement('img');"
                   "m.id='m'+i;f.append(m)}})()"));
    navigation.page.image_continuation_pending = false;
    CHECK(advance(16));
    relayouts = navigation.incremental_relayouts;
    navigation.page.image_continuation_pending = true;
    CHECK(evaluate("for(let i=0;i<20;i++)"
                   "document.getElementById('m'+i).src="
                   "'data:image/gif;v='+i+';base64,"
                   "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw=='"));
    CHECK(advance(16));
    CHECK(navigation.incremental_relayouts == relayouts + 1u);
    navigation.page.image_continuation_pending = false;
    return close_page();
}

/* What the wait must not lose: a box the image changes is laid out when it
   ends, and everything after it moves. */
static bool test_held_image_still_moves_layout(void)
{
    CHECK(open_page("#far{width:10px;min-height:2px;display:block}", "", 3000,
                    "<img id=far><p id=end>end</p>"));
    lxb_dom_node_t *end = by_id("end");
    const LayoutNodeBox *box = layout_box_for_node(&navigation.page.layout, end);
    CHECK(box != NULL);
    int end_y = box->y;
    navigation.page.image_continuation_pending = true;
    CHECK(evaluate("document.getElementById('far').src='" GIF "'"));
    CHECK(advance(500));
    box = layout_box_for_node(&navigation.page.layout, end);
    CHECK(box != NULL && box->y == end_y);
    CHECK(advance(500));
    navigation.page.image_continuation_pending = false;
    box = layout_box_for_node(&navigation.page.layout, end);
    CHECK(box != NULL && box->y > end_y);
    return close_page();
}

/* Past the table, the count and the byte quotas: what the reader reaches is
   still admitted, and what makes way for it is far from the reader. None of
   it walks the document or rebuilds the table. */

#define ICON "<svg style='display:block;width:4px;height:4px'>" \
    "<path d='M0 0h4v4H0z'/></svg>"
/* A 3000 px page of 1 px <b> filler below the icons. */
enum { TABLE_FILLER = 3000 };

/* Many icons sharing one raster, the way a result grid's tiles do. */
static bool open_table_full_page(const char *head, const char *top)
{
    static char body[64 * 1024];
    size_t used = (size_t) snprintf(body, sizeof(body), "%s", top);
    for (unsigned i = 0; i < IMAGE_TRACKED_NODE_LIMIT + 8u; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used, ICON);
    if (!open_page(head, body, TABLE_FILLER, "<div id=low></div>")) return false;
    return navigation.page.images.count == IMAGE_TRACKED_NODE_LIMIT;
}

/* Idle turns until the background work settles; bounded, so a loop that never
   settles fails the test. */
static bool settle_images(void)
{
    for (unsigned turn = 0; turn < 4000u; turn++) {
        if (!navigation_background_resources_pending(&navigation)) return true;
        if (navigation_run_background_resources(&navigation)
                == NAVIGATION_BACKGROUND_WORK_HARD_FAILURE) return false;
    }
    return false;
}

static const DrawCommand *image_command_for(const lxb_dom_node_t *node)
{
    const LayoutDocument *layout = &navigation.page.layout;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_IMAGE && command->image != NULL
            && command->image->node == node) return command;
    }
    return NULL;
}

/* Every display command still names the entry of its own element. */
static bool slots_match_table(void)
{
    const LayoutDocument *layout = &navigation.page.layout;
    const ImageResources *images = &navigation.page.images;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL) continue;
        if (command->image < images->items
            || command->image >= images->items + images->count) return false;
        if (command->text != NULL
            && command->text != (const char *) command->image->node)
            return false;
    }
    return true;
}

static bool scroll_to_node(lxb_dom_node_t *node)
{
    const LayoutNodeBox *box = layout_box_for_node(&navigation.page.layout, node);
    return box != NULL && navigation_set_scroll(&navigation, box->y)
        && settle_images();
}

#define TILES_SCRIPT(style) \
    "(()=>{const low=document.getElementById('low');" \
    "for(let i=0;i<8;i++){const m=document.createElement('img');m.id='t'+i;" \
    "m.style.cssText='" style "';" \
    "m.src='data:image/gif;v='+i+';base64," \
    "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==';low.append(m);" \
    "const n=document.createElementNS('http://www.w3.org/2000/svg','svg');" \
    "n.id='n'+i;n.setAttribute('style','display:block;width:5px;height:5px');" \
    "n.innerHTML='<path d=\"M0 0h'+(i+1)+'v5H0z\"/>';low.append(n)}})()"

/* The defect: tiles mounted once the table is full of off-screen icons. */
static bool test_viewport_admits_past_full_table(void)
{
    CHECK(open_table_full_page("", ""));
    CHECK(navigation.viewport.css_height > 0);
    size_t rebuilds = navigation.performance.mutation_image_rebuilds;
    CHECK(step(TILES_SCRIPT("display:block;width:8px;height:8px")));
    CHECK(navigation.page.images.count == IMAGE_TRACKED_NODE_LIMIT);
    CHECK(images_find_node(&navigation.page.images, by_id("t0")) == NULL);
    size_t visits = image_visits();
    CHECK(scroll_to_node(by_id("low")));
    static const char *const nodes[] = {"t0", "t1", "t2", "t3", "t4", "t5",
                                        "t6", "t7", "n0", "n7"};
    for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); i++) {
        lxb_dom_node_t *node = by_id(nodes[i]);
        CHECK(image_resource_available(
            images_find_node(&navigation.page.images, node)));
        CHECK(image_command_for(node) != NULL);
    }
    CHECK(slots_match_table());
    CHECK(navigation.page.images.count <= IMAGE_TRACKED_NODE_LIMIT);
    CHECK(navigation.performance.viewport_image_evictions != 0);
    CHECK(navigation.performance.mutation_image_rebuilds == rebuilds);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    /* An evicted icon comes back when the reader does. */
    CHECK(navigation_set_scroll(&navigation, 0));
    CHECK(settle_images());
    lxb_dom_node_t *icon = document_body_node(&navigation.page.document)
        ->first_child;
    while (icon != NULL && icon->local_name != LXB_TAG_SVG) icon = icon->next;
    CHECK(icon != NULL);
    CHECK(image_resource_available(
        images_find_node(&navigation.page.images, icon)));
    CHECK(image_command_for(icon) != NULL);
    CHECK(slots_match_table());
    CHECK(navigation.page.images.count <= IMAGE_TRACKED_NODE_LIMIT);
    return close_page();
}

/* A static page has no mutation to wake anything: scrolling alone admits, past
   the image count, and the count still limits what the page starts by itself. */
static bool test_scroll_admits_past_count_on_static_page(void)
{
    enum { IMAGES = 24, PADDING = 4200, COUNT = 4 };
    static char body[256 * 1024];
    static char padding[PADDING + 1];
    memset(padding, 'x', PADDING);
    size_t used = 0;
    for (unsigned i = 0; i < IMAGES; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used,
            "<img id=i%u style='display:block;width:8px;height:8px;"
            "margin-bottom:400px' src='data:image/gif;v=%u;p=%s;base64,"
            "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw=='>",
            i, i, padding);
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024,
        COUNT, 256 * 1024, 32 * 1024, 64 * 1024, 1000);
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}</style><body>%s", body);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_static_html(
        &navigation, generation, "https://img-relayout.test/", html, length,
        480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(navigation.page.runtime == NULL);
    CHECK(settle_images());
    char id[8];
    snprintf(id, sizeof(id), "i%u", IMAGES - 1u);
    lxb_dom_node_t *last = by_id(id);
    CHECK(!image_resource_available(
        images_find_node(&navigation.page.images, last)));
    CHECK(scroll_to_node(last));
    CHECK(image_resource_available(
        images_find_node(&navigation.page.images, last)));
    CHECK(image_command_for(last) != NULL);
    CHECK(slots_match_table());
    return close_page();
}

/* Images whose box does not prove itself fixed each need a flow to appear, and
   those around one position share it. */
static bool test_viewport_batch_shares_one_flow(void)
{
    CHECK(open_table_full_page(
        ".tile{height:20px}.tile img{width:100%;height:100%}", ""));
    CHECK(step("(()=>{const low=document.getElementById('low');"
               "for(let i=0;i<8;i++){const d=document.createElement('div');"
               "d.className='tile';const m=document.createElement('img');"
               "m.id='t'+i;m.src='data:image/gif;v='+i+';base64,"
               "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==';"
               "d.append(m);low.append(d)}})()"));
    size_t relayouts = navigation.performance.fast_relayouts;
    CHECK(scroll_to_node(by_id("low")));
    CHECK(navigation.performance.fast_relayouts - relayouts <= 2u);
    for (int i = 0; i < 8; i++) {
        char id[8];
        snprintf(id, sizeof(id), "t%d", i);
        CHECK(image_command_for(by_id(id)) != NULL);
    }
    return close_page();
}

/* Evicting cannot move the page or blank what paints at any scroll: an image
   sized by its resource stays, and so does a fixed layer's. */
static bool test_eviction_keeps_page_geometry(void)
{
    CHECK(open_table_full_page(
        "#keep{display:block;width:30px}"
        "#pin{position:fixed;top:0;left:0;width:6px;height:6px}",
        "<img id=keep src='" GIF "'><svg id=pin><path d='M0 0h6v6H0z'/></svg>"));
    lxb_dom_node_t *keep = by_id("keep"), *pin = by_id("pin");
    CHECK(images_find_node(&navigation.page.images, keep) != NULL);
    CHECK(images_find_node(&navigation.page.images, pin) != NULL);
    int height = navigation.page.layout.height;
    CHECK(step(TILES_SCRIPT("display:block;width:8px;height:8px")));
    int grown = navigation.page.layout.height;
    CHECK(grown > height);
    CHECK(scroll_to_node(by_id("low")));
    CHECK(navigation.performance.viewport_image_evictions != 0);
    CHECK(images_find_node(&navigation.page.images, keep) != NULL);
    CHECK(images_find_node(&navigation.page.images, pin) != NULL);
    CHECK(step("document.getElementById('low').setAttribute('title','x')"));
    CHECK(navigation_relayout(&navigation));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(navigation.page.layout.height == grown);
    CHECK(slots_match_table());
    return close_page();
}

/* The decoded quota gives way the same way, and returns its bytes. */
static bool test_viewport_admits_past_byte_quota(void)
{
    enum { QUOTA = 100 * 1024 };
    static const char big[] =
        "<svg id=%s width=100 height=100 style='display:block;width:100px;"
        "height:100px'><path d='M0 0h%uv100H0z'/></svg>";
    static char top[1024], tail[512];
    size_t used = 0;
    for (unsigned i = 0; i < 3u; i++) {
        char id[8];
        snprintf(id, sizeof(id), "b%u", i);
        used += (size_t) snprintf(top + used, sizeof(top) - used, big, id, 50u + i);
    }
    snprintf(tail, sizeof(tail), big, "last", 90u);
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{display:block;height:1px}</style>"
        "<body>%s", top);
    for (unsigned i = 0; i < TABLE_FILLER; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<b></b> ");
    length += (size_t) snprintf(html + length, sizeof(html) - length, "%s", tail);
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024, QUOTA,
        1000);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(
        &navigation, generation, "https://img-relayout.test/", html, length,
        480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(settle_images());
    lxb_dom_node_t *last = by_id("last");
    CHECK(images_find_node(&navigation.page.images, last) == NULL);
    CHECK(scroll_to_node(last));
    CHECK(image_command_for(last) != NULL);
    CHECK(navigation.performance.viewport_image_evictions != 0);
    CHECK(images_find_node(&navigation.page.images, by_id("b0")) == NULL);
    CHECK(slots_match_table());
    return close_page();
}

/* An icon whose attributes ask for more than the whole quota is drawn at the
   size CSS gives it. */
static bool test_oversized_inline_icon(void)
{
    enum { QUOTA = 100 * 1024 };
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}</style><body>"
        "<svg id=icon width=1000 height=1000 viewBox='0 0 1000 1000' "
        "style='display:block;width:20px;height:20px'>"
        "<path d='M0 0h1000v1000H0z'/></svg>");
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024, QUOTA,
        1000);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(
        &navigation, generation, "https://img-relayout.test/", html, length,
        480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(settle_images());
    const DrawCommand *command = image_command_for(by_id("icon"));
    CHECK(command != NULL && command->width == 20 && command->height == 20);
    CHECK(command->image != NULL && command->image->width == 20);
    return close_page();
}

/* An <img> of 100 x 100 CSS pixels whose raster costs 40 KB of the quota. */
#define BIG_IMG_SRC(fill) \
    "data:image/svg+xml,%%3Csvg xmlns='http://www.w3.org/2000/svg' width='100' " \
    "height='100'%%3E%%3Cpath d='M0 0h" fill "v100H0z'/%%3E%%3C/svg%%3E"

/* Three <img> filling the decoded quota, counted by a load listener, and a
   picture far below that makes the farthest make way. */
static bool open_evictable_image_page(void)
{
    enum { QUOTA = 100 * 1024 };
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{display:block;height:1px}"
        "img{display:block;width:100px;height:100px}</style><body>"
        "<script>globalThis.loads={};globalThis.note=e=>{"
        "loads[e.target.id]=(loads[e.target.id]||0)+1};"
        "document.addEventListener('load',note,true)</script>");
    for (unsigned i = 0; i < 3u; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
            i == 0u ? "<img id=b0 src=\"" BIG_IMG_SRC("50") "\">"
            : i == 1u ? "<img id=b1 src=\"" BIG_IMG_SRC("51") "\">"
                      : "<img id=b2 src=\"" BIG_IMG_SRC("52") "\">");
    for (unsigned i = 0; i < TABLE_FILLER; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<b></b> ");
    /* Each takes a smaller raster of what remains, until none fits. */
    for (unsigned i = 0; i < 6u; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
            "<svg width=100 height=100 style='display:block;width:100px;"
            "height:100px'><path d='M0 0h%uv100H0z'/></svg>", 70u + i);
    length += (size_t) snprintf(html + length, sizeof(html) - length,
        "<svg id=last width=100 height=100 style='display:block;width:100px;"
        "height:100px'><path d='M0 0h90v100H0z'/></svg>");
    if (!navigation_init(&navigation, &budget, 2)) return false;
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024, QUOTA,
        1000);
    uint64_t generation = navigation_begin(&navigation);
    return navigation_commit_html(
               &navigation, generation, "https://img-relayout.test/", html,
               length, 480, NULL, NULL, true)
        && navigation_complete_layout_sync(&navigation)
        && settle_images() && advance(16) && advance(16);
}

/* A picture halved because others held the quota is drawn at its own size
   once they are gone. */
static bool test_quota_shrunk_picture_grows(void)
{
    enum { QUOTA = 100 * 1024 };
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}img{display:block;width:100px;"
        "height:100px}</style><body><img id=b0 src=\"" BIG_IMG_SRC("50") "\">"
        "<img id=b1 src=\"" BIG_IMG_SRC("51") "\">"
        "<img id=b2 src=\"" BIG_IMG_SRC("52") "\">");
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024, QUOTA,
        1000);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(
        &navigation, generation, "https://img-relayout.test/", html, length,
        480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(settle_images());
    const ImageResource *small = images_find_node(
        &navigation.page.images, by_id("b2"));
    CHECK(small != NULL && small->width < 100);
    CHECK(step("document.getElementById('b0').remove();"
               "document.getElementById('b1').remove()"));
    CHECK(settle_images() && advance(16) && advance(16));
    for (unsigned at = 0; at < 64u
             && navigation_image_retarget_pending(&navigation); at++) {
        (void) navigation_run_image_retarget_work(&navigation);
        CHECK(settle_images());
    }
    const ImageResource *grown = images_find_node(
        &navigation.page.images, by_id("b2"));
    CHECK(grown != NULL && grown->width == 100);
    return close_page();
}

/* A sticky bar rides along with the reader: its icon stays when the quota
   needs room, though its place in the document is far above, and one the page
   adds to it meanwhile is drawn. A picture that scrolled away goes instead. */
static bool test_viewport_keeps_sticky_icons(void)
{
    enum { QUOTA = 100 * 1024 };
    static const char big[] =
        "<svg id=%s width=100 height=100 style='display:block;width:100px;"
        "height:100px'><path d='M0 0h%uv100H0z'/></svg>";
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{display:block;height:1px}"
        "#bar{position:sticky;top:0}</style><body><div id=bar>"
        "<svg id=icon width=16 height=16 style='display:block'>"
        "<path d='M0 0h9v9H0z'/></svg></div>");
    for (unsigned i = 0; i < 3u; i++) {
        char id[8];
        snprintf(id, sizeof(id), "b%u", i);
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    big, id, 50u + i);
    }
    for (unsigned i = 0; i < TABLE_FILLER; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<b></b> ");
    length += (size_t) snprintf(html + length, sizeof(html) - length,
                                big, "last", 90u);
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024, QUOTA,
        1000);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(
        &navigation, generation, "https://img-relayout.test/", html, length,
        480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(settle_images());
    CHECK(image_command_for(by_id("icon")) != NULL);
    CHECK(scroll_to_node(by_id("last")));
    CHECK(navigation.performance.viewport_image_evictions != 0);
    CHECK(images_find_node(&navigation.page.images, by_id("b0")) == NULL);
    CHECK(image_command_for(by_id("icon")) != NULL);
    CHECK(step("document.getElementById('bar').insertAdjacentHTML('beforeend',"
               "'<svg id=late width=16 height=16 style=\"display:block\">"
               "<path d=\"M0 0h7v7H0z\"/></svg>')"));
    CHECK(settle_images());
    CHECK(image_command_for(by_id("late")) != NULL);
    CHECK(slots_match_table());
    return close_page();
}

/* A fixed layer shows at its place on the screen, not where it was laid out:
   a dialog that ends a long page draws the icon added to it at once. */
static bool test_fixed_layer_icons(void)
{
    static const char page[] =
        "<!doctype html><style>body{margin:0}#bar{position:fixed;top:20px}"
        "</style><body><div style='height:9000px'></div><div id=bar>x</div>";
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024,
        100 * 1024, 1000);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(
        &navigation, generation, "https://img-relayout.test/", page,
        sizeof(page) - 1u, 480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(settle_images());
    CHECK(step("document.getElementById('bar').insertAdjacentHTML('beforeend',"
               "'<svg id=late width=16 height=16 style=\"display:block\">"
               "<path d=\"M0 0h7v7H0z\"/></svg>')"));
    CHECK(settle_images());
    CHECK(image_command_for(by_id("late")) != NULL);
    return close_page();
}

/* Pairs of <img> with one source share a surface, and fill the decoded quota
   between them. Neither alias frees anything alone, so eviction has to see the
   pair: the picture far below paints, and the quota has its bytes back. */
static bool test_viewport_evicts_shared_surfaces(void)
{
    enum { QUOTA = 100 * 1024 };
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{display:block;height:1px}"
        "img{display:block;width:100px;height:100px}</style><body>");
    for (unsigned i = 0; i < 8u; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
            "<img id=a%u src=\"" BIG_IMG_SRC("%u") "\">"
            "<img id=c%u src=\"" BIG_IMG_SRC("%u") "\">",
            i, 50u + i, i, 50u + i);
    for (unsigned i = 0; i < TABLE_FILLER; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<b></b> ");
    length += (size_t) snprintf(html + length, sizeof(html) - length, "<i id=end></i>");
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_enable_scripts(&navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, 64, 64 * 1024, 32 * 1024, QUOTA,
        1000);
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(
        &navigation, generation, "https://img-relayout.test/", html, length,
        480, NULL, NULL, true));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(settle_images());
    ImageResources *images = &navigation.page.images;
    const ImageResource *first = images_find_node(images, by_id("a0"));
    const ImageResource *second = images_find_node(images, by_id("c0"));
    CHECK(image_resource_available(first) && image_resource_available(second));
    CHECK(first->pixels == second->pixels && first->owns_pixels != second->owns_pixels);
    /* A picture the page adds once the quota is spent. */
    CHECK(step("document.getElementById('end').insertAdjacentHTML('afterend',"
               "'<svg id=last width=100 height=100 style=\"display:block;"
               "width:100px;height:100px\"><path d=\"M0 0h90v100H0z\"/></svg>')"));
    CHECK(settle_images());
    lxb_dom_node_t *last = by_id("last");
    CHECK(scroll_to_node(last));
    CHECK(images_find_node(images, last) != NULL);
    CHECK(navigation.performance.viewport_image_evictions != 0);
    CHECK(images_find_node(images, by_id("a0")) == NULL);
    CHECK(images_find_node(images, by_id("c0")) == NULL);
    /* Its full raster fits only because the pair gave its bytes back. */
    CHECK(images->stats.decoded_bytes <= QUOTA);
    CHECK(image_command_for(last) != NULL);
    CHECK(image_resource_available(images_find_node(images, last)));
    CHECK(images_find_node(images, last)->width == 100);
    CHECK(slots_match_table());
    /* Back at the top, the pair returns. */
    CHECK(navigation_set_scroll(&navigation, 0));
    CHECK(settle_images());
    CHECK(image_resource_available(images_find_node(images, by_id("a0"))));
    CHECK(image_resource_available(images_find_node(images, by_id("c0"))));
    CHECK(slots_match_table());
    return close_page();
}

/* Whether a JavaScript expression holds. */
static bool script_holds(const char *expression)
{
    char source[512];
    snprintf(source, sizeof(source), "if(!(%s))throw new Error('no')", expression);
    return evaluate(source);
}

/* An inline <svg> is only rasterized once it has a table entry, and a frame-
   work builds the whole subtree before connecting its root: the one record
   names a wrapper. Mastodon's banner icon arrives like this. */
static bool test_inserted_wrapper_finds_inline_svg(void)
{
    CHECK(open_page("", "<div id=host></div>", 2000, ""));
    size_t rebuilds = navigation.performance.mutation_image_rebuilds;
    size_t visits = image_visits();
    CHECK(step("(()=>{const w=document.createElement('div');"
               "w.innerHTML='<p><svg id=parsed width=4 height=4 "
               "style=\"display:block\"><path d=\"M0 0h4v4H0z\"/></svg></p>';"
               "const n=document.createElementNS("
               "'http://www.w3.org/2000/svg','svg');n.id='built';"
               "n.setAttribute('style','display:block;width:4px;height:4px');"
               "n.innerHTML='<path d=\"M0 0h3v4H0z\"/>';"
               "const b=document.createElement('button');b.append(n);w.append(b);"
               "document.getElementById('host').append(w)})()"));
    CHECK(images_find_node(&navigation.page.images, by_id("parsed")) != NULL);
    CHECK(images_find_node(&navigation.page.images, by_id("built")) != NULL);
    /* Found in the wrapper, not by walking the document or rebuilding. */
    CHECK(navigation.performance.mutation_image_rebuilds == rebuilds);
    CHECK(image_visits() - visits < 50);
    return close_page();
}

/* To the page, an image that made way for others never stopped being loaded:
   it keeps its natural size and `complete`, and its return is not a new load. */
static bool test_evicted_image_stays_loaded_to_script(void)
{
    CHECK(open_evictable_image_page());
    lxb_dom_node_t *far = by_id("b0");
    CHECK(image_resource_available(images_find_node(&navigation.page.images, far)));
    CHECK(script_holds("loads.b0===1"));
    CHECK(script_holds("(()=>{const m=document.getElementById('b0');"
                       "return m.complete&&m.naturalWidth===100"
                       "&&m.naturalHeight===100})()"));
    CHECK(scroll_to_node(by_id("last")));
    CHECK(navigation.performance.viewport_image_evictions != 0);
    CHECK(images_find_node(&navigation.page.images, far) == NULL);
    /* Whatever the eviction's publication queued has run. */
    CHECK(advance(16) && advance(16));
    CHECK(script_holds("(()=>{const m=document.getElementById('b0');"
                       "return m.complete&&m.naturalWidth===100"
                       "&&m.naturalHeight===100})()"));
    CHECK(script_holds("loads.b0===1"));
    /* A relayout republishes the table while it is away. */
    CHECK(step("document.body.append(document.createElement('i'))"));
    CHECK(images_find_node(&navigation.page.images, far) == NULL);
    CHECK(navigation_set_scroll(&navigation, 0));
    CHECK(settle_images());
    CHECK(image_resource_available(images_find_node(&navigation.page.images, far)));
    CHECK(advance(16) && advance(16));
    CHECK(script_holds("loads.b0===1"));
    CHECK(script_holds("document.getElementById('b0').naturalWidth===100"));
    return close_page();
}

/* The memory covers one source. A new one is a new load, seen when it arrives,
   and until then the old size is not reported. */
static bool test_evicted_image_new_source_loads_again(void)
{
    CHECK(open_evictable_image_page());
    lxb_dom_node_t *far = by_id("b0");
    CHECK(scroll_to_node(by_id("last")));
    CHECK(images_find_node(&navigation.page.images, far) == NULL);
    CHECK(advance(16) && advance(16));
    CHECK(script_holds("document.getElementById('b0').naturalWidth===100"));
    CHECK(evaluate("document.getElementById('b0').setAttribute('src',"
                   "\"data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///"
                   "ywAAAAAAQABAAACAUwAOw==\")"));
    CHECK(script_holds("(()=>{const m=document.getElementById('b0');"
                       "return !m.complete&&m.naturalWidth===0})()"));
    CHECK(script_runtime_consume_relayout(navigation.page.runtime));
    CHECK(navigation_relayout(&navigation));
    CHECK(navigation_complete_layout_sync(&navigation));
    CHECK(navigation_set_scroll(&navigation, 0));
    CHECK(settle_images());
    CHECK(advance(16) && advance(16));
    CHECK(script_holds("(()=>{const m=document.getElementById('b0');"
                       "return loads.b0===2&&m.complete&&m.naturalWidth===1})()"));
    return close_page();
}

/* A change can reveal an image outside everything the journal names, through
   a selector or an ancestor: nothing but the next layout knows. These resolve
   in idle turns from what that layout found, with no document walk. */
#define REVEAL_SVG(id, style) "<svg id=" id " class='" style "' " \
    "style='width:4px;height:4px'><path d='M0 0h4v4H0z'/></svg>"
#define REVEAL_RULES \
    ".on2+.b2,.c7>i:first-child,.c11:empty,.on12+.b12{display:block;height:9px}" \
    ".on2+.b2{background-image:url('" GIF_AT(2) "')}" \
    ".c7>i:first-child{background-image:url('" GIF_AT(7) "')}" \
    ".c11:empty{background-image:url('" GIF_AT(11) "')}" \
    ".on12+.b12{background-image:url('" GIF_AT(12) "')}" \
    ".x9+.y9{display:none}.t10,.t13{display:none}" \
    "[data-on] .t10{display:block}[data-on] .t13{display:block}"

static bool test_revealed_later_images_resolve(void)
{
    CHECK(open_page(REVEAL_RULES,
        "<i id=a2></i><p id=b2 class=b2></p>"
        "<div id=c7 class=c7><b id=f7></b><i id=n7></i></div>"
        "<i id=x9 class=x9></i>" REVEAL_SVG("s9", "y9")
        "<div id=d10>" REVEAL_SVG("s10", "t10") "</div>"
        "<div id=c11 class=c11><span id=e11>t</span></div>"
        "<div id=g5 style='height:0;overflow:hidden'>"
        "<img id=i5 src=\"" GIF_AT(5) "\"></div>"
        /* Holds the deferred queue open, waiting for a box it may never get. */
        "<img src=\"" GIF_AT(6) "\" style='display:none'>"
        "<div id=d14><img id=i14 class=t10 src=\"" GIF_AT(14) "\"></div>",
        3000,
        "<i id=a12></i><p id=b12 class=b12></p>"
        "<div id=d13>" REVEAL_SVG("s13", "t13") "</div>"));
    CHECK(settle_images());
    size_t visits = image_visits();
    const ImageResources *images = &navigation.page.images;
    CHECK(images_find_background_node(images, by_id("b2")) == NULL);
    CHECK(step("document.getElementById('a2').classList.add('on2')"));
    CHECK(settle_images());
    CHECK(image_resource_available(
        images_find_background_node(images, by_id("b2"))));
    CHECK(image_command_for(by_id("b2")) != NULL);
    CHECK(step("document.getElementById('f7').remove()"));
    CHECK(settle_images());
    CHECK(image_resource_available(
        images_find_background_node(images, by_id("n7"))));
    CHECK(step("document.getElementById('e11').remove()"));
    CHECK(settle_images());
    CHECK(image_resource_available(
        images_find_background_node(images, by_id("c11"))));
    CHECK(images_find_node(images, by_id("s9")) == NULL);
    CHECK(step("document.getElementById('x9').remove()"));
    CHECK(settle_images());
    CHECK(image_resource_available(images_find_node(images, by_id("s9"))));
    CHECK(images_find_node(images, by_id("s10")) == NULL);
    CHECK(step("document.getElementById('d10').dataset.on=1"));
    CHECK(settle_images());
    CHECK(image_resource_available(images_find_node(images, by_id("s10"))));
    CHECK(step("document.getElementById('g5').style.height='40px'"));
    CHECK(settle_images());
    CHECK(image_resource_available(images_find_node(images, by_id("i5"))));
    CHECK(step("document.getElementById('d14').dataset.on=1"));
    CHECK(settle_images());
    CHECK(image_resource_available(images_find_node(images, by_id("i14"))));
    /* Beyond the band: nothing yet, but the reader finds it when arriving. */
    CHECK(step("document.getElementById('a12').classList.add('on12');"
               "document.getElementById('d13').dataset.on=1"));
    CHECK(settle_images());
    CHECK(images_find_background_node(images, by_id("b12")) == NULL);
    CHECK(images_find_node(images, by_id("s13")) == NULL);
    CHECK(image_visits() - visits < LOCAL_VISITS);
    CHECK(scroll_to_node(by_id("b12")));
    CHECK(image_resource_available(
        images_find_background_node(images, by_id("b12"))));
    CHECK(image_resource_available(images_find_node(images, by_id("s13"))));
    CHECK(image_visits() - visits < LOCAL_VISITS);
    return close_page();
}

/* One look per change that could reveal something, and none for one that
   cannot. A full table admits nothing, however often the page asks. */
static bool test_reveal_look_stops_when_nothing_changed(void)
{
    CHECK(open_page(REVEAL_RULES,
        "<i id=a2></i><p id=b2 class=b2></p><p id=t>text</p>", 300, ""));
    CHECK(settle_images());
    size_t looks = navigation.performance.viewport_image_looks;
    /* Neither of these can show anything new. */
    CHECK(step("document.getElementById('t').firstChild.data='other';"
               "document.getElementById('t').setAttribute('aria-label','x')"));
    CHECK(settle_images());
    CHECK(navigation.performance.viewport_image_looks == looks);
    /* Nor can a class no rule mentions. */
    CHECK(step("document.getElementById('t').classList.add('unused')"));
    CHECK(settle_images());
    CHECK(navigation.performance.viewport_image_looks == looks);
    CHECK(step("document.getElementById('a2').classList.add('on2')"));
    CHECK(settle_images());
    CHECK(navigation.performance.viewport_image_looks == looks + 1u);
    for (unsigned turn = 0; turn < 8u; turn++) {
        CHECK(!navigation_background_resources_pending(&navigation));
        CHECK(advance(16));
    }
    CHECK(navigation.performance.viewport_image_looks == looks + 1u);
    CHECK(close_page());
    CHECK(open_table_full_page(REVEAL_RULES,
        "<i id=a2></i><p id=b2 class=b2></p>"));
    CHECK(settle_images());
    looks = navigation.performance.viewport_image_looks;
    size_t evictions = navigation.performance.viewport_image_evictions;
    /* This one can, once. */
    CHECK(step("document.getElementById('a2').classList.add('on2')"));
    CHECK(settle_images());
    size_t looked = navigation.performance.viewport_image_looks;
    CHECK(looked == looks + 1u);
    CHECK(navigation.page.images.count <= IMAGE_TRACKED_NODE_LIMIT);
    CHECK(slots_match_table());
    for (unsigned turn = 0; turn < 8u; turn++) {
        CHECK(!navigation_background_resources_pending(&navigation));
        CHECK(advance(16));
    }
    CHECK(navigation.performance.viewport_image_looks == looked);
    CHECK(navigation.performance.viewport_image_evictions - evictions
          <= 8u);
    return close_page();
}

/* What eviction gave up stays given up: a look only reaches around the reader,
   so a change there brings nothing far away back to churn the table. */
static bool test_reveal_look_leaves_evicted_images(void)
{
    CHECK(open_evictable_image_page());
    CHECK(scroll_to_node(by_id("last")));
    CHECK(images_find_node(&navigation.page.images, by_id("b0")) == NULL);
    CHECK(script_holds("loads.b0===1"));
    size_t evictions = navigation.performance.viewport_image_evictions;
    size_t looks = navigation.performance.viewport_image_looks;
    CHECK(step("document.getElementById('last').style.height='90px'"));
    CHECK(settle_images());
    CHECK(navigation.performance.viewport_image_looks == looks + 1u);
    CHECK(images_find_node(&navigation.page.images, by_id("b0")) == NULL);
    CHECK(navigation.performance.viewport_image_evictions == evictions);
    CHECK(script_holds("loads.b0===1"));
    return close_page();
}

/* The deferred image rank orders at most this many targets. */
enum { RANKED_IMAGE_LIMIT = 128 };

/* Idle turns while the queue works; bounded and not required to settle. */
static bool run_turns(unsigned turns)
{
    for (unsigned turn = 0; turn < turns; turn++) {
        if (!navigation_background_resources_pending(&navigation)) break;
        if (navigation_run_background_resources(&navigation)
                == NAVIGATION_BACKGROUND_WORK_HARD_FAILURE) return false;
        const NavigationPage *page = &navigation.page;
        if (page->deferred_image_count - page->deferred_image_cursor
                > RANKED_IMAGE_LIMIT) return false;
    }
    return true;
}

static bool queue_holds(const lxb_dom_node_t *node)
{
    const NavigationPage *page = &navigation.page;
    for (size_t i = page->deferred_image_cursor;
         i < page->deferred_image_count; i++)
        if (page->deferred_image_targets[i].node == node) return true;
    return false;
}

/* Infinite scroll with a full table: each look queues a batch of lazy images
   just below the reader, where they rest, so the resting queue grows by a
   batch a look. It once outgrew the rank's stack table, which overran it.
   The icons sit in rows beside the reader, so none of them gives way to the
   new images. */
static bool test_resting_queue_stays_within_rank(void)
{
    CHECK(open_table_full_page(
        "img{display:block}svg{display:inline-block!important}",
        "<div id=host style='position:absolute;top:600px;left:0'></div>"));
    enum { ROUNDS = 20 };
    for (unsigned round = 0; round < ROUNDS; round++) {
        char script[512];
        snprintf(script, sizeof(script),
            "(()=>{const h=document.getElementById('host');"
            "for(let i=15;i>=0;i--){const m=document.createElement('img');"
            "m.id='r%ui'+i;m.loading='lazy';m.width=8;m.height=8;"
            "m.src='data:image/gif;v=%u_'+i+';base64,"
            "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==';h.prepend(m)}"
            "})()", round, round);
        CHECK(step(script));
        CHECK(run_turns(8));
    }
    const NavigationPage *page = &navigation.page;
    CHECK(page->deferred_image_count - page->deferred_image_cursor
          == RANKED_IMAGE_LIMIT);
    /* The nearest batch waits in the queue (or has its entry already). */
    char id[16];
    snprintf(id, sizeof(id), "r%ui0", ROUNDS - 1u);
    lxb_dom_node_t *nearest = by_id(id);
    CHECK(nearest != NULL);
    CHECK(queue_holds(nearest)
          || images_find_node(&navigation.page.images, nearest) != NULL);
    /* The farthest gave way, and the reader still finds it on arriving. */
    lxb_dom_node_t *farthest = by_id("r0i0");
    CHECK(farthest != NULL && !queue_holds(farthest));
    CHECK(images_find_node(&navigation.page.images, farthest) == NULL);
    const LayoutNodeBox *box = layout_box_for_node(&navigation.page.layout,
                                                   farthest);
    CHECK(box != NULL && navigation_set_scroll(&navigation, box->y));
    for (unsigned turn = 0; turn < 400u; turn++) {
        if (image_resource_available(
                images_find_node(&navigation.page.images, farthest))) break;
        CHECK(run_turns(1));
    }
    CHECK(image_resource_available(
        images_find_node(&navigation.page.images, farthest)));
    CHECK(slots_match_table());
    return close_page();
}

/* More lazy images just below the reader than a look's batch: the nearest
   batch rests in the queue, and every later look finds that same batch and
   nothing else. Each one walked every layout box and re-ranked the queue, on
   every idle turn, while the page stayed open. What the reader scrolls to
   is still found. */
static bool test_resting_queue_look_settles(void)
{
    CHECK(open_table_full_page("img{display:block}",
        "<div style='height:600px'></div><div id=host></div>"));
    CHECK(step("(()=>{const h=document.getElementById('host');"
               "for(let i=39;i>=0;i--){const m=document.createElement('img');"
               "m.id='z'+i;m.loading='lazy';m.width=8;m.height=8;"
               "m.src='data:image/gif;v=z'+i+';base64,"
               "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==';h.prepend(m)}"
               "})()"));
    size_t looks = navigation.performance.viewport_image_looks;
    for (unsigned turn = 0; turn < 64u; turn++)
        CHECK(navigation_run_background_resources(&navigation)
              != NAVIGATION_BACKGROUND_WORK_HARD_FAILURE);
    size_t idle_looks = navigation.performance.viewport_image_looks - looks;
    fprintf(stderr, "resting queue: %zu looks in 64 idle turns, pending %d\n",
            idle_looks, navigation_background_resources_pending(&navigation));
    CHECK(idle_looks <= 2u);
    CHECK(!navigation_background_resources_pending(&navigation));
    /* The farthest is past the first batch; the reader reaching it loads it. */
    lxb_dom_node_t *farthest = by_id("z39");
    CHECK(farthest != NULL && !queue_holds(farthest));
    const LayoutNodeBox *box = layout_box_for_node(&navigation.page.layout,
                                                   farthest);
    CHECK(box != NULL && navigation_set_scroll(&navigation, box->y));
    for (unsigned turn = 0; turn < 400u; turn++) {
        if (image_resource_available(
                images_find_node(&navigation.page.images, farthest))) break;
        CHECK(run_turns(1));
    }
    CHECK(image_resource_available(
        images_find_node(&navigation.page.images, farthest)));
    CHECK(slots_match_table());
    return close_page();
}

/* An image with no box rests in the queue for as long as the page is open.
   That once kept a reader who scrolled on a page with its bounds spent from
   being looked for at all, so every later icon stayed blank. */
static bool test_resting_queue_yields_to_reader(void)
{
    CHECK(open_table_full_page("",
        "<img id=rest src=\"" GIF_AT(6) "\" style='display:none'>"));
    CHECK(step("document.getElementById('low').innerHTML="
               "\"" REVEAL_SVG("later", "y") "\""));
    CHECK(settle_images());
    /* The queue a page load leaves behind, at rest on an image without a
       box. */
    ImagePriorityTarget *queue = budget_calloc_category(
        navigation.budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*queue));
    CHECK(queue != NULL && navigation.page.deferred_image_targets == NULL);
    queue->node = by_id("rest");
    queue->kind = IMAGE_PRIORITY_KIND_DOCUMENT;
    navigation.page.deferred_image_targets = queue;
    navigation.page.deferred_image_count = 1;
    navigation.page.deferred_image_cursor = 0;
    navigation.page.deferred_images_from_viewport = false;
    navigation.page.image_continuation_pending = false;
    CHECK(queue_holds(by_id("rest")));
    CHECK(images_find_node(&navigation.page.images, by_id("later")) == NULL);
    CHECK(scroll_to_node(by_id("low")));
    CHECK(settle_images());
    CHECK(image_resource_available(
        images_find_node(&navigation.page.images, by_id("later"))));
    CHECK(slots_match_table());
    return close_page();
}

/* The slot a page gets after each presentation (the PSP loop's deferred-image
   pump, browser_engine_run_deferred_image_work). A page whose canvas commits
   a picture every frame stays dirty, so it never has a page-idle turn
   (navigation_run_background_resources): this slot is all it gets. */
static bool run_painting_frames(unsigned frames)
{
    for (unsigned frame = 0; frame < frames; frame++)
        if (!navigation_run_deferred_image_work(&navigation)) return false;
    return true;
}

/* A game starts: one change that could reveal an image (here a class a
   display rule depends on), then a canvas that paints every frame and no
   other change. The look that change asked for once waited for a page-idle
   turn that never came, so the page never settled: nothing that waits for a
   settled page ran for the whole match (the update check, retargeting,
   autofocus, a video preview, an input script's next step). */
static bool test_painting_page_settles_without_idle_turns(void)
{
    CHECK(open_page(".hud{display:none}.on .hud{display:block}",
        "<div id=shell><p class=hud>score</p></div><canvas id=game></canvas>",
        300, ""));
    CHECK(settle_images());
    size_t looks = navigation.performance.viewport_image_looks;
    CHECK(step("document.getElementById('shell').classList.add('on')"));
    CHECK(run_painting_frames(4));
    size_t painted_looks = navigation.performance.viewport_image_looks - looks;
    bool pending = navigation_background_resources_pending(&navigation);
    if (pending || painted_looks != 1u)
        fprintf(stderr, "painting page: %zu looks in 4 frames, pending %d\n",
                painted_looks, pending);
    CHECK(!pending);
    /* One look for the one change, not one a frame. */
    CHECK(painted_looks == 1u);
    CHECK(run_painting_frames(60));
    CHECK(navigation.performance.viewport_image_looks - looks == 1u);
    CHECK(!navigation_background_resources_pending(&navigation));
    return close_page();
}

/* What such a change does reveal also arrives without a page-idle turn: a
   background, an <img> and an inline <svg>, each drawn, and the page then
   settles. */
static bool test_painting_page_loads_revealed_images(void)
{
    CHECK(open_page(REVEAL_RULES,
        "<i id=a2></i><p id=b2 class=b2></p>"
        "<i id=x9 class=x9></i>" REVEAL_SVG("s9", "y9")
        "<div id=d14><img id=i14 class=t10 src=\"" GIF_AT(14) "\"></div>"
        "<canvas id=game></canvas>",
        300, ""));
    CHECK(settle_images());
    const ImageResources *images = &navigation.page.images;
    CHECK(images_find_background_node(images, by_id("b2")) == NULL);
    CHECK(images_find_node(images, by_id("s9")) == NULL);
    CHECK(images_find_node(images, by_id("i14")) == NULL);
    CHECK(step("document.getElementById('a2').classList.add('on2');"
               "document.getElementById('x9').remove();"
               "document.getElementById('d14').dataset.on=1"));
    unsigned frames = 0;
    while (frames < 64u && navigation_background_resources_pending(&navigation)) {
        CHECK(run_painting_frames(1));
        frames++;
    }
    bool b2 = image_resource_available(
        images_find_background_node(images, by_id("b2")));
    bool s9 = image_resource_available(images_find_node(images, by_id("s9")));
    bool i14 = image_resource_available(
        images_find_node(images, by_id("i14")));
    bool pending = navigation_background_resources_pending(&navigation);
    if (!b2 || !s9 || !i14 || pending)
        fprintf(stderr, "painting page reveal: %u frames background=%d svg=%d "
                "img=%d pending %d\n", frames, b2, s9, i14, pending);
    CHECK(b2 && s9 && i14 && !pending);
    CHECK(image_command_for(by_id("b2")) != NULL);
    CHECK(image_command_for(by_id("i14")) != NULL);
    CHECK(slots_match_table());
    return close_page();
}

#define SIZE_SVG "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/" \
    "svg' width='80' height='60'%3E%3Cpath d='M0 0h80v60H0z'/%3E%3C/svg%3E"
/* img.width and height are the size a loaded picture is shown at, without
   its padding and border; attributes and natural size stand in for it. */
static bool test_image_size_is_the_rendered_one(void)
{
    CHECK(open_page("img{display:block}"
                    "#pad{padding:5px;border:2px solid}",
                    "<img id=tall height=120 src=\"" SIZE_SVG "\">"
                    "<img id=pad height=30 src=\"" SIZE_SVG "\">"
                    "<img id=css width=10 style=width:40px src=\"" SIZE_SVG "\">"
                    "<img id=none width=70 height=9>", 3000, ""));
    static const char *const sizes[] = {
        "document.getElementById('tall').width===160"
        "&&document.getElementById('tall').height===120",
        "document.getElementById('pad').width===40"
        "&&document.getElementById('pad').height===30",
        "document.getElementById('css').width===40"
        "&&document.getElementById('css').height===30",
        "document.getElementById('none').width===70"
        "&&document.getElementById('none').height===9"
    };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
        CHECK(script_holds(sizes[i]));
    return close_page();
}

/* The picture of the video a page declares stands in for a player's poster,
   not for one of a muted loop that decorates the page. */
static bool test_decoration_video_has_no_declared_picture(void)
{
    CHECK(open_page("video{display:block;width:80px;height:60px}",
                    "<video id=player src=/a.mp4></video>"
                    "<video id=loop loop muted src=/b.mp4></video>"
                    "<script type=application/ld+json>{\"@type\":"
                    "\"VideoObject\",\"name\":\"Film\",\"thumbnailUrl\":\""
                    GIF "\",\"contentUrl\":\"/a.mp4\"}</script>", 3000, ""));
    const ImageResources *images = &navigation.page.images;
    CHECK(images_find_node(images, by_id("player")) != NULL);
    CHECK(images_find_node(images, by_id("loop")) == NULL);
    return close_page();
}

/* An <img> whose pixels arrive late, with width and height attributes and
   one specified width: its box comes from the attributes' ratio, so when
   the natural size is exactly that pair it paints in place
   (layout_ratio_image_slot). Any other size, or anything else that reads
   the natural size, relayouts. */
/* Past IMAGE_COUNT_EXEMPT_DATA_URL_BYTES, so the image count holds it. */
#define RATIO_PAD_64 "pppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppppp"
#define RATIO_PAD_1K RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 \
    RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 \
    RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 RATIO_PAD_64 \
    RATIO_PAD_64 RATIO_PAD_64
#define RATIO_PAD RATIO_PAD_1K RATIO_PAD_1K RATIO_PAD_1K RATIO_PAD_1K \
    RATIO_PAD_1K
#define RATIO_SVG(w, h) "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/" \
    "2000/svg' width='" #w "' height='" #h "'%3E%3Cdesc%3E" RATIO_PAD \
    "%3C/desc%3E%3Cpath d='M0 0h" #w "v" #h "H0z'/%3E%3C/svg%3E"
#define RATIO_IMG(attributes, style, w, h) "<img id=r " attributes \
    " alt='A red fox' style='" style "' src=\"" RATIO_SVG(w, h) "\">"
/* 3000 px of filler above the case keeps its image out of the first
   load; enough quota for every picture below. */
enum {
    RATIO_FILLER = 3000,
    RATIO_QUOTA = 256 * 1024,
    RATIO_DECODED_QUOTA = 2 * 1024 * 1024
};

typedef struct {
    const char *name;
    const char *css;
    const char *body;
} RatioCase;

/* A static page: a loaded 4 px image at the top (it spends an admission
   of 1), then filler, then the case in #case. Only `admitted` images load
   before the reader goes looking; the rest arrive when it scrolls to
   them. */
static bool open_ratio_page(const RatioCase *test, size_t admitted,
                            size_t encoded_quota)
{
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}b{display:block;height:1px}"
        "%s</style><body><img style='display:block;width:4px;height:4px' "
        "src='data:image/gif;p=" RATIO_PAD ";base64,"
        "R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw=='>", test->css);
    for (unsigned i = 0; i < RATIO_FILLER; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<b></b> ");
    length += (size_t) snprintf(html + length, sizeof(html) - length,
                                "<div id=case>%s</div>", test->body);
    for (unsigned i = 0; i < 600u; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<b></b> ");
    if (length + 1u >= sizeof(html)
        || !navigation_init(&navigation, &budget, 2)) return false;
    navigation.relayout_preview_threshold_us = UINT64_MAX;
    navigation_enable_external_resources(
        &navigation, 2, 32 * 1024, 32 * 1024, admitted, encoded_quota,
        32 * 1024, RATIO_DECODED_QUOTA, 1000);
    uint64_t generation = navigation_begin(&navigation);
    return navigation_commit_static_html(
               &navigation, generation, "https://img-relayout.test/", html,
               length, 480, NULL, NULL, true)
        && navigation_complete_layout_sync(&navigation) && settle_images();
}

static bool ratio_available(const lxb_dom_node_t *node)
{
    return image_resource_available(
        images_find_node(&navigation.page.images, (lxb_dom_node_t *) node));
}

/* The unloaded image's slot: a DRAW_IMAGE naming its node, no pixels. */
static const DrawCommand *ratio_slot_for(const lxb_dom_node_t *node)
{
    const LayoutDocument *layout = &navigation.page.layout;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_IMAGE && command->image == NULL
            && command->text == (const char *) node
            && (command->font_family & LAYOUT_IMAGE_SLOT_RATIO) != 0)
            return command;
    }
    return NULL;
}

static bool ratio_alt_text(const DrawCommand *command)
{
    return command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0;
}

/* The geometry of a page: its height and every command's box, without the
   alt text a late image leaves behind (retired, see test 7). */
typedef struct {
    DrawCommandType type;
    int x, y, width, height;
} RatioBox;
static RatioBox ratio_boxes[16384];
static size_t ratio_box_count;
static int ratio_page_height;

static bool ratio_snapshot(void)
{
    const LayoutDocument *layout = &navigation.page.layout;
    ratio_box_count = 0;
    ratio_page_height = layout->height;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (ratio_alt_text(command)) continue;
        if (ratio_box_count == sizeof(ratio_boxes) / sizeof(ratio_boxes[0]))
            return false;
        ratio_boxes[ratio_box_count++] = (RatioBox) {
            command->type, command->x, command->y,
            command->width, command->height };
    }
    return true;
}

static bool ratio_matches_snapshot(void)
{
    const LayoutDocument *layout = &navigation.page.layout;
    bool same = layout->height == ratio_page_height;
    if (!same)
        fprintf(stderr, "height %d, snapshot %d\n", layout->height,
                ratio_page_height);
    size_t at = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (ratio_alt_text(command)) continue;
        if (at == ratio_box_count) {
            fprintf(stderr, "more commands than the snapshot's %zu\n",
                    ratio_box_count);
            return false;
        }
        const RatioBox *box = &ratio_boxes[at++];
        if (box->type != command->type || box->x != command->x
            || box->y != command->y || box->width != command->width
            || box->height != command->height) {
            fprintf(stderr, "command %zu: type %d %d,%d %dx%d, snapshot "
                    "type %d %d,%d %dx%d\n", i, (int) command->type,
                    command->x, command->y, command->width, command->height,
                    (int) box->type, box->x, box->y, box->width, box->height);
            return false;
        }
    }
    if (at != ratio_box_count)
        fprintf(stderr, "%zu commands, snapshot %zu\n", at, ratio_box_count);
    return same && at == ratio_box_count;
}

static size_t ratio_relayouts(void)
{
    return navigation.performance.background_image_relayouts
        + navigation.performance.fast_relayouts
        + navigation.performance.full_relayouts;
}

/* The reader reaches the case and its picture arrives. *painted: it was
   published without a relayout. */
static bool ratio_arrive(bool *painted)
{
    lxb_dom_node_t *image = by_id("r");
    size_t paints = navigation.incremental_relayouts;
    size_t relayouts = ratio_relayouts();
    if (image == NULL || ratio_available(image)
        || !scroll_to_node(by_id("case"))
        || !navigation_complete_layout_sync(&navigation)
        || !ratio_available(image)) return false;
    *painted = navigation.incremental_relayouts > paints
        && ratio_relayouts() == relayouts;
    return image_command_for(image) != NULL;
}

/* The same page with the picture loaded before it is laid out, laid out
   again from scratch, against the snapshot. */
static bool ratio_fresh_build_matches(const RatioCase *test)
{
    if (!open_ratio_page(test, 64, RATIO_QUOTA)
        || (!ratio_available(by_id("r")) && !scroll_to_node(by_id("case")))
        || !ratio_available(by_id("r"))
        || !navigation_relayout(&navigation)
        || !navigation_complete_layout_sync(&navigation)) return false;
    bool same = ratio_matches_snapshot();
    return close_page() && same;
}

/* Late arrival, then a fresh build. `slot`: whether the unloaded image is a
   ratio slot; `painted`: whether its arrival painted in place. */
static bool ratio_case(const RatioCase *test, bool slot, bool painted)
{
    if (!open_ratio_page(test, 1, RATIO_QUOTA)) {
        fprintf(stderr, "%s: open\n", test->name);
        return false;
    }
    lxb_dom_node_t *image = by_id("r");
    if ((ratio_slot_for(image) != NULL) != slot) {
        fprintf(stderr, "%s: slot %d, want %d\n", test->name,
                ratio_slot_for(image) != NULL, slot);
        return false;
    }
    bool arrived_painted = false;
    if (!ratio_arrive(&arrived_painted)
        || arrived_painted != painted || !ratio_snapshot()) {
        fprintf(stderr, "%s: painted %d, want %d\n", test->name,
                arrived_painted, painted);
        return false;
    }
    if (!close_page() || !ratio_fresh_build_matches(test)) {
        fprintf(stderr, "%s: differs from a fresh build\n", test->name);
        return false;
    }
    return true;
}

/* 1. The core proof: a late picture of exactly its attributes' size paints
   in place, and the page is what laying it out loaded gives. */
static bool test_ratio_slot_matches_fresh_build(void)
{
    static const RatioCase cases[] = {
        {"link", ".w img{max-width:100%;height:auto !important}",
         "<p class=w><a href='#x'>"
         RATIO_IMG("width=250 height=142", "", 250, 142)
         "</a> A caption after the picture.</p>"},
        /* The article journey's thumbnails: inline in a link in a floated
           table figure, with Minerva's rules. */
        {"figure", ":root{--image-size-user:250px}"
         "figure{display:table;border-collapse:collapse;float:left;"
         "margin:0 .6em .6em 0}"
         "figcaption{display:table-caption;caption-side:bottom}"
         "img{max-width:100%}"
         ".f a > img{max-width:100% !important;height:auto !important}"
         ".f img[width='250']{height:auto;width:calc(var(--image-size-user)"
         " * var(--mw-file-upright,1))}",
         "<p>Text before.</p><figure class=f><a href='#x'>"
         RATIO_IMG("width=250 height=142", "", 250, 142)
         "</a><figcaption>A caption under the picture.</figcaption></figure>"
         "<p>Text beside the figure, long enough to wrap around it and "
         "run on below it.</p>"},
        {"block", "", RATIO_IMG("width=250 height=142",
                                "display:block;height:auto", 250, 142)
         "<p>Below.</p>"},
        {"floated", "", "<div>" RATIO_IMG("width=250 height=142",
                                          "float:left;height:auto", 250, 142)
         "Text beside the float, long enough to wrap around it and run on "
         "below it.</div><p>After.</p>"},
        {"in a float", "", "<div style='float:left;width:300px'>"
         RATIO_IMG("width=250 height=142", "height:auto", 250, 142)
         "</div>Text beside the float, long enough to wrap around it and "
         "run on below it.<p>After.</p>"},
        {"table cell", "", "<table><tr><td>"
         RATIO_IMG("width=250 height=142", "height:auto", 250, 142)
         "</td><td>Cell</td></tr></table>"},
        {"shrink-to-fit", "", "<div style='display:inline-block;"
         "border:1px solid #000'>"
         RATIO_IMG("width=250 height=142", "height:auto", 250, 142)
         "</div> after"},
        {"scaled down", "", "<div style='width:100px'>"
         RATIO_IMG("width=250 height=142", "height:auto", 250, 142)
         " words</div>"},
        {"padding and border", "",
         RATIO_IMG("width=250 height=142",
                   "height:auto;padding:3px;border:2px solid #000", 250, 142)},
        {"object-fit", "", RATIO_IMG("width=250 height=142",
                                     "height:auto;object-fit:cover", 250, 142)},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        CHECK(ratio_case(&cases[i], true, true));
    return true;
}

/* 2. One pixel off its attributes: laid out again. */
static bool test_ratio_slot_size_mismatch_relayouts(void)
{
    static const RatioCase test = {"mismatch", "",
        RATIO_IMG("width=250 height=188", "display:block;height:auto",
                  250, 187)};
    CHECK(ratio_case(&test, true, false));
    return true;
}

/* 3. The same ratio at twice the size (a 2x candidate) is another natural
   size, which shrink-to-fit reads: laid out again. */
static bool test_ratio_slot_scaled_source_relayouts(void)
{
    static const RatioCase test = {"2x", "",
        "<div style='display:inline-block'>"
        RATIO_IMG("width=250 height=142", "height:auto", 500, 284) "</div>"};
    CHECK(ratio_case(&test, true, false));
    return true;
}

/* 4. What reads the natural size other than through the attribute pair
   lays out no ratio slot, and relayouts as before. */
static bool test_ratio_slot_exclusions(void)
{
    static const RatioCase cases[] = {
        {"aspect-ratio", "", RATIO_IMG("width=250 height=142",
            "display:block;height:auto;aspect-ratio:2/1", 250, 142)},
        {"percentage width", "", RATIO_IMG("width=250 height=142",
            "display:block;width:50%;height:auto", 250, 142)},
        {"max-height min-content", "", RATIO_IMG("width=250 height=142",
            "display:block;height:auto;max-height:min-content", 250, 142)},
        {"absolute", "", "<div style='position:relative;height:300px'>"
         RATIO_IMG("width=250 height=142",
                   "position:absolute;top:0;left:0;height:auto", 250, 142)
         "</div>"},
        {"flex item", "", "<div style='display:flex'>"
         RATIO_IMG("width=250 height=142", "height:auto", 250, 142)
         "</div>"},
        {"grid item", "", "<div style='display:grid'>"
         RATIO_IMG("width=250 height=142", "height:auto", 250, 142)
         "</div>"},
        {"height only", "", RATIO_IMG("width=250 height=142",
            "display:block;width:auto", 250, 142)},
        {"zero width attribute", "", RATIO_IMG("width=0 height=142",
            "display:block;width:250px;height:auto", 250, 142)},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        CHECK(ratio_case(&cases[i], false, false));
    return true;
}

/* 5. Two late pictures reached at one scroll, one exact and one a pixel
   off: the check over every slot, before anything binds, refuses the
   paint, and the page is laid out again with both. (Here each arrives
   with its table entry. One already in the table, unloaded, when the
   layout was built goes through the same check, which reads every slot,
   not only the newly appended part of the table.) */
static bool test_ratio_slot_checks_before_binding(void)
{
    static const RatioCase test = {"pair", "",
        RATIO_IMG("width=250 height=142", "display:block;height:auto",
                  250, 142)
        "<img id=q width=250 height=188 style='display:block;height:auto' "
        "src=\"" RATIO_SVG(250, 187) "\">"};
    CHECK(open_ratio_page(&test, 1, RATIO_QUOTA));
    lxb_dom_node_t *image = by_id("r"), *other = by_id("q");
    CHECK(ratio_slot_for(image) != NULL);
    CHECK(ratio_slot_for(other) != NULL);
    bool painted = true;
    CHECK(ratio_arrive(&painted));
    CHECK(!painted);
    CHECK(ratio_available(other));
    CHECK(image_command_for(other) != NULL);
    CHECK(ratio_snapshot());
    CHECK(close_page());
    CHECK(ratio_fresh_build_matches(&test));
    return true;
}

/* 6. A painted ratio slot names its node, so a far reader's eviction may
   take it (its box does not depend on its resource): the page keeps its
   geometry, and the picture paints in place again when the reader is
   back. The encoded quota holds one of the two pictures (about 5.2 KB
   each), and its eviction room (a quarter free, see
   navigation_image_quota_room) is less than one, so reaching either
   picture evicts the other. The decoded quota cannot force this here:
   display retargeting drops a far raster to its encoded bytes first. */
static bool test_ratio_slot_eviction_keeps_geometry(void)
{
    static const RatioCase test = {"evicted", "",
        RATIO_IMG("width=250 height=142", "display:block;height:auto",
                  250, 142)
        "<div style='height:3000px'></div><div id=far>"
        "<img id=s width=250 height=143 style='display:block;height:auto' "
        "src=\"" RATIO_SVG(250, 143) "\"></div>"};
    CHECK(open_ratio_page(&test, 1, 6 * 1024));
    lxb_dom_node_t *image = by_id("r"), *far = by_id("s");
    size_t relayouts = ratio_relayouts();
    bool painted = false;
    CHECK(ratio_arrive(&painted));
    CHECK(painted);
    CHECK(ratio_snapshot());
    size_t evictions = navigation.performance.viewport_image_evictions;
    CHECK(scroll_to_node(by_id("far")));
    CHECK(ratio_available(far));
    CHECK(!ratio_available(image));
    CHECK(navigation.performance.viewport_image_evictions > evictions);
    CHECK(ratio_matches_snapshot());
    size_t paints = navigation.incremental_relayouts;
    CHECK(scroll_to_node(by_id("case")));
    CHECK(ratio_available(image));
    CHECK(image_command_for(image) != NULL);
    CHECK(navigation.incremental_relayouts > paints);
    CHECK(ratio_relayouts() == relayouts);
    CHECK(ratio_matches_snapshot());
    CHECK(slots_match_table());
    return close_page();
}

/* 7. Its alt text is retired when the picture binds, as a fixed slot's. */
static bool test_ratio_slot_retires_alt_text(void)
{
    static const RatioCase test = {"alt", "", RATIO_IMG(
        "width=250 height=142", "display:block;height:auto", 250, 142)};
    CHECK(open_ratio_page(&test, 1, RATIO_QUOTA));
    lxb_dom_node_t *image = by_id("r");
    const LayoutDocument *layout = &navigation.page.layout;
    size_t alt = SIZE_MAX;
    for (size_t i = 0; i < layout->count; i++)
        if (ratio_alt_text(&layout->commands[i])
            && layout->commands[i].image == (const ImageResource *) image)
            alt = i;
    CHECK(alt != SIZE_MAX);
    CHECK(layout->commands[alt].opacity_scale != 0);
    bool painted = false;
    CHECK(ratio_arrive(&painted));
    CHECK(painted);
    CHECK(layout->commands[alt].opacity_scale == 0);
    CHECK((layout->commands[alt].radius & LAYOUT_TEXT_FIND_EXCLUDED) != 0);
    return close_page();
}

/* An unloaded floated picture's alt text is painted inside the float's box
   and clipped there; it is no part of the lines beside the float. Those
   lines are where they would be with no alt text, for a box from the
   attribute ratio and for one from both dimensions. */
#define FLOAT_ALT_CASE(alt, style) "<div><img id=r width=250 height=142 " \
    alt " style='float:left;" style "' src=\"" RATIO_SVG(250, 142) "\">" \
    "Text beside the float, long enough to wrap around it and run on " \
    "below it.</div><p>After.</p>"
static bool float_alt_matches(const RatioCase *without, const RatioCase *with)
{
    CHECK(open_ratio_page(without, 1, RATIO_QUOTA));
    CHECK(!ratio_available(by_id("r")));
    CHECK(ratio_snapshot());
    CHECK(close_page());
    CHECK(open_ratio_page(with, 1, RATIO_QUOTA));
    CHECK(!ratio_available(by_id("r")));
    CHECK(ratio_matches_snapshot());
    return close_page();
}

static bool test_float_alt_text_leaves_lines_alone(void)
{
    static const RatioCase cases[] = {
        {"ratio", "", FLOAT_ALT_CASE("", "height:auto")},
        {"ratio alt", "", FLOAT_ALT_CASE("alt='A red fox'", "height:auto")},
        {"fixed", "", FLOAT_ALT_CASE("", "width:250px;height:142px")},
        {"fixed alt", "", FLOAT_ALT_CASE("alt='A red fox'",
                                         "width:250px;height:142px")},
    };
    CHECK(float_alt_matches(&cases[0], &cases[1]));
    CHECK(float_alt_matches(&cases[2], &cases[3]));
    return true;
}

/* 9. A picture's box that sets a baseline: a baseline-aligned flex or grid
   item, an inline-flex, inline-grid, inline-block or button, a table cell,
   a line with other text. Unloaded, the box also paints its alt text; the
   alt text of a box that holds a slot is no baseline candidate (the
   picture's box, which the slot keeps, is), so when the picture arrives
   in place the page is what laying it out loaded gives. Each case paints
   in place, or relayouts, as `painted` says; either way it must match. */
#define SLOT_IMG(style) RATIO_IMG("width=250 height=142", style, 250, 142)
#define SLOT_RATIO SLOT_IMG("height:auto")
#define SLOT_FIXED SLOT_IMG("width:250px;height:142px")
#define SLOT_NO_ALT(style) "<img id=r width=250 height=142 alt='' style='" \
    style "' src=\"" RATIO_SVG(250, 142) "\">"
#define SLOT_FLEX_BASELINE(item) "<div style='display:flex;" \
    "align-items:baseline'>" item "<div>Text</div></div>"
typedef struct {
    RatioCase test;
    bool painted;
} SlotBaselineCase;

static bool test_slot_baseline_contexts_match_fresh_build(void)
{
    static const SlotBaselineCase cases[] = {
        {{"flex baseline ratio", "", SLOT_FLEX_BASELINE("<div>" SLOT_RATIO "</div>")}, true},
        {{"flex baseline fixed", "", SLOT_FLEX_BASELINE("<div>" SLOT_FIXED "</div>")}, true},
        {{"flex baseline ratio no alt", "", SLOT_FLEX_BASELINE(
            "<div>" SLOT_NO_ALT("height:auto") "</div>")}, true},
        {{"flex baseline fixed no alt", "", SLOT_FLEX_BASELINE(
            "<div>" SLOT_NO_ALT("width:250px;height:142px") "</div>")}, true},
        {{"flex baseline float fixed", "", SLOT_FLEX_BASELINE(
            "<div style='width:300px'>"
            SLOT_IMG("float:left;width:250px;height:142px") "</div>")}, true},
        {{"flex baseline float ratio", "", SLOT_FLEX_BASELINE(
            "<div style='width:300px'>" SLOT_IMG("float:left;height:auto")
            "</div>")}, true},
        {{"flex baseline link ratio", "", SLOT_FLEX_BASELINE(
            "<a href='#x'>" SLOT_RATIO "</a>")}, true},
        {{"flex baseline link fixed", "", SLOT_FLEX_BASELINE(
            "<a href='#x'>" SLOT_FIXED "</a>")}, true},
        {{"flex baseline bordered link", "", SLOT_FLEX_BASELINE(
            "<a href='#x' style='border:1px solid #000'>" SLOT_RATIO "</a>")}, true},
        {{"flex baseline text first", "", SLOT_FLEX_BASELINE(
            "<div>Caption " SLOT_RATIO "</div>")}, true},
        {{"flex baseline text after", "", SLOT_FLEX_BASELINE(
            "<div>" SLOT_RATIO " caption</div>")}, true},
        {{"flex baseline wrap", "", "<div style='display:flex;flex-wrap:wrap;"
          "align-items:baseline'><div>" SLOT_RATIO "</div><div>Text</div></div>"}, true},
        {{"flex align-self baseline", "", "<div style='display:flex'>"
          "<div style='align-self:baseline'>" SLOT_RATIO "</div>"
          "<div style='align-self:baseline'>Text</div></div>"}, true},
        {{"flex center", "", "<div style='display:flex;align-items:center'><div>"
          SLOT_RATIO "</div><div>Text</div></div>"}, true},
        {{"flex default", "", "<div style='display:flex'><div>" SLOT_RATIO
          "</div><div>Text</div></div>"}, true},
        {{"natural column in inline-block", "", "before <span style='"
          "display:inline-block'><div style='display:flex;flex-direction:column'>"
          "<div>" SLOT_RATIO "</div><div>Text</div></div></span> after"}, true},
        {{"grid baseline", "", "<div style='display:grid;grid-template-columns:"
          "auto auto;align-items:baseline'><div>" SLOT_RATIO "</div>"
          "<div>Text</div></div>"}, true},
        {{"grid default", "", "<div style='display:grid;grid-template-columns:"
          "auto auto'><div>" SLOT_RATIO "</div><div>Text</div></div>"}, true},
        {{"inline-flex ratio", "", "<div style='display:inline-flex'><span>"
          SLOT_RATIO "</span></div> after"}, true},
        {{"inline-flex fixed", "", "<div style='display:inline-flex'><span>"
          SLOT_FIXED "</span></div> after"}, true},
        {{"inline-flex float fixed", "", "<div style='display:inline-flex'>"
          "<span style='display:block;width:300px'>"
          SLOT_IMG("float:left;width:250px;height:142px") "</span></div> after"}, true},
        {{"inline-grid ratio", "", "before <span style='display:inline-grid'><span>"
          SLOT_RATIO "</span></span> after"}, true},
        {{"inline-grid fixed", "", "before <span style='display:inline-grid'><span>"
          SLOT_FIXED "</span></span> after"}, true},
        {{"inline-block ratio", "", "before <span style='display:inline-block'>"
          SLOT_RATIO "</span> after"}, true},
        {{"inline-block caption", "", "before <span style='display:inline-block'>"
          SLOT_RATIO "<br>caption</span> after"}, true},
        {{"inline-block float fixed", "", "before <span style='display:inline-block;"
          "width:300px'>" SLOT_IMG("float:left;width:250px;height:142px")
          "</span> after"}, true},
        {{"inline-block float ratio", "", "before <span style='display:inline-block;"
          "width:300px'>" SLOT_IMG("float:left;height:auto") "</span> after"}, true},
        {{"inline-table", "", "before <span style='display:inline-table'>"
          SLOT_RATIO "</span> after"}, true},
        {{"button ratio", "", "before <button>" SLOT_RATIO "</button> after"}, true},
        {{"button fixed", "", "before <button>" SLOT_FIXED "</button> after"}, true},
        {{"list item", "", "<ul><li>" SLOT_RATIO " item</li></ul>"}, true},
        {{"table cell baseline", "", "<table><tr><td style='vertical-align:baseline'>"
          SLOT_RATIO "</td><td style='vertical-align:baseline'>Cell</td></tr></table>"}, true},
        {{"table cell text first", "", "<table><tr><td style='vertical-align:baseline'>"
          "Caption " SLOT_RATIO "</td><td style='vertical-align:baseline'>Cell</td>"
          "</tr></table>"}, true},
        {{"vertical-align middle", "", "Before " SLOT_IMG("height:auto;"
          "vertical-align:middle") " after"}, true},
        {{"vertical-align top", "", "Before " SLOT_IMG("height:auto;"
          "vertical-align:top") " after"}, true},
        {{"vertical-align text-bottom", "", "Before " SLOT_IMG("height:auto;"
          "vertical-align:text-bottom") " after"}, true},
        {{"min-width", "", SLOT_IMG("height:auto;min-width:300px") " after"}, true},
        {{"max-width", "", SLOT_IMG("height:auto;max-width:100px") " after"}, true},
        {{"min-height", "", SLOT_IMG("height:auto;min-height:200px") " after"}, true},
        {{"max-height", "", SLOT_IMG("height:auto;max-height:100px") " after"}, true},
        {{"border-box padding", "", SLOT_IMG("height:auto;box-sizing:border-box;"
          "padding:4px") " after"}, true},
        {{"centered", "", "<p style='text-align:center'>" SLOT_RATIO "</p>"}, true},
        {{"line-height 0", "", "<p style='line-height:0'>" SLOT_RATIO " text</p>"}, true},
        {{"picture", "", "<picture>" SLOT_RATIO "</picture> after"}, true},
        {{"transform", "", SLOT_IMG("height:auto;transform:translateX(4px)")
          " after"}, true},
        {{"filter", "", SLOT_IMG("height:auto;filter:grayscale(1)") " after"}, true},
        {{"relative", "", SLOT_IMG("height:auto;position:relative;top:3px")
          " after"}, true},
        {{"inline background", "", "<span style='background:#ff0;padding:2px'>"
          SLOT_RATIO "</span> text"}, true},
        {{"inline border", "", "<span style='border:1px solid #000'>"
          SLOT_RATIO "</span> text"}, true},
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const SlotBaselineCase *slot = &cases[i];
        const RatioCase *test = &slot->test;
        bool painted = false;
        bool opened = open_ratio_page(test, 1, RATIO_QUOTA);
        bool arrived = opened && ratio_arrive(&painted) && ratio_snapshot();
        bool closed = opened && close_page();
        bool same = arrived && closed && ratio_fresh_build_matches(test);
        if (!same || painted != slot->painted) {
            fprintf(stderr, "%s: arrived %d painted %d (want %d) fresh %d\n",
                    test->name, arrived, painted, slot->painted, same);
            ok = false;
        }
    }
    return ok;
}

int main(int argc, char **argv)
{
    budget_init(&budget, 48 * MIB);
    if (!budget_install_lexbor(&budget)) return 1;
    static const struct {
        const char *name;
        bool (*run)(void);
    } tests[] = {
        {"new source", test_new_source_examines_one_image},
        {"reveal", test_revealed_image_is_found},
        {"failed image", test_failed_image_waits_for_new_source},
        {"failed image rebuild", test_rebuild_leaves_failed_image},
        {"inserted subtrees", test_inserted_subtrees_are_walked},
        {"inserted relatives", test_insertion_styles_relatives},
        {"revealed later images", test_revealed_later_images_resolve},
        {"reveal look stops", test_reveal_look_stops_when_nothing_changed},
        {"reveal look and eviction", test_reveal_look_leaves_evicted_images},
        {"new sheet", test_new_sheet_still_walks_document},
        {"geometry write", test_geometry_write_keeps_table},
        {"adoption", test_adoption_keeps_other_styles},
        {"read sheet images", test_read_sheet_still_finds_images},
        {"unaccounted images", test_unaccounted_images_rebuild_table},
        {"unaccounted images dropped sheet",
         test_unaccounted_images_with_dropped_sheet},
        {"unaccounted images read", test_unaccounted_images_after_read},
        {"unaccounted images read dropped sheet",
         test_unaccounted_images_after_read_dropped_sheet},
        {"read then part-way append", test_read_then_part_way_append_rebuilds},
        {"read after part-way append keeps scopes",
         test_read_after_part_way_append_keeps_scopes},
        {"style leaves in place", test_style_leaves_in_place},
        {"user rules outlive styles", test_user_rules_outlive_styles},
        {"rewritten style kept", test_rewritten_style_kept},
        {"equal style replacement", test_equal_style_replacement},
        {"motion leaves with its style", test_motion_leaves_with_style},
        {"script reads", test_script_reads},
        {"forced layout", test_forced_layout_adopted_when_table_unchanged},
        {"sibling list", test_long_sibling_list_keeps_styles},
        {"first free", test_first_free_leaves_layout_cache},
        {"grown page free", test_grown_page_free_leaves_layout_cache},
        {"gathering", test_far_image_changes_gather},
        {"held box", test_held_image_still_moves_layout},
        {"full table", test_viewport_admits_past_full_table},
        {"resting queue rank", test_resting_queue_stays_within_rank},
        {"resting queue look settles", test_resting_queue_look_settles},
        {"resting queue yields to reader", test_resting_queue_yields_to_reader},
        {"painting page settles", test_painting_page_settles_without_idle_turns},
        {"painting page reveal", test_painting_page_loads_revealed_images},
        {"static count", test_scroll_admits_past_count_on_static_page},
        {"shared flow", test_viewport_batch_shares_one_flow},
        {"eviction geometry", test_eviction_keeps_page_geometry},
        {"byte quota", test_viewport_admits_past_byte_quota},
        {"oversized inline icon", test_oversized_inline_icon},
        {"quota-shrunk picture", test_quota_shrunk_picture_grows},
        {"shared surfaces under byte pressure", test_viewport_evicts_shared_surfaces},
        {"sticky icons under byte pressure", test_viewport_keeps_sticky_icons},
        {"fixed layer icons", test_fixed_layer_icons},
        {"inserted wrapper svg", test_inserted_wrapper_finds_inline_svg},
        {"evicted stays loaded", test_evicted_image_stays_loaded_to_script},
        {"evicted new source", test_evicted_image_new_source_loads_again},
        {"image size", test_image_size_is_the_rendered_one},
        {"decoration video", test_decoration_video_has_no_declared_picture},
        {"ratio slot", test_ratio_slot_matches_fresh_build},
        {"ratio mismatch", test_ratio_slot_size_mismatch_relayouts},
        {"ratio 2x", test_ratio_slot_scaled_source_relayouts},
        {"ratio exclusions", test_ratio_slot_exclusions},
        {"ratio check before binding", test_ratio_slot_checks_before_binding},
        {"ratio eviction", test_ratio_slot_eviction_keeps_geometry},
        {"ratio alt text", test_ratio_slot_retires_alt_text},
        {"float alt text", test_float_alt_text_leaves_lines_alone},
        {"slot baselines", test_slot_baseline_contexts_match_fresh_build},
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (argc > 1 && strcmp(argv[1], tests[i].name) != 0) continue;
        bool ok = tests[i].run();
        printf("%s: %s\n", tests[i].name, ok ? "ok" : "FAILED");
        if (!ok) failed = 1;
    }
    puts(failed ? "img-relayout-tests status=FAIL"
                : "img-relayout-tests status=PASS");
    return failed;
}

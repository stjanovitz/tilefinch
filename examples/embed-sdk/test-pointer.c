/* Pointer presses on the page: which element each one targets, and which
   events reach the page, recorded by listeners into the title. */
#include <tilefinch/embed.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "pointer:%d %s\n", __LINE__, #x); return 1; } } while (0)

enum { WIDTH = 800, HEIGHT = 480 };
static const char *font;

/* Listeners on window (w), document (d), the html element (h) and body (b)
   append "<where>:<event>@<target>" for pointerdown (pd), mousedown (md),
   pointerup (pu), mouseup (mu) and click (c); window's click also gives
   the client position. */
#define LOG_SCRIPT "<script>let log=[];" \
    "const tag=t=>t===window?'W':t===document?'D':t.nodeType===1?t.tagName:'?';" \
    "const short={pointerdown:'pd',mousedown:'md',pointerup:'pu',mouseup:'mu',click:'c'};" \
    "for(const [o,n] of [[window,'w'],[document,'d'],[document.documentElement,'h'],[document.body,'b']])" \
    "for(const ty in short)o.addEventListener(ty,e=>{log.push(n+':'+short[ty]+'@'+tag(e.target)+" \
    "(n==='w'&&ty==='click'?'('+e.clientX+','+e.clientY+')':''));document.title=log.join(' ')});" \
    "</script>"
#define HEAD "<!doctype html><meta name=viewport content='width=device-width, initial-scale=1'><title>-</title>"

/* The body box is 40,40 to 760,240; the card is 40,40 to 240,80. */
static const char spots_page[] = HEAD
    "<style>body{margin:40px;height:200px;background:#eee}"
    "p{margin:0;width:200px;height:40px;background:#ccc}</style><p>card</p>" LOG_SCRIPT;

static TilefinchView *open_input_page(const char *html, bool file_inputs, bool multitouch)
{
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.width = WIDTH;
    cfg.height = HEIGHT;
    cfg.sans_font_path = font;
    cfg.handle_file_inputs = file_inputs;
    cfg.multitouch = multitouch;
    TilefinchView *v = tilefinch_view_create(&cfg, NULL, 0);
    if (v && !tilefinch_view_load_html(v, "https://pointer.test/", html, strlen(html))) {
        tilefinch_view_destroy(v);
        return NULL;
    }
    return v;
}

static TilefinchView *open_page(const char *html, bool file_inputs)
{
    return open_input_page(html, file_inputs, false);
}

/* Steps the view; returns the last READY frame's pixel at x, y, or -1. */
static int steps(TilefinchView *v, unsigned n, int x, int y)
{
    int pixel = -1;
    for (unsigned i = 0; i < n; ++i) {
        TilefinchStep s = tilefinch_view_step(v, 16);
        if (s.paint == TILEFINCH_PAINT_READY && x >= 0)
            pixel = s.frame.pixels[(size_t)y * s.frame.stride_pixels + (size_t)x];
    }
    return pixel;
}

/* A press at one point and a release at another, with steps between. */
static void press(TilefinchView *v, int x0, int y0, int x1, int y1)
{
    tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, x0, y0);
    steps(v, 4, -1, -1);
    tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, x1, y1);
    steps(v, 30, -1, -1);
}

static int expect_title(const char *what, TilefinchView *v, const char *want)
{
    char title[1024] = "";
    tilefinch_view_title(v, title, sizeof title);
    if (!strcmp(title, want)) return 0;
    fprintf(stderr, "%s:\n  got  %s\n  want %s\n", what, title, want);
    return 1;
}

/* The full sequence for a press and release on one element, bubbling
   through the listeners from the first one given. */
#define SEQ_B(t, click) "b:pd@" t " h:pd@" t " d:pd@" t " w:pd@" t " b:md@" t " h:md@" t " d:md@" t \
    " w:md@" t " b:pu@" t " h:pu@" t " d:pu@" t " w:pu@" t " b:mu@" t " h:mu@" t " d:mu@" t " w:mu@" t \
    " b:c@" t " h:c@" t " d:c@" t " w:c@" t click
#define SEQ_H(t, click) "h:pd@" t " d:pd@" t " w:pd@" t " h:md@" t " d:md@" t " w:md@" t \
    " h:pu@" t " d:pu@" t " w:pu@" t " h:mu@" t " d:mu@" t " w:mu@" t " h:c@" t " d:c@" t " w:c@" t click

/* A press and release on one spot: on a child, on the body box with no
   child, below the body box and on the body's margin. Below the body and
   on the margin no element has a box, so the press is on the html
   element, as in browsers. */
static int test_spots(void)
{
    static const struct { const char *what; int x, y; const char *want; } spots[] = {
        {"card", 60, 60, SEQ_B("P", "(60,60)")},
        {"body, no child", 300, 150, SEQ_B("BODY", "(300,150)")},
        {"below the body box", 300, 400, SEQ_H("HTML", "(300,400)")},
        {"body margin", 10, 10, SEQ_H("HTML", "(10,10)")},
    };
    for (size_t i = 0; i < sizeof spots / sizeof *spots; ++i) {
        TilefinchView *v = open_page(spots_page, false);
        CHECK(v);
        steps(v, 120, -1, -1);
        press(v, spots[i].x, spots[i].y, spots[i].x, spots[i].y);
        CHECK(!expect_title(spots[i].what, v, spots[i].want));
        CHECK(tilefinch_view_destroy(v));
    }
    return 0;
}

/* Down and up target their respective elements. The click belongs to
   their nearest common ancestor, at the release coordinates. */
static int test_split(void)
{
    static const struct { const char *what; int x0, y0, x1, y1; const char *want; } presses[] = {
        {"card to body", 60, 60, 300, 150,
         "b:pd@P h:pd@P d:pd@P w:pd@P b:md@P h:md@P d:md@P w:md@P "
         "b:pu@BODY h:pu@BODY d:pu@BODY w:pu@BODY b:mu@BODY h:mu@BODY d:mu@BODY w:mu@BODY "
         "b:c@BODY h:c@BODY d:c@BODY w:c@BODY(300,150)"},
        {"empty to card", 300, 400, 60, 60,
         "h:pd@HTML d:pd@HTML w:pd@HTML h:md@HTML d:md@HTML w:md@HTML "
         "b:pu@P h:pu@P d:pu@P w:pu@P b:mu@P h:mu@P d:mu@P w:mu@P "
         "h:c@HTML d:c@HTML w:c@HTML(60,60)"},
        {"card to empty", 60, 60, 300, 400,
         "b:pd@P h:pd@P d:pd@P w:pd@P b:md@P h:md@P d:md@P w:md@P "
         "h:pu@HTML d:pu@HTML w:pu@HTML h:mu@HTML d:mu@HTML w:mu@HTML "
         "h:c@HTML d:c@HTML w:c@HTML(300,400)"},
    };
    for (size_t i = 0; i < sizeof presses / sizeof *presses; ++i) {
        TilefinchView *v = open_page(spots_page, false);
        CHECK(v);
        steps(v, 120, -1, -1);
        press(v, presses[i].x0, presses[i].y0, presses[i].x1, presses[i].y1);
        CHECK(!expect_title(presses[i].what, v, presses[i].want));
        CHECK(tilefinch_view_destroy(v));
    }
    return 0;
}

/* A menu that a click anywhere outside it closes. Every click also counts
   in the text at the top, so that each one paints a frame. */
static const char menu_page[] = HEAD
    "<style>body{margin:0;background:#fff}#m{position:absolute;left:500px;top:300px;width:200px;"
    "height:100px;background:#f00}</style><p id=n>0</p><div id=m>item</div>"
    "<script>const m=document.getElementById('m'),n=document.getElementById('n');let clicks=0;"
    "document.addEventListener('click',e=>{n.textContent=++clicks;document.title=e.target.tagName+clicks;"
    "if(!m.contains(e.target))m.style.display='none'})</script>";

static int test_menu(void)
{
    TilefinchView *v = open_page(menu_page, false);
    CHECK(v);
    CHECK(steps(v, 120, 650, 380) == 0xf800);
    /* Inside the menu: it stays open. */
    tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 520, 320);
    tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 520, 320);
    CHECK(steps(v, 60, 650, 380) == 0xf800);
    /* On empty page area: it closes. */
    tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 100, 420);
    tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 100, 420);
    CHECK(steps(v, 60, 650, 380) == 0xffff);
    CHECK(tilefinch_view_destroy(v));
    if (tilefinch_features() & TILEFINCH_FEATURE_MULTITOUCH) {
        v = open_input_page(menu_page, false, true);
        CHECK(v && steps(v, 120, 650, 380) == 0xf800);
        CHECK(tilefinch_view_contact(v, 42, TILEFINCH_POINTER_DOWN, 100, 420));
        CHECK(tilefinch_view_contact(v, 42, TILEFINCH_POINTER_CANCEL, 100, 420));
        CHECK(!expect_title("cancelled tap", v, "-"));
        CHECK(tilefinch_view_contact(v, 43, TILEFINCH_POINTER_DOWN, 100, 420));
        CHECK(tilefinch_view_contact(v, 43, TILEFINCH_POINTER_UP, 100, 420));
        CHECK(steps(v, 60, 650, 380) == 0xffff);
        CHECK(!expect_title("tap below menu", v, "HTML1"));
        CHECK(tilefinch_view_destroy(v));
    }
    return 0;
}

/* The modal backdrop targets the dialog, never the page behind it,
   even where no element has a box. A host request that
   owns input (here a file input waiting for its answer) refuses every
   press, on empty area too. */
static const char modal_page[] = HEAD
    "<style>body{margin:40px;height:200px}p{margin:0;width:200px;height:40px}</style><p>behind</p>"
    "<dialog id=dl><p>modal</p></dialog>" LOG_SCRIPT
    "<script>document.getElementById('dl').showModal()</script>";
static const char file_page[] = HEAD
    "<style>body{margin:40px;height:200px}input{display:block;width:200px;height:40px}</style>"
    "<input type=file>" LOG_SCRIPT;

static int test_modal(void)
{
    TilefinchView *v = open_page(modal_page, false);
    CHECK(v);
    steps(v, 120, -1, -1);
    press(v, 60, 60, 60, 60);
    CHECK(!expect_title("behind a dialog", v, SEQ_B("DIALOG", "(60,60)")));
    CHECK(tilefinch_view_destroy(v));
    v = open_page(modal_page, false);
    CHECK(v);
    steps(v, 120, -1, -1);
    press(v, 300, 420, 300, 420);
    CHECK(!expect_title("empty area behind a dialog", v, SEQ_B("DIALOG", "(300,420)")));
    CHECK(tilefinch_view_destroy(v));

    v = open_page(file_page, true);
    CHECK(v);
    steps(v, 120, -1, -1);
    press(v, 60, 60, 60, 60);
    TilefinchEvent event;
    bool asked = false;
    while (tilefinch_view_poll_event(v, &event)) asked |= event.kind == TILEFINCH_EVENT_FILE_INPUT;
    CHECK(asked);
    char before[1024] = "", after[1024] = "";
    CHECK(tilefinch_view_title(v, before, sizeof before));
    CHECK(!tilefinch_view_pointer(v, TILEFINCH_POINTER_DOWN, 300, 420));
    CHECK(!tilefinch_view_pointer(v, TILEFINCH_POINTER_UP, 300, 420));
    steps(v, 30, -1, -1);
    CHECK(tilefinch_view_title(v, after, sizeof after) && !strcmp(before, after));
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    font = argv[1];
    if (!strcmp(argv[2], "spots")) return test_spots();
    if (!strcmp(argv[2], "split")) return test_split();
    if (!strcmp(argv[2], "menu")) return test_menu();
    if (!strcmp(argv[2], "modal")) return test_modal();
    fprintf(stderr, "unknown case %s\n", argv[2]);
    return 2;
}

#include "tilefinch/budget.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/layout.h"
#include "tilefinch/media_hls.h"
#include "tilefinch/media_mp4.h"
#include "tilefinch/reader_mode.h"
#include "tilefinch/render.h"
#include "tilefinch/resources.h"
#include "tilefinch/session.h"
#include "tilefinch/style.h"
#include "../src/image_decode_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void js_wasm_release_idle_runtime(void);

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "OOM-TEST FAIL %s:%d: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef void (*OomJourneyFn)(Budget *budget);

static int run_oom_sweep(const char *name, OomJourneyFn fn,
                         size_t budget_limit, size_t max_steps,
                         bool needs_lexbor)
{
    size_t exercised = 0;
    for (size_t step = 0; step < max_steps; step++) {
        Budget budget;
        budget_init(&budget, budget_limit);
        if (needs_lexbor && !budget_install_lexbor(&budget)) {
            fprintf(stderr, "OOM sweep %s step=%zu: lexbor install failed\n",
                    name, step);
            return 1;
        }
        budget_inject_failure_after(&budget, step);
        fn(&budget);
        size_t injected = budget.injected_failure_count;
        budget_clear_failure_injection(&budget);
        js_wasm_release_idle_runtime();
        if (needs_lexbor && !budget_uninstall_lexbor(&budget)) {
            fprintf(stderr, "OOM sweep %s step=%zu: lexbor uninstall failed\n",
                    name, step);
            return 1;
        }
        if (budget.current != 0) {
            fprintf(stderr,
                    "OOM LEAK in %s at fail-after=%zu (injected=%zu): "
                    "budget.current=%zu\n",
                    name, step, injected, budget.current);
            return 1;
        }
        if (injected == 0) break;
        exercised++;
    }
    if (exercised == 0) {
        fprintf(stderr, "OOM sweep %s exercised 0 injected failures\n", name);
        return 1;
    }
    printf("oom-sweep %-28s ok (%zu failure points verified, 0 leaks)\n",
           name, exercised);
    return 0;
}

static void journey_html_css_layout_render(Budget *budget)
{
    static const char html[] =
        "<!doctype html><html><head><style>"
        ":root{--c:#235;--w:48px}"
        "body{margin:0;display:grid;grid-template-columns:1fr 1fr;gap:4px}"
        ".card{display:flex;flex-direction:column;padding:4px;"
        "background:linear-gradient(90deg,var(--c),#89a);"
        "clip-path:inset(2px round 4px);box-shadow:0 1px 2px rgba(0,0,0,.3)}"
        "table{width:100%;border-collapse:collapse}td{border:1px solid #444}"
        "@media (max-width:480px){.card{width:calc(var(--w) + 12px)}}"
        "</style></head><body>"
        "<div class=card><h2>Title</h2><p>Hello <b>world</b></p>"
        "<form><input value=abc><button>Go</button></form></div>"
        "<table><tr><td>A</td><td>B</td></tr></table>"
        "<svg width=16 height=16 viewBox='0 0 16 16'>"
        "<circle cx=8 cy=8 r=6 fill='#f00'/></svg>"
        "</body></html>";
    PocDocument doc = {0};
    if (document_parse(&doc, budget, html, sizeof(html) - 1u, 64)) {
        Stylesheet sheet = {0};
        if (stylesheet_build(&sheet, budget, &doc, 240)) {
            LayoutDocument layout = {0};
            if (layout_build(&layout, budget, &doc, &sheet, NULL, NULL, 240)) {
                uint16_t pixels[32 * 32];
                memset(pixels, 0, sizeof(pixels));
                TileCache cache = {0};
                if (tile_cache_init(&cache, budget, &layout, 2)
                    && tile_cache_set_frame(&cache, pixels, 32u * 32u)) {
                    (void) tile_cache_render_frame(&cache, 0, 32, 32, NULL);
                }
                tile_cache_destroy(&cache);
            }
            layout_destroy(&layout);
        }
        stylesheet_destroy(&sheet);
    }
    document_destroy(&doc);
}

static void journey_js_dom_runtime(Budget *budget)
{
    static const char html[] =
        "<!doctype html><html><body>"
        "<div id=root class='a b'><span id=s>x</span></div>"
        "<script>"
        "var r = document.getElementById('root');"
        "for (var i = 0; i < 4; i++) {"
        "  var p = document.createElement('p');"
        "  p.textContent = 'item-' + i;"
        "  p.setAttribute('data-k', String(i));"
        "  r.appendChild(p);"
        "}"
        "r.addEventListener('click', function(){ r.dataset.seen = '1'; });"
        "r.dispatchEvent(new Event('click'));"
        "var cs = getComputedStyle(r); void cs.display;"
        "</script></body></html>";
    PocDocument doc = {0};
    if (document_parse(&doc, budget, html, sizeof(html) - 1u, 64)) {
        ScriptResult result = {0};
        (void) scripts_run_document_at(&doc, budget, 2u * 1024u * 1024u, 100u,
                                       "https://oom-js.test/", &result);
    }
    document_destroy(&doc);
}

static void journey_image_decode_png_svg(Budget *budget)
{
    /* Minimal valid 1x1 RGBA PNG. */
    static const unsigned char png_1x1[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
        0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
        0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
        0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99,
        0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
        0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
    };
    static const char svg_doc[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
        "<rect x='1' y='1' width='14' height='14' fill='#0af'/>"
        "<circle cx='8' cy='8' r='5' fill='#f80'/></svg>";

    unsigned char *enc = budget_malloc(budget, sizeof(png_1x1));
    if (enc != NULL) {
        memcpy(enc, png_1x1, sizeof(png_1x1));
        ImageResource res = {0};
        res.encoded = enc;
        res.encoded_length = sizeof(png_1x1);
        res.width = 1;
        res.height = 1;
        res.source_width = 1;
        res.source_height = 1;
        unsigned char *pixels = NULL;
        if (image_resource_decode_checked(&res, budget, &pixels)
                == IMAGE_DECODE_SUCCEEDED
            && pixels != NULL) {
            image_resource_free_decoded(budget, pixels);
        }
        budget_free(budget, enc);
    }

    unsigned char *senc = budget_malloc(budget, sizeof(svg_doc) - 1u);
    if (senc != NULL) {
        memcpy(senc, svg_doc, sizeof(svg_doc) - 1u);
        ImageResource sres = {0};
        sres.encoded = senc;
        sres.encoded_length = sizeof(svg_doc) - 1u;
        sres.width = 16;
        sres.height = 16;
        sres.source_width = 16;
        sres.source_height = 16;
        sres.retarget_flags = IMAGE_RETARGET_VECTOR;
        unsigned char *pixels = NULL;
        if (image_resource_decode_checked(&sres, budget, &pixels)
                == IMAGE_DECODE_SUCCEEDED
            && pixels != NULL) {
            image_resource_free_decoded(budget, pixels);
        }
        budget_free(budget, senc);
    }
}

static void journey_session_cookies_cache_storage(Budget *budget)
{
    BrowserSession session = {0};
    browser_session_init(&session, budget, 256u * 1024u);
    (void) browser_session_cookie_set_http(
        &session, "https://oom.example/app",
        "sid=abc123; Path=/; Secure; HttpOnly; SameSite=Lax");
    (void) browser_session_cookie_set_http(
        &session, "https://oom.example/app",
        "pref=dark; Domain=oom.example; Path=/");
    char header[256];
    (void) browser_session_cookie_header(
        &session, "https://oom.example/app/page", header, sizeof(header));
    static const char body[] = "cached response payload body";
    (void) browser_session_cache_put_http(
        &session, "https://oom.example/asset.js",
        (const unsigned char *) body, sizeof(body) - 1u,
        "\"etag1\"", "Wed, 21 Oct 2026 07:28:00 GMT",
        "application/javascript", "max-age=600", NULL, 1001);
    browser_session_destroy(&session);
}

static void journey_media_hls_and_csp(Budget *budget)
{
    static const char m3u8[] =
        "#EXTM3U\n"
        "#EXT-X-VERSION:3\n"
        "#EXT-X-TARGETDURATION:6\n"
        "#EXTINF:6.0,\n"
        "seg0.ts\n"
        "#EXTINF:5.5,\n"
        "seg1.ts\n"
        "#EXT-X-ENDLIST\n";
    char err[128] = {0};
    MediaHlsPlaylist *playlist = media_hls_playlist_parse(
        budget, "https://media.example/live/index.m3u8",
        (const unsigned char *) m3u8, sizeof(m3u8) - 1u, err, sizeof(err));
    if (playlist != NULL) {
        (void) media_hls_playlist_kind(playlist);
        media_hls_playlist_destroy(playlist);
    }

    TilefinchContentSecurityPolicy csp = {0};
    static const char csp_hdr[] =
        "Content-Security-Policy: default-src 'self' https://cdn.example; "
        "script-src 'nonce-abc' 'strict-dynamic'; frame-ancestors 'self'\r\n";
    (void) tilefinch_csp_parse_response_headers(
        &csp, "https://media.example/", csp_hdr, sizeof(csp_hdr) - 1u, false);
}

static void journey_reader_mode(Budget *budget)
{
    static const char html[] =
        "<!doctype html><html><head><title>Article</title></head><body>"
        "<nav><a href='/'>Home</a></nav>"
        "<article><h1>Headline</h1>"
        "<p>First paragraph of an article with enough words to trigger "
        "simplified reader extraction cleanly across multiple sentences.</p>"
        "<p>Second paragraph describing PSP safety hardening under tight "
        "memory limits and deterministic allocation failure sweeps.</p>"
        "</article></body></html>";
    PocDocument doc = {0};
    if (document_parse(&doc, budget, html, sizeof(html) - 1u, 64)) {
        Stylesheet sheet = {0};
        if (stylesheet_build(&sheet, budget, &doc, 480)) {
            ReaderDocumentAnalysis analysis = {0};
            (void) reader_document_prepare_with_stylesheet(
                &doc, &sheet, &analysis);
        }
        stylesheet_destroy(&sheet);
    }
    document_destroy(&doc);
}

static void journey_webgl_and_wasm(Budget *budget)
{
    static const char html[] =
        "<!doctype html><html><body>"
        "<canvas id='c' width='16' height='16'></canvas>"
        "<script>"
        "var c=document.getElementById('c');"
        "var gl=c.getContext('webgl');"
        "if(gl){"
        "  gl.clearColor(0.2,0.4,0.6,1);gl.clear(gl.COLOR_BUFFER_BIT);"
        "  var b=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,b);"
        "  gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([0,0,1,0,0,1]),gl.STATIC_DRAW);"
        "  var tx=gl.createTexture();gl.bindTexture(gl.TEXTURE_2D,tx);"
        "  gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,2,2,0,gl.RGBA,gl.UNSIGNED_BYTE,new Uint8Array(16));"
        "  gl.deleteTexture(tx);gl.deleteBuffer(b);"
        "}"
        "var wasm=new Uint8Array([0,97,115,109,1,0,0,0,1,5,1,96,0,1,127,3,2,1,0,7,5,1,1,102,0,0,10,6,1,4,0,65,42,11]);"
        "if(typeof WebAssembly!=='undefined'&&WebAssembly.validate(wasm)){"
        "  var inst=new WebAssembly.Instance(new WebAssembly.Module(wasm));"
        "  void inst.exports.f();"
        "}"
        "</script></body></html>";
    PocDocument doc = {0};
    if (document_parse(&doc, budget, html, sizeof(html) - 1u, 64)) {
        ScriptResult result = {0};
        (void) scripts_run_document_at(&doc, budget, 3u * 1024u * 1024u, 120u,
                                       "https://oom-gl-wasm.test/", &result);
    }
    document_destroy(&doc);
}

int main(void)
{
    CHECK(run_oom_sweep("html-css-layout-render",
                        journey_html_css_layout_render,
                        8u * 1024u * 1024u, 600u, true) == 0);
    CHECK(run_oom_sweep("js-dom-runtime",
                        journey_js_dom_runtime,
                        8u * 1024u * 1024u, 500u, true) == 0);
    CHECK(run_oom_sweep("webgl-and-wasm",
                        journey_webgl_and_wasm,
                        10u * 1024u * 1024u, 500u, true) == 0);
    CHECK(run_oom_sweep("image-decode-png-svg",
                        journey_image_decode_png_svg,
                        4u * 1024u * 1024u, 128u, false) == 0);
    CHECK(run_oom_sweep("session-cookies-cache",
                        journey_session_cookies_cache_storage,
                        2u * 1024u * 1024u, 128u, false) == 0);
    CHECK(run_oom_sweep("media-hls-csp",
                        journey_media_hls_and_csp,
                        2u * 1024u * 1024u, 96u, false) == 0);
    CHECK(run_oom_sweep("reader-mode",
                        journey_reader_mode,
                        8u * 1024u * 1024u, 300u, true) == 0);
    puts("oom-fault-injection-tests status=PASS");
    return 0;
}

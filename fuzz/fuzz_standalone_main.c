/* Deterministic CTest smoke runner for all 9 airlock LibFuzzer targets.
   Feeds curated crash-regression seeds plus deterministic PRNG mutations into
   every airlock target and verifies zero crashes and zero Budget leaks. */
#include "fuzz_airlock.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int (*AirlockFuzzFn)(const uint8_t *data, size_t size);

typedef struct {
    const uint8_t *bytes;
    size_t length;
} BinarySeed;

static uint64_t xorshift64(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static void run_airlock_binary(const char *name, AirlockFuzzFn fn,
                               const BinarySeed *seeds, size_t seed_count,
                               size_t mutations)
{
    uint64_t rng = UINT64_C(0x517cc1b727220a95);
    for (size_t i = 0; i < seed_count; i++) {
        (void) fn(seeds[i].bytes, seeds[i].length);
    }
    uint8_t buf[512];
    for (size_t m = 0; m < mutations; m++) {
        const BinarySeed *base = &seeds[m % seed_count];
        size_t len = base->length;
        if (len > sizeof(buf)) len = sizeof(buf);
        if (len != 0) memcpy(buf, base->bytes, len);
        size_t edits = 1u + (size_t) (xorshift64(&rng) % 6u);
        for (size_t e = 0; e < edits; e++) {
            uint64_t r = xorshift64(&rng);
            if ((r & 7u) == 0 && len < sizeof(buf)) {
                buf[len++] = (uint8_t) (r >> 8);
            } else if ((r & 7u) == 1 && len > 1u) {
                len--;
            } else if (len != 0) {
                buf[(size_t) (r >> 16) % len] ^= (uint8_t) (r >> 8);
            }
        }
        (void) fn(buf, len);
    }
    printf("airlock-fuzz-smoke %s: seeds=%zu mutations=%zu status=PASS\n",
           name, seed_count, mutations);
}

#define BINARY_SEED(lit) { (const uint8_t *) (lit), sizeof(lit) - 1u }

static void run_airlock(const char *name, AirlockFuzzFn fn,
                        const char *const *seeds, size_t seed_count,
                        size_t mutations)
{
    BinarySeed binary[16];
    size_t count = seed_count < 16u ? seed_count : 16u;
    for (size_t i = 0; i < count; i++) {
        binary[i].bytes = (const uint8_t *) seeds[i];
        binary[i].length = strlen(seeds[i]);
    }
    run_airlock_binary(name, fn, binary, count, mutations);
}

int main(void)
{
    static const char *const css_seeds[] = {
        "@scope (.card) to (.limit) { , .a { color: red; } }",
        "@scope (.card) { , { .b { color: blue; } } }",
        ":is(]:,[:has(a)]) { color: rgb(from var(--a, red) r g b / 0.5); }",
        "@keyframes k { from { transform: rotate(999999deg); } to { opacity: 0; } }",
        "@property --x { syntax: '<length>'; inherits: false; initial-value: 10px; }",
        "div { font: italic bold 16px/1.5 'A', 'B', serif; clip-path: polygon(0 0, 100% 0, 50% 100%); }",
    };
    static const char *const clip_seeds[] = {
        "polygon(0 0, 10px 0, 10px 10px)",
        "path('M 0 0 L 10 10 Z')",
        "inset(10px 20px round 5px)",
        "circle(50% at 50% 50%)",
        "ellipse(999999px 999999px at -500000px 0)",
        "rect(0 10px 10px 0)",
    };
    static const BinarySeed image_seeds[] = {
        BINARY_SEED("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x02\x00\x00\x00"),
        BINARY_SEED("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x01\x00\x00\x00\x01\x00\x00\x08\x06\x00\x00\x00"),
        BINARY_SEED("\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00\xff\xd9"),
        BINARY_SEED("GIF89a\x01\x00\x01\x00\x80\x00\x00\xff\xff\xff\x00\x00\x00!\xf9\x04\x00\x00\x00\x00\x00,\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02D\x01\x00;"),
        BINARY_SEED("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'><rect width='16' height='16' fill='red'/></svg>"),
        BINARY_SEED("<svg viewBox='0 0 999999 999999'><path d='M0 0 L10 10 Z'/></svg>"),
    };
    static const char *const csp_seeds[] = {
        "content-security-policy: script-src 'self' 'wasm-unsafe-eval'; frame-ancestors 'self'\n",
        "Cross-Origin-Resource-Policy: same-site\r\nX-Frame-Options: SAMEORIGIN\r\n",
        "content-security-policy: default-src 'none'; script-src 'nonce-abc+/' 'strict-dynamic'\n",
        "Cross-Origin-Resource-Policy: same-origin\nCross-Origin-Resource-Policy: cross-origin\n",
        "../../../etc/passwd",
        "https://user:pass@[::1]:8080/a/../b?q=1#f",
    };
    static const BinarySeed media_seeds[] = {
        BINARY_SEED("\x00\x00\x00\x18" "ftypisom\x00\x00\x02\x00isomiso2"),
        BINARY_SEED("#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:6\n#EXTINF:6.0,\nseg0.ts\n#EXT-X-ENDLIST\n"),
        BINARY_SEED("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360\nlow.m3u8\n"),
        BINARY_SEED("\xff\xfb\x90\x00\x00\x00\x00\x00Xing\x00\x00\x00\x0f\x00\x00\x00\x10"),
        BINARY_SEED("ID3\x03\x00\x00\x00\x00\x00\x10TIT2\x00\x00\x00\x05\x00\x00\x00test"),
        BINARY_SEED("\x01\x42\x00\x1e\xff\xe1\x00\x05\x67\x42\x00\x1e\x9a"),
    };
    static const char *const html_seeds[] = {
        "<!doctype html><style>div{width:0;height:0;clip-path:path('M 0 0 L 10 10 Z');backdrop-filter:blur(2px);transform:rotate(15deg)}</style><div>hi</div>",
        "<table><tr><td rowspan=999999 colspan=99>a</td><td>b</td></tr></table>",
        "<div style='width:20px;text-wrap:balance'>superlongword and another word</div>",
        "<div style='direction:rtl;unicode-bidi:bidi-override'>abc 123 \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d</div>",
        "<div style='position:sticky;top:10%;overflow:auto;height:20px'><p>1</p><p>2</p></div>",
        "<svg width=10 height=10><use href='#x'/><g id=x><use href='#x'/></g></svg>",
    };
    static const BinarySeed js_dom_seeds[] = {
        BINARY_SEED("\x00" "const p=Proxy.revocable([],{});p.revoke();document.body.classList.add('z');new URL('https://a.test/x?k=1#h');"),
        BINARY_SEED("\x00" "const s=a.attachShadow({mode:'open'});s.innerHTML='<slot></slot>';a.cloneNode(true);getComputedStyle(a).color;"),
        BINARY_SEED("\x00" "const r=document.createRange();r.selectNodeContents(a);r.toString();t.innerHTML='<i>1</i>';"),
        BINARY_SEED("\x00" "Array.prototype.push=null;Set.prototype.add=null;new Intl.NumberFormat('en-US').format(1234.5);"),
        BINARY_SEED("\x01" "<!doctype html><body><script>document.cookie='a=1';location.hash='#x';</script></body>"),
    };
    static const char *const http_cookie_seeds[] = {
        "__Host-sid=abc; Secure; Path=/; HttpOnly; SameSite=Strict\n__Secure-tok=1; Secure; Max-Age=60\n",
        "a=1; Domain=fuzz.test; Path=/dir; Expires=Wed, 21 Oct 2030 07:28:00 GMT\n",
        "Cross-Origin-Resource-Policy: same-origin\r\nStrict-Transport-Security: max-age=31536000; includeSubDomains\r\nX-Content-Type-Options: nosniff\r\n",
        "https://0x7f000001:8080/a%2e%2e/b?q=%00",
        "ms0:/PSP/GAME/tilefinch/../../secret",
    };
    static const uint8_t wasm_valid_mem[] = {
        0,97,115,109,1,0,0,0,1,11,2,96,1,127,1,127,96,2,127,127,0,
        3,3,2,0,1,5,4,1,1,1,2,7,25,3,6,109,101,109,111,114,121,2,0,
        4,108,111,97,100,0,0,5,115,116,111,114,101,0,1,10,19,2,7,0,
        32,0,45,0,0,11,9,0,32,0,32,1,58,0,0,11
    };
    static const uint8_t wasm_import_call[] = {
        0,97,115,109,1,0,0,0,1,5,1,96,0,1,127,
        2,9,1,3,101,110,118,1,102,0,0,3,2,1,0,7,8,1,4,99,97,108,108,0,1,
        10,6,1,4,0,16,0,11
    };
    static const uint8_t wasm_bad_header[] = { 0,97,115,109,0,0,0,0,0xff,0xff };
    static const BinarySeed wasm_seeds[] = {
        { wasm_valid_mem, sizeof(wasm_valid_mem) },
        { wasm_import_call, sizeof(wasm_import_call) },
        { wasm_bad_header, sizeof(wasm_bad_header) },
    };

    static const BinarySeed stateful_dom_seeds[] = {
        BINARY_SEED("\x00\x01\x02\x13\x03\x24\x04\x05\x05\x10\x06\x07\x0e\x00\x01\x02"),
        BINARY_SEED("\x09\x11\x0c\x02\x0a\x03\x0b\x04\x0d\x00\x0f\x01\x05\x00\x02\x01"),
        BINARY_SEED("\x07\x12\x08\x23\x04\x00\x01\x01\x06\x02\x0e\x03"),
    };
    static const BinarySeed storage_update_seeds[] = {
        BINARY_SEED("TFUPv1\x00\x00\x00\x01\x00\x01\x00\x00\x00\x3b\x09" "EBOOT.PBP"),
        BINARY_SEED("TFVPv1\x00\x00\x00\x01\x00\x01\x00\x00\x00\x40\x0d" "model-info.tfv"),
        BINARY_SEED("TFMP\x01\x02\x00\x00\x00\x00\x00\x01\x00\x00\x00\x02\x00\x00\x00\x03\x00\x01\x00\x02\x00\x00\x00\x04hi"),
        BINARY_SEED("ABCD-EFGH-2345"),
    };
    static const BinarySeed webgl_reader_seeds[] = {
        BINARY_SEED("\x00" "<!doctype html><body><article><h1>T</h1><p>First long paragraph for reader extraction.</p><p>Second paragraph.</p></article></body>"),
        BINARY_SEED("\x00" "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'><circle cx='8' cy='8' r='4'/></svg>"),
        BINARY_SEED("\x01\x0f\x0f\x10\x10\x04\x00\x03"),
        BINARY_SEED("\x01\xff\x00\x80\x01\x05\x02\x06"),
    };

    run_airlock("css-parser", tilefinch_fuzz_css_parser_one_input,
                css_seeds, sizeof(css_seeds) / sizeof(css_seeds[0]), 96);
    run_airlock("clip-shape", tilefinch_fuzz_clip_shape_one_input,
                clip_seeds, sizeof(clip_seeds) / sizeof(clip_seeds[0]), 128);
    run_airlock_binary("image-decode", tilefinch_fuzz_image_decode_one_input,
                       image_seeds, sizeof(image_seeds) / sizeof(image_seeds[0]), 128);
    run_airlock("csp-security-gate", tilefinch_fuzz_csp_security_gate_one_input,
                csp_seeds, sizeof(csp_seeds) / sizeof(csp_seeds[0]), 128);
    run_airlock_binary("media-demux", tilefinch_fuzz_media_demux_one_input,
                       media_seeds, sizeof(media_seeds) / sizeof(media_seeds[0]), 128);
    run_airlock("html-layout-render", tilefinch_fuzz_html_layout_render_one_input,
                html_seeds, sizeof(html_seeds) / sizeof(html_seeds[0]), 64);
    run_airlock_binary("js-dom-runtime", tilefinch_fuzz_js_dom_runtime_one_input,
                       js_dom_seeds, sizeof(js_dom_seeds) / sizeof(js_dom_seeds[0]), 24);
    run_airlock("http-cookies-paths", tilefinch_fuzz_http_cookies_paths_one_input,
                http_cookie_seeds,
                sizeof(http_cookie_seeds) / sizeof(http_cookie_seeds[0]), 128);
    run_airlock_binary("wasm-module", tilefinch_fuzz_wasm_module_one_input,
                       wasm_seeds, sizeof(wasm_seeds) / sizeof(wasm_seeds[0]),
                       24);
    run_airlock_binary("stateful-dom-gc",
                       tilefinch_fuzz_stateful_dom_gc_one_input,
                       stateful_dom_seeds,
                       sizeof(stateful_dom_seeds) / sizeof(stateful_dom_seeds[0]),
                       16);
    run_airlock_binary("storage-zip-update",
                       tilefinch_fuzz_storage_zip_update_one_input,
                       storage_update_seeds,
                       sizeof(storage_update_seeds) / sizeof(storage_update_seeds[0]),
                       128);
    run_airlock_binary("webgl-reader-svg",
                       tilefinch_fuzz_webgl_reader_svg_one_input,
                       webgl_reader_seeds,
                       sizeof(webgl_reader_seeds) / sizeof(webgl_reader_seeds[0]),
                       24);
    puts("tilefinch-airlock-fuzz-smoke-tests status=PASS");
    return 0;
}

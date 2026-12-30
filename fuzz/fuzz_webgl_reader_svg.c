/* Airlock LibFuzzer target: Reader mode extraction + WebGL JS bridge +
   inline SVG & computed-style stress. Asserts zero Budget leaks after every
   input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/reader_mode.h"
#include "tilefinch/style.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void js_wasm_release_idle_runtime(void);

int tilefinch_fuzz_webgl_reader_svg_one_input(const uint8_t *data, size_t size)
{
    if (size == 0) return 0;
    if (size > 16u * 1024u) size = 16u * 1024u;

    Budget budget;
    budget_init(&budget, 10u * 1024u * 1024u);
    if (!budget_install_lexbor(&budget)) abort();

    if ((data[0] & 1u) == 0u) {
        /* Mode A: Reader mode + stylesheet extraction on hostile HTML/SVG. */
        PocDocument doc = {0};
        if (document_parse(&doc, &budget, (const char *) (data + 1u),
                           size - 1u, 64)) {
            Stylesheet sheet = {0};
            if (stylesheet_build(&sheet, &budget, &doc, 480)) {
                ReaderDocumentAnalysis analysis = {0};
                (void) reader_document_prepare_with_stylesheet(
                    &doc, &sheet, &analysis);
            }
            stylesheet_destroy(&sheet);
        }
        document_destroy(&doc);
    } else {
        /* Mode B: WebGL context + shaders/buffers/textures/draw + readPixels
           parameterized by fuzz bytes. */
        static const char html[] =
            "<!doctype html><html><body>"
            "<canvas id='c' width='32' height='32'></canvas>"
            "</body></html>";
        PocDocument doc = {0};
        if (document_parse(&doc, &budget, html, sizeof(html) - 1u, 64)) {
            ScriptResult result = {0};
            ScriptRuntime *rt = script_runtime_create_deferred(
                &doc, &budget, 4u * 1024u * 1024u, 120u,
                "https://webgl-fuzz.test/", NULL, &result);
            if (rt != NULL) {
                uint8_t b0 = size > 1u ? data[1] : 0u;
                uint8_t b1 = size > 2u ? data[2] : 0u;
                uint8_t b2 = size > 3u ? data[3] : 0u;
                uint8_t b3 = size > 4u ? data[4] : 0u;
                char script[1536];
                snprintf(
                    script, sizeof(script),
                    "try{"
                    "var c=document.getElementById('c');"
                    "c.width=%u;c.height=%u;"
                    "var gl=c.getContext('webgl');"
                    "if(gl){"
                    "gl.viewport(0,0,%u,%u);"
                    "gl.clearColor(%u/255,%u/255,%u/255,1);"
                    "gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);"
                    "var vs=gl.createShader(gl.VERTEX_SHADER);"
                    "gl.shaderSource(vs,'attribute vec2 p;void main(){gl_Position=vec4(p,0.,1.);}');"
                    "gl.compileShader(vs);"
                    "var fs=gl.createShader(gl.FRAGMENT_SHADER);"
                    "gl.shaderSource(fs,'precision mediump float;void main(){gl_FragColor=vec4(1.,0.,0.,1.);}');"
                    "gl.compileShader(fs);"
                    "var pr=gl.createProgram();gl.attachShader(pr,vs);gl.attachShader(pr,fs);"
                    "gl.linkProgram(pr);gl.useProgram(pr);"
                    "var b=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,b);"
                    "gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([0,0,1,0,0,1]),gl.STATIC_DRAW);"
                    "var loc=gl.getAttribLocation(pr,'p');"
                    "if(loc>=0){gl.enableVertexAttribArray(loc);gl.vertexAttribPointer(loc,2,gl.FLOAT,false,0,0);}"
                    "gl.drawArrays(%u,%u,%u);"
                    "var tx=gl.createTexture();gl.bindTexture(gl.TEXTURE_2D,tx);"
                    "gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,%u,%u,0,gl.RGBA,gl.UNSIGNED_BYTE,new Uint8Array(%u));"
                    "var px=new Uint8Array(16);"
                    "gl.readPixels(0,0,2,2,gl.RGBA,gl.UNSIGNED_BYTE,px);"
                    "gl.deleteTexture(tx);gl.deleteBuffer(b);gl.deleteProgram(pr);"
                    "gl.deleteShader(vs);gl.deleteShader(fs);"
                    "}}catch(e){}",
                    (unsigned) ((b0 & 31u) + 1u),
                    (unsigned) ((b1 & 31u) + 1u),
                    (unsigned) ((b2 & 63u) + 1u),
                    (unsigned) ((b3 & 63u) + 1u),
                    (unsigned) b0, (unsigned) b1, (unsigned) b2,
                    (unsigned) (b0 & 7u),
                    (unsigned) (b1 & 3u),
                    (unsigned) ((b2 & 7u) + 1u),
                    (unsigned) ((b0 & 7u) + 1u),
                    (unsigned) ((b1 & 7u) + 1u),
                    (unsigned) (((b0 & 7u) + 1u) * ((b1 & 7u) + 1u) * 4u));
                (void) script_runtime_evaluate_diagnostic(
                    rt, script, "<webgl>", &result);
                script_runtime_destroy(rt);
            }
        }
        document_destroy(&doc);
    }

    js_wasm_release_idle_runtime();
    if (!budget_uninstall_lexbor(&budget) || budget.current != 0) {
        fprintf(stderr, "fuzz_webgl_reader_svg leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_webgl_reader_svg_one_input(data, size);
}
#endif

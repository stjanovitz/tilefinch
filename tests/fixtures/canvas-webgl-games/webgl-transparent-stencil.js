(() => {
  "use strict";
  const assert = (ok, why) => { if (!ok) throw new Error(why); };
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 8;
  document.body.appendChild(canvas);
  const gl = canvas.getContext("webgl", {alpha:true, stencil:true,
    premultipliedAlpha:true, preserveDrawingBuffer:true});
  assert(gl && gl.getContextAttributes().alpha && gl.getContextAttributes().stencil,
    "software stencil context did not admit alpha");
  const pixel = (x, y) => {
    const data = new Uint8Array(4);
    gl.readPixels(x, y, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, data);
    return String(data);
  };
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.enable(gl.SCISSOR_TEST);
  gl.scissor(0, 0, 4, 8);
  gl.clearColor(0.5, 0, 0, 0.5);
  gl.clear(gl.COLOR_BUFFER_BIT);
  assert(pixel(0, 0) === "128,0,0,128" && pixel(7, 0) === "0,0,0,0",
    "drawing-buffer clear alpha or scissor");
  gl.colorMask(false, false, false, true);
  gl.clearColor(0, 0, 1, 1);
  gl.scissor(0, 0, 1, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  assert(pixel(0, 0) === "128,0,0,255", "alpha-only clear");
  gl.disable(gl.SCISSOR_TEST);
  gl.colorMask(true, true, true, true);

  const shader = (kind, code) => {
    const s = gl.createShader(kind);
    gl.shaderSource(s, code);
    gl.compileShader(s);
    assert(gl.getShaderParameter(s, gl.COMPILE_STATUS), gl.getShaderInfoLog(s));
    return s;
  };
  const program = gl.createProgram();
  gl.attachShader(program, shader(gl.VERTEX_SHADER,
    "attribute vec2 p;void main(){gl_Position=vec4(p,0.,1.);}"));
  gl.attachShader(program, shader(gl.FRAGMENT_SHADER,
    "precision mediump float;void main(){gl_FragColor=vec4(0.,0.5,0.,0.5);}"));
  gl.linkProgram(program);
  assert(gl.getProgramParameter(program, gl.LINK_STATUS), gl.getProgramInfoLog(program));
  gl.useProgram(program);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1,-1,3,-1,-1,3]), gl.STATIC_DRAW);
  const position = gl.getAttribLocation(program, "p");
  gl.enableVertexAttribArray(position);
  gl.vertexAttribPointer(position, 2, gl.FLOAT, false, 0, 0);
  gl.enable(gl.BLEND);
  gl.blendFuncSeparate(gl.ONE, gl.ONE_MINUS_SRC_ALPHA, gl.ZERO, gl.ONE);
  gl.drawArrays(gl.TRIANGLES, 0, 3);
  assert(pixel(2, 2) === "64,128,0,128", "separate alpha must preserve destination");
  gl.blendFuncSeparate(gl.ONE, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  gl.drawArrays(gl.TRIANGLES, 0, 3);
  assert(pixel(2, 2) === "32,192,0,192" && pixel(7, 2) === "0,192,0,128",
    "source-over must retain the actual alpha");

  const copy = document.createElement("canvas");
  copy.width = copy.height = 8;
  const ctx = copy.getContext("2d");
  ctx.drawImage(canvas, 0, 0);
  assert(String(ctx.getImageData(2, 5, 1, 1).data) === "43,255,0,192",
    "2D snapshot should use straight instead of premultiplied colors");
  assert(gl.getError() === gl.NO_ERROR, "unexpected GL error");
  globalThis.pocSummary = "WEBGL-TRANSPARENT-STENCIL-PASS";
})();

(() => {
  "use strict";
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 16;
  document.body.appendChild(canvas);
  const gl = canvas.getContext("webgl", {
    alpha: false, antialias: true, stencil: true, preserveDrawingBuffer: true,
  });
  const assert = (ok, why) => { if (!ok) throw new Error(why); };
  assert(gl.getContextAttributes().stencil && gl.getParameter(gl.STENCIL_BITS) === 8
    && !gl.getContextAttributes().alpha && !gl.getContextAttributes().antialias,
    "bounded opaque stencil was not provided");
  const compile = (kind, source) => {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    assert(gl.getShaderParameter(shader, gl.COMPILE_STATUS), gl.getShaderInfoLog(shader));
    return shader;
  };
  const program = gl.createProgram();
  gl.attachShader(program, compile(gl.VERTEX_SHADER,
    "attribute vec2 aPosition;void main(){gl_Position=vec4(aPosition,0.,1.);}"));
  gl.attachShader(program, compile(gl.FRAGMENT_SHADER,
    "precision mediump float;uniform vec4 uColor;void main(){gl_FragColor=uColor;}"));
  gl.linkProgram(program);
  assert(gl.getProgramParameter(program, gl.LINK_STATUS), gl.getProgramInfoLog(program));
  gl.useProgram(program);
  const buffer = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1, 1,-1, -1,1, -1,1, 1,-1, 1,1,
  ]), gl.STATIC_DRAW);
  const at = gl.getAttribLocation(program, "aPosition");
  gl.enableVertexAttribArray(at);
  gl.vertexAttribPointer(at, 2, gl.FLOAT, false, 0, 0);
  const color = gl.getUniformLocation(program, "uColor");
  const draw = () => gl.drawArrays(gl.TRIANGLES, 0, 6);
  const pixel = (x, y) => {
    const rgba = new Uint8Array(4);
    gl.readPixels(x, y, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
    return rgba.join(",");
  };
  gl.clearColor(0, 0, 1, 1);
  gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
  gl.stencilMask(0x0f);
  gl.enable(gl.SCISSOR_TEST);
  gl.scissor(0, 0, 8, 16);
  gl.clearStencil(0x21);
  gl.clear(gl.STENCIL_BUFFER_BIT);
  gl.disable(gl.SCISSOR_TEST);
  gl.stencilMask(0xff);
  gl.enable(gl.STENCIL_TEST);
  gl.enable(gl.DEPTH_TEST);
  gl.depthFunc(gl.NEVER);
  gl.depthMask(false);
  gl.colorMask(false, false, false, false);
  gl.stencilFunc(gl.EQUAL, 1, 0xff);
  gl.stencilOpSeparate(gl.FRONT, gl.KEEP, gl.INCR, gl.KEEP);
  gl.stencilOpSeparate(gl.BACK, gl.KEEP, gl.ZERO, gl.KEEP);
  assert(gl.getParameter(gl.STENCIL_BACK_PASS_DEPTH_FAIL) === gl.ZERO
    && gl.getParameter(gl.STENCIL_PASS_DEPTH_FAIL) === gl.INCR
    && !gl.getParameter(gl.DEPTH_WRITEMASK)
    && gl.isEnabled(gl.STENCIL_TEST), "separate state not reflected");
  draw();
  gl.finish(); // A synchronous flush must retain the stencil for later commands.
  assert(pixel(4, 4) === "0,0,255,255", "stencil writes leaked into color/alpha");
  gl.disable(gl.DEPTH_TEST);
  gl.colorMask(false, true, false, true);
  gl.stencilFunc(gl.EQUAL, 2, 0xff);
  gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
  gl.uniform4f(color, 1, 1, 0, 1);
  draw();
  assert(pixel(4, 4) === "0,255,255,255"
    && pixel(12, 4) === "0,0,255,255", "incorrect stencil/depth/RGB mask result");
  gl.stencilFuncSeparate(gl.BACK, gl.EQUAL, 3, 0xff);
  gl.drawArrays(gl.TRIANGLES, 0, 6);
  assert(gl.getError() === gl.INVALID_OPERATION, "mismatched face refs accepted");
  gl.stencilFunc(gl.EQUAL, 2, 0xff);
  gl.colorMask(true, true, true, true);
  gl.uniform4f(color, 1, 0, 0, 1);
  draw();
  assert(pixel(4, 12) === "255,0,0,255" && pixel(12, 12) === "0,0,255,255",
    "stencil did not survive color mask changes");

  gl.clearStencil(255);
  gl.clear(gl.STENCIL_BUFFER_BIT);
  gl.frontFace(gl.CW);
  gl.stencilFunc(gl.ALWAYS, 0, 0xff);
  gl.stencilOpSeparate(gl.BACK, gl.KEEP, gl.KEEP, gl.INCR_WRAP);
  gl.colorMask(false, false, false, false);
  draw();
  gl.stencilFunc(gl.EQUAL, 0, 0xff);
  gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
  gl.colorMask(true, true, true, true);
  draw();
  assert(pixel(12, 12) === "255,0,0,255",
    "back-face increment did not wrap 255 to 0");

  gl.stencilFunc(gl.EQUAL, 2, 0xff);
  canvas.width = 15; // Discards the old drawing buffer, including stencil.
  gl.viewport(0, 0, 15, 16);
  gl.clearColor(0, 0, 1, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  draw();
  assert(gl.getError() === gl.NO_ERROR && pixel(4, 4) === "0,0,255,255",
    "resize inherited stale stencil");
  gl.clearStencil(1);
  gl.clear(gl.STENCIL_BUFFER_BIT);
  gl.finish();
  gl.stencilMask(0);
  gl.colorMask(false, false, false, false);
  canvas.width = 16;
  canvas.width = 15;
  assert(pixel(4, 4) === "0,0,0,255", "coalesced resize did not clear color");
  gl.colorMask(true, true, true, true);
  gl.stencilFunc(gl.EQUAL, 1, 0xff);
  draw();
  assert(pixel(4, 4) === "0,0,0,255", "coalesced resize kept old stencil");
  gl.stencilFunc(gl.EQUAL, 0, 0xff);
  draw();
  assert(pixel(4, 4) === "255,0,0,255", "resize obeyed the author's stencil mask");
  globalThis.pocSummary = "WEBGL-STENCIL-PASS";
})()

(async () => {
  "use strict";
  const assert = (ok, why) => { if (!ok) throw new Error(why); };
  const source = new ImageData(new Uint8ClampedArray([
    239,31,17,255, 239,31,17,255, 17,31,239,255, 17,31,239,255,
  ]), 2, 2);
  const makeLarge = () => createImageBitmap(source,
    { resizeWidth: 576, resizeHeight: 576, resizeQuality: "pixelated" });
  let bitmap = await makeLarge();
  assert(bitmap.width === 576 && bitmap.height === 576, "incorrect bitmap dimensions");
  const resized = await createImageBitmap(bitmap, 575, 575, 1, 1,
    { resizeWidth: 8, resizeHeight: 8, resizeQuality: "pixelated" });
  const twoD = document.createElement("canvas");
  twoD.width = twoD.height = 8;
  const ctx = twoD.getContext("2d");
  ctx.drawImage(resized, 0, 0);
  assert(resized.width === 8 && resized.height === 8
    && ctx.getImageData(4, 4, 1, 1).data.join(",") === "17,31,239,255",
    "explicit crop/resize did not preserve pixels");
  const another = await makeLarge(), third = await makeLarge();
  const clone = await createImageBitmap(bitmap);
  bitmap.close();
  bitmap = clone;
  let rejected = false;
  try { await makeLarge(); }
  catch (error) { rejected = error.name === "QuotaExceededError"; }
  assert(rejected, "bitmap limit must refuse without partial publication");
  another.close(); third.close();
  const tiny = [];
  for (let i = 0; i < 14; i++) tiny.push(await createImageBitmap(source));
  rejected = false;
  try { await createImageBitmap(source); }
  catch (error) { rejected = error.name === "QuotaExceededError"; }
  assert(rejected, "bitmap count was not bounded independently of bytes");
  for (const item of tiny) item.close();
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 8;
  document.body.appendChild(canvas);
  const gl = canvas.getContext("webgl", {stencil: true, preserveDrawingBuffer: true});
  assert(gl.getParameter(gl.MAX_TEXTURE_SIZE) >= 576, "advertised texture size excludes the bitmap");
  const texture = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, texture);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, true);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, bitmap);
  assert(gl.getError() === gl.NO_ERROR, "exact-size bitmap upload failed");
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1025, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  assert(gl.getError() === gl.INVALID_VALUE, "oversized texture replacement accepted");
  const compile = (type, text) => {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, text); gl.compileShader(shader);
    assert(gl.getShaderParameter(shader, gl.COMPILE_STATUS), gl.getShaderInfoLog(shader));
    return shader;
  };
  const program = gl.createProgram();
  gl.attachShader(program, compile(gl.VERTEX_SHADER,
    "attribute vec2 p;attribute vec2 uv;varying vec2 v;void main(){v=uv;gl_Position=vec4(p,0.,1.);}"));
  gl.attachShader(program, compile(gl.FRAGMENT_SHADER,
    "precision mediump float;uniform sampler2D tex;varying vec2 v;void main(){gl_FragColor=texture2D(tex,v);}"));
  gl.linkProgram(program);
  assert(gl.getProgramParameter(program, gl.LINK_STATUS), gl.getProgramInfoLog(program));
  gl.useProgram(program);
  gl.uniform1i(gl.getUniformLocation(program, "tex"), 0);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1,0,0, 1,-1,0,0, -1,1,0,0, 1,1,0,0,
  ]), gl.STATIC_DRAW);
  for (const [name, offset] of [["p",0], ["uv",8]]) {
    const position = gl.getAttribLocation(program, name);
    gl.enableVertexAttribArray(position);
    gl.vertexAttribPointer(position, 2, gl.FLOAT, false, 16, offset);
  }
  const draw = () => {
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    const pixels = new Uint8Array(4);
    gl.readPixels(4, 4, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
    assert(gl.getError() === gl.NO_ERROR, "software texture draw failed");
    return pixels.join(",");
  };
  assert(draw() === "239,31,17,255", "bitmap close or refused replacement lost texture");
  gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, gl.RGBA, gl.UNSIGNED_BYTE, resized);
  ctx.drawImage(bitmap, 0, 0);
  assert(String(ctx.getImageData(0, 0, 1, 1).data) === "239,31,17,255",
    "updating the texture must not mutate its source bitmap");
  bitmap.close();
  resized.close();
  assert(draw() === "17,31,239,255", "bitmap sub-image upload did not update pixels");
  const translucent = new ImageData(Uint8ClampedArray.of(168,96,32,64), 1, 1);
  const borrowedAlpha = await createImageBitmap(translucent,
    {resizeWidth:576,resizeHeight:576,resizeQuality:"pixelated"});
  const straightAlpha = await createImageBitmap(translucent, {premultiplyAlpha:"none"});
  gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, true);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, borrowedAlpha);
  const sampledAlpha = draw();
  assert(sampledAlpha.startsWith("42,24,8,"), "borrowed bitmap did not upload premultiplied pixels: " + sampledAlpha);
  gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, gl.RGBA, gl.UNSIGNED_BYTE, straightAlpha);
  assert(draw().startsWith("168,96,32,"), "the bitmap option did not override pixelStorei");
  const alphaClone = await createImageBitmap(borrowedAlpha);
  gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, gl.RGBA, gl.UNSIGNED_BYTE, alphaClone);
  assert(draw().startsWith("42,24,8,"), "copying a borrowed bitmap changed its color representation");
  ctx.clearRect(0, 0, 8, 8);
  ctx.drawImage(borrowedAlpha, 0, 0);
  assert(String(ctx.getImageData(0, 0, 1, 1).data) === "168,96,32,64",
    "WebGL upload changed the originating bitmap's Canvas2D colors");
  const rounded = await createImageBitmap(
    new ImageData(Uint8ClampedArray.of(31, 96, 168, 64), 1, 1));
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, rounded);
  assert(draw() === "8,24,42,255", "small bitmap upload lost round-to-nearest");
  ctx.clearRect(0, 0, 1, 1);
  ctx.drawImage(rounded, 0, 0);
  assert(String(ctx.getImageData(0, 0, 1, 1).data) === "31,96,168,64",
    "small bitmap conversion changed the originating bitmap");
  rounded.close();
  alphaClone.close(); borrowedAlpha.close(); straightAlpha.close();
  // Canvas and typed-array uploads use truncation, unlike ImageBitmap.
  const uploadPixels = Uint8Array.of(168, 96, 31, 64);
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA,
    gl.UNSIGNED_BYTE, uploadPixels);
  assert(draw() === "42,24,7,255" && String(uploadPixels) === "168,96,31,64",
    "packed RGBA upload changed truncation or mutated its source");
  uploadPixels.fill(255);
  assert(draw() === "42,24,7,255", "packed RGBA upload did not take a snapshot");
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, true);
  // An atlas update accepts a Canvas source, and the upload takes a snapshot.
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 8, 8, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  const patch = document.createElement("canvas");
  patch.width = 1; patch.height = 2;
  const patchCtx = patch.getContext("2d");
  patchCtx.putImageData(new ImageData(Uint8ClampedArray.of(
    31,127,231,255, 168,96,32,64), 1, 2), 0, 0);
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
  gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, gl.RGBA, gl.UNSIGNED_BYTE, patch);
  assert(draw() === "31,127,231,255",
    "packed Canvas upload did not preserve the top row");
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, true);
  gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, gl.RGBA, gl.UNSIGNED_BYTE, patch);
  assert(gl.getError() === gl.NO_ERROR, "Canvas atlas sub-image upload refused");
  patchCtx.clearRect(0, 0, 1, 2);
  assert(draw() === "42,24,8,255", "Canvas sub-image lost flip, premultiply or snapshot semantics");
  gl.enable(gl.BLEND);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  gl.clearColor(0, 0, 1, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  assert(draw() === "42,24,199,255", "textured premultiplied source-over changed bytes");
  // Retain more small sprites than a single native packet can bind. The
  // command stream must split, not refuse valid textures or change ordering.
  const glyphs = [];
  for (let i = 1; i <= 127; i++) {
    const glyph = gl.createTexture();
    assert(glyph, "software glyph texture refused at " + i);
    glyphs.push(glyph);
    gl.bindTexture(gl.TEXTURE_2D, glyph);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0,
      gl.RGBA, gl.UNSIGNED_BYTE, Uint8Array.of(i, 6, 9, 255));
  }
  assert(gl.createTexture() === null && gl.getError() === gl.OUT_OF_MEMORY,
    "software texture-object limit was not enforced");
  gl.disable(gl.BLEND);
  for (const glyph of glyphs.slice(-13)) {
    gl.bindTexture(gl.TEXTURE_2D, glyph);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }
  assert(draw() === "127,6,9,255", "sprite packets must preserve draw order");
  gl.deleteTexture(glyphs.pop());
  assert(gl.createTexture() && gl.getError() === gl.NO_ERROR, "deleted glyph slot was not returned");
  // Repeating within (0,1) yields identical samples but uses the general
  // triangle path; compare with clamped affine spans across rows and seams.
  canvas.width = 480; canvas.height = 272;
  gl.viewport(0, 0, 480, 272);
  gl.bindTexture(gl.TEXTURE_2D, texture);
  const texels = new Uint8Array(512 * 16 * 4);
  for (let i = 0; i < texels.length; i += 4) {
    const alpha = (i * 13) % 256;
    texels.set([i % (alpha + 1), 17 % (alpha + 1), 31 % (alpha + 1), alpha], i);
    // GL_ONE still adds stored RGB when the source alpha is zero.
    if (alpha === 0 && (i & 256)) texels[i] = 73;
  }
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
  gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 512, 16, 0,
    gl.RGBA, gl.UNSIGNED_BYTE, texels);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-0.93,0.0625,0.08, 1,-0.88,0.94,0.0625,
    -0.92,1,0.072,0.93, 0.87,0.90,0.928,0.95,
  ]), gl.STATIC_DRAW);
  gl.enable(gl.SCISSOR_TEST);
  gl.scissor(7, 11, 462, 250);
  gl.enable(gl.BLEND);
  const spanImage = (wrap) => {
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, wrap);
    gl.clearColor(0.1, 0.2, 0.3, 0.5);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    const output = new Uint8Array(480 * 272 * 4);
    gl.readPixels(0, 0, 480, 272, gl.RGBA, gl.UNSIGNED_BYTE, output);
    assert(gl.getError() === gl.NO_ERROR, "affine sprite draw failed");
    return output;
  };
  const clamped = spanImage(gl.CLAMP_TO_EDGE), repeated = spanImage(gl.REPEAT);
  const centre = (136 * 480 + 240) * 4;
  assert(clamped[centre] !== 26 || clamped[centre + 1] !== 51
    || clamped[centre + 2] !== 77, "affine sprite did not blend inside the scissor");
  assert(clamped.every((value, i) => value === repeated[i]),
    "clamped span changed the reference texture samples or coverage");
  // On an axis-aligned sprite V stays fixed for a whole span. Reverse U
  // to cover negative steps; repeated-but-in-range still uses the scalar
  // sampler and should be exactly the same as the row-specialized draw.
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1,0.94,0.0625, 1,-1,0.0625,0.0625,
    -1,1,0.94,0.95, 1,1,0.0625,0.95,
  ]), gl.STATIC_DRAW);
  const rows = spanImage(gl.CLAMP_TO_EDGE), scalarRows = spanImage(gl.REPEAT);
  assert(rows.every((value, i) => value === scalarRows[i]),
    "row-specialized sprite changed the texel or blend");
  gl.disable(gl.SCISSOR_TEST);
  const full = new Uint8Array(4), clipped = new Uint8Array(4);
  gl.clearColor(1, 1, 1, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.readPixels(240, 136, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, full);
  gl.enable(gl.SCISSOR_TEST);
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.readPixels(240, 136, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, clipped);
  const clearError = gl.getError();
  assert(clearError === gl.NO_ERROR
    && full.every((value, i) => value === 255 && value === clipped[i]),
    "full single-byte clear changed color or alpha: " + [clearError, String(full), String(clipped)]);
  // A smaller indexed range reuses the same vertex bound, not the first
  // draw's offset. Use non-overlapping triangles to catch a stale wire word.
  gl.disable(gl.SCISSOR_TEST);
  gl.disable(gl.BLEND);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA,
    gl.UNSIGNED_BYTE, Uint8Array.of(213, 31, 7, 255));
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1,0,0, 0,-1,0,0, -1,1,0,0,
     0,-1,0,0, 1,-1,0,0,  1,1,0,0,
  ]), gl.STATIC_DRAW);
  const indices = gl.createBuffer();
  gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, indices);
  gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, Uint8Array.of(0, 1, 2, 3, 4, 5), gl.DYNAMIC_DRAW);
  const redAt = x => {
    gl.readPixels(x, 40, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, full);
    return full[0];
  };
  gl.clearColor(0, 0, 0, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 3);
  assert(redAt(430) === 213 && redAt(40) === 0, "first indexed range changed");
  const planHits = __tilefinchWebGLDiagnostics.drawPlanHits;
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 0);
  assert(redAt(40) === 213 && redAt(430) === 0,
    "reused vertex proof did not keep this draw's index offset");
  assert(__tilefinchWebGLDiagnostics.drawPlanHits === planHits + 1,
    "covered indexed range unnecessarily rebuilt the draw plan");
  gl.bufferSubData(gl.ELEMENT_ARRAY_BUFFER, 0, Uint8Array.of(6));
  gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 0);
  assert(gl.getError() === gl.INVALID_OPERATION, "stale index bound admitted invalid geometry");
  const diagnostics = __tilefinchWebGLDiagnostics;
  gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, Uint8Array.of(0, 1, 2, 3, 4, 5), gl.DYNAMIC_DRAW);
  const rgbaAt = x => {
    gl.readPixels(x, 40, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, full);
    assert(gl.getError() === gl.NO_ERROR, "stencil snapshot draw failed");
    return [...full].join(",");
  };
  const stencilDraws = reference => {
    diagnostics.referenceStencilWire = reference;
    gl.bindTexture(gl.TEXTURE_2D, texture);
    gl.clearColor(0.125, 0.25, 0.5, 0.75);
    gl.colorMask(true, true, true, true);
    gl.stencilMask(255);
    gl.clearStencil(5);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
    gl.enable(gl.STENCIL_TEST);
    gl.enable(gl.BLEND);
    gl.stencilFunc(gl.EQUAL, 5, 255);
    gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
    gl.blendEquationSeparate(gl.FUNC_ADD, gl.FUNC_ADD);
    gl.blendColor(0.25, 0.5, 0.75, 0.375);
    gl.blendFuncSeparate(gl.ONE, gl.ZERO, gl.CONSTANT_ALPHA, gl.ZERO);
    gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 0);
    const first = rgbaAt(40);
    gl.colorMask(false, true, true, true);
    gl.stencilFunc(gl.EQUAL, 6, 255);
    gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 3);
    gl.stencilFunc(gl.EQUAL, 5, 255);
    gl.blendColor(0.25, 0.5, 0.75, 0.625);
    gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 3);
    gl.colorMask(true, false, true, false);
    gl.blendEquationSeparate(gl.FUNC_ADD, gl.FUNC_REVERSE_SUBTRACT);
    gl.drawElements(gl.TRIANGLES, 3, gl.UNSIGNED_BYTE, 0);
    const output = [first, rgbaAt(40), rgbaAt(430)];
    gl.disable(gl.STENCIL_TEST);
    gl.disable(gl.BLEND);
    return output.join(";");
  };
  const stencilReference = stencilDraws(true);
  assert(stencilDraws(false) === stencilReference,
    "cached stencil and blend words failed to snapshot changing state");

  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 2, 1, 0, gl.RGBA,
    gl.UNSIGNED_BYTE, Uint8Array.of(255,0,0,255, 0,0,255,255));
  const filtered = (left, right, wrap, mag, min) => {
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, wrap);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, mag);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, min);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
      -1,-1,left,0, 1,-1,right,0, -1,1,left,0, 1,1,right,0,
    ]), gl.STATIC_DRAW);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    return rgbaAt(240);
  };
  gl.enable(gl.BLEND);
  gl.blendEquation(gl.FUNC_ADD);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  gl.colorMask(true, true, true, true);
  const purple = "128,0,128,255";
  const spanLinear = filtered(.5, .5, gl.CLAMP_TO_EDGE, gl.LINEAR, gl.NEAREST);
  const scalarLinear = filtered(.5, .5, gl.REPEAT, gl.LINEAR, gl.NEAREST);
  assert(spanLinear === purple && scalarLinear === purple,
    "LINEAR magnification did not blend consistently: " + spanLinear + " / " + scalarLinear);
  assert(filtered(0, 0, gl.REPEAT, gl.LINEAR, gl.LINEAR) === purple
    && filtered(0, 0, gl.CLAMP_TO_EDGE, gl.LINEAR, gl.LINEAR) === "255,0,0,255",
    "LINEAR used the wrong wrap mode at the texel-centred boundary");
  /* Over two texels per output pixel: use MIN rather than MAG. The
     selected pixel's centre is at u=.5 (modulo wrapping). */
  assert(filtered(-480.5, 479.5, gl.REPEAT, gl.NEAREST, gl.LINEAR) === purple,
    "minification did not use TEXTURE_MIN_FILTER");

  const plain = twoD.cloneNode().getContext("webgl");
  assert(plain.getParameter(plain.MAX_TEXTURE_SIZE) === 512,
    "ordinary context changed its dimension limit");
  for (let i = 0; i < 8; i++) assert(plain.createTexture(), "ordinary texture refused");
  assert(!plain.createTexture() && plain.getError() === plain.OUT_OF_MEMORY,
    "ordinary context changed its object limit");
  globalThis.pocSummary = "WEBGL-BITMAP-PASS";
})().catch(error => { globalThis.pocSummary = String(error); });

(async () => {
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 8;
  document.body.append(canvas);
  const gl = canvas.getContext("webgl", {
    alpha: true, stencil: true, preserveDrawingBuffer: false,
  });
  gl.clearColor(1, 0, 0, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  await Promise.resolve();
  gl.enable(gl.SCISSOR_TEST);
  gl.scissor(0, 0, 1, 1);
  gl.clearColor(0, 1, 0, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  const pixel = new Uint8Array(4);
  gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
  if (String(pixel) !== "0,255,0,255") throw Error("scissored clear missing");
  gl.readPixels(4, 4, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
  if (String(pixel) !== "255,0,0,255")
    throw Error("an unpainted drawing buffer was discarded: " + pixel);
  globalThis.pocSummary = "WEBGL-TASK-PASS";
})().catch(error => { globalThis.pocSummary = String(error); });

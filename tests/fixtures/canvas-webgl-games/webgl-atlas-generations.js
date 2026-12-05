(() => {
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 8;
  document.body.append(canvas);
  const gl = canvas.getContext("webgl", {stencil: true, preserveDrawingBuffer: true});
  const assert = (ok, message) => { if (!ok) throw Error(message); };
  const p = gl.createProgram();
  for (const [kind, source] of [
    [gl.VERTEX_SHADER, "attribute vec2 a;attribute vec2 uv;varying vec2 v;void main(){v=uv;gl_Position=vec4(a,0.,1.);}"],
    [gl.FRAGMENT_SHADER, "precision mediump float;varying vec2 v;uniform sampler2D t;void main(){gl_FragColor=texture2D(t,v);}"],
  ]) {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source); gl.compileShader(shader);
    gl.attachShader(p, shader);
  }
  gl.linkProgram(p);
  assert(gl.getProgramParameter(p, gl.LINK_STATUS), gl.getProgramInfoLog(p));
  gl.useProgram(p);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1,0,0, 1,-1,0,0, -1,1,0,0, 1,1,0,0,
  ]), gl.STATIC_DRAW);
  for (const [name, offset] of [["a",0], ["uv",8]]) {
    const attr = gl.getAttribLocation(p, name);
    gl.enableVertexAttribArray(attr);
    gl.vertexAttribPointer(attr, 2, gl.FLOAT, false, 16, offset);
  }
  gl.bindTexture(gl.TEXTURE_2D, gl.createTexture());
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 512, 512, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  const pixel = new Uint8Array(4), patch = Uint8Array.of(0, 23, 77, 255);
  for (let i = 1; i <= 8; i++) {
    patch[0] = i * 17;
    gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, patch);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    gl.finish();
    assert(gl.getError() === gl.NO_ERROR && !gl.isContextLost(), "atlas generation " + i);
    gl.readPixels(4, 4, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
    assert(String(pixel) === String(patch), "wrong atlas pixels on update " + i);
  }
  globalThis.pocSummary = "WEBGL-ATLAS-PASS";
})();

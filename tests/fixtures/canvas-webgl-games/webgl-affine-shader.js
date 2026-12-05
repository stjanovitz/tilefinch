(() => {
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 16;
  document.body.appendChild(canvas);
  const gl = canvas.getContext("webgl", {stencil: true, preserveDrawingBuffer: true});
  const assert = (condition, message) => { if (!condition) throw Error(message); };
  const compile = (kind, source) => {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source); gl.compileShader(shader);
    assert(gl.getShaderParameter(shader, gl.COMPILE_STATUS), gl.getShaderInfoLog(shader));
    return shader;
  };
  const program = gl.createProgram();
  gl.attachShader(program, compile(gl.VERTEX_SHADER, `
    #ifdef GL_ES
    #define input attribute
    #endif
    input vec2 coords;
    input float snap;
    uniform mat3 model;
    uniform vec2 grid;
    vec2 pixel(vec2 xy,vec2 size) {
      return floor((xy*.5+.5)*size+.5)/size*2.-1.;
    }
    void main(){
      gl_Position=vec4((model*mat3(1.)*vec3(coords,1.)).xy,0.,1.);
      if(snap==1.){gl_Position.xy=pixel(gl_Position.xy,grid);}
    }`));
  gl.attachShader(program, compile(gl.FRAGMENT_SHADER, `
    #ifdef GL_ES
    #define colorOut gl_FragColor
    #endif
    precision mediump float;
    void main(){colorOut=vec4(1.,0.,0.,1.);}`));
  gl.linkProgram(program);
  assert(gl.getProgramParameter(program, gl.LINK_STATUS), gl.getProgramInfoLog(program));
  gl.useProgram(program);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([
    -1,-1, 0,-1, -1,1, 0,1,
  ]), gl.STATIC_DRAW);
  const coords = gl.getAttribLocation(program, "coords");
  gl.enableVertexAttribArray(coords);
  gl.vertexAttribPointer(coords, 2, gl.FLOAT, false, 0, 0);
  const matrix = gl.getUniformLocation(program, "model");
  const sample = (x) => {
    const pixels = new Uint8Array(4);
    gl.readPixels(x, 8, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
    return pixels.join(",");
  };
  const draw = offset => {
    gl.uniformMatrix3fv(matrix, false, new Float32Array([1,0,0,0,1,0,offset,0,1]));
    gl.clearColor(0,0,1,1); gl.clear(gl.COLOR_BUFFER_BIT);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  };
  draw(0);
  assert(sample(4) === "255,0,0,255" && sample(12) === "0,0,255,255", "affine position was wrong");
  draw(1);
  assert(sample(4) === "0,0,255,255" && sample(12) === "255,0,0,255",
    "mat3 update did not invalidate retained draw state");
  const scaled = gl.createProgram();
  gl.attachShader(scaled, compile(gl.VERTEX_SHADER,
    "attribute vec2 coords;uniform float s;void main(){"
    + "gl_Position=vec4((mat3(s)*vec3(coords,1.)).xy,0.,1.);}"));
  gl.attachShader(scaled, compile(gl.FRAGMENT_SHADER,
    "precision mediump float;void main(){gl_FragColor=vec4(1.,0.,0.,1.);}"));
  gl.linkProgram(scaled);
  assert(gl.getProgramParameter(scaled, gl.LINK_STATUS), gl.getProgramInfoLog(scaled));
  gl.useProgram(scaled);
  const position = gl.getAttribLocation(scaled, "coords");
  gl.enableVertexAttribArray(position);
  gl.vertexAttribPointer(position, 2, gl.FLOAT, false, 0, 0);
  const scale = gl.getUniformLocation(scaled, "s");
  for (const [factor, expected] of [[1, "255,0,0,255"], [.25, "0,0,255,255"]]) {
    gl.uniform1f(scale, factor);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    assert(sample(4) === expected, "scalar affine input did not move geometry");
  }
  assert(gl.getError() === gl.NO_ERROR, "unexpected WebGL error");
  globalThis.pocSummary = "WEBGL-AFFINE-PASS";
})();

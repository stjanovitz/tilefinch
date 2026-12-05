(async () => {
  const assert = (condition, message) => { if (!condition) throw Error(message); };
  const create = () => {
    const canvas = document.createElement("canvas");
    canvas.width = canvas.height = 8;
    return canvas;
  };
  const probeCanvas = create(), first = probeCanvas.getContext("webgl"),
    second = create().getContext("webgl"), thirdCanvas = create();
  assert(first && second && !thirdCanvas.getContext("webgl"), "active slots not bounded");
  const extension = first.getExtension("WEBGL_lose_context");
  assert(extension && first.getSupportedExtensions().includes("WEBGL_lose_context"), "extension not advertised");
  const oldTexture = first.createTexture();
  const lost = new Promise(resolve => probeCanvas.addEventListener("webglcontextlost", e => {
    e.preventDefault(); resolve();
  }));
  extension.loseContext();
  assert(first.isContextLost() && first.getError() === first.CONTEXT_LOST_WEBGL,
    "loss did not invalidate context synchronously");
  await lost;
  assert(first.isContextLost(), "opt-in loss restored without a request");
  const restored = new Promise(resolve => probeCanvas.addEventListener("webglcontextrestored", resolve));
  extension.restoreContext();
  assert(first.isContextLost(), "restoration ran inline");
  await restored;
  assert(!first.isContextLost() && !first.isTexture(oldTexture), "old resources survived loss");
  extension.loseContext();
  assert(thirdCanvas.getContext("webgl"), "probe held a slot after explicit loss");
  globalThis.pocSummary = "WEBGL-LOSS-PASS";
})().catch(error => { globalThis.pocSummary = String(error); });

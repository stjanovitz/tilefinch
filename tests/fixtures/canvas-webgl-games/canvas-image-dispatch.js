(() => {
  const makeCanvas = (w, h) => {
    const canvas = document.createElement("canvas");
    canvas.width = w;
    canvas.height = h;
    return canvas;
  };
  const sprite = makeCanvas(4, 4);
  const art = sprite.getContext("2d");
  const probe = globalThis.__tilefinchCanvasDiagnostics;
  art.fillStyle = "#008800";
  art.fillRect(0, 0, 4, 4);
  art.fillStyle = "rgba(255,0,0,0.6)";
  art.fillRect(1, 0, 2, 2);
  const run = (reference) => {
    if (probe) {
      probe.referenceImageDispatch = reference;
      probe.referenceImageArguments = reference;
      probe.referenceImageSource = reference;
      probe.referenceImagePacking = reference;
    }
    const dst = makeCanvas(28, 24);
    document.body.appendChild(dst);
    const ctx = dst.getContext("2d");
    ctx.imageSmoothingEnabled = false;
    let converted = "";
    const coordinate = (key, pos) => ({ valueOf() { converted += key; return pos; } });
    ctx.fillStyle = "#456789";
    ctx.fillRect(0, 0, 28, 24);
    ctx.drawImage(sprite, coordinate("x", 0), coordinate("y", 1));
    ctx.drawImage(sprite, coordinate("i", "5"), coordinate("j", 1),
      coordinate("k", -4n), coordinate("l", 6));
    ctx.drawImage(sprite, coordinate("a", 0), coordinate("b", 0),
      coordinate("c", 3), coordinate("d", 4), coordinate("e", 13),
      coordinate("f", 1), coordinate("g", 7), coordinate("h", 6));
    // Non-finite input still converts later arguments. A throwing conversion
    // must abort before evaluating the next argument's conversion.
    ctx.drawImage(sprite, coordinate("m", Infinity), coordinate("n", 0));
    const stop = new Error("stop conversion");
    let trapped = false, invalid = false;
    try {
      ctx.drawImage(sprite, { valueOf() { converted += "q"; throw stop; } },
        coordinate("r", 0));
    } catch (error) { trapped = error === stop; }
    try { ctx.drawImage(sprite, 1, 2, 3); }
    catch (error) { invalid = error instanceof TypeError; }
    ctx.save();
    ctx.translate(0.5, 0.25);
    ctx.drawImage(sprite, 22, 2);
    ctx.translate(-3.5, -0.25);
    ctx.drawImage(sprite, 23, 9, -5, 5);
    ctx.restore();
    ctx.save();
    ctx.setTransform(-1, 0, 0, 1, 27, 1);
    ctx.drawImage(sprite, 4, 14);
    ctx.restore();
    ctx.save();
    ctx.beginPath();
    ctx.rect(4, 6, 10, 10);
    ctx.clip();
    ctx.setTransform(1, 0.25, 0.25, 1, -2, -1);
    ctx.drawImage(sprite, 4, 4, 9, 10);
    ctx.restore();
    ctx.save();
    ctx.beginPath();
    ctx.rect(2, 17, 10, 6);
    ctx.clip();
    ctx.globalCompositeOperation = "copy";
    ctx.drawImage(sprite, 5, 18);
    ctx.restore();
    // Exercise clipped and completely offscreen bounds and a partial batch.
    for (let i = 0; i < 18; i++) ctx.drawImage(sprite, i * 2 - 5, 20);
    ctx.drawImage(sprite, 20000, -20000);
    // A source may have queued paint, image, or rectangle commands. Each
    // type must be applied before its pixels can be used as a source.
    const work = makeCanvas(4, 4), wc = work.getContext("2d");
    wc.fillStyle = "#ff41b3";
    wc.beginPath();
    wc.moveTo(0, 0); wc.lineTo(4, 0); wc.lineTo(0, 4); wc.closePath();
    wc.fill();
    ctx.drawImage(work, 0, 7);
    const pendingPaint = ctx.getImageData(0, 7, 1, 1).data[0];
    wc.drawImage(sprite, 0, 0);
    ctx.drawImage(work, 0, 12);
    const pendingImage = ctx.getImageData(0, 12, 1, 1).data[1];
    wc.fillStyle = "#e80000";
    wc.fillRect(0, 0, 4, 4);
    ctx.drawImage(work, 0, 16);
    const pendingRect = ctx.getImageData(0, 16, 1, 1).data[0];
    const pixels = ctx.getImageData(0, 0, 28, 24).data;
    const png = dst.toDataURL();
    dst.remove();
    return { pixels, png, converted, trapped, invalid,
      pending: [pendingPaint, pendingImage, pendingRect].join(":") };
  };
  const before = probe?.imageDispatchDirect || 0;
  const reference = run(true);
  const between = probe?.imageDispatchDirect || 0;
  const refArgs = probe?.imageArgumentsDirect || 0;
  const refSource = probe?.imageSourceDirect || 0;
  const refPacking = probe?.imagePackingDirect || 0;
  const current = run(false);
  const after = probe?.imageDispatchDirect || 0;
  const directArgs = probe?.imageArgumentsDirect || 0;
  const directSource = probe?.imageSourceDirect || 0;
  const directPacking = probe?.imagePackingDirect || 0;
  const exercise = !!probe && before === between && after > between
    && refArgs === 0 && directArgs > 0 && refSource === 0 && directSource > 0
    && refPacking === 0 && directPacking > 0;
  // An empty clip between two visible tiles must not block the batch,
  // replay a translucent tile twice or poison subsequent drawing.
  const row = makeCanvas(3, 1).getContext("2d");
  const tile = makeCanvas(1, 1);
  tile.getContext("2d").fillRect(0, 0, 1, 1);
  row.globalAlpha = 0.5;
  row.drawImage(tile, 0, 0);
  row.save();
  row.beginPath();
  row.clip();
  row.drawImage(tile, 1, 0);
  row.restore();
  row.drawImage(tile, 2, 0);
  const strip = row.getImageData(0, 0, 3, 1).data;
  const match = strip[3] === 128 && strip[7] === 0 && strip[11] === 128
    && current.converted === "xyijklabcdefghmnq"
    && current.converted === reference.converted && current.png === reference.png
    && reference.trapped && current.trapped && reference.invalid && current.invalid
    && CanvasRenderingContext2D.prototype.drawImage.length === 3
    && current.pixels[(16 * 28 + 27) * 4] === 0x45
    && reference.pending === "255:136:232" && current.pending === reference.pending
    && current.pixels.every((v, i) => v === reference.pixels[i]);
  globalThis.pocSummary = exercise && match ? "CANVAS-DISPATCH-PASS" :
    `CANVAS-DISPATCH-FAIL:${exercise}:${match}:${refPacking}:${directPacking}:${current.pending}`;
})();

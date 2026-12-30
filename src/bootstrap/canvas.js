((caps) => {
  /* Loaded after the page may have replaced these globals: build
     errors, promises and platform objects with the constructors
     hardening.js captured. */
  const { defineProperty, freeze, TypeError, RangeError,
    DOMException, Promise, Array, ArrayBuffer, Uint8Array,
    Uint8ClampedArray, Float32Array, Float64Array, Blob, TextEncoder,
    String: NativeString, isFinite: nativeIsFinite, regExpTest, push,
    typedArrayTag, primordials, claimHooks } = globalThis.__tilefinchEventInterfaces;
  const { SafeMap: Map, SafeWeakMap: WeakMap } = primordials;
  /* Private hooks other modules call, reserved by hardening.js: this
     module's publisher, claimed before any page code can run (a realm
     without reserved hooks takes plain globals). */
  const publish = claimHooks?.()
    || ((name, value) => { globalThis[name] = value; });
  const { FinalizationRegistry, registerFinalizer, unregisterFinalizer } =
    publish.bitmapFinalization ?? { __proto__: null };
  /* Origin-clean authority, and every pixel that is not origin-clean, is
     native (DomBridge.canvas_taints). The host passes these bridges directly
     as private capabilities without ever exposing them on globalThis. */
  const {
    __tilefinchCanvasConfiguredLimit: canvasLimit,
    __tilefinchCanvasNativeSurface: nativeSurface,
    __tilefinchCanvasBitmapSurface: bitmapSurface,
    __tilefinchCanvasBitmapImage: bitmapImage,
    __tilefinchCanvasRasterBitmap: rasterBitmap,
    __tilefinchCanvasOriginClean: originCleanNative,
    __tilefinchCanvasFont: parseFont,
    __tilefinchCanvasPngChecksum: pngChecksum,
  } = caps;
  /* Loaded after the page may have replaced the global: add members to,
     and recognise canvases by, the interface hardening.js captured. */
  const { HTMLCanvasElement, EventTarget, apply } =
    globalThis.__tilefinchEventInterfaces;
  let offscreen;
  /* A canvas is origin-clean only while both the bootstrap's flag and the
     native registry agree. Tainting is one-way (HTML keeps the flag false
     across a bitmap reset) and moves the canvas's pixels into a native
     store: from then on state.pixels is null and every drawing call names
     the store by the element's handle, so no script-visible value ever
     holds an unclean pixel. Cross-origin images, tainted canvases and
     unclean ImageBitmaps are likewise passed to natives by handle or id,
     and natives draw those only into a native store. A canvas the registry
     cannot record (or whose store cannot be allocated) stays clean and
     must not receive the unclean pixels, so callers skip the draw. */
  const canvasElementOriginClean = (canvas) =>
      typeof originCleanNative !== "function" ||
      originCleanNative(canvas?.__handle) !== false,
    canvasOriginClean = (state) =>
      state.originClean !== false && canvasElementOriginClean(state.canvas),
    /* What drawing natives write: a clean canvas's script buffer, a tainted
       one's store (its element handle), or null while it has none. */
    surfaceTarget = (state) => state.originClean !== false ? state.pixels
      : state.nativeStore ? state.canvas.__handle : null,
    taintCanvas = (state) => {
      if (state.originClean === false) return true;
      if (typeof nativeSurface !== "function") return false;
      /* Queued work lands in the script pixels first, so its fallbacks still
         apply; whatever a flush leaves queued replays onto the store. */
      if (state.pixels) flushRectCommands(state);
      const pixels = state.pixels;
      if (nativeSurface(state.canvas.__handle, pixels ? state.width : 0,
          pixels ? state.height : 0, pixels) !== true) return false;
      state.originClean = false;
      state.nativeStore = !!pixels;
      state.pixels = null;
      return true;
    };
  /* Pixel storage remains deliberately small and lazy. QuickJS charges every
     backing Uint8ClampedArray to the existing script heap, while this
     per-surface ceiling prevents one canvas from consuming the whole PSP
     profile before ordinary script state gets a chance to run. */
  const pixelByteLimit = canvasLimit?.(2) ?? 512 * 1024,
    pixelLimit = pixelByteLimit / 4,
    // A chart has a point for each of its samples.
    currentPathLimit = 8192,
    maximumDrawingWidth = canvasLimit?.(0) ?? 480,
    maximumDrawingHeight = canvasLimit?.(1) ?? 272,
    maximumPositiveDrawingWidth = Math.min(maximumDrawingWidth, pixelLimit),
    maximumPositiveDrawingHeight = Math.min(maximumDrawingHeight, pixelLimit),
    rectBatchLimit = canvasLimit?.(3) ?? 32,
    imageBatchLimit = Math.min(16, rectBatchLimit),
    compositeOperations = [
      "", "source-over", "copy", "destination-over", "source-in",
      "source-out", "source-atop", "destination-in", "destination-out",
      "destination-atop", "xor", "lighter",
    ],
    /* Drawn as source-over with a mixed color; the native's order. */
    blendModes = [
      "", "multiply", "screen", "darken", "lighten", "overlay", "hard-light",
      "soft-light", "color-dodge", "color-burn", "difference", "exclusion",
      "hue", "saturation", "color", "luminosity",
    ],
    rasterOps = (() => {
      const map = Object.create(null);
      for (let i = 1; i < compositeOperations.length; i++) {
        const mode = compositeOperations[i];
        const clears = mode === "copy" || mode === "source-in" ||
          mode === "source-out" || mode === "destination-in" ||
          mode === "destination-atop";
        map[mode] = i | (clears ? 32 : 0);
      }
      for (let i = 1; i < blendModes.length; i++)
        map[blendModes[i]] = (i << 6) | 1;
      return map;
    })(),
    replacesClip = (state) => !!(rasterOps[state.globalCompositeOperation] & 32),
    rasterOperation = (state) =>
      (rasterOps[state.globalCompositeOperation] ?? 1) | (state.opaque ? 16 : 0),
    paintDamage = (state, bounds) => replacesClip(state)
      ? { left: state.clipRect[0], top: state.clipRect[1],
          right: state.clipRect[2], bottom: state.clipRect[3] } : bounds,
    states = new WeakMap(),
    contexts = new WeakMap(),
    contextKinds = new WeakMap(),
    imageBitmapByteLimit = 4 * 1024 * 1024,
    imageBitmapMaxBytes = 2 * 1024 * 1024,
    imageBitmapCountLimit = 16,
    imageBitmapState = { bytes: 0, count: 0 },
    imageBitmapStates = globalThis.__tilefinchCreatePrivateWeakMap(),
    imageBitmapConstructorKey = {},
    releaseImageBitmap = (storage) => {
      imageBitmapState.count--;
      if (--storage.references !== 0) return;
      imageBitmapState.bytes -= storage.bytes;
      if (storage.surface) bitmapSurface(storage.surface);
    },
    imageBitmapFinalizer = typeof FinalizationRegistry === "function"
      ? new FinalizationRegistry(releaseImageBitmap) : null,
    pendingCommits = [],
    //#if TEST_PROBES
    /* Batching counters for host tests (published below). */
    canvasDiagnostics = {
      rectangleCommands: 0,
      rectangleBatches: 0,
      pathRasters: 0,
      textRasters: 0,
      imageRasters: 0,
      imageCommands: 0,
      imageBatches: 0,
      imageDispatchDirect: 0,
      referenceImageDispatch: false,
      referenceImageArguments: false,
      imageArgumentsDirect: 0,
      imageArgumentsProfile: null,
      referenceImageSource: false,
      imageSourceDirect: 0,
      referenceImagePacking: false,
      imagePackingDirect: 0,
      imagePackingProfile: null,
      paintCommands: 0,
      paintBatches: 0,
      clippedCommands: 0,
      shadowCommands: 0,
      surfaceCommits: 0,
    },
    //#endif
    /* Canvases with a queued draw of another canvas's live pixels. Every
       writer of a canvas's pixels flushes its commands first, and that
       flushes these before the pixels change; the commit microtask empties
       the list, so none is held past its task. */
    pixelReaders = [],
    settlePixelReaders = (state) => {
      if (!state.pixelsQueued) return true;
      const snapshot = [];
      for (let i = 0; i < pixelReaders.length; i++) snapshot[i] = pixelReaders[i];
      let ok = true;
      for (let i = 0; i < snapshot.length; i++) {
        const reader = snapshot[i];
        if (reader === state) continue;
        let usesSource = false;
        for (let j = 0; j < reader.imageCommands.length; j++) {
          if (reader.imageCommands[j].source === state.pixels) {
            usesSource = true;
            break;
          }
        }
        if (usesSource && !flushImageCommands(reader)) ok = false;
      }
      if (ok) state.pixelsQueued = false;
      dropSettledReaders();
      return ok;
    },
    /* A flush can settle further canvases and so change the list: loops
       that flush walk a copy. */
    dropSettledReaders = () => {
      let write = 0;
      for (let i = 0; i < pixelReaders.length; i++)
        if (pixelReaders[i].imageCommands.length) pixelReaders[write++] = pixelReaders[i];
      pixelReaders.length = write;
    },
    flushPaintCommands = (state) => {
      if (!settlePixelReaders(state)) return false;
      const target = state.paintCommands.length ? surfaceTarget(state) : null;
      if (!target) return true;
      const payloads = state.paintCommands.map((command) => command.args),
        outcome = Number(__tilefinchCanvasRasterPaintBatch(
          target, state.width, state.height, payloads,
        ));
      if (!Number.isSafeInteger(outcome) || outcome < 0) return false;
      const failed = outcome & 0xffff,
        clipped = (outcome >>> 16) & 0xffff;
      for (let index = 0; index < state.paintCommands.length; index++) {
        const command = state.paintCommands[index];
        /* The script fallback blends script pixels: a tainted canvas has
           none, so a path its native raster refuses is not drawn. */
        if (failed & (1 << index)) {
          if (state.originClean !== false) fallbackPaintCommand(state, command);
        }
        //#if TEST_PROBES
        else {
          if (clipped & (1 << index)) canvasDiagnostics.clippedCommands++;
          if (command.kind === 0) canvasDiagnostics.pathRasters++;
          else canvasDiagnostics.textRasters++;
        }
        //#endif
      }
      //#if TEST_PROBES
      canvasDiagnostics.paintBatches++;
      //#endif
      state.paintCommands.length = 0;
      state.paintCommandValues = 0;
      return true;
    },
    flushImageCommands = (state) => {
      if (!flushPaintCommands(state)) return false;
      const commands = state.imageCommands, count = commands.length,
        target = count ? surfaceTarget(state) : null;
      if (!target) return true;
      //#if TEST_PROBES
      const packing = canvasDiagnostics.imagePackingProfile,
        start = packing ? performance.now() : 0;
      //#endif
      const sources = [], serialized = new Float64Array(count * 24);
      let at = 0;
      //#if TEST_PROBES
      if (canvasDiagnostics.referenceImagePacking) {
        for (const command of commands) {
          const sourceIndex = sources.length;
          sources.push(command.source);
          for (const value of [
            sourceIndex, command.sourceWidth, command.sourceHeight,
            command.sx, command.sy, command.sw, command.sh,
            command.dx, command.dy, command.dw, command.dh,
            command.smooth ? 1 : 0, command.globalAlpha, command.operation,
            ...command.transform, ...command.clip,
          ]) serialized[at++] = value;
        }
      } else
      //#endif
      {
        /* Write the native packet directly. Retain its exact length and
           keep it local to this flush; no reusable shared scratch to alias
           a nested flush, and no short-lived list per command. */
        for (let i = 0; i < count; i++) {
          const command = commands[i], transform = command.transform,
            clip = command.clip;
          sources[i] = command.source;
          serialized[at++] = i;
          serialized[at++] = command.sourceWidth;
          serialized[at++] = command.sourceHeight;
          serialized[at++] = command.sx;
          serialized[at++] = command.sy;
          serialized[at++] = command.sw;
          serialized[at++] = command.sh;
          serialized[at++] = command.dx;
          serialized[at++] = command.dy;
          serialized[at++] = command.dw;
          serialized[at++] = command.dh;
          serialized[at++] = command.smooth ? 1 : 0;
          serialized[at++] = command.globalAlpha;
          serialized[at++] = command.operation;
          for (let j = 0; j < 6; j++) serialized[at++] = transform[j];
          for (let j = 0; j < 4; j++) serialized[at++] = clip[j];
        }
        //#if TEST_PROBES
        canvasDiagnostics.imagePackingDirect += count;
        //#endif
      }
      //#if TEST_PROBES
      if (packing) {
        packing.ms += performance.now() - start;
        packing.batches++;
        packing.commands += count;
      }
      //#endif
      const outcome = Number(__tilefinchCanvasRasterImageBatch(
        target, state.width, state.height, sources, serialized,
      ));
      if (!outcome) return false;
      //#if TEST_PROBES
      if (outcome === 2) canvasDiagnostics.clippedCommands++;
      canvasDiagnostics.imageBatches++;
      //#endif
      state.imageCommands.length = 0;
      state.imageCommandBytes = 0;
      return true;
    },
    flushRectCommands = (state) => {
      if (!flushImageCommands(state)) return false;
      const target = state.rectCommands.length ? surfaceTarget(state) : null;
      if (!target) return true;
      const serialized = new Float64Array(state.rectCommands.length * 10);
      let at = 0;
      for (let i = 0; i < state.rectCommands.length; i++) {
        const command = state.rectCommands[i];
        for (let j = 0; j < command.length; j++) serialized[at++] = command[j];
      }
      const outcome = Number(__tilefinchCanvasRasterRectBatch(
        target, state.width, state.height, serialized,
      ));
      if (outcome !== 1) {
        //#if TEST_PROBES
        if (outcome === 2) canvasDiagnostics.clippedCommands++;
        //#endif
        return false;
      }
      //#if TEST_PROBES
      canvasDiagnostics.rectangleBatches++;
      //#endif
      state.rectCommands.length = 0;
      return true;
    },
    flushCanvasState = (state) => {
      const dirty = state.dirty;
      if (!dirty || !surfaceTarget(state)) return false;
      /* A disconnected canvas cannot publish and must not occupy one of the
         eight strong queue slots indefinitely. Keep its dirty state and
         commands intact: the DOM insertion hook schedules it again if the
         author later reconnects the same canvas. */
      if (!state.canvas.isConnected) return false;
      if (!flushRectCommands(state)) return true;
      /* A tainted canvas passes null: the native commits its store. */
      const committed = __tilefinchCommitCanvasSurface(
        state.canvas.__handle,
        state.width,
        state.height,
        state.pixels,
        dirty.left,
        dirty.top,
        dirty.right,
        dirty.bottom,
      );
      if (committed) state.dirty = null;
      //#if TEST_PROBES
      if (committed) canvasDiagnostics.surfaceCommits++;
      //#endif
      return !committed;
    },
    flushCanvasSurfaces = (deferredState = null) => {
      const snapshot = [];
      for (let i = 0; i < pixelReaders.length; i++) snapshot[i] = pixelReaders[i];
      for (let i = 0; i < snapshot.length; i++) flushImageCommands(snapshot[i]);
      dropSettledReaders();
      let write = 0;
      for (let index = 0; index < pendingCommits.length; index++) {
        const state = pendingCommits[index];
        if (flushCanvasState(state)) pendingCommits[write++] = state;
      }
      pendingCommits.length = write;
      /* A ninth dirty surface deliberately does not enlarge the retained
         eight-entry queue. Its own microtask gets one bounded publication
         attempt after the queued batch drains; on success it can never be
         stranded merely because it was omitted during scheduling. */
      if (deferredState && deferredState.dirty) {
        let seen = false;
        for (let i = 0; i < pendingCommits.length; i++)
          if (pendingCommits[i] === deferredState) { seen = true; break; }
        if (!seen && flushCanvasState(deferredState) && pendingCommits.length < 8)
          push(pendingCommits, deferredState);
      }
    },
    scheduleCanvasCommit = (state, rect) => {
      if (!surfaceTarget(state) || !rect) return;
      if (!state.dirty) state.dirty = { ...rect };
      else {
        state.dirty.left = Math.min(state.dirty.left, rect.left);
        state.dirty.top = Math.min(state.dirty.top, rect.top);
        state.dirty.right = Math.max(state.dirty.right, rect.right);
        state.dirty.bottom = Math.max(state.dirty.bottom, rect.bottom);
      }
      let seen = false;
      for (let i = 0; i < pendingCommits.length; i++)
        if (pendingCommits[i] === state) { seen = true; break; }
      if (!seen) {
        if (pendingCommits.length < 8) push(pendingCommits, state);
        else if (state.canvas.isConnected) {
          let displaced = -1;
          for (let i = 0; i < pendingCommits.length; i++) {
            if (!pendingCommits[i].canvas.isConnected) { displaced = i; break; }
          }
          if (displaced >= 0) pendingCommits[displaced] = state;
        }
      }
      if (!state.commitQueued) {
        state.commitQueued = true;
        queueMicrotask(() => {
          state.commitQueued = false;
          flushCanvasSurfaces(state);
        });
      }
    },
    markCanvasFull = (state) =>
      scheduleCanvasCommit(state, {
        left: 0,
        top: 0,
        right: state.width,
        bottom: state.height,
      }),
    defaultFont = { size: 10, family: 0, bold: false, italic: false },
    dimension = (canvas, name, fallback) => {
      const text = canvas.getAttribute(name);
      if (text === null || !/^(?:0|[1-9][0-9]*)$/.test(text))
        return fallback;
      const value = Number(text);
      return Number.isSafeInteger(value) && value <= 0x7fffffff
        ? value
        : fallback;
    },
    /* `width` x `height` is what the page sees; a canvas over the surface
       limits is stored smaller and drawn through a base scale. */
    dimensions = (canvas) => {
      const width = dimension(canvas, "width", 300),
        height = dimension(canvas, "height", 150);
      if (!width || !height) return { width, height,
        storedWidth: Math.min(width, maximumDrawingWidth),
        storedHeight: Math.min(height, maximumDrawingHeight),
      };
      const scale = Math.min(
        1,
        maximumPositiveDrawingWidth / width,
        maximumPositiveDrawingHeight / height,
        Math.sqrt(pixelLimit / (width * height)),
      );
      return { width, height,
        storedWidth: Math.max(1, Math.floor(width * scale)),
        storedHeight: Math.max(1, Math.floor(height * scale)),
      };
    },
    /* A page's matrix as one that draws into the stored surface. */
    storedMatrix = (state, [a, b, c, d, e, f]) => {
      const { scaleX, scaleY } = state;
      return [a * scaleX, b * scaleY, c * scaleX, d * scaleY,
        e * scaleX, f * scaleY];
    },
    resetState = (state) => {
      const size = dimensions(state.canvas);
      state.logicalWidth = size.width;
      state.logicalHeight = size.height;
      state.width = size.storedWidth;
      state.height = size.storedHeight;
      state.scaleX = size.width ? size.storedWidth / size.width : 1;
      state.scaleY = size.height ? size.storedHeight / size.height : 1;
      state.scaled = size.width !== size.storedWidth ||
        size.height !== size.storedHeight;
      state.pixels = null;
      if (state.originClean === false && state.nativeStore) {
        nativeSurface(state.canvas.__handle, 0, 0, null);
        state.nativeStore = false;
      }
      state.dirty = null;
      state.rectCommands.length = 0;
      state.imageCommands.length = 0;
      state.imageCommandBytes = 0;
      state.paintCommands.length = 0;
      state.paintCommandValues = 0;
      state.surfaceUnavailable =
        state.width !== 0 &&
        state.height !== 0 &&
        state.width > Math.floor(pixelLimit / state.height);
      /* originClean is deliberately kept: resetting the bitmap does not make
         a canvas origin-clean again (HTML), and the native taint stays. */
      state.ignoredSaveDepth = 0;
      state.fill = [0, 0, 0, 255];
      state.fillStyle = "#000000";
      state.fillPaint = null;
      state.stroke = [0, 0, 0, 255];
      state.strokeStyle = "#000000";
      state.strokePaint = null;
      state.shadow = [0, 0, 0, 0];
      state.shadowColor = "rgba(0, 0, 0, 0)";
      state.shadowBlur = 0;
      state.shadowOffsetX = 0;
      state.shadowOffsetY = 0;
      state.globalAlpha = 1;
      state.globalCompositeOperation = "source-over";
      state.lineWidth = 1;
      state.lineCap = "butt";
      state.lineJoin = "miter";
      state.miterLimit = 10;
      state.font = "10px sans-serif";
      state.fontSpec = defaultFont;
      state.letterSpacing = state.wordSpacing = [0, "px"];
      state.fontKerning = state.textRendering = "auto";
      state.fontStretch = state.fontVariantCaps = "normal";
      state.textAlign = "start";
      state.textBaseline = "alphabetic";
      state.direction = "inherit";
      state.imageSmoothingEnabled = true;
      state.imageSmoothingQuality = "low";
      state.transform = [state.scaleX, 0, 0, state.scaleY, 0, 0];
      state.clipRect = [0, 0, state.width, state.height];
      state.clipPaths = [];
      state.path = [];
      state.subpath = null;
      state.lineDash = [];
      state.lineDashOffset = 0;
      state.stack.length = 0;
    },
    stateFor = (canvas) => {
      let state = states.get(canvas);
      if (!state) {
        /* resetState() fills in the rest. */
        state = {
          canvas,
          nativeStore: false,
          originClean: true,
          opaque: false,
          stack: [],
          commitQueued: false,
          pixelsQueued: false,
          rectCommands: [],
          imageCommands: [],
          paintCommands: [],
          sizeCheckedAt: globalThis.__tilefinchNow,
        };
        states.set(canvas, state);
        resetState(state);
      } else {
        /* setAttribute, removeAttribute and the width/height setters reset
           the state through the attribute hook at once. Re-reading both
           attributes (two bridge calls) on every drawing call only guards
           against other attribute paths, so do it once per scheduler tick,
           or on every call when no tick clock exists. */
        const tick = globalThis.__tilefinchNow;
        if (tick === undefined || state.sizeCheckedAt !== tick) {
          state.sizeCheckedAt = tick;
          const size = dimensions(state.canvas);
          if (size.width !== state.logicalWidth ||
              size.height !== state.logicalHeight) resetState(state);
        }
      }
      return state;
    },
    requirePositiveSize = (width, height) => {
      width = Math.trunc(Number(width));
      height = Math.trunc(Number(height));
      if (!width || !height)
        throw new DOMException(
          "The source width or height is zero",
          "IndexSizeError",
        );
      if (width < 0) width = -width;
      if (height < 0) height = -height;
      if (width * height * 4 > pixelByteLimit &&
          !(width * height * 4 <= canvasLimit?.(5)))
        throw new DOMException(
          "The requested pixel buffer exceeds the canvas limit",
          "QuotaExceededError",
        );
      return { width, height };
    },
    imageDataCoordinate = (value) => {
      value = Number(value);
      if (Number.isNaN(value)) return 0;
      if (!Number.isFinite(value) || Math.abs(value) > 0x7fffffff)
        throw new DOMException(
          "ImageData coordinate is outside the supported range",
          "NotSupportedError",
        );
      return Math.trunc(value);
    },
    byte = (value) =>
      Math.max(0, Math.min(255, Math.round(Number(value) || 0))),
    hexByte = (value) => value.toString(16).padStart(2, "0"),
    colorSpecs = new Map(),
    parseColor = (value) => {
      const key = String(value);
      const cached = colorSpecs.get(key);
      if (cached !== undefined) return cached;
      const packed = __tilefinchParseColor(key);
      if (packed === null) return null;
      const bits = Number(packed) >>> 0,
        red = (bits >>> 16) & 255,
        green = (bits >>> 8) & 255,
        blue = bits & 255,
        alpha = bits >>> 24;
      const parsed = {
        components: [red, green, blue, alpha],
        serialized:
          alpha === 255
            ? `#${hexByte(red)}${hexByte(green)}${hexByte(blue)}`
            : `rgba(${red}, ${green}, ${blue}, ${Number(
                (alpha / 255).toFixed(3),
              )})`,
      };
      if (colorSpecs.size >= 64) colorSpecs.clear();
      colorSpecs.set(key, parsed);
      return parsed;
    },
    ensureSurface = (state) => {
      if (state.surfaceUnavailable || state.width === 0 || state.height === 0)
        return null;
      if (state.originClean === false) {
        if (!state.nativeStore)
          state.nativeStore = nativeSurface(state.canvas.__handle,
            state.width, state.height, null, state.opaque) === true;
        return surfaceTarget(state);
      }
      if (!state.pixels) {
        state.pixels = new Uint8ClampedArray(
          state.width * state.height * 4,
        );
        if (state.opaque)
          for (let at = 3; at < state.pixels.length; at += 4) state.pixels[at] = 255;
      }
      return state.pixels;
    },
    normalizedRect = (state, x, y, width, height) => {
      x = Number(x);
      y = Number(y);
      width = Number(width);
      height = Number(height);
      if (![x, y, width, height].every(Number.isFinite) || !width || !height)
        return null;
      if (width < 0) {
        x += width;
        width = -width;
      }
      if (height < 0) {
        y += height;
        height = -height;
      }
      const left = Math.max(state.clipRect[0], Math.floor(x)),
        top = Math.max(state.clipRect[1], Math.floor(y)),
        right = Math.min(state.clipRect[2], Math.ceil(x + width)),
        bottom = Math.min(state.clipRect[3], Math.ceil(y + height));
      return right <= left || bottom <= top
        ? null
        : { left, top, right, bottom };
    },
    /* A rectangle on a canvas stored smaller than its size, in whole stored
       pixels: neighbours meet without a seam and a thin line stays visible.
       Null when the plain path has to draw it. */
    storedRect = (state, x, y, width, height) => {
      const m = state.transform;
      if (!state.scaled || m[1] || m[2] || !(m[0] > 0 && m[3] > 0) ||
          !(width > 0 && height > 0)) return null;
      const left = Math.round(m[0] * x + m[4]), top = Math.round(m[3] * y + m[5]);
      return [left, top,
        Math.max(1, Math.round(m[0] * (x + width) + m[4]) - left),
        Math.max(1, Math.round(m[3] * (y + height) + m[5]) - top)];
    },
    transformPoint = (state, x, y) => {
      const [a, b, c, d, e, f] = state.transform;
      return {
        x: a * Number(x) + c * Number(y) + e,
        y: b * Number(x) + d * Number(y) + f,
      };
    },
    blendPixel = (state, x, y, color) => {
      x = Math.round(x);
      y = Math.round(y);
      if (
        x < state.clipRect[0] || y < state.clipRect[1] ||
        x >= state.clipRect[2] || y >= state.clipRect[3]
      ) return;
      for (const clip of state.clipPaths)
        if (!pointInSubpaths(clip.subpaths, x + 0.5, y + 0.5, clip.evenOdd))
          return;
      /* Script blending writes script pixels; a tainted canvas has none. */
      const pixels = state.originClean === false ? null : ensureSurface(state);
      if (!pixels) return;
      const at = (y * state.width + x) * 4,
        sourceAlpha = (color[3] / 255) * state.globalAlpha;
      if (state.globalCompositeOperation === "source-over" && sourceAlpha <= 0)
        return;
      if (state.globalCompositeOperation === "source-over" && sourceAlpha >= 1) {
        pixels[at] = color[0];
        pixels[at + 1] = color[1];
        pixels[at + 2] = color[2];
        pixels[at + 3] = 255;
        return;
      }
      const destinationAlpha = pixels[at + 3] / 255,
        operation = state.globalCompositeOperation;
      let sourceFactor = 1,
        destinationFactor = 1 - sourceAlpha;
      if (operation === "copy") destinationFactor = 0;
      else if (operation === "destination-over") {
        sourceFactor = 1 - destinationAlpha;
        destinationFactor = 1;
      } else if (operation === "source-in") {
        sourceFactor = destinationAlpha;
        destinationFactor = 0;
      } else if (operation === "source-out") {
        sourceFactor = 1 - destinationAlpha;
        destinationFactor = 0;
      } else if (operation === "source-atop") {
        sourceFactor = destinationAlpha;
        destinationFactor = 1 - sourceAlpha;
      } else if (operation === "destination-in") {
        sourceFactor = 0;
        destinationFactor = sourceAlpha;
      } else if (operation === "destination-out") {
        sourceFactor = 0;
        destinationFactor = 1 - sourceAlpha;
      } else if (operation === "destination-atop") {
        sourceFactor = 1 - destinationAlpha;
        destinationFactor = sourceAlpha;
      } else if (operation === "xor") {
        sourceFactor = 1 - destinationAlpha;
        destinationFactor = 1 - sourceAlpha;
      } else if (operation === "lighter") {
        destinationFactor = 1;
      }
      const outputAlpha = Math.min(
        1,
        sourceAlpha * sourceFactor + destinationAlpha * destinationFactor,
      );
      if (outputAlpha <= 0) {
        pixels.fill(0, at, at + 4);
        if (state.opaque) pixels[at + 3] = 255;
        return;
      }
      for (let channel = 0; channel < 3; channel++)
        pixels[at + channel] = byte(
          (color[channel] * sourceAlpha * sourceFactor +
            pixels[at + channel] * destinationAlpha * destinationFactor) /
            (state.opaque ? 1 : outputAlpha),
        );
      pixels[at + 3] = state.opaque ? 255 : byte(outputAlpha * 255);
    },
    drawLine = (state, from, to, color, width = 1) => {
      let x0 = Math.round(from.x),
        y0 = Math.round(from.y),
        x1 = Math.round(to.x),
        y1 = Math.round(to.y);
      const dx = Math.abs(x1 - x0),
        sx = x0 < x1 ? 1 : -1,
        dy = -Math.abs(y1 - y0),
        sy = y0 < y1 ? 1 : -1,
        radius = Math.min(8, Math.max(0, Math.floor(width / 2)));
      if (
        (Math.max(dx, -dy) + 1) * (radius * 2 + 1) ** 2 >
        256 * 1024
      )
        throw new DOMException(
          "Stroke exceeds the bounded canvas work limit",
          "QuotaExceededError",
        );
      let error = dx + dy,
        work = 0;
      for (;;) {
        for (let oy = -radius; oy <= radius; oy++)
          for (let ox = -radius; ox <= radius; ox++)
            blendPixel(state, x0 + ox, y0 + oy, color);
        if (x0 === x1 && y0 === y1) break;
        if (++work > pixelLimit) break;
        const twice = 2 * error;
        if (twice >= dy) {
          error += dy;
          x0 += sx;
        }
        if (twice <= dx) {
          error += dx;
          y0 += sy;
        }
      }
    },
    pointInSubpaths = (subpaths, x, y, evenOdd = false, includeEdge = false) => {
      let winding = 0,
        parity = false;
      for (const points of subpaths) {
        if (points.length < 2) continue;
        for (let index = 0; index < points.length; index++) {
          const first = points[index],
            second = points[(index + 1) % points.length];
          if (includeEdge && x >= Math.min(first.x, second.x) &&
              x <= Math.max(first.x, second.x) && y >= Math.min(first.y, second.y) &&
              y <= Math.max(first.y, second.y) &&
              (x - first.x) * (second.y - first.y) === (y - first.y) * (second.x - first.x))
            return true;
          if (
            (first.y <= y && second.y > y) ||
            (second.y <= y && first.y > y)
          ) {
            const crossing =
              first.x +
              ((y - first.y) * (second.x - first.x)) /
                (second.y - first.y);
            if (crossing > x) {
              parity = !parity;
              winding += second.y > first.y ? 1 : -1;
            }
          }
        }
      }
      return evenOdd ? parity : winding !== 0;
    },
    pointSegmentProjection = (point, first, second) => {
      const dx = second.x - first.x,
        dy = second.y - first.y,
        denominator = dx * dx + dy * dy,
        position = denominator
          ? ((point.x - first.x) * dx + (point.y - first.y) * dy) /
            denominator : 0,
        ratio = Math.max(0, Math.min(1, position)),
        x = first.x + ratio * dx,
        y = first.y + ratio * dy;
      return {
        distance: Math.hypot(point.x - x, point.y - y),
        length: Math.sqrt(denominator),
        perpendicular: denominator
          ? Math.abs(dx * (first.y - point.y) -
                     (first.x - point.x) * dy) / Math.sqrt(denominator)
          : Math.hypot(point.x - first.x, point.y - first.y),
        position,
      };
    },
    dashContains = (dash, offset, distance) => {
      if (!dash.length) return true;
      const total = dash.reduce((sum, value) => sum + value, 0);
      if (total <= 0) return true;
      let at = ((distance + offset) % total + total) % total;
      for (let index = 0; index < dash.length; index++) {
        if (at <= dash[index]) return index % 2 === 0;
        at -= dash[index];
      }
      return true;
    },
    flattenedPath = (subpaths) => {
      let count = Math.max(0, subpaths.length - 1);
      for (const points of subpaths) count += points.length;
      const output = new Float64Array(count * 2);
      let at = 0;
      for (let index = 0; index < subpaths.length; index++) {
        if (index) {
          output[at++] = NaN;
          output[at++] = NaN;
        }
        for (const point of subpaths[index]) {
          output[at++] = point.x;
          output[at++] = point.y;
        }
      }
      return output;
    },
    canvasDirtyBounds = (state, subpaths, padding = 0) => {
      let left = state.width,
        top = state.height,
        right = 0,
        bottom = 0,
        found = false;
      for (let i = 0; i < subpaths.length; i++) {
        const points = subpaths[i];
        for (let j = 0; j < points.length; j++) {
          const {x, y} = points[j];
          if (!Number.isFinite(x) || !Number.isFinite(y)) continue;
          found = true;
          if (x < left) left = x;
          if (y < top) top = y;
          if (x > right) right = x;
          if (y > bottom) bottom = y;
        }
      }
      if (!found) return null;
      left = Math.max(state.clipRect[0], Math.floor(left - padding));
      top = Math.max(state.clipRect[1], Math.floor(top - padding));
      right = Math.min(state.clipRect[2], Math.ceil(right + padding));
      bottom = Math.min(state.clipRect[3], Math.ceil(bottom + padding));
      return right > left && bottom > top ? { left, top, right, bottom } : null;
    },
    imageDamage = (state, x, y, w, h) => {
      const m = state.transform;
      //#if TEST_PROBES
      if (!canvasDiagnostics.referenceImageDispatch)
      //#endif
      if (m[1] === 0 && m[2] === 0) {
        const x0 = m[0] * x + m[4], x1 = m[0] * (x + w) + m[4],
          y0 = m[3] * y + m[5], y1 = m[3] * (y + h) + m[5];
        if (Number.isFinite(x0) && Number.isFinite(x1) &&
            Number.isFinite(y0) && Number.isFinite(y1)) {
          //#if TEST_PROBES
          canvasDiagnostics.imageDispatchDirect++;
          //#endif
          if (replacesClip(state)) return paintDamage(state, null);
          /* Two transformed edges per axis suffice, including for a
             negative extent/scale. Keep the generic bounds' padding and
             initial surface extrema so the published damage stays exact. */
          const clip = state.clipRect,
            left = Math.max(clip[0], Math.floor(Math.min(state.width, x0, x1) - 1)),
            top = Math.max(clip[1], Math.floor(Math.min(state.height, y0, y1) - 1)),
            right = Math.min(clip[2], Math.ceil(Math.max(0, x0, x1) + 1)),
            bottom = Math.min(clip[3], Math.ceil(Math.max(0, y0, y1) + 1));
          return right > left && bottom > top ? { left, top, right, bottom } : null;
        }
      }
      return paintDamage(state, canvasDirtyBounds(state, [[
        transformPoint(state, x, y), transformPoint(state, x + w, y),
        transformPoint(state, x + w, y + h), transformPoint(state, x, y + h),
      ]], 1));
    },
    serializedClips = (state) => {
      let count = 1;
      const paths = [];
      for (const clip of state.clipPaths) {
        const path = flattenedPath(clip.subpaths);
        paths.push({ evenOdd: clip.evenOdd, path });
        count += 2 + path.length;
      }
      const output = new Float64Array(count);
      output[0] = paths.length;
      let at = 1;
      for (const clip of paths) {
        output[at++] = clip.evenOdd ? 1 : 0;
        output[at++] = clip.path.length;
        output.set(clip.path, at);
        at += clip.path.length;
      }
      return output;
    },
    serializedPaint = (paint, inverse) => {
      if (!(paint instanceof CanvasGradient)) return new Float64Array();
      const output = new Float64Array(8 + paint._stops.length * 5 + (inverse ? 6 : 0));
      output[0] = { linear: 1, radial: 2, conic: 3 }[paint._kind] || 0;
      for (let index = 0; index < Math.min(6, paint._values.length); index++)
        output[index + 1] = paint._values[index];
      output[7] = paint._stops.length;
      let at = 8;
      for (const stop of paint._stops) {
        output[at++] = stop.offset;
        for (const channel of stop.color) output[at++] = channel;
      }
      if (inverse) output.set(inverse, at);
      return output;
    },
    /* The used font of a CSS font value, or null for an invalid one. */
    canvasFontSpec = (value, canvas) => {
      const parsed = parseFont?.(value, true),
        families = /(?:\d(?:[a-z]+|%)|\)|(?:^|[\s-])(?:smaller|larger|medium|small|large))(?:\s*\/\s*\S+)?\s+([^\d\s/].*)$/is
          .exec(value);
      if (!parsed || !families) return null;
      let [italic, weight, size, family] = parsed;
      if (size < 0) {
        const root = size <= -4096, element = root ? document.documentElement : canvas;
        size = -(size + (root ? 4096 : 0)) * (element.isConnected
          ? parseFloat(getComputedStyle(element).fontSize) : 10);
      }
      return { size, family, bold: weight >= 600, italic: !!italic,
        text: (italic ? "italic " : "") +
          (/\bsmall-caps\s/i.test(value) ? "small-caps " : "") +
          (weight === 400 ? "" : weight === 700 ? "bold " : weight + " ") +
          +size.toFixed(4) + "px " +
          families[1].match(/(?:"[^"]*"|'[^']*'|[^,])+/g).map((name) => {
            name = name.trim();
            return /^["']/.test(name) ? `"${name.slice(1, -1)}"`
              : /^(?:sans-serif|serif|monospace|cursive|fantasy|system-ui)$/i.test(name)
                ? name.toLowerCase() : name.replace(/\s+/g, " ");
          }).join(", ") };
    },
    /* The face to draw `state.font` with; a face script adds can load later. */
    usedFont = (state) => {
      const font = state.fontSpec, author = globalThis
        .__tilefinchCanvasAuthorFontMatch?.(state.canvas.ownerDocument, state.font);
      return author ? { ...font, family: author.face, bold: author.weight } : font;
    },
    spacingUnits = { px: 1, pt: 4 / 3, pc: 16, in: 96, cm: 96 / 2.54,
      mm: 96 / 25.4, q: 96 / 101.6, rem: 16 },
    /* A letterSpacing or wordSpacing value as [number, unit], or null. */
    parseSpacing = (value) => {
      const match = /^\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)([a-z]*)\s*$/i.exec(value);
      if (!match) return null;
      const number = Number(match[1]);
      if (!nativeIsFinite(number)) return null;
      const unit = match[2].toLowerCase() || (number ? "" : "px");
      return unit === "em" || spacingUnits[unit] ? [number, unit] : null;
    },
    spacingPixels = (state, name) => {
      const [number, unit] = state[name];
      return number * (unit === "em" ? state.fontSpec.size : spacingUnits[unit]);
    },
    /* Width and font box of `text` at `size` pixels, `scale` times the size
       the page asked for. */
    textExtent = (state, text, font, size, scale) => {
      const native = __tilefinchCanvasMeasureText(
          text, size, font.family, font.bold, font.italic, false, state.fontKerning !== "none"),
        letter = spacingPixels(state, "letterSpacing") * scale,
        word = spacingPixels(state, "wordSpacing") * scale;
      let width = native?.width ?? text.length * size * 0.6;
      if (letter || word) {
        let count = 0, spaces = 0;
        for (const c of text) {
          count++;
          if (c === " " || c === "\xa0") spaces++;
        }
        width += letter * count + word * spaces;
      }
      return { width, letter, word, ascent: native?.ascent ?? size * 0.8,
        descent: native?.descent ?? size * 0.2 };
    },
    rasterFontSize = (size) => Math.max(1, Math.min(256, Math.round(size))),
    /* Offset of the anchor from the text's left edge, and of the baseline
       from the anchor. */
    textAnchor = (state, extent, width) => {
      const { textAlign: align, textBaseline: line, direction } = state,
        right = align === "right" || align === (direction === "rtl" ? "start" : "end");
      return [align === "center" ? width / 2 : right ? width : 0,
        line === "top" ? extent.ascent : line === "hanging" ? extent.ascent * 0.8
          : line === "middle" ? (extent.ascent - extent.descent) / 2
            : line === "alphabetic" ? 0 : -extent.descent];
    },
    canvasText = (value) => {
      const text = NativeString(value);
      if (text.length > 16384) throw new RangeError("Canvas text limit exceeded");
      if (!regExpTest(/[\t\n\f\r]/, text)) return text;
      let out = "";
      for (let i = 0; i < text.length; i++) {
        const ch = text[i];
        out += ch === "\t" || ch === "\n" || ch === "\f" || ch === "\r" ? " " : ch;
      }
      return out;
    },
    drawText = (state, text, x, y, maximumWidth, stroke) => {
      text = canvasText(text);
      x = Number(x);
      y = Number(y);
      let limit = maximumWidth === undefined ? Infinity : Number(maximumWidth);
      if (!Number.isFinite(x) || !Number.isFinite(y) || !(limit > 0) ||
          !ensureSurface(state)) return;
      if ((state.rectCommands.length || state.imageCommands.length) &&
          !flushRectCommands(state)) return;
      const paint = stroke ? state.strokePaint : state.fillPaint,
        pattern = patternStates.get(paint);
      if (paint && !paintAllowed(state, paint)) return;
      /* Glyphs are rasterized at the size the transform draws them at. */
      const font = usedFont(state);
      let scale = transformedLineScale(state), matrix = state.transform;
      if (Math.abs(scale - 1) < 1e-6) scale = 1;
      else scale = Math.min(scale, 256 / font.size);
      const size = rasterFontSize(font.size * scale);
      limit *= scale;
      if (scale !== 1) {
        const [a, b, c, d, e, f] = matrix;
        if (!b && !c && a > 0 && Math.abs(a - d) < a / 50
            && Math.abs(a - scale) < a / 50) {
          x = a * x + e;
          y = d * y + f;
          matrix = identityTransform;
        } else {
          x *= scale;
          y *= scale;
          matrix = [a / scale, b / scale, c / scale, d / scale, e, f];
        }
      }
      const extent = textExtent(state, text, font, size, scale),
        width = Math.min(extent.width, limit),
        [left, down] = textAnchor(state, extent, width);
      x -= left;
      y += down;
      const top = y - extent.ascent, bottom = y + extent.descent,
        lineWidth = stroke ? Math.min(16, state.lineWidth * scale) : 0,
        dirty = canvasDirtyBounds(state, [[
          matrixPoint(matrix, x, top), matrixPoint(matrix, x + width, top),
          matrixPoint(matrix, x + width, bottom), matrixPoint(matrix, x, bottom),
        ]], lineWidth / 2 + 1 + shadowPadding(state)),
        args = [
          text, x, y, size, font.family, font.bold, font.italic,
          ...(stroke ? state.stroke : state.fill), state.globalAlpha,
          rasterOperation(state),
          stroke, lineWidth, new Float64Array([...matrix, extent.letter,
            extent.word, state.fontKerning === "none" ? 1 : 0]),
          new Float64Array(state.clipRect),
          width < extent.width ? width / extent.width : 1, serializedClips(state),
        ];
      if (!queueTextShadows(state, args)) return;
      if (pattern) args.push(...patternArguments(state, pattern));
      else if (paint)
        args.push(serializedPaint(paint, affineInverse(state.transform)), null);
      if (queuePaintCommand(state, { kind: paint ? 2 : 1, args }) &&
          (!pattern || flushPaintCommands(state)))
        scheduleCanvasCommit(state, paintDamage(state, dirty));
    },
    transformedLineScale = (state) => {
      const [a, b, c, d] = state.transform,
        determinant = Math.abs(a * d - b * c);
      return Math.max(0.01, Math.min(64, Math.sqrt(determinant)));
    },
    paintCommandCost = (args) => {
      let total = 1;
      for (let i = 0; i < args.length; i++) {
        const value = args[i];
        total += typeof value === "string" ? Math.ceil(value.length / 4)
          : typeof value === "object" && ArrayBuffer.isView(value) ? value.length : 1;
      }
      return total;
    },
    queuePaintCommand = (state, command) => {
      const cost = paintCommandCost(command.args);
      if (
        state.paintCommands.length >= 16 ||
        (state.paintCommands.length &&
          cost > 4096 - Math.min(4096, state.paintCommandValues))
      ) {
        if (!flushPaintCommands(state)) return false;
      }
      // The queue owns this array after shadow generation. Include the
      // native tag once, not a second spread copy on every flush attempt.
      command.args.unshift(command.kind);
      state.paintCommands.push(command);
      state.paintCommandValues = Math.min(
        8192, state.paintCommandValues + cost,
      );
      //#if TEST_PROBES
      canvasDiagnostics.paintCommands++;
      if (command.shadow) canvasDiagnostics.shadowCommands++;
      //#endif
      return state.paintCommands.length < 16 || flushPaintCommands(state);
    },
    fallbackPaintCommand = (state, command) => {
      const fallback = command.fallback;
      if (!fallback || command.kind !== 0) return;
      const local = {
        ...state,
        fill: fallback.color,
        fillPaint: fallback.paint,
        stroke: fallback.color,
        globalAlpha: fallback.globalAlpha,
        globalCompositeOperation: fallback.operation,
        clipRect: fallback.clipRect,
        clipPaths: fallback.clipPaths,
      };
      if (fallback.fill) {
        const bounds = paintDamage(local, canvasDirtyBounds(local, fallback.subpaths, 1));
        if (!bounds || (replacesClip(local) &&
            (bounds.right - bounds.left) * (bounds.bottom - bounds.top) *
              fallback.subpaths.reduce((total, points) => total + points.length, 0) > 4 * 1024 * 1024))
          return;
        for (let y = bounds.top; y < bounds.bottom; y++)
          for (let x = bounds.left; x < bounds.right; x++)
            if (pointInSubpaths(
              fallback.subpaths, x + 0.5, y + 0.5, fallback.evenOdd,
            ))
              blendPixel(
                local, x, y,
                fallback.paint
                  ? gradientColorAt(fallback.paint, x + 0.5, y + 0.5, fallback.paintInverse)
                  : fallback.color,
              );
            else if (replacesClip(local)) blendPixel(local, x, y, [0, 0, 0, 0]);
      } else {
        for (const points of fallback.subpaths)
          for (let index = 1; index < points.length; index++)
            drawLine(
              local, points[index - 1], points[index], fallback.color,
              fallback.lineWidth,
            );
      }
    },
    shadowActive = (state) => state.shadow[3] !== 0 &&
      (state.shadowBlur !== 0 || state.shadowOffsetX !== 0 ||
       state.shadowOffsetY !== 0),
    shadowSamples = (state, workUnits = 0) => {
      if (!shadowActive(state)) return [];
      const x = state.shadowOffsetX * state.scaleX,
        y = state.shadowOffsetY * state.scaleY;
      /* Nine samples are enough to soften small controls without introducing
         a general blur pass. Complex paths and long labels deliberately fall
         back to one offset sample so hostile geometry cannot multiply native
         raster work by nine. */
      if (state.shadowBlur <= 0 || workUnits > 512) return [[x, y, 1]];
      const radius = Math.max(1, Math.ceil(state.shadowBlur * state.scaleX / 2));
      return [
        [x, y, 0.24],
        [x - radius, y, 0.095], [x + radius, y, 0.095],
        [x, y - radius, 0.095], [x, y + radius, 0.095],
        [x - radius, y - radius, 0.095],
        [x + radius, y - radius, 0.095],
        [x - radius, y + radius, 0.095],
        [x + radius, y + radius, 0.095],
      ];
    },
    shiftedCoordinates = (coordinates, x, y) => {
      const shifted = new Float64Array(coordinates.length);
      for (let at = 0; at < coordinates.length; at += 2) {
        shifted[at] = Number.isFinite(coordinates[at])
          ? coordinates[at] + x : coordinates[at];
        shifted[at + 1] = Number.isFinite(coordinates[at + 1])
          ? coordinates[at + 1] + y : coordinates[at + 1];
      }
      return shifted;
    },
    queuePathShadows = (state, args) => {
      for (const [offsetX, offsetY, weight] of shadowSamples(
        state, args[0].length,
      )) {
        const shadowArgs = [...args];
        shadowArgs[0] = shiftedCoordinates(args[0], offsetX, offsetY);
        shadowArgs.splice(3, 4, ...state.shadow);
        shadowArgs[7] = state.globalAlpha * weight;
        shadowArgs[8] &= ~32;
        if (!queuePaintCommand(state, {
          kind: 0, args: shadowArgs, shadow: true,
        })) return false;
      }
      return true;
    },
    queueTextShadows = (state, args) => {
      for (const [offsetX, offsetY, weight] of shadowSamples(
        state, String(args[0]).length * Math.max(1, args[3]),
      )) {
        const shadowArgs = [...args],
          transform = new Float64Array(args[15]);
        transform[4] += offsetX;
        transform[5] += offsetY;
        shadowArgs.splice(7, 4, ...state.shadow);
        shadowArgs[11] = state.globalAlpha * weight;
        shadowArgs[12] &= ~32;
        shadowArgs[15] = transform;
        if (!queuePaintCommand(state, {
          kind: 1, args: shadowArgs, shadow: true,
        })) return false;
      }
      return true;
    },
    shadowPadding = (state) => shadowActive(state)
      ? Math.ceil(state.shadowBlur + Math.max(
          Math.abs(state.shadowOffsetX), Math.abs(state.shadowOffsetY),
        )) : 0;

  /* Decoded <img> snapshots between drawImage calls, most recent last, so
     sprite sheets are not re-copied through QuickJS per draw. A game draws a
     few sheets in turn, which a single entry turned into a copy per switch.
     Entries other than the newest are bounded in count and bytes, so this
     retains at most that much more than one entry did; a source change
     replaces the element's entry. */
  const identityTransform = Object.freeze([1, 0, 0, 1, 0, 0]);
  const affineInverse = ([a,b,c,d,e,f]) => {
    const det = a*d - b*c;
    if (!det || !Number.isFinite(det)) return null;
    return [d/det, -b/det, -c/det, a/det, (c*f-d*e)/det, (b*e-a*f)/det];
  };
  const matrixPoint = (m, x, y) => ({
    x: m[0]*x + m[2]*y + m[4], y: m[1]*x + m[3]*y + m[5],
  });
  const pushCurrentPath = (state, command) => {
    if (state.path.length >= currentPathLimit) return;
    if (!state.path.length) state.pathTransform = state.transform;
    if (state.transform !== state.pathTransform) command.matrix = state.transform;
    state.path.push(command);
  };
  const imageSnapshots = new Map(),
    imageSnapshotLimit = 4,
    imageSnapshotExtraBytes = 512 * 1024;
  let newestImageSource = null;
  const rememberImageSnapshot = (source, key, snapshot) => {
    imageSnapshots.delete(source);
    imageSnapshots.set(source, { key, snapshot });
    newestImageSource = source;
    let extra = -snapshot.pixels.byteLength;
    imageSnapshots.forEach((entry) => {
      extra += entry.snapshot.pixels.byteLength;
    });
    let done = false;
    imageSnapshots.forEach((entry, older) => {
      if (done) return;
      if (older === source
          || (imageSnapshots.size <= imageSnapshotLimit
              && extra <= imageSnapshotExtraBytes)) {
        done = true;
        return;
      }
      extra -= entry.snapshot.pixels.byteLength;
      imageSnapshots.delete(older);
    });
  };

  class CanvasGradient {
    constructor(kind, values) {
      this._kind = kind;
      this._values = values.map(Number);
      this._stops = [];
    }
    addColorStop(offset, color) {
      offset = Number(offset);
      const parsed = parseColor(color);
      if (!Number.isFinite(offset) || offset < 0 || offset > 1)
        throw new DOMException("Invalid gradient offset", "IndexSizeError");
      if (!parsed) throw new DOMException("Invalid gradient color", "SyntaxError");
      if (this._stops.length >= 64)
        throw new DOMException(
          "Gradient stop quota exceeded",
          "QuotaExceededError",
        );
      this._stops.push({ offset, color: parsed.components });
      this._stops.sort((left, right) => left.offset - right.offset);
    }
    _colorAt(x, y) {
      if (!this._stops.length) return [0, 0, 0, 0];
      let offset = 0;
      if (this._kind === "linear") {
        const [x0, y0, x1, y1] = this._values,
          dx = x1 - x0,
          dy = y1 - y0,
          denominator = dx * dx + dy * dy;
        offset =
          denominator === 0 ? 0 : ((x - x0) * dx + (y - y0) * dy) / denominator;
      } else if (this._kind === "radial") {
        const [x0, y0, r0, x1, y1, r1] = this._values,
          distance = Math.hypot(x - x1, y - y1);
        offset = r1 === r0 ? 0 : (distance - r0) / (r1 - r0);
        if (x0 !== x1 || y0 !== y1) offset = Math.max(offset, 0);
      } else {
        const [start, x0, y0] = this._values;
        offset = ((Math.atan2(y - y0, x - x0) - start) / (Math.PI * 2)) % 1;
        if (offset < 0) offset += 1;
      }
      offset = Math.max(0, Math.min(1, offset));
      if (offset <= this._stops[0].offset)
        return [...this._stops[0].color];
      if (offset >= this._stops[this._stops.length - 1].offset)
        return [...this._stops[this._stops.length - 1].color];
      let left = this._stops[0],
        right = this._stops[this._stops.length - 1];
      for (let index = 1; index < this._stops.length; index++) {
        if (this._stops[index].offset >= offset) {
          left = this._stops[index - 1];
          right = this._stops[index];
          break;
        }
      }
      const span = right.offset - left.offset,
        ratio = span <= 0 ? 0 : (offset - left.offset) / span;
      return left.color.map((value, index) =>
        byte(value + (right.color[index] - value) * ratio),
      );
    }
  }

  /* A pattern's source pixels may be cross-origin, and a canvas source's
     state is the live canvas: neither may be reachable from the pattern
     object page script holds. */
  const patternStates = new WeakMap();
  class CanvasPattern {
    /* `source` is the retained pixel state; `sourceCanvas` the 2D canvas
       it is the live state of, if any. An unclean image or ImageBitmap
       source has no script pixels: `native` names its pixels (an element
       handle or a bitmap store id), and `element` keeps it alive. */
    constructor(source, repetition, sourceCanvas = null, native = null,
        element = null) {
      const state = source;
      if (!(sourceCanvas instanceof HTMLCanvasElement)) sourceCanvas = null;
      patternStates.set(this, {
        state,
        sourceCanvas,
        native,
        element,
        originClean: sourceCanvas ? canvasOriginClean(state)
          : state.originClean !== false,
        repetition,
        transform: new DOMMatrix(),
      });
    }
    setTransform(transform) {
      const pattern = patternStates.get(this);
      if (!pattern) return;
      pattern.transform =
        transform instanceof DOMMatrix ? transform : new DOMMatrix(transform);
    }
  }
  /* A canvas-backed pattern reads the live source canvas, so it stops being
     origin-clean as soon as that canvas does. */
  const patternOriginClean = (paint) => {
      const pattern = patternStates.get(paint);
      return !pattern || (pattern.originClean &&
        (!pattern.sourceCanvas || canvasOriginClean(pattern.state)));
    },
    /* Painting with an unclean pattern taints the target first; a target
       that cannot be tainted is not painted. */
    paintAllowed = (state, paint) =>
      patternOriginClean(paint) || taintCanvas(state),
    /* A pattern's pixels as raster natives take them: a clean script
       buffer, a number naming native pixels, or null for none. */
    patternSource = (pattern) => {
      if (pattern.sourceCanvas) return surfaceTarget(pattern.state);
      return pattern.native ?? pattern.state.pixels ?? null;
    },
    patternParameters = (state, pattern, ...extra) => {
      const repeat = pattern.repetition, { a, b, c, d, e, f } = pattern.transform,
        m = affineInverse(domMatrixMultiply(state.transform, [a, b, c, d, e, f]));
      if (!m) return null;
      return new Float64Array([
        ...(pattern.sourceCanvas ? storedMatrix(pattern.state, m) : m),
        repeat === "repeat" || repeat === "repeat-x" ? 1 : 0,
        repeat === "repeat" || repeat === "repeat-y" ? 1 : 0,
        pattern.state.width, pattern.state.height, ...extra,
      ]);
    },
    /* The two more values of a paint command drawn with a pattern. */
    patternArguments = (state, pattern, ...extra) => {
      const parameters = patternParameters(state, pattern, ...extra);
      return [parameters && pattern.state.width && pattern.state.height
        ? patternSource(pattern) : null,
        parameters ?? new Float64Array(10 + extra.length)];
    },
    gradientColorAt = (paint, x, y, inverse) => {
      if (inverse) ({ x, y } = matrixPoint(inverse, x, y));
      return paint._colorAt(x, y);
    };

  const domMatrixNumber = (text, unit = "") => {
      const match = String(text).trim().match(
        /^([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?)([a-z%]*)$/i,
      );
      if (!match) return null;
      const value = Number(match[1]), suffix = match[2].toLowerCase();
      if (!Number.isFinite(value) || (suffix && suffix !== unit)) return null;
      return value;
    },
    domMatrixAngle = (text) => {
      const match = String(text).trim().match(
        /^([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?)(deg|grad|rad|turn)?$/i,
      );
      if (!match) return null;
      const value = Number(match[1]), unit = (match[2] || "deg").toLowerCase();
      if (!Number.isFinite(value)) return null;
      if (unit === "rad") return value;
      if (unit === "grad") return value * Math.PI / 200;
      if (unit === "turn") return value * Math.PI * 2;
      return value * Math.PI / 180;
    },
    domMatrixMultiply = (left, right) => [
      left[0] * right[0] + left[2] * right[1],
      left[1] * right[0] + left[3] * right[1],
      left[0] * right[2] + left[2] * right[3],
      left[1] * right[2] + left[3] * right[3],
      left[0] * right[4] + left[2] * right[5] + left[4],
      left[1] * right[4] + left[3] * right[5] + left[5],
    ],
    parseDOMMatrixString = (source) => {
      source = String(source).trim();
      if (!source || source.toLowerCase() === "none") return [1, 0, 0, 1, 0, 0];
      if (source.length > 1024)
        throw new DOMException("Matrix string exceeds bounded size", "SyntaxError");
      let matrix = [1, 0, 0, 1, 0, 0], at = 0, functions = 0;
      const fail = () => {
        throw new DOMException("Invalid matrix string", "SyntaxError");
      };
      while (at < source.length) {
        while (at < source.length && /\s/.test(source[at])) at++;
        const start = at;
        while (at < source.length && /[a-z0-9]/i.test(source[at])) at++;
        const name = source.slice(start, at).toLowerCase();
        while (at < source.length && /\s/.test(source[at])) at++;
        if (!name || source[at++] !== "(" || ++functions > 32) fail();
        const argumentsStart = at;
        while (at < source.length && source[at] !== ")") at++;
        if (at >= source.length) fail();
        const args = source.slice(argumentsStart, at++).split(/\s*,\s*|\s+/)
          .filter((value) => value.length);
        let next = null;
        if (name === "matrix" && args.length === 6) {
          const numbers = args.map((value) => domMatrixNumber(value));
          if (numbers.every((value) => value !== null)) next = numbers;
        } else if (name === "matrix3d" && args.length === 16) {
          const numbers = args.map((value) => domMatrixNumber(value));
          if (
            numbers.every((value) => value !== null) &&
            numbers[2] === 0 && numbers[3] === 0 && numbers[6] === 0 &&
            numbers[7] === 0 && numbers[8] === 0 && numbers[9] === 0 &&
            numbers[10] === 1 && numbers[11] === 0 && numbers[14] === 0 &&
            numbers[15] === 1
          ) next = [numbers[0], numbers[1], numbers[4], numbers[5],
            numbers[12], numbers[13]];
        } else if (name === "translate" && args.length >= 1 && args.length <= 2) {
          const x = domMatrixNumber(args[0], "px"),
            y = args.length === 2 ? domMatrixNumber(args[1], "px") : 0;
          if (x !== null && y !== null) next = [1, 0, 0, 1, x, y];
        } else if ((name === "translatex" || name === "translatey") && args.length === 1) {
          const value = domMatrixNumber(args[0], "px");
          if (value !== null) next = name === "translatex"
            ? [1, 0, 0, 1, value, 0] : [1, 0, 0, 1, 0, value];
        } else if (name === "scale" && args.length >= 1 && args.length <= 2) {
          const x = domMatrixNumber(args[0]),
            y = args.length === 2 ? domMatrixNumber(args[1]) : x;
          if (x !== null && y !== null) next = [x, 0, 0, y, 0, 0];
        } else if ((name === "scalex" || name === "scaley") && args.length === 1) {
          const value = domMatrixNumber(args[0]);
          if (value !== null) next = name === "scalex"
            ? [value, 0, 0, 1, 0, 0] : [1, 0, 0, value, 0, 0];
        } else if ((name === "rotate" || name === "rotatez") && args.length === 1) {
          const angle = domMatrixAngle(args[0]);
          if (angle !== null) {
            const cosine = Math.cos(angle), sine = Math.sin(angle);
            next = [cosine, sine, -sine, cosine, 0, 0];
          }
        } else if ((name === "skewx" || name === "skewy") && args.length === 1) {
          const angle = domMatrixAngle(args[0]);
          if (angle !== null) next = name === "skewx"
            ? [1, 0, Math.tan(angle), 1, 0, 0]
            : [1, Math.tan(angle), 0, 1, 0, 0];
        }
        if (!next || !next.every(Number.isFinite)) fail();
        matrix = domMatrixMultiply(matrix, next);
      }
      return matrix;
    },
    domMatrixList = (values) => {
      if (typeof values === "string") return parseDOMMatrixString(values);
      const list =
        values && typeof values === "object" && !("length" in values) &&
        !values[Symbol.iterator]
          ? [values.a, values.b, values.c, values.d, values.e, values.f]
          : Array.from(values ?? [1, 0, 0, 1, 0, 0]);
      if (list.length !== 6)
        throw new TypeError("DOMMatrix requires six 2D values");
      const numbers = list.map((value, index) =>
        Number(value ?? (index === 0 || index === 3 ? 1 : 0)));
      if (!numbers.every(Number.isFinite))
        throw new TypeError("DOMMatrix values must be finite");
      return numbers;
    };

  class DOMMatrixReadOnly {
    constructor(values = [1, 0, 0, 1, 0, 0]) {
      const list = domMatrixList(values);
      defineProperty(this, "_values", { value: list });
    }
    get a() { return this._values[0]; }
    get b() { return this._values[1]; }
    get c() { return this._values[2]; }
    get d() { return this._values[3]; }
    get e() { return this._values[4]; }
    get f() { return this._values[5]; }
    get m11() { return this.a; }
    get m12() { return this.b; }
    get m13() { return 0; }
    get m14() { return 0; }
    get m21() { return this.c; }
    get m22() { return this.d; }
    get m23() { return 0; }
    get m24() { return 0; }
    get m31() { return 0; }
    get m32() { return 0; }
    get m33() { return 1; }
    get m34() { return 0; }
    get m41() { return this.e; }
    get m42() { return this.f; }
    get m43() { return 0; }
    get m44() { return 1; }
    get is2D() { return true; }
    get isIdentity() {
      return this.a === 1 && this.b === 0 && this.c === 0 && this.d === 1 &&
        this.e === 0 && this.f === 0;
    }
    multiply(other) {
      other = other instanceof DOMMatrixReadOnly ? other : new DOMMatrix(other);
      return new DOMMatrix(domMatrixMultiply(this._values, other._values));
    }
    translate(x, y = 0) {
      return this.multiply([1, 0, 0, 1, Number(x), Number(y)]);
    }
    scale(x, y = x) {
      return this.multiply([Number(x), 0, 0, Number(y), 0, 0]);
    }
    rotate(angle) {
      const radians = (Number(angle) * Math.PI) / 180,
        cosine = Math.cos(radians),
        sine = Math.sin(radians);
      return this.multiply([cosine, sine, -sine, cosine, 0, 0]);
    }
    toFloat64Array() {
      return new Float64Array([
        this.a,
        this.b,
        0,
        0,
        this.c,
        this.d,
        0,
        0,
        0,
        0,
        1,
        0,
        this.e,
        this.f,
        0,
        1,
      ]);
    }
    toFloat32Array() { return new Float32Array(this.toFloat64Array()); }
    toJSON() {
      return {
        a: this.a, b: this.b, c: this.c, d: this.d, e: this.e, f: this.f,
        m11: this.m11, m12: this.m12, m13: 0, m14: 0,
        m21: this.m21, m22: this.m22, m23: 0, m24: 0,
        m31: 0, m32: 0, m33: 1, m34: 0,
        m41: this.m41, m42: this.m42, m43: 0, m44: 1,
        is2D: true, isIdentity: this.isIdentity,
      };
    }
    toString() {
      return `matrix(${this.a}, ${this.b}, ${this.c}, ${this.d}, ${this.e}, ${this.f})`;
    }
  }

  class DOMMatrix extends DOMMatrixReadOnly {}
  defineProperty(DOMMatrixReadOnly.prototype, Symbol.toStringTag, {
    configurable: true, value: "DOMMatrixReadOnly",
  });
  defineProperty(DOMMatrix.prototype, Symbol.toStringTag, {
    configurable: true, value: "DOMMatrix",
  });

  const pathCurrentPoint = (commands) => {
      for (let index = commands.length - 1; index >= 0; index--) {
        const command = commands[index];
        if (command[0] === "M" || command[0] === "L")
          return { x: command[1], y: command[2] };
        if (command[0] === "Q") return { x: command[3], y: command[4] };
        if (command[0] === "C") return { x: command[5], y: command[6] };
        if (command[0] === "A")
          return {
            x: command[1] + Math.cos(command[5]) * command[3],
            y: command[2] + Math.sin(command[5]) * command[3],
          };
        if (command[0] === "E")
          return {
            x: command[1] + Math.cos(command[7]) * command[3],
            y: command[2] + Math.sin(command[7]) * command[4],
          };
        if (command[0] === "R")
          return { x: command[1], y: command[2] };
      }
      return null;
    },
    normalizedRadii = (value, width, height) => {
      const list = Array.isArray(value) ? value : [value ?? 0];
      if (list.length < 1 || list.length > 4)
        throw new RangeError("roundRect radii must contain one to four values");
      const numbers = list.map((radius) => {
        if (typeof radius === "object" && radius !== null) {
          const x = Number(radius.x), y = Number(radius.y);
          if (![x, y].every(Number.isFinite) || x < 0 || y < 0)
            throw new RangeError("roundRect radius must be non-negative");
          return Math.min(x, y);
        }
        radius = Number(radius);
        if (!Number.isFinite(radius) || radius < 0)
          throw new RangeError("roundRect radius must be non-negative");
        return radius;
      });
      let radii;
      if (numbers.length === 1) radii = [numbers[0], numbers[0], numbers[0], numbers[0]];
      else if (numbers.length === 2) radii = [numbers[0], numbers[1], numbers[0], numbers[1]];
      else if (numbers.length === 3) radii = [numbers[0], numbers[1], numbers[2], numbers[1]];
      else radii = numbers;
      const maximum = Math.min(Math.abs(width), Math.abs(height)) / 2;
      return radii.map((radius) => Math.min(maximum, radius));
    },
    appendRoundRect = (push, x, y, width, height, radii) => {
      x = Number(x); y = Number(y); width = Number(width); height = Number(height);
      if (![x, y, width, height].every(Number.isFinite)) return;
      const corners = normalizedRadii(radii, width, height);
      if (width < 0) { x += width; width = -width; [corners[0], corners[1], corners[2], corners[3]] = [corners[1], corners[0], corners[3], corners[2]]; }
      if (height < 0) { y += height; height = -height; [corners[0], corners[1], corners[2], corners[3]] = [corners[3], corners[2], corners[1], corners[0]]; }
      const [tl, tr, br, bl] = corners;
      push(["M", x + tl, y]);
      push(["L", x + width - tr, y]);
      push(["A", x + width - tr, y + tr, tr, -Math.PI / 2, 0, false]);
      push(["L", x + width, y + height - br]);
      push(["A", x + width - br, y + height - br, br, 0, Math.PI / 2, false]);
      push(["L", x + bl, y + height]);
      push(["A", x + bl, y + height - bl, bl, Math.PI / 2, Math.PI, false]);
      push(["L", x, y + tl]);
      push(["A", x + tl, y + tl, tl, Math.PI, Math.PI * 1.5, false]);
      push(["Z"]);
    },
    appendArcTo = (commands, push, x1, y1, x2, y2, radius,
                   from = pathCurrentPoint(commands)) => {
      [x1, y1, x2, y2, radius] = [x1, y1, x2, y2, radius].map(Number);
      if (radius < 0) throw new DOMException("Negative arc radius", "IndexSizeError");
      if (![x1, y1, x2, y2, radius].every(Number.isFinite)) return;
      if (!from) { push(["M", x1, y1]); return; }
      const first = { x: from.x - x1, y: from.y - y1 },
        second = { x: x2 - x1, y: y2 - y1 },
        firstLength = Math.hypot(first.x, first.y),
        secondLength = Math.hypot(second.x, second.y);
      if (!radius || !firstLength || !secondLength) { push(["L", x1, y1]); return; }
      first.x /= firstLength; first.y /= firstLength;
      second.x /= secondLength; second.y /= secondLength;
      const dot = Math.max(-1, Math.min(1, first.x * second.x + first.y * second.y)),
        angle = Math.acos(dot);
      if (angle < 1e-5 || Math.abs(Math.PI - angle) < 1e-5) { push(["L", x1, y1]); return; }
      const tangent = radius / Math.tan(angle / 2),
        start = { x: x1 + first.x * tangent, y: y1 + first.y * tangent },
        end = { x: x1 + second.x * tangent, y: y1 + second.y * tangent },
        cross = first.x * second.y - first.y * second.x,
        normal = cross < 0 ? { x: first.y, y: -first.x } : { x: -first.y, y: first.x },
        center = { x: start.x + normal.x * radius, y: start.y + normal.y * radius },
        startAngle = Math.atan2(start.y - center.y, start.x - center.x),
        endAngle = Math.atan2(end.y - center.y, end.x - center.x);
      push(["L", start.x, start.y]);
      push(["A", center.x, center.y, radius, startAngle, endAngle, cross > 0]);
    },
    appendSvgArc = (push, from, rx, ry, rotation, largeArc, sweep, x, y) => {
      [rx, ry, rotation, x, y] = [rx, ry, rotation, x, y].map(Number);
      rx = Math.abs(rx); ry = Math.abs(ry);
      if (![rx, ry, rotation, x, y].every(Number.isFinite)) return;
      if (!rx || !ry || (from.x === x && from.y === y)) {
        if (from.x !== x || from.y !== y) push(["L", x, y]);
        return;
      }
      const phi = rotation * Math.PI / 180,
        cosine = Math.cos(phi), sine = Math.sin(phi),
        halfX = (from.x - x) / 2, halfY = (from.y - y) / 2,
        primeX = cosine * halfX + sine * halfY,
        primeY = -sine * halfX + cosine * halfY,
        scale = primeX * primeX / (rx * rx) +
          primeY * primeY / (ry * ry);
      if (scale > 1) {
        const root = Math.sqrt(scale);
        rx *= root; ry *= root;
      }
      const rx2 = rx * rx, ry2 = ry * ry,
        numerator = Math.max(
          0, rx2 * ry2 - rx2 * primeY * primeY - ry2 * primeX * primeX,
        ),
        denominator = rx2 * primeY * primeY + ry2 * primeX * primeX,
        coefficient = (largeArc === sweep ? -1 : 1) *
          Math.sqrt(denominator ? numerator / denominator : 0),
        centerPrimeX = coefficient * rx * primeY / ry,
        centerPrimeY = -coefficient * ry * primeX / rx,
        centerX = cosine * centerPrimeX - sine * centerPrimeY +
          (from.x + x) / 2,
        centerY = sine * centerPrimeX + cosine * centerPrimeY +
          (from.y + y) / 2,
        ux = (primeX - centerPrimeX) / rx,
        uy = (primeY - centerPrimeY) / ry,
        vx = (-primeX - centerPrimeX) / rx,
        vy = (-primeY - centerPrimeY) / ry,
        start = Math.atan2(uy, ux);
      let delta = Math.atan2(ux * vy - uy * vx, ux * vx + uy * vy);
      if (!sweep && delta > 0) delta -= Math.PI * 2;
      else if (sweep && delta < 0) delta += Math.PI * 2;
      push(["E", centerX, centerY, rx, ry, phi, start, start + delta, !sweep]);
    },
    parseSvgPath = (text, push) => {
      text = String(text);
      if (text.length > 16 * 1024) return false;
      const tokens = [], expression =
        /[A-Za-z]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?/g;
      let match, previousEnd = 0;
      while ((match = expression.exec(text)) !== null) {
        if (!/^[\s,]*$/.test(text.slice(previousEnd, match.index)) ||
            tokens.length >= 2048) return false;
        tokens.push(match[0]);
        previousEnd = expression.lastIndex;
      }
      if (!/^[\s,]*$/.test(text.slice(previousEnd))) return false;
      let index = 0, command = "", current = { x: 0, y: 0 },
        subpath = { x: 0, y: 0 }, cubicControl = null,
        quadraticControl = null, commands = 0;
      const isCommand = (token) => /^[A-Za-z]$/.test(token || ""),
        countFor = (letter) => ({
          M: 2, L: 2, H: 1, V: 1, C: 6, S: 4, Q: 4, T: 2, A: 7, Z: 0,
        })[letter.toUpperCase()],
        emit = (value) => {
          if (commands >= currentPathLimit) return false;
          push(value); commands++;
          return true;
        };
      while (index < tokens.length) {
        if (isCommand(tokens[index])) command = tokens[index++];
        else if (!command) return false;
        const upper = command.toUpperCase(), relative = command !== upper,
          argumentCount = countFor(command);
        if (argumentCount === undefined) return false;
        if (upper === "Z") {
          if (!emit(["Z"])) return false;
          current = { ...subpath }; cubicControl = quadraticControl = null;
          command = "";
          continue;
        }
        if (index + argumentCount > tokens.length || isCommand(tokens[index]))
          return false;
        let first = true;
        while (index < tokens.length && !isCommand(tokens[index])) {
          if (index + argumentCount > tokens.length) return false;
          const values = tokens.slice(index, index + argumentCount).map(Number);
          if (!values.every(Number.isFinite)) return false;
          index += argumentCount;
          const point = (x, y) => ({
            x: x + (relative ? current.x : 0),
            y: y + (relative ? current.y : 0),
          });
          if (upper === "M") {
            const to = point(values[0], values[1]);
            if (!emit([first ? "M" : "L", to.x, to.y])) return false;
            current = to;
            if (first) subpath = { ...to };
          } else if (upper === "L") {
            const to = point(values[0], values[1]);
            if (!emit(["L", to.x, to.y])) return false;
            current = to;
          } else if (upper === "H") {
            const x = values[0] + (relative ? current.x : 0);
            if (!emit(["L", x, current.y])) return false;
            current = { x, y: current.y };
          } else if (upper === "V") {
            const y = values[0] + (relative ? current.y : 0);
            if (!emit(["L", current.x, y])) return false;
            current = { x: current.x, y };
          } else if (upper === "C") {
            const c1 = point(values[0], values[1]),
              c2 = point(values[2], values[3]), to = point(values[4], values[5]);
            if (!emit(["C", c1.x, c1.y, c2.x, c2.y, to.x, to.y])) return false;
            cubicControl = c2; current = to;
          } else if (upper === "S") {
            const c1 = cubicControl
                ? { x: current.x * 2 - cubicControl.x,
                    y: current.y * 2 - cubicControl.y }
                : { ...current },
              c2 = point(values[0], values[1]), to = point(values[2], values[3]);
            if (!emit(["C", c1.x, c1.y, c2.x, c2.y, to.x, to.y])) return false;
            cubicControl = c2; current = to;
          } else if (upper === "Q") {
            const control = point(values[0], values[1]),
              to = point(values[2], values[3]);
            if (!emit(["Q", control.x, control.y, to.x, to.y])) return false;
            quadraticControl = control; current = to;
          } else if (upper === "T") {
            const control = quadraticControl
                ? { x: current.x * 2 - quadraticControl.x,
                    y: current.y * 2 - quadraticControl.y }
                : { ...current },
              to = point(values[0], values[1]);
            if (!emit(["Q", control.x, control.y, to.x, to.y])) return false;
            quadraticControl = control; current = to;
          } else if (upper === "A") {
            const to = point(values[5], values[6]), before = commands;
            appendSvgArc(
              (value) => { if (commands < currentPathLimit) { push(value); commands++; } },
              current, values[0], values[1], values[2],
              !!values[3], !!values[4], to.x, to.y,
            );
            if (commands === before && (current.x !== to.x || current.y !== to.y))
              return false;
            current = to;
          }
          if (upper !== "C" && upper !== "S") cubicControl = null;
          if (upper !== "Q" && upper !== "T") quadraticControl = null;
          first = false;
          if (upper === "M") command = relative ? "l" : "L";
        }
      }
      return commands !== 0;
    },
    pathCommandsToSubpaths = (commands, matrix) => {
      const subpaths = [];
      let current = null, currentMatrix = matrix;
      const transform = (point) => matrixPoint(currentMatrix, point.x, point.y),
        appendDevice = (point) => {
          if (!Number.isFinite(point.x) || !Number.isFinite(point.y)) return;
          if (!current) { current = []; subpaths.push(current); }
          current.push(point);
        },
        append = point => appendDevice(transform(point));
      for (let i = 0; i < commands.length; i++) {
        const command = commands[i];
        currentMatrix = command.matrix ?? matrix;
        if (command[0] === "M" || command[0] === "L") {
          if (command[0] === "M") { current = []; subpaths.push(current); }
          appendDevice(matrixPoint(currentMatrix, command[1], command[2]));
        } else if (command[0] === "R") {
          const x = command[1], y = command[2],
            width = command[3], height = command[4];
          current = []; subpaths.push(current);
          for (const point of [
            { x, y }, { x: x + width, y },
            { x: x + width, y: y + height }, { x, y: y + height }, { x, y },
          ]) append(point);
        } else if (command[0] === "A") {
          let start = command[4], end = command[5];
          const anticlockwise = command[6], full = Math.PI * 2;
          if (!anticlockwise) {
            while (end < start) end += full;
            end = Math.min(end, start + full);
          } else {
            while (end > start) end -= full;
            end = Math.max(end, start - full);
          }
          const steps = Math.min(
            32, Math.max(1, Math.ceil(Math.abs(end - start) / full * 32)),
          );
          for (let step = 0; step <= steps; step++) {
            const angle = start + (end - start) * step / steps;
            append({
              x: command[1] + Math.cos(angle) * command[3],
              y: command[2] + Math.sin(angle) * command[3],
            });
          }
        } else if (command[0] === "Q") {
          const control = transform({x:command[1],y:command[2]}),
            to = transform({x:command[3],y:command[4]}),
            from = current?.[current.length - 1] ?? control;
          for (let step = 1; step <= 16; step++) {
            const t = step / 16, inverse = 1 - t;
            appendDevice({
              x: inverse * inverse * from.x + 2 * inverse * t * control.x + t * t * to.x,
              y: inverse * inverse * from.y + 2 * inverse * t * control.y + t * t * to.y,
            });
          }
        } else if (command[0] === "C") {
          const c1 = transform({x:command[1],y:command[2]}),
            c2 = transform({x:command[3],y:command[4]}),
            to = transform({x:command[5],y:command[6]}),
            from = current?.[current.length - 1] ?? c1;
          for (let step = 1; step <= 24; step++) {
            const t = step / 24, inverse = 1 - t;
            appendDevice({
              x: inverse ** 3 * from.x +
                3 * inverse * inverse * t * c1.x +
                3 * inverse * t * t * c2.x + t ** 3 * to.x,
              y: inverse ** 3 * from.y +
                3 * inverse * inverse * t * c1.y +
                3 * inverse * t * t * c2.y + t ** 3 * to.y,
            });
          }
        } else if (command[0] === "E") {
          let start = command[6], end = command[7];
          const anticlockwise = command[8], full = Math.PI * 2,
            cosine = Math.cos(command[5]), sine = Math.sin(command[5]);
          if (!anticlockwise) {
            while (end < start) end += full;
            end = Math.min(end, start + full);
          } else {
            while (end > start) end -= full;
            end = Math.max(end, start - full);
          }
          const steps = Math.min(
            32, Math.max(1, Math.ceil(Math.abs(end - start) / full * 32)),
          );
          for (let step = 0; step <= steps; step++) {
            const angle = start + (end - start) * step / steps,
              localX = Math.cos(angle) * command[3],
              localY = Math.sin(angle) * command[4];
            append({
              x: command[1] + localX * cosine - localY * sine,
              y: command[2] + localX * sine + localY * cosine,
            });
          }
        } else if (command[0] === "Z" && current?.length) {
          current.push({ ...current[0] });
        }
      }
      return subpaths;
    };

  class Path2D {
    constructor(path) {
      this._commands = [];
      if (path instanceof Path2D)
        this._commands = path._commands.map((command) => [...command]);
      else if (path !== undefined && path !== null)
        parseSvgPath(path, (command) => this._push(command));
    }
    _push(command) {
      if (this._commands.length < currentPathLimit) this._commands.push(command);
    }
    moveTo(x, y) {
      this._push(["M", Number(x), Number(y)]);
    }
    lineTo(x, y) {
      this._push(["L", Number(x), Number(y)]);
    }
    closePath() {
      this._push(["Z"]);
    }
    rect(x, y, width, height) {
      this._push([
        "R",
        Number(x),
        Number(y),
        Number(width),
        Number(height),
      ]);
    }
    arc(x, y, radius, start, end, counterclockwise = false) {
      radius = Number(radius);
      if (radius < 0)
        throw new DOMException("Negative arc radius", "IndexSizeError");
      this._push([
        "A",
        Number(x),
        Number(y),
        radius,
        Number(start),
        Number(end),
        !!counterclockwise,
      ]);
    }
    quadraticCurveTo(controlX, controlY, x, y) {
      this._push([
        "Q",
        Number(controlX),
        Number(controlY),
        Number(x),
        Number(y),
      ]);
    }
    bezierCurveTo(controlX1, controlY1, controlX2, controlY2, x, y) {
      this._push([
        "C",
        Number(controlX1),
        Number(controlY1),
        Number(controlX2),
        Number(controlY2),
        Number(x),
        Number(y),
      ]);
    }
    ellipse(
      x,
      y,
      radiusX,
      radiusY,
      rotation,
      start,
      end,
      counterclockwise = false,
    ) {
      radiusX = Number(radiusX);
      radiusY = Number(radiusY);
      if (radiusX < 0 || radiusY < 0)
        throw new DOMException("Negative ellipse radius", "IndexSizeError");
      this._push([
        "E",
        Number(x),
        Number(y),
        radiusX,
        radiusY,
        Number(rotation),
        Number(start),
        Number(end),
        !!counterclockwise,
      ]);
    }
    roundRect(x, y, width, height, radii = 0) {
      appendRoundRect((command) => this._push(command), x, y, width, height, radii);
    }
    arcTo(x1, y1, x2, y2, radius) {
      appendArcTo(this._commands, (command) => this._push(command), x1, y1, x2, y2, radius);
    }
    addPath(path, transform = new DOMMatrix()) {
      if (!(path instanceof Path2D))
        throw new TypeError("addPath requires a Path2D");
      const matrix = transform instanceof DOMMatrix
          ? transform : new DOMMatrix(transform),
        subpaths = pathCommandsToSubpaths(
          path._commands,
          [matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f],
        );
      for (const points of subpaths) {
        if (!points.length || this._commands.length >= currentPathLimit) break;
        this._push(["M", points[0].x, points[0].y]);
        for (let index = 1; index < points.length; index++)
          this._push(["L", points[index].x, points[index].y]);
      }
    }
  }

  const imageDataArrayName = typedArrayTag;
  class ImageData {
    constructor(dataOrWidth, widthOrHeight, heightOrSettings) {
      let data, width, height;
      if (imageDataArrayName(dataOrWidth) === "Uint8ClampedArray") {
        data = dataOrWidth;
        width = Math.trunc(Number(widthOrHeight));
        if (!Number.isFinite(width) || width <= 0)
          throw new DOMException("Invalid ImageData width", "IndexSizeError");
        if (heightOrSettings === undefined || typeof heightOrSettings === "object")
          height = data.length / 4 / width;
        else height = Math.trunc(Number(heightOrSettings));
        if (
          !Number.isSafeInteger(height) ||
          height <= 0 ||
          data.length !== width * height * 4
        )
          throw new DOMException(
            "ImageData dimensions do not match its data",
            "IndexSizeError",
          );
        requirePositiveSize(width, height);
      } else {
        const size = requirePositiveSize(dataOrWidth, widthOrHeight);
        width = size.width;
        height = size.height;
        data = new Uint8ClampedArray(width * height * 4);
      }
      Object.defineProperties(this, {
        data: { enumerable: true, value: data },
        width: { enumerable: true, value: width },
        height: { enumerable: true, value: height },
        colorSpace: { enumerable: true, value: "srgb" },
      });
    }
  }

  class ImageBitmap {
    /* A clean bitmap keeps script pixels; an unclean one only `surface`,
       the id of its native store. */
    constructor(key, width, height, pixels, originClean, surface = 0, storage = null,
                premultiplyUpload = true) {
      if (key !== imageBitmapConstructorKey)
        throw new TypeError("Illegal constructor");
      if (!storage) {
        storage = { __proto__: null, bytes: width * height * 4, surface, references: 0 };
        imageBitmapState.bytes += storage.bytes;
      }
      storage.references++;
      const state = { __proto__: null, width, height, pixels, surface, storage,
        originClean: originClean !== false, premultiplyUpload,
        closed: false, finalizerToken: {} };
      imageBitmapStates.set(this, state);
      imageBitmapState.count++;
      if (imageBitmapFinalizer)
        registerFinalizer(imageBitmapFinalizer, this, storage, state.finalizerToken);
    }
    get width() { return imageBitmapStates.get(this)?.width || 0; }
    get height() { return imageBitmapStates.get(this)?.height || 0; }
    close() {
      const state = imageBitmapStates.get(this);
      if (!state || state.closed) return;
      state.closed = true;
      if (imageBitmapFinalizer)
        unregisterFinalizer(imageBitmapFinalizer, state.finalizerToken);
      releaseImageBitmap(state.storage);
      state.storage = null;
      state.pixels = null;
      state.surface = 0;
      state.width = 0;
      state.height = 0;
    }
  }

  const liveBitmapState = (bitmap) => {
      const state = imageBitmapStates.get(bitmap);
      if (!state || state.closed || (!state.pixels && !state.surface))
        throw new DOMException("ImageBitmap is closed", "InvalidStateError");
      return state;
    },
    /* A drawing source: `pixels` is a clean script buffer or a number
       naming native pixels (a tainted canvas or a cross-origin image by
       handle, an unclean bitmap by store id). */
    bitmapSource = (source) => {
      if (offscreen) source = offscreen.get(source) ?? source;
      if (source instanceof ImageBitmap) {
        const state = liveBitmapState(source);
        return { width: state.width, height: state.height,
          pixels: state.pixels || state.surface,
          originClean: state.originClean, storage: state.storage };
      }
      if (source instanceof ImageData)
        return { width: source.width, height: source.height,
          pixels: source.data, originClean: true };
      if (source instanceof HTMLCanvasElement) {
        if (contextKinds.get(source) === "webgl") {
          const state = globalThis.__tilefinchWebGLReadback?.(source);
          return state?.pixels ? { width: state.width, height: state.height,
            pixels: state.pixels, originClean: state.originClean !== false }
            : null;
        }
        const state = stateFor(source);
        if (!flushRectCommands(state)) return null;
        const pixels = surfaceTarget(state);
        return pixels ? { width: state.width, height: state.height, pixels,
          canvas: state, originClean: canvasOriginClean(state) } : null;
      }
      if (typeof HTMLImageElement === "function" &&
          source instanceof HTMLImageElement) {
        const handle = source.__handle, image = bitmapImage(handle, false);
        if (!image) return null;
        const clean = image.sameOrigin === true;
        return { width: Number(image.width), height: Number(image.height),
          handle, pixels: clean ? null : handle, originClean: clean };
      }
      throw new TypeError("Unsupported ImageBitmap source");
    },
    createBitmap = (source, args) => {
      const input = bitmapSource(source);
      if (!input) throw new DOMException(
        "The image is not decoded", "InvalidStateError");
      const { canvas } = input;
      let sx = 0, sy = 0, sw = canvas?.logicalWidth ?? input.width,
        sh = canvas?.logicalHeight ?? input.height, options = {};
      if (args.length === 1) options = args[0] || {};
      else if (args.length === 4) {
        [sx, sy, sw, sh] = args;
      } else if (args.length === 5) {
        [sx, sy, sw, sh, options] = args;
        options ||= {};
      } else if (args.length !== 0)
        throw new TypeError("Invalid createImageBitmap arguments");
      const rawAlpha = options.premultiplyAlpha;
      const alpha = rawAlpha === undefined ? "default" : String(rawAlpha);
      if (alpha !== "default" && alpha !== "none" && alpha !== "premultiply")
        throw new TypeError("Invalid bitmap premultiplyAlpha");
      const premultiplyUpload = alpha !== "none";
      [sx, sy, sw, sh] = [sx, sy, sw, sh].map(Number);
      if (![sx, sy, sw, sh].every(Number.isFinite) || sw === 0 || sh === 0)
        throw new DOMException("Invalid bitmap crop", "IndexSizeError");
      if (sw < 0) { sx += sw; sw = -sw; }
      if (sh < 0) { sy += sh; sh = -sh; }
      const hasWidth = options.resizeWidth !== undefined,
        hasHeight = options.resizeHeight !== undefined;
      let width = hasWidth ? Number(options.resizeWidth) : Math.ceil(sw),
        height = hasHeight ? Number(options.resizeHeight) : Math.ceil(sh);
      if (hasWidth && !hasHeight && sw > 0)
        height = Math.max(1, Math.round(sh * width / sw));
      else if (hasHeight && !hasWidth && sh > 0)
        width = Math.max(1, Math.round(sw * height / sh));
      if (!Number.isFinite(width) || !Number.isFinite(height) ||
          width <= 0 || height <= 0)
        throw new DOMException("Invalid bitmap size", "InvalidStateError");
      width = Math.trunc(width); height = Math.trunc(height);
      if (canvas) {
        sx *= canvas.scaleX; sw *= canvas.scaleX;
        sy *= canvas.scaleY; sh *= canvas.scaleY;
      }
      const bytes = width * height * 4;
      if (!Number.isSafeInteger(bytes) || width < 1 || height < 1 ||
          bytes > imageBitmapMaxBytes)
        throw new DOMException("ImageBitmap dimensions exceed the limit", "QuotaExceededError");
      if (imageBitmapState.count >= imageBitmapCountLimit)
        throw new DOMException("Too many live bitmaps", "QuotaExceededError");
      /* A plain clone of an origin-clean, immutable bitmap needs only an
         independent handle. In particular, cloning an atlas for delivery
         doesn't double-charge storage just because both handles are live. */
      if (!args.length && input.originClean && input.storage)
        return new ImageBitmap(imageBitmapConstructorKey, width, height,
          input.pixels, true, 0, input.storage, premultiplyUpload);
      if (bytes > imageBitmapByteLimit - imageBitmapState.bytes)
        throw new DOMException("Live bitmap bytes exceed the limit", "QuotaExceededError");
      /* An unclean bitmap's pixels go straight into a native store. */
      const clean = input.originClean !== false;
      const adopt = clean && input.handle && sx === 0 && sy === 0 &&
        sw === width && sh === height && width === input.width && height === input.height;
      const fitsReserve = () => !(bytes > pixelByteLimit ||
          imageBitmapState.bytes + bytes > 1024 * 1024 || imageBitmapState.count >= 8)
        || bytes <= canvasLimit(adopt ? 4 : 5);
      if (!fitsReserve())
        throw new DOMException("Not enough free memory for this bitmap", "QuotaExceededError");
      if (clean && input.handle) {
        const snapshot = bitmapImage(input.handle, true);
        if (snapshot === false)
          throw new DOMException("Not enough free memory for bitmap import", "QuotaExceededError");
        if (!snapshot || !snapshot.sameOrigin || !snapshot.pixels ||
            snapshot.width !== input.width || snapshot.height !== input.height)
          throw new DOMException("The image is not decoded", "InvalidStateError");
        input.pixels = new Uint8ClampedArray(snapshot.pixels);
        if (adopt)
          return new ImageBitmap(imageBitmapConstructorKey, width, height,
            input.pixels, true, 0, null, premultiplyUpload);
        if (!fitsReserve())
          throw new DOMException("Not enough free memory to resize the bitmap", "QuotaExceededError");
      }
      if (!clean && typeof bitmapSurface !== "function")
        throw new DOMException("Bitmap conversion failed", "OperationError");
      const surface = clean ? 0 : Number(bitmapSurface(width, height)) || 0;
      if (!clean && !surface)
        throw new DOMException("ImageBitmap budget exceeded", "QuotaExceededError");
      const pixels = clean ? new Uint8ClampedArray(bytes) : null,
        smooth = options.resizeQuality !== "pixelated";
      if (rasterBitmap(
        pixels || surface, width, height, input.pixels, input.width,
        input.height, sx, sy, sw, sh, 0, 0, width, height, smooth, 1, 1,
        new Float64Array([1, 0, 0, 1, 0, 0]),
        new Float64Array([0, 0, width, height]), new Float64Array(0),
      ) !== 1) {
        if (surface) bitmapSurface(surface);
        throw new DOMException("Bitmap conversion failed", "OperationError");
      }
      return new ImageBitmap(imageBitmapConstructorKey, width, height,
        pixels, clean, surface, null, premultiplyUpload);
    };
  /* Copies the stored rectangle (sx, sy, sw, sh) of a clean canvas into
     `pixels`, width x height. False when the native refuses the size. */
  const resample = (pixels, width, height, state, sx, sy, sw, sh) =>
    state.pixels && width * height * 4 <= imageBitmapMaxBytes &&
    rasterBitmap?.(pixels, width, height, state.pixels, state.width,
      state.height, sx, sy, sw, sh, 0, 0, width, height, false, 1, 0,
      new Float64Array(identityTransform),
      new Float64Array([0, 0, width, height]), new Float64Array(0)) === 1;
  const createImageBitmap = (image, ...args) =>
    Promise.resolve().then(() => createBitmap(image, args));
  globalThis.createImageBitmap = createImageBitmap;

  class TextMetrics {
    #ink; #box; #extent; #left; #down;
    constructor(state, text) {
      const font = usedFont(state), size = rasterFontSize(font.size),
        extent = this.#extent = textExtent(state, text, font, size, 1),
        kerning = state.fontKerning !== "none";
      [this.#left, this.#down] = textAnchor(state, extent, extent.width);
      /* Few pages read the ink box, and it draws every glyph. */
      this.#ink = () => this.#box ??= __tilefinchCanvasMeasureText(
        text, size, font.family, font.bold, font.italic, true,
        kerning, extent.letter, extent.word) ?? [0, 0, 0, 0];
    }
    get width() { return this.#extent.width; }
    get actualBoundingBoxLeft() { return this.#left - this.#ink()[0]; }
    get actualBoundingBoxRight() {
      return this.#ink()[2] - this.#left;
    }
    get actualBoundingBoxAscent() { return -this.#down - this.#ink()[1]; }
    get actualBoundingBoxDescent() { return this.#down + this.#ink()[3]; }
    get fontBoundingBoxAscent() { return this.#extent.ascent - this.#down; }
    get fontBoundingBoxDescent() { return this.#extent.descent + this.#down; }
    get emHeightAscent() { return this.fontBoundingBoxAscent; }
    get emHeightDescent() { return this.fontBoundingBoxDescent; }
    get alphabeticBaseline() { return -this.#down; }
    get hangingBaseline() { return this.#extent.ascent * 0.8 - this.#down; }
    get ideographicBaseline() { return -this.#extent.descent - this.#down; }
  }
  globalThis.TextMetrics = TextMetrics;

  /* Pages set the same few fonts for every label they draw. */
  const fontSpecs = new Map(),
    setFont = (state, value) => {
      let spec = fontSpecs.get(value);
      if (!spec) {
        spec = canvasFontSpec(value, state.canvas);
        if (!spec) return;
        if (fontSpecs.size >= 32) fontSpecs.clear();
        /* A relative size belongs to this canvas alone. */
        if (/px/i.test(value)) fontSpecs.set(value, spec);
      }
      state.font = spec.text;
      state.fontSpec = spec;
    };
  /* `name` is "fill" or "stroke". */
  const setPaint = (state, name, value) => {
      if (typeof value === "string" && state[name + "Paint"] === null &&
          value === state[name + "Style"]) return;
      const parsed = value instanceof CanvasGradient || value instanceof CanvasPattern
        ? null : parseColor(value);
      if (parsed) {
        state[name] = parsed.components;
        value = parsed.serialized;
      } else if (typeof value !== "object" || !value || !paintAllowed(state, value))
        return;
      state[name + "Style"] = value;
      state[name + "Paint"] = parsed ? null : value;
    },
    /* Queue a path with its shadows. args[16] is the place of a gradient. */
    queuePath = (state, args, paint, subpaths, fallback) => {
      if (!queuePathShadows(state, args)) return false;
      const pattern = patternStates.get(paint),
        inverse = pattern || !paint ? null : affineInverse(state.transform);
      if (paint && !paintAllowed(state, paint)) return false;
      if (pattern) args.push(...patternArguments(state, pattern));
      else if (paint) args[16] = serializedPaint(paint, inverse);
      /* A live source canvas can change before a later flush. */
      return queuePaintCommand(state, {
        kind: pattern ? 3 : 0,
        args,
        fallback: {
          ...fallback,
          subpaths,
          color: args.slice(3, 7),
          paint: pattern ? null : paint,
          paintInverse: inverse,
          globalAlpha: state.globalAlpha,
          operation: state.globalCompositeOperation,
          clipRect: [...state.clipRect],
          clipPaths: [...state.clipPaths],
        },
      }) && (!pattern || flushPaintCommands(state));
    };

  class CanvasRenderingContext2D {
    constructor(canvas) {
      if (!(canvas instanceof HTMLCanvasElement) && !offscreen?.get(canvas))
        throw new TypeError("CanvasRenderingContext2D requires a canvas");
      defineProperty(this, "canvas", {
        enumerable: true,
        value: canvas,
      });
    }
    get fillStyle() {
      return stateFor(this.canvas).fillStyle;
    }
    set fillStyle(value) {
      setPaint(stateFor(this.canvas), "fill", value);
    }
    get strokeStyle() {
      return stateFor(this.canvas).strokeStyle;
    }
    set strokeStyle(value) {
      setPaint(stateFor(this.canvas), "stroke", value);
    }
    get shadowColor() {
      return stateFor(this.canvas).shadowColor;
    }
    set shadowColor(value) {
      const parsed = parseColor(value);
      if (!parsed) return;
      const state = stateFor(this.canvas);
      state.shadow = parsed.components;
      state.shadowColor = parsed.serialized;
    }
    get shadowBlur() {
      return stateFor(this.canvas).shadowBlur;
    }
    set shadowBlur(value) {
      value = Number(value);
      if (Number.isFinite(value) && value >= 0)
        stateFor(this.canvas).shadowBlur = Math.min(12, value);
    }
    get shadowOffsetX() {
      return stateFor(this.canvas).shadowOffsetX;
    }
    set shadowOffsetX(value) {
      value = Number(value);
      if (Number.isFinite(value))
        stateFor(this.canvas).shadowOffsetX = Math.max(-256, Math.min(256, value));
    }
    get shadowOffsetY() {
      return stateFor(this.canvas).shadowOffsetY;
    }
    set shadowOffsetY(value) {
      value = Number(value);
      if (Number.isFinite(value))
        stateFor(this.canvas).shadowOffsetY = Math.max(-256, Math.min(256, value));
    }
    get globalAlpha() {
      return stateFor(this.canvas).globalAlpha;
    }
    set globalAlpha(value) {
      value = Number(value);
      if (Number.isFinite(value) && value >= 0 && value <= 1)
        stateFor(this.canvas).globalAlpha = value;
    }
    get globalCompositeOperation() {
      return stateFor(this.canvas).globalCompositeOperation;
    }
    set globalCompositeOperation(value) {
      value = String(value);
      if (value in rasterOps)
        stateFor(this.canvas).globalCompositeOperation = value;
    }
    get lineWidth() {
      return stateFor(this.canvas).lineWidth;
    }
    set lineWidth(value) {
      value = Number(value);
      if (Number.isFinite(value) && value > 0)
        stateFor(this.canvas).lineWidth = value;
    }
    get miterLimit() {
      return stateFor(this.canvas).miterLimit;
    }
    set miterLimit(value) {
      value = Number(value);
      if (Number.isFinite(value) && value > 0)
        stateFor(this.canvas).miterLimit = Math.min(64, value);
    }
    get font() {
      return stateFor(this.canvas).font;
    }
    set font(value) {
      const state = stateFor(this.canvas);
      setFont(state, String(value));
    }
    get imageSmoothingEnabled() {
      return stateFor(this.canvas).imageSmoothingEnabled;
    }
    set imageSmoothingEnabled(value) {
      stateFor(this.canvas).imageSmoothingEnabled = !!value;
    }
    save() {
      const state = stateFor(this.canvas);
      state.stack.push({
        fill: [...state.fill],
        fillStyle: state.fillStyle,
        fillPaint: state.fillPaint,
        stroke: [...state.stroke],
        strokeStyle: state.strokeStyle,
        strokePaint: state.strokePaint,
        shadow: [...state.shadow],
        shadowColor: state.shadowColor,
        shadowBlur: state.shadowBlur,
        shadowOffsetX: state.shadowOffsetX,
        shadowOffsetY: state.shadowOffsetY,
        globalAlpha: state.globalAlpha,
        globalCompositeOperation: state.globalCompositeOperation,
        lineWidth: state.lineWidth,
        lineCap: state.lineCap,
        lineJoin: state.lineJoin,
        miterLimit: state.miterLimit,
        font: state.font,
        fontSpec: state.fontSpec,
        letterSpacing: state.letterSpacing,
        wordSpacing: state.wordSpacing,
        fontKerning: state.fontKerning,
        fontStretch: state.fontStretch,
        fontVariantCaps: state.fontVariantCaps,
        textRendering: state.textRendering,
        textAlign: state.textAlign,
        textBaseline: state.textBaseline,
        direction: state.direction,
        imageSmoothingEnabled: state.imageSmoothingEnabled,
        imageSmoothingQuality: state.imageSmoothingQuality,
        transform: [...state.transform],
        clipRect: [...state.clipRect],
        /* Clip records are created whole by clip() and only read after,
           so a saved or queued state can share them. */
        clipPaths: [...state.clipPaths],
        lineDash: [...state.lineDash],
        lineDashOffset: state.lineDashOffset,
      });
      /* At capacity, retain the outer eight states and the eight newest.
         A page leaking saves across frames must still be able to isolate
         a local transform. Account for the gap when unwinding. */
      if (state.stack.length > 16) {
        state.stack.splice(8, 1);
        state.ignoredSaveDepth++;
      }
    }
    restore() {
      const state = stateFor(this.canvas);
      if (state.stack.length === 8 && state.ignoredSaveDepth > 0) {
        state.ignoredSaveDepth--;
        return;
      }
      const
        saved = state.stack.pop();
      if (!saved) return;
      state.fill = saved.fill;
      state.fillStyle = saved.fillStyle;
      state.fillPaint = saved.fillPaint;
      state.stroke = saved.stroke;
      state.strokeStyle = saved.strokeStyle;
      state.strokePaint = saved.strokePaint;
      state.shadow = saved.shadow;
      state.shadowColor = saved.shadowColor;
      state.shadowBlur = saved.shadowBlur;
      state.shadowOffsetX = saved.shadowOffsetX;
      state.shadowOffsetY = saved.shadowOffsetY;
      state.globalAlpha = saved.globalAlpha;
      state.globalCompositeOperation = saved.globalCompositeOperation;
      state.lineWidth = saved.lineWidth;
      state.lineCap = saved.lineCap;
      state.lineJoin = saved.lineJoin;
      state.miterLimit = saved.miterLimit;
      state.font = saved.font;
      state.fontSpec = saved.fontSpec;
      state.letterSpacing = saved.letterSpacing;
      state.wordSpacing = saved.wordSpacing;
      state.fontKerning = saved.fontKerning;
      state.fontStretch = saved.fontStretch;
      state.fontVariantCaps = saved.fontVariantCaps;
      state.textRendering = saved.textRendering;
      state.textAlign = saved.textAlign;
      state.textBaseline = saved.textBaseline;
      state.direction = saved.direction;
      state.imageSmoothingEnabled = saved.imageSmoothingEnabled;
      state.imageSmoothingQuality = saved.imageSmoothingQuality;
      state.transform = saved.transform;
      state.clipRect = saved.clipRect;
      state.clipPaths = saved.clipPaths;
      state.lineDash = saved.lineDash;
      state.lineDashOffset = saved.lineDashOffset;
    }
    clearRect(x, y, width, height) {
      const state = stateFor(this.canvas);
      if (!surfaceTarget(state)) return;
      if (!flushRectCommands(state)) return;
      const target = surfaceTarget(state),
        stored = storedRect(state, +x, +y, +width, +height);
      if (state.clipPaths.length || (!stored && state.transform.some(
        (value, index) => value !== identityTransform[index],
      ))) {
        const path = new Path2D();
        path.rect(x, y, width, height);
        const subpaths = this._subpaths(path),
          dirty = canvasDirtyBounds(state, subpaths, 1);
        if (__tilefinchCanvasRasterPath(
          target, state.width, state.height, flattenedPath(subpaths),
          true, false, 0, 0, 0, 0, 1, state.opaque ? 18 : 2,
          1, 0, 0, 10, new Float64Array(), 0,
          new Float64Array(state.clipRect), new Float64Array(),
          serializedClips(state),
        )) scheduleCanvasCommit(state, dirty);
        return;
      }
      const rect = normalizedRect(state, ...(stored ?? [x, y, width, height]));
      if (!rect) return;
      if (!__tilefinchCanvasRasterRect(
        target, state.width, state.height, rect.left, rect.top,
        rect.right, rect.bottom, 0, 0, 0, 0, 1, state.opaque ? 16 : 0,
      )) return;
      scheduleCanvasCommit(state, rect);
    }
    fillRect(x, y, width, height) {
      const state = stateFor(this.canvas);
      const operation = rasterOperation(state), replace = (operation & 32) !== 0;
      if (replace) {
        x = Number(x); y = Number(y); width = Number(width); height = Number(height);
        if (![x, y, width, height].every(Number.isFinite) || !width || !height) return;
      }
      if (state.imageCommands.length && !flushImageCommands(state)) return;
      if (state.fillPaint || shadowActive(state)) {
        const path = new Path2D();
        path.rect(x, y, width, height);
        this.fill(path);
        return;
      }
      const stored = storedRect(state, +x, +y, +width, +height);
      if (
        replace || (!stored && state.transform.some(
          (value, index) => value !== identityTransform[index],
        ))
      ) {
        const path = new Path2D();
        path.rect(x, y, width, height);
        this.fill(path);
        return;
      }
      const
        rect = normalizedRect(state, ...(stored ?? [x, y, width, height])),
        pixels = rect && ensureSurface(state);
      if (!rect || !pixels) return;
      const red = state.fill[0],
        green = state.fill[1],
        blue = state.fill[2],
        sourceAlpha = (state.fill[3] / 255) * state.globalAlpha;
      if (sourceAlpha <= 0 && state.globalCompositeOperation === "source-over")
        return;
      if (state.clipPaths.length) {
        if (!flushRectCommands(state)) return;
        if (state.originClean === false) {
          /* The native mirrors blendPixel's clip test and blend. */
          if (!__tilefinchCanvasRasterRect(
            pixels, state.width, state.height, rect.left, rect.top,
            rect.right, rect.bottom, red, green, blue, state.fill[3],
            state.globalAlpha,
            operation,
            serializedClips(state),
          )) return;
        } else
          for (let row = rect.top; row < rect.bottom; row++)
            for (let column = rect.left; column < rect.right; column++)
              blendPixel(state, column, row, state.fill);
      } else {
        state.rectCommands.push([
          rect.left, rect.top, rect.right, rect.bottom,
          red, green, blue, state.fill[3], state.globalAlpha,
          operation,
        ]);
        //#if TEST_PROBES
        canvasDiagnostics.rectangleCommands++;
        //#endif
        /* The native batch limit allows every rectangle to paint the whole
           surface. A clipped, partially blended batch must not be replayed. */
        if (state.rectCommands.length >= rectBatchLimit &&
            !flushRectCommands(state)) return;
      }
      scheduleCanvasCommit(state, rect);
    }
    strokeRect(x, y, width, height) {
      const path = new Path2D();
      path.rect(x, y, width, height);
      this.stroke(path);
    }
    beginPath() {
      const state = stateFor(this.canvas);
      state.path = [];
      state.pathTransform = null;
      state.subpath = null;
    }
    moveTo(x, y) {
      const state = stateFor(this.canvas);
      pushCurrentPath(state, ["M", Number(x), Number(y)]);
    }
    lineTo(x, y) {
      const state = stateFor(this.canvas);
      pushCurrentPath(state, ["L", Number(x), Number(y)]);
    }
    closePath() {
      const state = stateFor(this.canvas);
      pushCurrentPath(state, ["Z"]);
    }
    rect(x, y, width, height) {
      const state = stateFor(this.canvas);
      if (state.path.length < currentPathLimit)
        pushCurrentPath(state, [
          "R",
          Number(x),
          Number(y),
          Number(width),
          Number(height),
        ]);
    }
    arc(x, y, radius, startAngle, endAngle, counterclockwise = false) {
      radius = Number(radius);
      if (radius < 0)
        throw new DOMException("Negative arc radius", "IndexSizeError");
      const state = stateFor(this.canvas);
      if (state.path.length < currentPathLimit)
        pushCurrentPath(state, [
          "A",
          Number(x),
          Number(y),
          radius,
          Number(startAngle),
          Number(endAngle),
          !!counterclockwise,
        ]);
    }
    roundRect(x, y, width, height, radii = 0) {
      const state = stateFor(this.canvas);
      appendRoundRect(
        (command) => {
          pushCurrentPath(state, command);
        },
        x, y, width, height, radii,
      );
    }
    arcTo(x1, y1, x2, y2, radius) {
      const state = stateFor(this.canvas);
      let from;
      if (state.path.length &&
          (state.path[state.path.length - 1].matrix ?? state.pathTransform) !== state.transform) {
        const subpaths = pathCommandsToSubpaths(state.path, state.pathTransform),
          last = subpaths[subpaths.length - 1], pos = last?.[last.length - 1],
          inverse = affineInverse(state.transform);
        from = pos && inverse ? matrixPoint(inverse, pos.x, pos.y) : null;
      }
      appendArcTo(
        state.path,
        (command) => pushCurrentPath(state, command),
        x1, y1, x2, y2, radius, from,
      );
    }
    quadraticCurveTo(controlX, controlY, x, y) {
      const state = stateFor(this.canvas);
      if (state.path.length < currentPathLimit)
        pushCurrentPath(state, [
          "Q",
          Number(controlX),
          Number(controlY),
          Number(x),
          Number(y),
        ]);
    }
    bezierCurveTo(controlX1, controlY1, controlX2, controlY2, x, y) {
      const state = stateFor(this.canvas);
      if (state.path.length < currentPathLimit)
        pushCurrentPath(state, [
          "C",
          Number(controlX1),
          Number(controlY1),
          Number(controlX2),
          Number(controlY2),
          Number(x),
          Number(y),
        ]);
    }
    ellipse(
      x,
      y,
      radiusX,
      radiusY,
      rotation,
      startAngle,
      endAngle,
      counterclockwise = false,
    ) {
      radiusX = Number(radiusX);
      radiusY = Number(radiusY);
      if (radiusX < 0 || radiusY < 0)
        throw new DOMException("Negative ellipse radius", "IndexSizeError");
      const state = stateFor(this.canvas);
      if (state.path.length < currentPathLimit)
        pushCurrentPath(state, [
          "E",
          Number(x),
          Number(y),
          radiusX,
          radiusY,
          Number(rotation),
          Number(startAngle),
          Number(endAngle),
          !!counterclockwise,
        ]);
    }
    _subpaths(path) {
      const state = stateFor(this.canvas);
      return path instanceof Path2D
        ? pathCommandsToSubpaths(path._commands, state.transform)
        : pathCommandsToSubpaths(state.path, state.pathTransform ?? identityTransform);
    }
    fill(pathOrRule, rule) {
      const path = pathOrRule instanceof Path2D ? pathOrRule : null,
        fillRule = path
          ? String(rule || "nonzero")
          : String(pathOrRule || "nonzero"),
        state = stateFor(this.canvas),
        subpaths = this._subpaths(path),
        pixels = ensureSurface(state);
      if (!pixels || !subpaths.length) return;
      if ((state.rectCommands.length || state.imageCommands.length) &&
          !flushRectCommands(state)) return;
      const flattened = flattenedPath(subpaths),
        dirty = paintDamage(state,
          canvasDirtyBounds(state, subpaths, 1 + shadowPadding(state))),
        evenOdd = fillRule === "evenodd";
      if (queuePath(state, [
        flattened, true, evenOdd, ...state.fill, state.globalAlpha,
        rasterOperation(state),
        1, 0, 0, 10, new Float64Array(), 0,
        new Float64Array(state.clipRect), new Float64Array(),
        serializedClips(state),
      ], state.fillPaint, subpaths, { fill: true, evenOdd }))
        scheduleCanvasCommit(state, dirty);
    }
    stroke(path) {
      const state = stateFor(this.canvas),
        subpaths = this._subpaths(path),
        pixels = ensureSurface(state),
        lineScale = transformedLineScale(state),
        lineWidth = state.lineWidth * lineScale;
      if (!pixels || !subpaths.length) return;
      if ((state.rectCommands.length || state.imageCommands.length) &&
          !flushRectCommands(state)) return;
      const args = [
        flattenedPath(subpaths), false, false, ...state.stroke,
        state.globalAlpha,
        rasterOperation(state),
        lineWidth,
        ["butt", "round", "square"].indexOf(state.lineCap),
        ["miter", "round", "bevel"].indexOf(state.lineJoin),
        state.miterLimit,
        new Float64Array(state.lineDash.map((value) => value * lineScale)),
        state.lineDashOffset * lineScale,
        new Float64Array(state.clipRect), new Float64Array(),
        serializedClips(state),
      ];
      if (!queuePath(state, args, state.strokePaint, subpaths,
        { fill: false, lineWidth })) return;
      const strokePadding = lineWidth / 2 *
        (state.lineJoin === "miter" ? state.miterLimit : 1) + 1 +
        shadowPadding(state);
      scheduleCanvasCommit(
        state, paintDamage(state, canvasDirtyBounds(state, subpaths, strokePadding)),
      );
    }
    clip(pathOrRule, rule) {
      const path = pathOrRule instanceof Path2D ? pathOrRule : null,
        fillRule = path
          ? String(rule || "nonzero")
          : String(pathOrRule || "nonzero"),
        state = stateFor(this.canvas),
        subpaths = this._subpaths(path);
      if (!subpaths.length) {
        state.clipRect = [0, 0, 0, 0];
        state.clipPaths = [];
        return;
      }
      let left = state.width, top = state.height, right = 0, bottom = 0;
      for (const points of subpaths)
        for (const point of points) {
          left = Math.min(left, point.x);
          top = Math.min(top, point.y);
          right = Math.max(right, point.x);
          bottom = Math.max(bottom, point.y);
        }
      state.clipRect = [
        Math.max(state.clipRect[0], Math.floor(left)),
        Math.max(state.clipRect[1], Math.floor(top)),
        Math.min(state.clipRect[2], Math.ceil(right)),
        Math.min(state.clipRect[3], Math.ceil(bottom)),
      ];
      let rectangle = false;
      if (subpaths.length === 1 && left < right && top < bottom) {
        const raw = subpaths[0], verts = [];
        for (let i = 0; i < raw.length; i++) {
          const pt = raw[i], prev = verts[verts.length - 1];
          if (!prev || prev.x !== pt.x || prev.y !== pt.y) verts.push(pt);
        }
        if (verts.length > 1 &&
            verts[0].x === verts[verts.length - 1].x &&
            verts[0].y === verts[verts.length - 1].y)
          verts.pop();
        if (verts.length === 4) {
          let corners = 0, axisAligned = true;
          for (let i = 0; i < 4; i++) {
            const p = verts[i], q = verts[(i + 1) & 3];
            const xBit = p.x === left ? 0 : p.x === right ? 1 : -1;
            const yBit = p.y === top ? 0 : p.y === bottom ? 2 : -1;
            if (xBit < 0 || yBit < 0 ||
                !((p.x === q.x && p.y !== q.y) || (p.y === q.y && p.x !== q.x))) {
              axisAligned = false;
              break;
            }
            corners |= 1 << (xBit | yBit);
          }
          rectangle = axisAligned && corners === 15;
        }
      }
      if (!rectangle) {
        if (state.clipPaths.length < 4)
          state.clipPaths.push({
            subpaths,
            evenOdd: fillRule === "evenodd",
          });
        else {
          /* Never broaden a fifth unrepresentable clip. Emptying the bounded
             clip is a safe, visible degradation and keeps later drawing from
             escaping a limit the page asked us to enforce. */
          state.clipRect = [0, 0, 0, 0];
          state.clipPaths = [];
        }
      }
    }
    isPointInPath(pathOrX, xOrY, yOrRule, maybeRule) {
      const path = pathOrX instanceof Path2D ? pathOrX : null,
        x = Number(path ? xOrY : pathOrX),
        y = Number(path ? yOrRule : xOrY),
        fillRule = String(path ? maybeRule || "nonzero" : yOrRule || "nonzero");
      const { scaleX, scaleY } = stateFor(this.canvas);
      return pointInSubpaths(this._subpaths(path), x * scaleX, y * scaleY,
        fillRule === "evenodd", true);
    }
    isPointInStroke(pathOrX, xOrY, maybeY) {
      const path = pathOrX instanceof Path2D ? pathOrX : null,
        state = stateFor(this.canvas),
        point = {
          x: Number(path ? xOrY : pathOrX) * state.scaleX,
          y: Number(path ? maybeY : xOrY) * state.scaleY,
        },
        scale = transformedLineScale(state),
        radius = state.lineWidth * scale / 2,
        dash = state.lineDash.map((value) => value * scale),
        dashOffset = state.lineDashOffset * scale;
      for (const points of this._subpaths(path)) {
        let distanceAlong = 0;
        const closed = points.length >= 3 &&
          points[0].x === points[points.length - 1].x &&
          points[0].y === points[points.length - 1].y;
        for (let index = 1; index < points.length; index++) {
          const projection = pointSegmentProjection(
              point, points[index - 1], points[index]),
            first = !closed && index === 1,
            last = !closed && index + 1 === points.length;
          let inside = projection.position >= 0 && projection.position <= 1 &&
            projection.distance <= radius;
          if (!inside && state.lineCap === "round" &&
              ((projection.position < 0 && first) ||
               (projection.position > 1 && last)))
            inside = projection.distance <= radius;
          if (!inside && state.lineCap === "square" && projection.length > 0 &&
              ((projection.position < 0 && first) ||
               (projection.position > 1 && last))) {
            const extension = radius / projection.length;
            inside = projection.perpendicular <= radius &&
              projection.position >= -extension &&
              projection.position <= 1 + extension;
          }
          if (inside && dashContains(
            dash, dashOffset,
            distanceAlong + Math.max(0, Math.min(1, projection.position)) *
              projection.length,
          )) return true;
          distanceAlong += projection.length;
        }
        if (state.lineJoin === "round")
          for (let index = 1; index + 1 < points.length; index++)
            if (Math.hypot(point.x - points[index].x,
                           point.y - points[index].y) <= radius) return true;
      }
      return false;
    }
    setLineDash(segments) {
      const values = Array.from(segments, Number);
      if (values.some(value => !Number.isFinite(value) || value < 0)) return;
      if (values.length > 32) throw new TypeError("Line dash quota exceeded");
      if (values.length % 2) values.push(...values);
      stateFor(this.canvas).lineDash = values;
    }
    getLineDash() {
      return [...stateFor(this.canvas).lineDash];
    }
    get lineDashOffset() {
      return stateFor(this.canvas).lineDashOffset;
    }
    set lineDashOffset(value) {
      value = Number(value);
      if (Number.isFinite(value)) stateFor(this.canvas).lineDashOffset = value;
    }
    getTransform() {
      const state = stateFor(this.canvas), { scaleX, scaleY } = state;
      return new DOMMatrix(state.scaled
        ? storedMatrix({ scaleX: 1 / scaleX, scaleY: 1 / scaleY }, state.transform)
        : state.transform);
    }
    setTransform(a, b, c, d, e, f) {
      const state = stateFor(this.canvas);
      if (arguments.length === 0 || (arguments.length === 1 && (a === undefined || a === null))) {
        state.transform = storedMatrix(state, identityTransform);
        return;
      }
      if (typeof a === "object") {
        let matrix;
        if (a instanceof DOMMatrix) {
          matrix = a;
        } else {
          const ma = a.a !== undefined ? a.a : a.m11 !== undefined ? a.m11 : 1,
            mb = a.b !== undefined ? a.b : a.m12 !== undefined ? a.m12 : 0,
            mc = a.c !== undefined ? a.c : a.m21 !== undefined ? a.m21 : 0,
            md = a.d !== undefined ? a.d : a.m22 !== undefined ? a.m22 : 1,
            me = a.e !== undefined ? a.e : a.m41 !== undefined ? a.m41 : 0,
            mf = a.f !== undefined ? a.f : a.m42 !== undefined ? a.m42 : 0;
          matrix = new DOMMatrix([ma, mb, mc, md, me, mf]);
        }
        const values = [
          matrix.a,
          matrix.b,
          matrix.c,
          matrix.d,
          matrix.e,
          matrix.f,
        ];
        if (values.every(Number.isFinite))
          state.transform = storedMatrix(state, values);
        return;
      }
      const values = [a, b, c, d, e, f].map(Number);
      if (values.every(Number.isFinite))
        state.transform = storedMatrix(state, values);
    }
    resetTransform() {
      const state = stateFor(this.canvas);
      state.transform = storedMatrix(state, identityTransform);
    }
    transform(a, b, c, d, e, f) {
      a = Number(a); b = Number(b); c = Number(c);
      d = Number(d); e = Number(e); f = Number(f);
      if (!Number.isFinite(a) || !Number.isFinite(b) || !Number.isFinite(c) ||
          !Number.isFinite(d) || !Number.isFinite(e) || !Number.isFinite(f)) return;
      const state = stateFor(this.canvas), m = state.transform;
      state.transform = [
        m[0] * a + m[2] * b,
        m[1] * a + m[3] * b,
        m[0] * c + m[2] * d,
        m[1] * c + m[3] * d,
        m[0] * e + m[2] * f + m[4],
        m[1] * e + m[3] * f + m[5],
      ];
    }
    translate(x, y) {
      x = Number(x); y = Number(y);
      if (!Number.isFinite(x) || !Number.isFinite(y)) return;
      const state = stateFor(this.canvas), m = state.transform;
      state.transform = [
        m[0], m[1], m[2], m[3],
        m[0] * x + m[2] * y + m[4],
        m[1] * x + m[3] * y + m[5],
      ];
    }
    scale(x, y) {
      x = Number(x); y = Number(y);
      if (!Number.isFinite(x) || !Number.isFinite(y)) return;
      const state = stateFor(this.canvas), m = state.transform;
      state.transform = [
        m[0] * x, m[1] * x,
        m[2] * y, m[3] * y,
        m[4], m[5],
      ];
    }
    rotate(angle) {
      angle = Number(angle);
      if (!Number.isFinite(angle)) return;
      const cosine = Math.cos(angle), sine = Math.sin(angle);
      const state = stateFor(this.canvas), m = state.transform;
      state.transform = [
        m[0] * cosine + m[2] * sine,
        m[1] * cosine + m[3] * sine,
        m[2] * cosine - m[0] * sine,
        m[3] * cosine - m[1] * sine,
        m[4], m[5],
      ];
    }
    measureText(text) {
      return new TextMetrics(stateFor(this.canvas), canvasText(text));
    }
    fillText(text, x, y, maximumWidth = undefined) {
      drawText(stateFor(this.canvas), text, x, y, maximumWidth, false);
    }
    strokeText(text, x, y, maximumWidth = undefined) {
      drawText(stateFor(this.canvas), text, x, y, maximumWidth, true);
    }
    /* Web IDL length 3: the shortest overload (image, dx, dy). */
    drawImage(source, first, second) {
      if (offscreen) source = offscreen.get(source) ?? source;
      //#if TEST_PROBES
      const imageArgsControl = canvasDiagnostics.imageArgumentsProfile,
        imageArgsSample = imageArgsControl && (imageArgsControl.calls++ & 7) === 0,
        imageArgsStart = imageArgsSample ? performance.now() : 0,
        arguments_ = canvasDiagnostics.referenceImageArguments
          ? Array.prototype.slice.call(arguments, 1) : null,
        imageSourceStart = imageArgsSample ? performance.now() : 0;
      //#endif
      /* sourcePixels is a clean script buffer or a number naming
         unclean pixels (a tainted canvas or cross-origin image by handle,
         an unclean ImageBitmap by store id), which only natives read. */
      let sourceState = null, sourceCanvas = null, sourcePixels,
        sourceWidth, sourceHeight, sourceWasClean;
      if (source instanceof HTMLCanvasElement) {
        if (contextKinds.get(source) === "webgl")
          sourceState = globalThis.__tilefinchWebGLReadback?.(source);
        else {
          //#if TEST_PROBES
          const stateStart = imageArgsSample ? performance.now() : 0;
          //#endif
          const state = sourceCanvas = stateFor(source);
          //#if TEST_PROBES
          const queueStart = imageArgsSample ? performance.now() : 0;
          if (canvasDiagnostics.referenceImageSource) {
            if (!flushRectCommands(state)) return;
          } else
          //#endif
          if ((state.paintCommands.length || state.imageCommands.length ||
               state.rectCommands.length) && !flushRectCommands(state)) return;
          //#if TEST_PROBES
          const snapshotStart = imageArgsSample ? performance.now() : 0;
          if (canvasDiagnostics.referenceImageSource) {
            sourceState = { width: state.width, height: state.height,
              pixels: surfaceTarget(state), originClean: canvasOriginClean(state),
              state };
          } else
          //#endif
          {
            /* Snapshot metadata before coercing arguments, which may run
               script and resize or taint this source. Do not cache origin
               cleanliness or the pixel buffer across an authored call. */
            sourceWidth = state.width;
            sourceHeight = state.height;
            sourcePixels = surfaceTarget(state);
            sourceWasClean = canvasOriginClean(state);
            //#if TEST_PROBES
            canvasDiagnostics.imageSourceDirect++;
            //#endif
          }
          //#if TEST_PROBES
          if (imageArgsSample && imageArgsControl.canvas) {
            const c = imageArgsControl.canvas;
            c.state += queueStart - stateStart;
            c.queue += snapshotStart - queueStart;
            c.snapshot += performance.now() - snapshotStart;
            c.samples++;
          }
          //#endif
        }
        if (!sourceCanvas && !sourceState) return;
      }
      else if (
        typeof HTMLImageElement === "function" &&
        source instanceof HTMLImageElement
      ) {
        /* The host's selected source identifies the decoded image; unlike
           currentSrc it needs no URL resolution on every draw. */
        const sourceKey = String(
          __tilefinchImageProperty(source.__handle, 0) ||
            source.getAttribute("src") || "");
        const cached = imageSnapshots.get(source);
        let snapshot = cached && cached.key === sourceKey
          ? cached.snapshot : null;
        if (!snapshot) {
          const decoded = __tilefinchCanvasImageSource(source.__handle);
          if (!decoded) return;
          /* A cross-origin image is drawn by handle and never cached. */
          if (decoded.sameOrigin !== true) {
            sourceState = { width: Number(decoded.width),
              height: Number(decoded.height), pixels: source.__handle,
              originClean: false };
          } else {
            snapshot = {
              width: Number(decoded.width),
              height: Number(decoded.height),
              pixels: new Uint8ClampedArray(decoded.pixels),
              originClean: true,
            };
            rememberImageSnapshot(source, sourceKey, snapshot);
          }
        } else if (newestImageSource !== source)
          rememberImageSnapshot(source, sourceKey, snapshot);
        sourceState ||= snapshot;
      } else if (source instanceof ImageBitmap) {
        const bitmap = liveBitmapState(source);
        sourceState = { width: bitmap.width, height: bitmap.height,
          pixels: bitmap.pixels || bitmap.surface,
          originClean: bitmap.originClean };
      } else
        throw new DOMException(
          "The image source is not supported by this bounded backend",
          "NotSupportedError",
        );
      if (sourceState) {
        sourcePixels = sourceState.pixels;
        if (!sourcePixels) return;
        sourceWidth = sourceState.width;
        sourceHeight = sourceState.height;
        sourceWasClean = sourceState.originClean;
      } else if (!sourcePixels) return;
      //#if TEST_PROBES
      const imageConvertStart = imageArgsSample ? performance.now() : 0;
      if (imageArgsSample) {
        imageArgsControl.samples++;
        imageArgsControl.slice += imageSourceStart - imageArgsStart;
        imageArgsControl.source += imageConvertStart - imageSourceStart;
      }
      //#endif
      const sourceScaleX = sourceCanvas?.scaleX ?? 1,
        sourceScaleY = sourceCanvas?.scaleY ?? 1;
      let sx = 0,
        sy = 0,
        sw = sourceCanvas ? sourceCanvas.logicalWidth : sourceWidth,
        sh = sourceCanvas ? sourceCanvas.logicalHeight : sourceHeight,
        dx,
        dy,
        dw,
        dh;
      //#if TEST_PROBES
      if (arguments_) {
        if (arguments_.length === 2) {
          [dx, dy] = arguments_;
          dw = sw;
          dh = sh;
        } else if (arguments_.length === 4) {
          [dx, dy, dw, dh] = arguments_;
        } else if (arguments_.length === 8) {
          [sx, sy, sw, sh, dx, dy, dw, dh] = arguments_;
        } else throw new TypeError("Invalid drawImage arguments");
        [sx, sy, sw, sh, dx, dy, dw, dh] =
          [sx, sy, sw, sh, dx, dy, dw, dh].map(Number);
        if (![sx, sy, sw, sh, dx, dy, dw, dh].every(Number.isFinite)) return;
      } else
      //#endif
      {
        /* Coerce authored coordinates left to right, even when an earlier
           one is non-finite. Defaults are already numbers; don't create
           arrays or invoke their iterator just to rediscover the overload. */
        switch (arguments.length) {
          case 3:
            dx = Number(first); dy = Number(second);
            dw = sw; dh = sh;
            break;
          case 5:
            dx = Number(first); dy = Number(second);
            dw = Number(arguments[3]); dh = Number(arguments[4]);
            break;
          case 9:
            sx = Number(first); sy = Number(second);
            sw = Number(arguments[3]); sh = Number(arguments[4]);
            dx = Number(arguments[5]); dy = Number(arguments[6]);
            dw = Number(arguments[7]); dh = Number(arguments[8]);
            break;
          default: throw new TypeError("Invalid drawImage arguments");
        }
        const finite = Number.isFinite;
        if (!finite(sx) || !finite(sy) || !finite(sw) || !finite(sh) ||
            !finite(dx) || !finite(dy) || !finite(dw) || !finite(dh)) return;
        //#if TEST_PROBES
        canvasDiagnostics.imageArgumentsDirect++;
        //#endif
      }
      //#if TEST_PROBES
      if (imageArgsSample) imageArgsControl.convert += performance.now() - imageConvertStart;
      //#endif
      const target = stateFor(this.canvas),
        sourceClean = sourceWasClean !== false &&
          (!(sourceCanvas || source instanceof HTMLCanvasElement) ||
            canvasElementOriginClean(source));
      if (!sourceClean && !taintCanvas(target)) return;
      if (target.rectCommands.length && !flushRectCommands(target)) return;
      /* Tainting the target can move the source's own pixels (a canvas
         drawn onto itself) into its store: name them as they are now. A
         native copies a store that is also the target. */
      const retainedSourcePixels = sourceCanvas
          ? surfaceTarget(sourceCanvas) : sourcePixels,
        targetPixels = ensureSurface(target),
        dirty = imageDamage(target, dx, dy, dw, dh),
        stored = storedRect(target, dx, dy, dw, dh),
        transform = stored ? identityTransform : target.transform;
      if (stored) [dx, dy, dw, dh] = stored;
      sx *= sourceScaleX;
      sy *= sourceScaleY;
      sw *= sourceScaleX;
      sh *= sourceScaleY;
      if (!targetPixels || !retainedSourcePixels || !sw || !sh || !dw || !dh)
        return;
      const operation = rasterOperation(target),
        retainedBytes = typeof retainedSourcePixels === "number"
          ? 0 : retainedSourcePixels.byteLength;
      /* A canvas source named by handle, and a canvas drawn onto itself,
         rasterize at once: a queued draw would read later pixels. Another
         canvas's script pixels are queued live, and flushed before they
         change (settlePixelReaders).
         An opted-in image source can be larger than the destination and the
         batch retention cap. Draw it immediately after older commands, just
         like a draw with a path clip. So is an unclean bitmap, whose store
         close() gives back before a queued draw would read it. */
      if (!(sourceCanvas && (sourceCanvas === target ||
            typeof retainedSourcePixels === "number")) &&
          !target.clipPaths.length &&
          retainedBytes <= pixelByteLimit &&
          (sourceClean || !(source instanceof ImageBitmap))) {
        if (target.imageCommands.length >= imageBatchLimit &&
            !flushImageCommands(target))
          return;
        const sourceAlreadyQueued = target.imageCommands.some(
          (command) => command.source === retainedSourcePixels,
        );
        const sourceBytes = sourceAlreadyQueued ? 0 : retainedBytes;
        if (sourceBytes > pixelByteLimit - target.imageCommandBytes &&
            !flushImageCommands(target)) return;
        target.imageCommands.push({
          source: retainedSourcePixels,
          /* Keeps a handle-named source alive until the flush. */
          element: source,
          sourceWidth, sourceHeight,
          sx, sy, sw, sh, dx, dy, dw, dh,
          smooth: target.imageSmoothingEnabled,
          globalAlpha: target.globalAlpha,
          operation,
          transform,
          clip: [...target.clipRect],
        });
        target.imageCommandBytes += sourceBytes;
        if (sourceCanvas) {
          sourceCanvas.pixelsQueued = true;
          let seen = false;
          for (let i = 0; i < pixelReaders.length; i++) {
            if (pixelReaders[i] === target) { seen = true; break; }
          }
          if (!seen) push(pixelReaders, target);
        }
        //#if TEST_PROBES
        canvasDiagnostics.imageCommands++;
        //#endif
        scheduleCanvasCommit(target, dirty);
        return;
      }
      if (!flushImageCommands(target)) return;
      if (__tilefinchCanvasRasterImage(
        targetPixels, target.width, target.height,
        retainedSourcePixels, sourceWidth, sourceHeight,
        sx, sy, sw, sh, dx, dy, dw, dh,
        target.imageSmoothingEnabled, target.globalAlpha, operation,
        new Float64Array(transform), new Float64Array(target.clipRect),
        serializedClips(target),
      )) {
        //#if TEST_PROBES
        canvasDiagnostics.imageRasters++;
        //#endif
        scheduleCanvasCommit(target, dirty);
      }
    }
    createLinearGradient(x0, y0, x1, y1) {
      return new CanvasGradient("linear", [x0, y0, x1, y1]);
    }
    createRadialGradient(x0, y0, r0, x1, y1, r1) {
      if (Number(r0) < 0 || Number(r1) < 0)
        throw new DOMException("Negative gradient radius", "IndexSizeError");
      return new CanvasGradient("radial", [x0, y0, r0, x1, y1, r1]);
    }
    createConicGradient(startAngle, x, y) {
      return new CanvasGradient("conic", [startAngle, x, y]);
    }
    createPattern(source, repetition) {
      if (offscreen) source = offscreen.get(source) ?? source;
      /* [LegacyNullToEmptyString]: null is the empty string, "repeat". */
      repetition = repetition == null || repetition === ""
        ? "repeat" : String(repetition);
      if (!["repeat", "repeat-x", "repeat-y", "no-repeat"].includes(repetition))
        throw new DOMException("Invalid pattern repetition", "SyntaxError");
      let retained = source, native = null;
      if (source instanceof HTMLCanvasElement) {
        retained = contextKinds.get(source) === "webgl"
          ? globalThis.__tilefinchWebGLReadback?.(source)
          : stateFor(source);
        if (!retained || (contextKinds.get(source) !== "webgl" &&
            !flushRectCommands(retained))) return null;
      }
      if (
        !(source instanceof HTMLCanvasElement) &&
        !(source instanceof ImageBitmap) &&
        typeof HTMLImageElement === "function" &&
        source instanceof HTMLImageElement
      ) {
        const snapshot = __tilefinchCanvasImageSource(source.__handle);
        if (!snapshot) return null;
        const clean = snapshot.sameOrigin === true;
        retained = {
          width: Number(snapshot.width),
          height: Number(snapshot.height),
          pixels: clean ? new Uint8ClampedArray(snapshot.pixels) : null,
          originClean: clean,
        };
        if (!clean) native = source.__handle;
      } else if (source instanceof ImageBitmap) {
        const bitmap = liveBitmapState(source);
        retained = { width: bitmap.width, height: bitmap.height,
          pixels: bitmap.pixels, originClean: bitmap.originClean };
        if (!bitmap.pixels) native = bitmap.surface;
      } else if (!(source instanceof HTMLCanvasElement))
        throw new DOMException(
          "The pattern source is not supported by this bounded backend",
          "NotSupportedError",
        );
      /* An unclean pattern holds no pixels script can reach (natives read
         them by handle), so creating one taints nothing: painting with it
         taints the canvas painted. */
      return new CanvasPattern(retained, repetition,
        source instanceof HTMLCanvasElement &&
          contextKinds.get(source) !== "webgl" ? source : null,
        native, native === null ? null : source);
    }
    createImageData(width, height) {
      if (width instanceof ImageData) {
        if (arguments.length !== 1)
          throw new TypeError(
            "createImageData(ImageData) accepts one argument",
          );
        return new ImageData(width.width, width.height);
      }
      return new ImageData(width, height);
    }
    getImageData(x, y, width, height) {
      if (!canvasOriginClean(stateFor(this.canvas)))
        throw new DOMException("Canvas is not origin-clean", "SecurityError");
      x = Math.trunc(Number(x));
      y = Math.trunc(Number(y));
      const size = requirePositiveSize(width, height);
      if (Number(width) < 0) x -= size.width;
      if (Number(height) < 0) y -= size.height;
      const output = new ImageData(size.width, size.height),
        state = stateFor(this.canvas),
        source = state.pixels;
      if (!source) return output;
      if (!flushRectCommands(state)) return output;
      const { scaleX, scaleY } = state;
      if (resample(output.data, size.width, size.height, state,
        x * scaleX, y * scaleY, size.width * scaleX, size.height * scaleY))
        return output;
      for (let row = 0; row < size.height; row++) {
        const sourceY = Math.floor((y + row + 0.5) * scaleY);
        if (sourceY < 0 || sourceY >= state.height) continue;
        for (let column = 0; column < size.width; column++) {
          const sourceX = Math.floor((x + column + 0.5) * scaleX);
          if (sourceX < 0 || sourceX >= state.width) continue;
          const from = (sourceY * state.width + sourceX) * 4,
            to = (row * size.width + column) * 4;
          for (let c = 0; c < 4; c++) output.data[to + c] = source[from + c];
        }
      }
      return output;
    }
    putImageData(
      imageData,
      x,
      y,
      dirtyX = 0,
      dirtyY = 0,
      dirtyWidth = imageData?.width,
      dirtyHeight = imageData?.height,
    ) {
      if (!(imageData instanceof ImageData))
        throw new TypeError("putImageData requires ImageData");
      if (arguments.length !== 3 && arguments.length < 7)
        throw new TypeError(
          "putImageData requires either three or seven arguments",
        );
      x = imageDataCoordinate(x);
      y = imageDataCoordinate(y);
      dirtyX = imageDataCoordinate(dirtyX);
      dirtyY = imageDataCoordinate(dirtyY);
      dirtyWidth = imageDataCoordinate(dirtyWidth);
      dirtyHeight = imageDataCoordinate(dirtyHeight);
      if (dirtyWidth < 0) {
        dirtyX += dirtyWidth;
        dirtyWidth = -dirtyWidth;
      }
      if (dirtyHeight < 0) {
        dirtyY += dirtyHeight;
        dirtyHeight = -dirtyHeight;
      }
      if (!dirtyWidth || !dirtyHeight) return;
      const state = stateFor(this.canvas),
        target = ensureSurface(state);
      if (!target) return;
      if (!flushRectCommands(state)) return;
      const sourceLeft = Math.max(0, dirtyX, -x),
        sourceTop = Math.max(0, dirtyY, -y),
        sourceRight = Math.min(
          imageData.width,
          dirtyX + dirtyWidth,
          state.logicalWidth - x,
        ),
        sourceBottom = Math.min(
          imageData.height,
          dirtyY + dirtyHeight,
          state.logicalHeight - y,
        ),
        copyWidth = sourceRight - sourceLeft,
        copyHeight = sourceBottom - sourceTop;
      if (copyWidth <= 0 || copyHeight <= 0) return;
      if (typeof target === "number" || state.scaled) {
        /* Into a tainted canvas's store, or one stored smaller: a raw copy
           (operation 0). */
        const { scaleX, scaleY } = state;
        if (!__tilefinchCanvasRasterImage(
          target, state.width, state.height, imageData.data,
          imageData.width, imageData.height, sourceLeft, sourceTop,
          copyWidth, copyHeight, (x + sourceLeft) * scaleX,
          (y + sourceTop) * scaleY, copyWidth * scaleX, copyHeight * scaleY,
          state.scaled, 1, state.opaque ? 16 : 0, new Float64Array(identityTransform),
          new Float64Array([0, 0, state.width, state.height]),
          new Float64Array(0),
        )) return;
        markCanvasFull(state);
        return;
      }
      const rowBytes = copyWidth * 4;
      for (let row = 0; row < copyHeight; row++) {
        const sourceY = sourceTop + row,
          targetY = y + sourceY,
          from = (sourceY * imageData.width + sourceLeft) * 4,
          to = (targetY * state.width + x + sourceLeft) * 4;
        target.set(imageData.data.subarray(from, from + rowBytes), to);
        if (state.opaque)
          for (let at = to; at < to + rowBytes; at += 4) {
            const alpha = target[at + 3];
            for (let c = 0; c < 3; c++)
              target[at + c] = Math.round(target[at + c] * alpha / 255);
            target[at + 3] = 255;
          }
      }
      const dirty = normalizedRect(
        state, x + sourceLeft, y + sourceTop, copyWidth, copyHeight);
      scheduleCanvasCommit(state, dirty);
    }
    reset() {
      const state = stateFor(this.canvas);
      resetState(state);
      if (!state.surfaceUnavailable && state.width && state.height) {
        ensureSurface(state);
        markCanvasFull(state);
      }
    }
    isContextLost() {
      return false;
    }
    getContextAttributes() {
      return { alpha: !stateFor(this.canvas).opaque, colorSpace: "srgb", willReadFrequently: false };
    }
  }

  const contextAttribute = (name, get, set) =>
    defineProperty(CanvasRenderingContext2D.prototype, name, {
      __proto__: null, configurable: true, enumerable: true, get, set,
    });
  for (const [name, values] of [
    ["lineCap", "butt round square"],
    ["lineJoin", "round bevel miter"],
    ["textAlign", "start end left right center"],
    ["textBaseline", "top hanging middle alphabetic ideographic bottom"],
    ["direction", "ltr rtl inherit"],
    ["imageSmoothingQuality", "low medium high"],
    ["fontKerning", "auto normal none"],
    ["fontStretch", "ultra-condensed extra-condensed condensed semi-condensed " +
      "normal semi-expanded expanded extra-expanded ultra-expanded"],
    ["fontVariantCaps", "normal small-caps all-small-caps petite-caps " +
      "all-petite-caps unicase titling-caps"],
    ["textRendering", "auto optimizeSpeed optimizeLegibility geometricPrecision"],
  ]) {
    const allowed = values.split(" ");
    contextAttribute(name, function() {
      return stateFor(this.canvas)[name];
    }, function(value) {
      value = String(value);
      if (allowed.includes(value)) stateFor(this.canvas)[name] = value;
    });
  }
  for (const name of ["letterSpacing", "wordSpacing"])
    contextAttribute(name, function() {
      return stateFor(this.canvas)[name].join("");
    }, function(value) {
      const spacing = parseSpacing(String(value));
      if (spacing) stateFor(this.canvas)[name] = spacing;
    });

  const uint32Bytes = (value) =>
      new Uint8Array([
        (value >>> 24) & 255,
        (value >>> 16) & 255,
        (value >>> 8) & 255,
        value & 255,
      ]),
    /* zlib's CRC-32 (native): an interpreted one cost 8 steps a byte. */
    crc32 = (parts) => {
      let crc = 0;
      for (const part of parts) crc = pngChecksum(false, crc, part);
      return crc;
    },
    pngChunk = (name, data) => {
      const type = new TextEncoder().encode(name),
        output = new Uint8Array(12 + data.length);
      output.set(uint32Bytes(data.length), 0);
      output.set(type, 4);
      output.set(data, 8);
      output.set(uint32Bytes(crc32([type, data])), 8 + data.length);
      return output;
    },
    canvasReadbackState = (canvas) => {
      if (contextKinds.get(canvas) === "webgl")
        return globalThis.__tilefinchWebGLReadback?.(canvas) || null;
      const state = stateFor(canvas);
      flushRectCommands(state);
      return state;
    },
    /* A canvas's pixels at the size the page gave it, or as stored while
       memory has no room for the copies an encoding makes. */
    readbackPixels = (state) => {
      const { logicalWidth: width, logicalHeight: height } = state,
        bytes = width * height * 4;
      if (state.scaled && bytes <= imageBitmapMaxBytes && bytes * 4 <= canvasLimit(5)) {
        const pixels = new Uint8ClampedArray(bytes);
        if (!state.pixels || resample(pixels, width, height, state,
          0, 0, state.width, state.height)) return { width, height, pixels };
      }
      return state;
    },
    encodeCanvasPNG = (canvas) => {
      if (typeof pngChecksum !== "function") return new Uint8Array();
      const state = canvasReadbackState(canvas);
      if (!state || state.originClean === false ||
          !canvasElementOriginClean(canvas)) return new Uint8Array();
      if (state.width === 0 || state.height === 0) return new Uint8Array();
      return encodePixelsPNG(readbackPixels(state));
    },
    encodePixelsPNG = ({width, height, pixels}) => {
      const raw = new Uint8Array(height * (width * 4 + 1));
      if (pixels) for (let row = 0; row < height; row++)
        raw.set(
          pixels.subarray(row * width * 4, (row + 1) * width * 4),
          row * (width * 4 + 1) + 1,
        );
      const deflateParts = [new Uint8Array([0x78, 0x01])];
      for (let offset = 0; offset < raw.length; offset += 65535) {
        const length = Math.min(65535, raw.length - offset),
          final = offset + length === raw.length,
          header = new Uint8Array([
            final ? 1 : 0,
            length & 255,
            (length >>> 8) & 255,
            (~length) & 255,
            ((~length) >>> 8) & 255,
          ]);
        deflateParts.push(header, raw.subarray(offset, offset + length));
      }
      deflateParts.push(uint32Bytes(pngChecksum(true, 1, raw)));
      const compressedLength = deflateParts.reduce(
          (total, part) => total + part.length,
          0,
        ),
        compressed = new Uint8Array(compressedLength);
      let offset = 0;
      for (const part of deflateParts) {
        compressed.set(part, offset);
        offset += part.length;
      }
      const header = new Uint8Array(13);
      header.set(uint32Bytes(width), 0);
      header.set(uint32Bytes(height), 4);
      header.set([8, 6, 0, 0, 0], 8);
      const parts = [
          new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]),
          pngChunk("IHDR", header),
          pngChunk("IDAT", compressed),
          pngChunk("IEND", new Uint8Array()),
        ],
        length = parts.reduce((total, part) => total + part.length, 0),
        output = new Uint8Array(length);
      offset = 0;
      for (const part of parts) {
        output.set(part, offset);
        offset += part.length;
      }
      return output;
    },
    bytesToBase64 = (bytes) => {
      let binary = "";
      for (let offset = 0; offset < bytes.length; offset += 4096)
        binary += String.fromCharCode(...bytes.subarray(offset, offset + 4096));
      return btoa(binary);
    };

  defineProperty(HTMLCanvasElement.prototype, "width", {
    __proto__: null,
    configurable: true,
    enumerable: true,
    get() {
      return dimensions(this).width;
    },
    set(value) {
      this.setAttribute("width", String(Number(value) >>> 0));
    },
  });
  defineProperty(HTMLCanvasElement.prototype, "height", {
    __proto__: null,
    configurable: true,
    enumerable: true,
    get() {
      return dimensions(this).height;
    },
    set(value) {
      this.setAttribute("height", String(Number(value) >>> 0));
    },
  });
  HTMLCanvasElement.prototype.getContext = function getContext(type, attributes = undefined) {
    type = String(type).toLowerCase();
    const existingKind = contextKinds.get(this);
    if (type === "webgl" || type === "experimental-webgl") {
      if (existingKind && existingKind !== "webgl") return null;
      globalThis.__tilefinchEnsureWebGLBootstrap?.();
      const context = globalThis.__tilefinchCreateWebGLContext?.(
        this, attributes,
      ) || null;
      if (context) contextKinds.set(this, "webgl");
      return context;
    }
    if (type !== "2d" || (existingKind && existingKind !== "2d")) return null;
    let context = contexts.get(this);
    if (!context) {
      context = new CanvasRenderingContext2D(this);
      contexts.set(this, context);
      contextKinds.set(this, "2d");
      if (attributes?.alpha !== undefined && !attributes.alpha) {
        const state = stateFor(this);
        state.opaque = true;
        if (ensureSurface(state)) markCanvasFull(state);
      }
    }
    return context;
  };
  HTMLCanvasElement.prototype.toDataURL = function toDataURL() {
    const state = canvasReadbackState(this);
    if (!state) return "data:,";
    if (state.originClean === false || !canvasElementOriginClean(this))
      throw new DOMException("Canvas is not origin-clean", "SecurityError");
    if (
      state.width === 0 ||
      state.height === 0 ||
      state.surfaceUnavailable
    )
      return "data:,";
    return "data:image/png;base64," + bytesToBase64(encodeCanvasPNG(this));
  };
  HTMLCanvasElement.prototype.toBlob = function toBlob(callback) {
    if (typeof callback !== "function")
      throw new TypeError("toBlob requires a callback");
    const state = canvasReadbackState(this);
    if (state && (state.originClean === false || !canvasElementOriginClean(this)))
      throw new DOMException("Canvas is not origin-clean", "SecurityError");
    // Freeze only the bitmap here. Resampling already made a private copy.
    let bitmap = null;
    if (state && state.width && state.height && !state.surfaceUnavailable &&
        typeof pngChecksum === "function") {
      try {
        const image = readbackPixels(state);
        if (image !== state) bitmap = image;
        else if (!state.pixels || state.pixels.byteLength <= canvasLimit(5)) bitmap = {
          width:state.width, height:state.height,
          pixels:state.pixels && new Uint8ClampedArray(state.pixels),
        };
      } catch (_) { /* A refused snapshot reports null in the same task. */ }
    }
    __tilefinchRealmGlobal.__tilefinchScheduleTask(() => {
      let blob = null;
      try {
        if (bitmap) blob = new Blob([encodePixelsPNG(bitmap)], { type: "image/png" });
      } catch (_) { /* Encoding failed. */ }
      bitmap = null;
      callback(blob);
    }, 0);
  };
  // Reuse a detached canvas's single backing store, including native taint
  // tracking.
  const offscreenSize = (width, height) => {
    if (!Number.isFinite(width) || !Number.isFinite(height) || width < 0 || height < 0)
      throw new TypeError("Invalid canvas dimensions");
  };
  let offscreenConstructor;
  defineProperty(globalThis, "OffscreenCanvas", {
    __proto__: null, configurable: true,
    set(value) {
      defineProperty(this, "OffscreenCanvas", {
        __proto__: null, configurable: true, writable: true, value,
      });
    },
    get() {
      return offscreenConstructor ||= class OffscreenCanvas extends EventTarget {
        constructor(width, height) {
          super();
          width = Math.trunc(width);
          height = Math.trunc(height);
          offscreenSize(width, height);
          const backing = apply(publish.createElement, document, ["canvas"]);
          backing.width = width;
          backing.height = height;
          offscreen ||= globalThis.__tilefinchCreatePrivateWeakMap();
          offscreen.set(this, backing);
        }
        get width() { return offscreen.get(this).width; }
        get height() { return offscreen.get(this).height; }
        set width(value) {
          const backing = offscreen.get(this), width = Math.trunc(value);
          offscreenSize(width, backing.height);
          backing.width = width;
        }
        set height(value) {
          const backing = offscreen.get(this), height = Math.trunc(value);
          offscreenSize(backing.width, height);
          backing.height = height;
        }
        getContext(type, options = undefined) {
          if (String(type) !== "2d") return null;
          const backing = offscreen.get(this);
          let context = contexts.get(backing);
          if (!context) {
            const opaque = options?.alpha === false, state = stateFor(backing);
            context = new CanvasRenderingContext2D(this);
            states.set(this, state);
            contexts.set(backing, context);
            contextKinds.set(backing, "2d");
            state.opaque = opaque;
            if (opaque) ensureSurface(state);
          }
          return context;
        }
        transferToImageBitmap() {
          const backing = offscreen.get(this), state = states.get(backing);
          if (!state || !state.width || !state.height)
            throw new DOMException("No drawable context", "InvalidStateError");
          if (!ensureSurface(state))
            throw new DOMException("Canvas limit reached", "QuotaExceededError");
          const bitmap = createBitmap(backing, []);
          if (!settlePixelReaders(state))
            throw new DOMException("Canvas limit reached", "QuotaExceededError");
          // Replace pixels only after the snapshot succeeded. Drawing styles
          // and transforms belong to the context, not the transferred image.
          if (state.originClean) state.pixels.fill(0);
          else {
            nativeSurface(backing.__handle, 0, 0, null);
            state.nativeStore = false;
          }
          if (state.opaque) {
            state.pixels = null;
            ensureSurface(state);
          }
          return bitmap;
        }
        convertToBlob() {
          return new Promise(resolve => {
            const backing = offscreen.get(this), state = canvasReadbackState(backing);
            if (!canvasOriginClean(state))
              throw new DOMException("Canvas is not origin-clean", "SecurityError");
            if (!state.width || !state.height)
              throw new DOMException("Empty canvas", "IndexSizeError");
            const bytes = encodeCanvasPNG(backing);
            if (!bytes.length)
              throw new DOMException("PNG limit reached", "EncodingError");
            resolve(new Blob([bytes], {type:"image/png"}));
          });
        }
      };
    },
  });
  publish("__tilefinchCanvasAttributeChanged", (node, name) => {
    if (
      node instanceof HTMLCanvasElement &&
      (name === "width" || name === "height")
    ) {
      const state = states.get(node);
      if (contextKinds.get(node) === "webgl") {
        globalThis.__tilefinchWebGLResize?.(node);
      } else if (state) {
        resetState(state);
        if (!state.surfaceUnavailable && state.width && state.height) {
          ensureSurface(state);
          markCanvasFull(state);
        }
      }
    }
  });
  publish("__tilefinchCanvasDimension", (node, name) => {
    return dimensions(node)[name];
  });
  publish("__tilefinchSetCanvasDimension", (node, name, value) =>
    node.setAttribute(name, String(Number(value) >>> 0)));
  publish("__tilefinchFlushCanvasSurfaces", flushCanvasSurfaces);
  /* webgl.js's texImage2D(canvas) source. It is page-callable, so it hands
     out a copy of an origin-clean canvas only, never the live state. */
  publish("__tilefinchCanvasReadbackState", (canvas) => {
    if (!(canvas instanceof HTMLCanvasElement) &&
        !(canvas instanceof OffscreenCanvas)) return null;
    const state = canvasReadbackState(canvas);
    if (!state || state.originClean === false ||
        !canvasElementOriginClean(canvas)) return null;
    return { width: state.width, height: state.height,
      pixels: state.pixels ? state.pixels.slice().buffer : null,
      originClean: true };
  });
  publish("__tilefinchCanvasUploads", {
    allowance: () => canvasLimit(5),
    bitmap: (source, copy = false) => {
      if (!imageBitmapStates.get(source)) return null;
      const state = liveBitmapState(source);
      if (!state.originClean)
        throw new DOMException("The image is not origin-clean", "SecurityError");
      return copy === "borrow" ? state.pixels : copy ? new Uint8Array(state.pixels)
        : { __proto__: null, width: state.width, height: state.height,
          premultiply: state.premultiplyUpload };
    },
  });
  //#if TEST_PROBES
  /* Batching counters for host tests (test-probe realms only). */
  if (globalThis.__tilefinchTestProbes)
    defineProperty(globalThis, "__tilefinchCanvasDiagnostics", {
      __proto__: null,
      configurable: false,
      enumerable: false,
      value: canvasDiagnostics,
      writable: false,
    });
  //#endif
  publish("__tilefinchCanvasConnected", (root) => {
    /* DOMParser, createHTMLDocument, and ordinary detached construction use
       the same Node wrappers as the live page.  They must remain inert: even
       calling a page-visible querySelectorAll override here is observable and
       can recursively enter author instrumentation while an inert tree is
       being parsed.  Publication only has work once the subtree is connected. */
    if (!root?.isConnected) return;
    const candidates = [];
    if (root instanceof HTMLCanvasElement) candidates.push(root);
    if (typeof root?.querySelectorAll === "function") {
      for (const canvas of root.querySelectorAll("canvas"))
        candidates.push(canvas);
    }
    for (const canvas of candidates) {
      if (contextKinds.get(canvas) === "webgl") {
        globalThis.__tilefinchWebGLConnected?.(canvas);
        continue;
      }
      const state = states.get(canvas);
      // A disconnected 2D presentation copy may have yielded its slot.
      if (state) markCanvasFull(state);
    }
  });
  globalThis.CanvasGradient = CanvasGradient;
  globalThis.CanvasPattern = CanvasPattern;
  globalThis.CanvasRenderingContext2D = CanvasRenderingContext2D;
  globalThis.DOMMatrix = DOMMatrix;
  globalThis.DOMMatrixReadOnly = DOMMatrixReadOnly;
  globalThis.ImageData = ImageData;
  globalThis.ImageBitmap = ImageBitmap;
  globalThis.Path2D = Path2D;
});

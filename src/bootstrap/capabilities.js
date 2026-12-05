(() => {
  /* Loaded after the page may have replaced these globals: build
     errors, promises and platform objects with the constructors
     hardening.js captured. */
  const { defineProperty, Error, TypeError, Promise, promiseThen, Set, URL,
    ArrayBuffer, Uint8Array, fetch: fontFetch, claimHooks } =
    globalThis.__tilefinchEventInterfaces;
  const publish = claimHooks?.();
  const authorFont = globalThis.__tilefinchCanvasAuthorFont;
  delete globalThis.__tilefinchCanvasAuthorFont;
  const createPrivateWeakMap = globalThis.__tilefinchCreatePrivateWeakMap;
  if (typeof createPrivateWeakMap !== "function")
    throw new Error("Private runtime storage is unavailable");
  /* Loaded on first use, after the page may have replaced these globals:
     extend the interfaces hardening.js captured; handler attributes
     register through its listener pair. */
  const { Event, EventTarget, DOMException, PerformanceEntry,
    Document: DocumentInterface, addListener, removeListener } =
    globalThis.__tilefinchEventInterfaces;

  /* PSP has no speech synthesizer, but exposing the bounded Web Speech shape
     lets feature detection observe an empty engine instead of failing while
     walking an otherwise standard browser surface. */
  const speechToken = {};
  const handlerSlots = createPrivateWeakMap();
  class SpeechSynthesisVoice {
    constructor(value) {
      if (value !== speechToken) throw new TypeError("Illegal constructor");
    }
  }
  class SpeechSynthesisEvent extends Event {
    constructor(type, init = {}) {
      init ??= {};
      super(type, init);
      this.utterance = init.utterance || null;
      this.charIndex = Math.max(0, Number(init.charIndex) || 0);
      this.charLength = Math.max(0, Number(init.charLength) || 0);
      this.elapsedTime = Math.max(0, Number(init.elapsedTime) || 0);
      this.name = String(init.name || "");
    }
  }
  class SpeechSynthesisErrorEvent extends SpeechSynthesisEvent {
    constructor(type, init = {}) {
      init ??= {};
      super(type, init);
      this.error = String(init.error || "synthesis-unavailable");
    }
  }
  const eventAttributes = [
    "start",
    "end",
    "error",
    "pause",
    "resume",
    "mark",
    "boundary",
  ];
  class SpeechSynthesisUtterance extends EventTarget {
    constructor(text = "") {
      super();
      this.text = String(text);
      this.lang = "";
      this.voice = null;
      this.volume = 1;
      this.rate = 1;
      this.pitch = 1;
      const slots = Object.create(null);
      handlerSlots.set(this, slots);
      for (const type of eventAttributes) slots[type] = null;
    }
  }
  for (const type of eventAttributes)
    defineProperty(SpeechSynthesisUtterance.prototype, "on" + type, {
      configurable: true,
      enumerable: true,
      get() {
        return handlerSlots.get(this)?.[type] || null;
      },
      set(value) {
        const slots = handlerSlots.get(this);
        if (!slots) throw new TypeError("Illegal invocation");
        const prior = slots[type];
        if (prior) removeListener(this, type, prior);
        slots[type] = typeof value === "function" ? value : null;
        if (slots[type]) addListener(this, type, slots[type]);
      },
    });
  class SpeechSynthesis extends EventTarget {
    constructor(value) {
      if (value !== speechToken) throw new TypeError("Illegal constructor");
      super();
      this.onvoiceschanged = null;
    }
    get pending() {
      return false;
    }
    get speaking() {
      return false;
    }
    get paused() {
      return false;
    }
    getVoices() {
      return [];
    }
    cancel() {}
    pause() {}
    resume() {}
    speak(utterance) {
      if (!(utterance instanceof SpeechSynthesisUtterance))
        throw new TypeError("SpeechSynthesisUtterance required");
      __tilefinchRealmGlobal.__tilefinchScheduleTask(
        () =>
          utterance.dispatchEvent(
            new SpeechSynthesisErrorEvent("error", {
              __proto__: null,
              utterance,
              error: "synthesis-unavailable",
            }),
          ),
        0,
      );
    }
  }
  for (const [constructor, tag] of [
    [SpeechSynthesis, "SpeechSynthesis"],
    [SpeechSynthesisVoice, "SpeechSynthesisVoice"],
    [SpeechSynthesisEvent, "SpeechSynthesisEvent"],
    [SpeechSynthesisErrorEvent, "SpeechSynthesisErrorEvent"],
    [SpeechSynthesisUtterance, "SpeechSynthesisUtterance"],
  ])
    defineProperty(constructor.prototype, Symbol.toStringTag, {
      configurable: true,
      value: tag,
    });
  globalThis.SpeechSynthesis = SpeechSynthesis;
  globalThis.SpeechSynthesisVoice = SpeechSynthesisVoice;
  globalThis.SpeechSynthesisEvent = SpeechSynthesisEvent;
  globalThis.SpeechSynthesisErrorEvent = SpeechSynthesisErrorEvent;
  globalThis.SpeechSynthesisUtterance = SpeechSynthesisUtterance;
  defineProperty(globalThis, "speechSynthesis", {
    configurable: true,
    enumerable: true,
    value: new SpeechSynthesis(speechToken),
  });

  /* Tilefinch does not expose the Media Source byte-stream pipeline. Keep
     standards capability probes well-formed without advertising a type that
     addSourceBuffer cannot actually accept. */
  const mediaToken = {};
  const mediaSourceState = createPrivateWeakMap();
  const requireMediaSource = (source) => {
    if (mediaSourceState.get(source) !== true)
      throw new TypeError("Illegal invocation");
  };
  class SourceBuffer extends EventTarget {
    constructor(value) {
      if (value !== mediaToken) throw new TypeError("Illegal constructor");
      super();
    }
  }
  class SourceBufferList extends EventTarget {
    constructor(value) {
      if (value !== mediaToken) throw new TypeError("Illegal constructor");
      super();
    }
    get length() {
      return 0;
    }
  }
  const emptyBuffers = new SourceBufferList(mediaToken);
  class MediaSource extends EventTarget {
    constructor() {
      super();
      mediaSourceState.set(this, true);
    }
    get sourceBuffers() {
      requireMediaSource(this);
      return emptyBuffers;
    }
    get activeSourceBuffers() {
      requireMediaSource(this);
      return emptyBuffers;
    }
    get readyState() {
      requireMediaSource(this);
      return "closed";
    }
    get duration() {
      requireMediaSource(this);
      return NaN;
    }
    set duration(_) {
      requireMediaSource(this);
      throw new DOMException("MediaSource is not open", "InvalidStateError");
    }
    addSourceBuffer(type) {
      requireMediaSource(this);
      String(type);
      throw new DOMException("MediaSource is not open", "InvalidStateError");
    }
    removeSourceBuffer(_) {
      requireMediaSource(this);
      throw new DOMException("SourceBuffer was not found", "NotFoundError");
    }
    endOfStream() {
      requireMediaSource(this);
      throw new DOMException("MediaSource is not open", "InvalidStateError");
    }
    setLiveSeekableRange() {
      requireMediaSource(this);
      throw new DOMException("MediaSource is not open", "InvalidStateError");
    }
    clearLiveSeekableRange() {
      requireMediaSource(this);
      throw new DOMException("MediaSource is not open", "InvalidStateError");
    }
    static isTypeSupported(type) {
      String(type);
      return false;
    }
  }
  defineProperty(MediaSource, "canConstructInDedicatedWorker", {
    enumerable: true,
    value: false,
  });
  for (const [constructor, tag] of [
    [MediaSource, "MediaSource"],
    [SourceBuffer, "SourceBuffer"],
    [SourceBufferList, "SourceBufferList"],
  ])
    defineProperty(constructor.prototype, Symbol.toStringTag, {
      configurable: true,
      value: tag,
    });
  globalThis.MediaSource = MediaSource;
  globalThis.SourceBuffer = SourceBuffer;
  globalThis.SourceBufferList = SourceBufferList;

  /* Page @font-face rules still load through the style sheet. Script-created
     faces own a bounded native font and are available to Canvas text after
     registering with document.fonts. */
  const fontSetToken = {},
    fontSets = createPrivateWeakMap(),
    fontSetSlots = createPrivateWeakMap(),
    faceSlots = createPrivateWeakMap(),
    fontByteLimit = 256 * 1024,
    /* The cascade's own font shorthand grammar. */
    fontShorthandValid = globalThis.__tilefinchFontShorthandValid;
  const requireFontSet = (value) => {
    const slots = fontSetSlots.get(value);
    if (!slots) throw new TypeError("Illegal invocation");
    return slots;
  };
  const parseFont = (font) => {
    const shorthand = String(font);
    if (!fontShorthandValid(shorthand))
      throw new DOMException("Could not parse font", "SyntaxError");
    return shorthand;
  };
  const requireFace = (face) => {
    const slots = faceSlots.get(face);
    if (!slots) throw new TypeError("Argument is not a FontFace");
    return slots;
  };
  const fontFailure = () => new DOMException("Could not load font", "NetworkError");
  let pendingFonts = 0, fontLoadSerial = 0;
  let fontSettlement = null, notifyFontSettlement = null;
  const fontSettled = () => {
    if (!notifyFontSettlement) return;
    const notify = notifyFontSettlement;
    fontSettlement = notifyFontSettlement = null;
    notify();
  };
  class FontFace {
    constructor(family, source, descriptors = {}) {
      if (arguments.length < 2) throw new TypeError("FontFace requires a family and source");
      family = String(family).trim();
      if (!family || family.length > 128) throw new DOMException("Invalid font family", "SyntaxError");
      const slots = { family, style: String(descriptors?.style ?? "normal"),
        weight: String(descriptors?.weight ?? "normal"), status: "unloaded",
        native: null, promise: null, source: null, url: null, loadSerial: 0 };
      slots.promise = new Promise((resolve, reject) => {
        slots.resolve = resolve; slots.reject = reject;
      });
      if (typeof source === "string") {
        const match = source.length <= 2048 &&
          /^\s*url\(\s*(?:"([^"]+)"|'([^']+)'|([^\s()"']+))\s*\)(?:\s+format\([^()]+\))?\s*$/i.exec(source);
        if (match) {
          try { slots.url = new URL(match[1] || match[2] || match[3], document.baseURI).href; }
          catch (_) {}
        }
      } else if ((source instanceof ArrayBuffer || ArrayBuffer.isView(source))
          && authorFont()) {
        const bytes = source instanceof ArrayBuffer ? new Uint8Array(source)
          : new Uint8Array(source.buffer, source.byteOffset, source.byteLength);
        if (bytes.byteLength <= fontByteLimit) slots.source = new Uint8Array(bytes).buffer;
      }
      faceSlots.set(this, slots);
      if (typeof source !== "string") this.load();
    }
    get status() { return requireFace(this).status; }
    get loaded() { return requireFace(this).promise; }
    get family() { return requireFace(this).family; }
    set family(value) { requireFace(this).family = String(value).trim().slice(0, 128); }
    get weight() { return requireFace(this).weight; }
    set weight(value) { requireFace(this).weight = String(value).slice(0, 32); }
    get style() { return requireFace(this).style; }
    set style(value) { requireFace(this).style = String(value).slice(0, 32); }
    load() {
      const slots = requireFace(this);
      if (slots.status !== "unloaded") return slots.promise;
      slots.status = "loading";
      slots.loadSerial = ++fontLoadSerial;
      if (pendingFonts >= 4) {
        slots.status = "error";
        slots.source = null;
        slots.reject(fontFailure());
        return slots.promise;
      }
      pendingFonts++;
      const bytes = promiseThen(Promise.resolve(), async () => {
        if (slots.source) return slots.source;
        if (!slots.url || !authorFont(slots.url)) throw fontFailure();
        const response = await fontFetch(slots.url, { redirect: "error" });
        if (!response.ok || Number(response.headers.get("content-length")) > fontByteLimit)
          throw fontFailure();
        const body = await response.arrayBuffer();
        if (body.byteLength > fontByteLimit) throw fontFailure();
        return body;
      });
      const decoded = promiseThen(bytes, (data) => {
        const native = authorFont(data);
        if (!native) throw fontFailure();
        slots.native = native;
        return this;
      });
      promiseThen(decoded, (face) => {
        pendingFonts--; slots.source = null; slots.status = "loaded";
        slots.resolve(face); fontSettled();
      }, (error) => {
        pendingFonts--; slots.source = null; slots.status = "error";
        slots.reject(error); fontSettled();
      });
      return slots.promise;
    }
  }
  const canvasFontWeight = value => value?.toLowerCase() === "bold" ? 700
    : Math.max(1, Math.min(1000, Math.round(Number(value)) || 400));
  const matchingFaces = (faces, font, canvas = false) => {
    const matches = [];
    if (!faces.size) return matches;
    const family = /\d(?:px|pt|em|rem|%)(?:\/\S+)?\s+([^,]+)/i.exec(font)?.[1]
      ?.trim().replace(/^['"]|['"]$/g, "").toLowerCase();
    if (!family) return matches;
    let desired = 0, italic = false, bestRank = Infinity;
    for (const face of faces) {
      const slot = requireFace(face);
      if ((canvas && !slot.native) || slot.family.toLowerCase() !== family) continue;
      if (!desired) {
        const prefix = font.split(/(?:^|\s)\d+(?:\.\d+)?(?:px|pt|em|rem|%)/i, 1)[0];
        desired = canvasFontWeight(/(?:^|\s)(bold|\d{1,4}(?:\.\d+)?)(?=\s|$)/i.exec(prefix)?.[1]);
        italic = /\b(?:italic|oblique)\b/i.test(prefix);
      }
      const words = slot.weight.trim().toLowerCase().split(/\s+/, 2),
        low = canvasFontWeight(words[0]), high = words.length < 2 ? low : canvasFontWeight(words[1]),
        weight = Math.max(low, Math.min(high, desired));
      const delta = weight - desired;
      // CSS Fonts weight search: 400..500 prefers up through 500, then down.
      const rank = (italic === /\b(?:italic|oblique)\b/i.test(slot.style) ? 0 : 4000)
        + (desired >= 400 && desired <= 500
          ? delta < 0 ? 1000 - delta : weight <= 500 ? delta : 2000 + delta
          : desired < 400
            ? delta <= 0 ? -delta : 1000 + delta
            : delta >= 0 ? delta : 1000 - delta);
      if (rank < bestRank) {
        matches.length = 0;
        bestRank = rank;
      } else if (rank !== bestRank || canvas) continue;
      matches.push({face, weight});
      if (canvas && rank === 0) break;
    }
    return matches;
  };
  const updateFontSetReady = (set, slots) => {
    let loading = false;
    let newest = slots.seenLoad;
    for (const face of slots.faces) {
      const font = requireFace(face);
      if (font.status === "loading") loading = true;
      if (font.loadSerial > newest && font.loadSerial !== slots.existingLoads.get(face))
        newest = font.loadSerial;
    }
    const started = newest !== slots.seenLoad;
    slots.seenLoad = newest;
    if (!loading) {
      if (slots.resolveReady) {
        const resolve = slots.resolveReady;
        slots.resolveReady = null;
        resolve(set);
      } else if (started) {
        /* A member started and settled between observations. No listener
           or additional promise had to keep the set alive during the load. */
        slots.ready = Promise.resolve(set);
      }
      return false;
    }
    if (!slots.resolveReady)
      slots.ready = new Promise(resolve => { slots.resolveReady = resolve; });
    if (!slots.watching) {
      /* One observer per interested set, independent of how often a page
         polls ready or removes/re-adds a still-pending face. */
      slots.watching = true;
      fontSettlement ??= new Promise(resolve => { notifyFontSettlement = resolve; });
      promiseThen(fontSettlement, () => {
        slots.watching = false;
        updateFontSetReady(set, slots);
      });
    }
    return true;
  };
  class FontFaceSet extends EventTarget {
    constructor(token) {
      if (token !== fontSetToken) throw new TypeError("Illegal constructor");
      super();
      const slots = { loading: null, loadingdone: null, loadingerror: null,
        faces: new Set(), existingLoads: createPrivateWeakMap(), seenLoad: 0,
        resolveReady: null, watching: false };
      fontSetSlots.set(this, slots);
      slots.ready = Promise.resolve(this);
    }
    get ready() {
      const slots = requireFontSet(this);
      updateFontSetReady(this, slots);
      return slots.ready;
    }
    get status() {
      return updateFontSetReady(this, requireFontSet(this)) ? "loading" : "loaded";
    }
    get size() { return requireFontSet(this).faces.size; }
    add(face) {
      const slots = requireFontSet(this), faces = slots.faces;
      const font = requireFace(face);
      if (!faces.has(face)) {
        if (faces.size >= 16)
          throw new DOMException("Font set limit exceeded", "QuotaExceededError");
        slots.existingLoads.set(face, font.status === "loading" ? 0 : font.loadSerial);
        faces.add(face);
      }
      updateFontSetReady(this, slots);
      return this;
    }
    delete(face) {
      const slots = requireFontSet(this);
      if (!slots.faces.has(face)) return false;
      updateFontSetReady(this, slots);
      slots.faces.delete(face);
      slots.existingLoads.delete(face);
      updateFontSetReady(this, slots);
      return true;
    }
    has(face) { return requireFontSet(this).faces.has(face); }
    clear() {
      const slots = requireFontSet(this);
      if (slots.faces.size) updateFontSetReady(this, slots);
      for (const face of slots.faces) slots.existingLoads.delete(face);
      slots.faces.clear();
      updateFontSetReady(this, slots);
    }
    check(font, text) {
      const faces = requireFontSet(this).faces;
      return matchingFaces(faces, parseFont(font))
        .every(match => requireFace(match.face).status === "loaded");
    }
    load(font) {
      let slots;
      try {
        slots = requireFontSet(this);
        font = parseFont(font);
      } catch (error) {
        return Promise.reject(error);
      }
      return Promise.all(matchingFaces(slots.faces, font).map(match => match.face.load()));
    }
    forEach(callback, thisArg) {
      const faces = requireFontSet(this).faces;
      if (typeof callback !== "function")
        throw new TypeError("callback is not a function");
      for (const face of faces) callback.call(thisArg, face, face, this);
    }
    values() { return requireFontSet(this).faces.values(); }
    entries() { return requireFontSet(this).faces.entries(); }
  }
  FontFaceSet.prototype.keys = FontFaceSet.prototype.values;
  FontFaceSet.prototype[Symbol.iterator] = FontFaceSet.prototype.values;
  for (const type of ["loading", "loadingdone", "loadingerror"])
    defineProperty(FontFaceSet.prototype, "on" + type, {
      configurable: true,
      enumerable: true,
      get() { return requireFontSet(this)[type]; },
      set(value) {
        requireFontSet(this)[type] = typeof value === "function" ? value : null;
      },
    });
  if (typeof DocumentInterface === "function")
    defineProperty(DocumentInterface.prototype, "fonts", {
      configurable: true,
      enumerable: true,
      get() {
        if (!(this instanceof DocumentInterface))
          throw new TypeError("Illegal invocation");
        let set = fontSets.get(this);
        if (!set) fontSets.set(this, (set = new FontFaceSet(fontSetToken)));
        return set;
      },
    });
  publish?.("__tilefinchCanvasAuthorFontMatch", (document, font) => {
    const set = fontSets.get(document);
    if (!set) return null;
    const best = matchingFaces(requireFontSet(set).faces, String(font), true)[0];
    return best && authorFont()
      ? { __proto__: null, face: requireFace(best.face).native, weight: best.weight } : null;
  });

  /* Event Timing's interface, for feature detection. Tilefinch records no
     event or first-input entries, so PerformanceObserver.supportedEntryTypes
     does not list them and no instance ever exists. */
  class PerformanceEventTiming extends PerformanceEntry {
    constructor() {
      throw new TypeError("Illegal constructor");
    }
  }
  const noEventTiming = () => {
    throw new TypeError("Illegal invocation");
  };
  for (const name of [
    "processingStart", "processingEnd", "cancelable", "target",
    "interactionId",
  ])
    defineProperty(PerformanceEventTiming.prototype, name, {
      configurable: true,
      enumerable: true,
      get: noEventTiming,
    });
  PerformanceEventTiming.prototype.toJSON = noEventTiming;
  for (const [constructor, tag] of [
    [FontFace, "FontFace"], [FontFaceSet, "FontFaceSet"],
    [PerformanceEventTiming, "PerformanceEventTiming"],
  ])
    defineProperty(constructor.prototype, Symbol.toStringTag, {
      configurable: true,
      value: tag,
    });
  globalThis.FontFace = FontFace;
  globalThis.FontFaceSet = FontFaceSet;
  globalThis.PerformanceEventTiming = PerformanceEventTiming;
})();

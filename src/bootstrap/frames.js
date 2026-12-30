/* Nested-frame WindowProxy machinery: per-frame window proxies, the
   same-origin frame evaluator (persistent global bindings with the child
   WindowProxy receiver, with top-level declarations shared across a frame's
   scripts), local srcdoc/blob/about:blank frame loads, frame window
   state driven by native navigation, and window message delivery.

   platform.js installs this module with its private helpers immediately
   after defining them and then deletes the installer, so author code never
   observes a privileged bridge on the global object. This module must be
   evaluated after dom.js and before platform.js. */
globalThis.__tilefinchInstallFrames = (support) => {
  /* Bound before author code runs: what this module converts, collects
     and throws with stays the realm's own when a page replaces the
     global. */
  const { String, Number, Map, Set, Error, TypeError, RangeError, Element,
    HTMLIFrameElement, URL, TextDecoder, queueMicrotask, WeakMap, Document,
    XMLDocument } = globalThis;
  let DOMException;
  __tilefinchRealmGlobal.__tilefinchTrustedEventShare.bindDOMException(
    (value) => { DOMException = value; });
  const trustedEvent =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.trustedEvent,
    newEvent =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.createBrowserEvent;
  const reflectDescriptor = Reflect.getOwnPropertyDescriptor,
    reflectDefine = Reflect.defineProperty,
    reflectDelete = Reflect.deleteProperty,
    reflectPrototype = Reflect.getPrototypeOf,
    reflectSetPrototype = Reflect.setPrototypeOf,
    FrameTypeError = TypeError;
  const documentOrigin = support.domShared.documentOrigin;
  const {
    wrap,
    encodeFrameMessage,
    decodeFrameMessage,
    postNativeFrameMessage,
    discardFrameKeyBytes,
    trustedStringLower,
    trustedCharCodeAt,
    trustedStringSlice,
    blobForURL,
    blobBytes,
    normalizePostMessageTarget,
    location,
    browserDispatch,
    domShared,
  } = support;
  const frameSandboxPolicy = (element) => {
      const value = element?.getAttribute?.("sandbox");
      if (value === null || value === undefined)
        return { present: false, scripts: true, sameOrigin: true };
      const raw = String(value);
      if (raw.length > 1024)
        return { present: true, scripts: false, sameOrigin: false };
      const text = trustedStringLower(raw);
      let scripts = false,
        sameOrigin = false,
        at = 0;
      const whitespace = (index) => {
        const code = trustedCharCodeAt(text, index);
        return code === 9 || code === 10 || code === 12 || code === 13 || code === 32;
      };
      while (at < text.length) {
        while (at < text.length && whitespace(at)) at++;
        const start = at;
        while (at < text.length && !whitespace(at)) at++;
        const token = trustedStringSlice(text, start, at);
        if (token === "allow-scripts") scripts = true;
        else if (token === "allow-same-origin") sameOrigin = true;
      }
      return {
        present: true,
        scripts,
        sameOrigin,
      };
    },
    frameScope = globalThis.__tilefinchFrameScope,
    bindFrameRealm = globalThis.__tilefinchBindFrameRealm,
    /* Remove the privileged native frame-binding bridges from globalThis
       immediately after capturing them. */
    _deletedFrameBridges = (
      reflectDelete(globalThis, "__tilefinchFrameScope"),
      reflectDelete(globalThis, "__tilefinchBindFrameRealm")
    ),
    /* A frame window's own Crypto (compat.js, which loads after this
       module and fills stopCryptoScope) names the scope of its pending
       derivations. They stop with its document (removed, navigated away or
       closed): rejected while its realm runs, else dropped. The scope then
       stays stopped (subtle-crypto.js) until observable is null for a
       native-managed realm that becomes active again. */
    stopFrameCrypto = (state, observable) =>
      domShared.stopCryptoScope?.(state.crypto, observable),
    frameWindows = new Map(),
    frameTargetName = (state, handle) =>
      state?.targetName ??
      String(wrap(handle)?.getAttribute?.("name") ?? ""),
    frameWindowLimit = 16,
    retireFrameWindow = (handle, state) => {
      state.active = false;
      state.loadGeneration++;
      state.scope.document = null;
      state.scope.location = null;
      stopFrameCrypto(state, false);
      frameScope(state.scope);
      frameWindows.delete(handle);
    },
    evictFrameWindow = () => {
      let candidate = null;
      for (const entry of frameWindows) {
        if (!entry[1].active && !entry[1].managed) {
          candidate = entry;
          break;
        }
        if (!entry[1].active && candidate === null) candidate = entry;
      }
      if (candidate === null) {
        for (const entry of frameWindows) {
          if (!entry[1].managed) {
            candidate = entry;
            break;
          }
        }
      }
      if (candidate === null) return;
      retireFrameWindow(candidate[0], candidate[1]);
    },
    initializeFrameRealm = (
      state,
      handle,
      proxy,
      frameDocument = null,
      frameLocation = null,
    ) => {
      const scope = frameScope();
      /* Publish ownership before any author-replaceable intrinsic runs so the
       * caller can retire a partially initialized realm on failure. */
      state.scope = scope;
      /* The native scope already inherits this page's global names
         (frame_realm_inherit_page_global). */
      scope.document = frameDocument ||
        globalThis.__tilefinchCreateFrameDocument(false);
      scope.location = frameLocation || frameParts().locationOf(handle, "about:blank");
      globalThis.__tilefinchBindFrameDocument(
        scope.document, scope.location, proxy);
      scope.crypto = state.crypto = globalThis.__tilefinchCreateWorkerCrypto();
      scope.window = proxy;
      scope.self = proxy;
      scope.globalThis = proxy;
      Object.defineProperty(scope, Symbol.toStringTag, {
        configurable: true,
        value: "Window",
      });
      scope.parent = globalThis;
      scope.top = globalThis;
      Object.defineProperty(scope, "opener", {
        configurable: true,
        enumerable: true,
        writable: true,
        value: null,
      });
      scope.frames = proxy;
      scope.length = 0;
      frameParts().bindViewport(scope, handle);
      /* The browsing context name: the container's name attribute until
         the child assigns its own. */
      Object.defineProperty(scope, "name", {
        configurable: true,
        enumerable: true,
        get() {
          return frameTargetName(state, handle);
        },
        set(value) {
          state.targetName = String(value);
          globalThis.__tilefinchChildNavigablesChanged?.(null);
        },
      });
      Object.defineProperty(scope, "frameElement", {
        configurable: true,
        enumerable: true,
        get() {
          const current = wrap(handle);
          return state.active && state.sameOrigin && current?.isConnected
            ? current
            : null;
        },
      });
      /* The realm's own eval is window.eval for the frame's scripts and
         for its parent alike: a child script's eval(source) is a direct
         eval, a parent's contentWindow.eval(source) an indirect one in the
         frame realm, with the proxy as top-level this. */
      bindFrameRealm(scope, proxy, handle);
      /* A WebIDL operation: named, length 1, not a constructor. */
      scope.postMessage = { postMessage(data, targetOrigin = "/") {
        const normalizedTarget = normalizePostMessageTarget(
          targetOrigin,
          documentOrigin(),
          arguments.length,
        );
        const current = wrap(handle);
        if (!state.active || !current?.isConnected) return;
        postNativeFrameMessage(handle, data, normalizedTarget);
      } }.postMessage;
      return scope;
    },
    replaceFrameRealm = (state, handle, proxy, documentValue, locationValue) => {
      const previous = state.scope;
      if (previous) {
        stopFrameCrypto(state, false);
        frameScope(previous);
        state.scope = null;
      }
      return initializeFrameRealm(
        state, handle, proxy, documentValue, locationValue);
    },
    adoptInitialFrameDocument = (state, proxy, documentValue, locationValue) => {
      state.scope.document = documentValue;
      state.scope.location = locationValue;
      globalThis.__tilefinchBindFrameDocument(
        documentValue, locationValue, proxy);
    };
  /* A frame whose content the page makes itself (srcdoc, a blob:, written
     or inserted markup) is loaded by the page's owner, which lays it out,
     draws it and runs its scripts in a realm of its own; this realm keeps a
     copy of the document for contentDocument. Without an owner (a realm on
     its own) the copy is all there is and its load event is sent here. */
  const { __tilefinchNavigateFrame: nativeNavigateFrame } = globalThis,
    FRAME_BLANK = 0, FRAME_ATTRIBUTES = 1, FRAME_DOCUMENT = 2,
    FRAME_GET = 3, FRAME_POST = 5, FRAME_SELF = -1,
    navigateFrame = (handle, kind, url = "", body, type = "", mute = false, again = false) =>
      nativeNavigateFrame(handle, kind, url, body, type, mute, again) === true,
    HTML_TYPE = "text/html;charset=utf-8",
    frameDocuments = new WeakMap(),
    fireLoad = (element, state) => {
      const generation = ++state.loadGeneration;
      queueMicrotask(() => {
        if (element.isConnected && state.loadGeneration === generation)
          browserDispatch(element, trustedEvent(newEvent("load")));
      });
    },
    keepFrameDocument = (doc, state, handle) => {
      frameDocuments.set(doc, { state, handle });
      state.scripted = false;
      state.writing = null;
      domShared.frameMutation ||= frameParts().mutation;
    },
    /* The frame whose current document `doc` is, if the page may reach it. */
    frameOf = (doc) => {
      const entry = doc === document ? undefined : frameDocuments.get(doc);
      return entry && entry.state.sameOrigin && entry.state.scope?.document === doc
        ? entry : undefined;
    };
  /* The half only a page with frames uses is the lazy frame-content.js. */
  const ensureFrameContent = globalThis.__tilefinchEnsureFrameContentBootstrap;
  let frameContent = null;
  const frameParts = () => {
    if (frameContent) return frameContent;
    ensureFrameContent();
    const create = globalThis.__tilefinchCreateFrameContent;
    delete globalThis.__tilefinchCreateFrameContent;
    return frameContent = create({
      Proxy, Math, URL, RangeError, DOMException, Symbol,
      queueMicrotask, parseFloat, wrap, location, frameOf, fireLoad, goFrame,
      domShared, mayGrow: __tilefinchMayGrow, global: globalThis,
      reload: (element) => loadLocalFrame(element, true, false),
      send: (handle, url, markup, mute) => navigateFrame(
        handle, FRAME_DOCUMENT, url, markup, HTML_TYPE, mute),
    });
  };
  {
    /* While the parser runs a script of this document, write() feeds the
       parser at its insertion point (written scripts run, in HTML's order);
       the native reports false when there is no insertion point. Without
       one, as in Chromium: an external script's write (an async, deferred
       or inserted src script; ad loaders) is ignored, and any other write
       (timer, event, callback) once the document is parsed first opens it,
       which replaces the page (see open()). A document already opened takes
       every write until close(). While the main document is still parsing,
       such a write is added at the end of the body instead: Chromium would
       abort the parse and blank the page. */
    const writtenMarkup = globalThis.__tilefinchSetInnerHTML,
      parserWrite = globalThis.__tilefinchParserWrite;
    delete globalThis.__tilefinchParserWrite;
    const documentWriteStates = new WeakMap(),
      stateFor = (receiver) => {
        if (!(receiver instanceof Document))
          throw new TypeError("Illegal invocation");
        let state = documentWriteStates.get(receiver);
        if (!state) {
          state = {
            buffer: "", pending: false, opened: false, fresh: false,
          };
          documentWriteStates.set(receiver, state);
        }
        return state;
      },
      flush = (receiver, state) => {
        state.pending = false;
        if (!state.buffer) return;
        const source = state.buffer;
        state.buffer = "";
        const target = receiver.body || receiver.documentElement;
        if (!target) return;
        /* The body element is kept, and takes the written one's attributes. */
        const tag = state.fresh && /<body\s[^>]*>/i.exec(source);
        state.fresh = false;
        if (tag) {
          const given = domShared.parseHTMLString(tag[0]).body.attributes;
          for (let at = 0; at < given.length; at++)
            receiver.body?.setAttribute(given[at].name, given[at].value);
        }
        const container = receiver.createDocumentFragment();
        /* The main document's scripts run as they are inserted, still the
           parser's to its policy: 'strict-dynamic' does not trust them. */
        if (receiver === document)
          writtenMarkup(container.__handle, source, "body", true);
        else {
          const holder = receiver.createElement("div");
          holder.innerHTML = source;
          while (holder.firstChild) container.appendChild(holder.firstChild);
        }
        target.appendChild(container);
      },
      reopen = (receiver, state) => {
        if (receiver === document && receiver.readyState === "loading") return;
        state.buffer = "";
        state.opened = true;
        state.fresh = true;
        receiver.body?.replaceChildren();
      };
    Object.defineProperties(Document.prototype, {
      write: {
        configurable: true,
        writable: true,
        value: function write(...parts) {
          const state = stateFor(this),
            addition = parts.map(String).join("");
          const frame = frameOf(this);
          if (frame) return frameParts().write(this, frame, addition);
          const written = this === document && parserWrite(addition);
          if (written === true) return domShared.adoptDeclaredShadows();
          if (!state.opened) {
            if (written === 0) return;
            reopen(this, state);
          }
          if (state.buffer.length + addition.length > 256 * 1024)
            throw new RangeError("document.write buffer exceeds bounded size");
          state.buffer += addition;
          if (!state.pending) {
            state.pending = true;
            queueMicrotask(() => flush(this, state));
          }
        },
      },
      writeln: {
        configurable: true,
        writable: true,
        value: function writeln(...parts) {
          this.write(...parts, "\n");
        },
      },
      close: {
        configurable: true,
        writable: true,
        value: function close() {
          const state = stateFor(this);
          const frame = frameOf(this);
          if (frame) return frameParts().close(this, frame);
          if (state.pending) flush(this, state);
          state.opened = false;
        },
      },
      /* Outside a parser-run script (no insertion point) Tilefinch's
         write() appends markup to the body rather than opening a new
         parser, so open() is shaped to match: the three-argument form is
         window.open; while the main document is still being parsed HTML
         ignores open() (its active-parser case) and so does this; an XML
         document throws; otherwise the reopened document starts empty:
         queued writes are dropped and the body's children removed, so the
         write()/close() that follow replace the page as they would in a
         browser. The head (and its styles) and listeners are kept. A
         frame's document is written as a whole and handed to the frame. */
      open: {
        configurable: true,
        writable: true,
        value: function open(...args) {
          if (args.length >= 3)
            return globalThis.open(args[0], args[1], args[2]);
          const state = stateFor(this);
          if (this instanceof XMLDocument ||
              (this.contentType && this.contentType !== "text/html"))
            throw new DOMException(
              "open() is not supported on XML documents",
              "InvalidStateError",
            );
          const frame = frameOf(this);
          if (frame) frameParts().open(this, frame);
          else reopen(this, state);
          return this;
        },
      },
    });
  }
  const goFrame = (element, url, kind = FRAME_GET, body = undefined, type = "",
    again = false) => {
      const handle = Number(element.__handle), state = frameWindows.get(handle);
      if (/^(?:blob:|about:blank$)/i.test(url)) {
        if (kind !== FRAME_POST) loadLocalFrame(element, true, false, url);
        return;
      }
      if (!navigateFrame(handle, kind, url, body, type, false, again)) {
        if (kind !== FRAME_POST) element.src = url;
        return;
      }
      if (!state) return;
      state.sent = true;
      state.localSource = state.localSrcdoc = null;
      state.loadGeneration++;
    },
    inFrame = domShared.inFrame = () => globalThis.parent !== globalThis;
  /* The element whose frame a link's or form's target names. */
  domShared.targetFrame = (name) => {
    if (!name || name[0] === "_") return null;
    const frames = document.querySelectorAll("iframe,frame");
    for (let at = 0; at < frames.length; at++)
      if (frames[at].getAttribute("name") === name) return frames[at];
    return null;
  };
  /* Follows a link or form into the frame its target names, or a frame's
     own form in place. False leaves it to the caller. */
  domShared.navigateTarget = (name, url, kind, body, type) => {
    const element = domShared.targetFrame(name);
    if (element) goFrame(element, url, kind, body, type);
    else if (kind === undefined || !inFrame() ||
        !/^(?:_self)?$/i.test(name || "")) return false;
    else navigateFrame(FRAME_SELF, kind, url, body, type);
    return true;
  };
  /* Ordinary reparenting disconnects and reconnects in one native move.
     The post-mutation connected bit alone cannot distinguish it from a
     state-preserving moveBefore. */
  domShared.discardMovedFrames = (handles) => {
    for (let i = 0; i < handles.length; i++) {
      const state = frameWindows.get(handles[i]);
      if (state && !state.managed) retireFrameWindow(handles[i], state);
    }
  };
  globalThis.__tilefinchFrameWindow = (handle) => {
    handle = Number(handle);
    let state = frameWindows.get(handle);
    const element = wrap(handle);
    if (state && !state.managed && !state.active && element?.isConnected) {
      retireFrameWindow(handle, state);
      state = null;
    }
    if (!state) {
      if (frameWindows.size >= frameWindowLimit) evictFrameWindow();
      try {
      const initialSandbox = frameSandboxPolicy(element),
        initialOpaque = initialSandbox.present && !initialSandbox.sameOrigin;
      state = {
        active: !!element?.isConnected,
        sameOrigin: !initialOpaque,
        opaqueOrigin: initialOpaque,
        managed: false,
        initialAboutBlank: true,
        targetName: null,
        loadGeneration: 0,
        scripted: false,
        writing: null,
        changed: false,
        syncing: false,
        pause: 0,
        localSource: null,
        localSrcdoc: null,
        localSandboxScripts: false,
        localSandboxSameOrigin: false,
        sent: false,
        proxy: null,
        foreign: null,
        scope: null,
        crypto: null,
      };
      let proxy;
      proxy = new Proxy(Object.create(null), {
        has(target, key) {
          if (key === "source" || key === "execute") return false;
          if (state.sameOrigin) return key in state.scope;
          return (
            key === "closed" ||
            key === "location" ||
            key === "window" ||
            key === "self" ||
            key === "frames" ||
            key === "frameElement" ||
            key === "postMessage" ||
            key === "parent" ||
            key === "top" ||
            key === "opener" ||
            key === "length"
          );
        },
        get(target, key) {
          if (key === "closed") return !state.active;
          if (key === "frameElement") {
            const current = wrap(handle);
            return state.active && state.sameOrigin && current?.isConnected
              ? current
              : null;
          }
          if ((key === "document" || key === "location") && !state.managed &&
              state.initialAboutBlank && state.localSource === null &&
              !loadingFrame && frameWindows.get(handle) === state) {
            const current = wrap(handle);
            if (current?.isConnected) loadLocalFrame(current, false, true);
          }
          if (key === "document" || key === "location")
            return state.sameOrigin
              ? key in state.scope
                ? state.scope[key]
                : globalThis[key]
              : key === "location"
              ? (state.foreign ??= frameParts().foreignLocation(handle)) : undefined;
          if (key === "eval")
            /* The sandboxed-scripts flag suppresses scripts owned by the
               child document; it does not hide Window.eval from a
               same-origin parent. Chromium exposes and permits this call
               for sandbox="allow-same-origin". Opaque-origin frames remain
               inaccessible through the same-origin gate below. */
            return !state.sameOrigin
              ? undefined
              : (frameScope(state.scope, true), state.scope.eval);
          if (!state.sameOrigin) {
            if (key === "window" || key === "self" || key === "frames")
              return proxy;
            if (
              key === "postMessage" ||
              key === "parent" ||
              key === "top" ||
              key === "opener" ||
              key === "length"
            )
              return state.scope[key];
            return undefined;
          }
          // Window/document identity and messaging do not require a full
          // set of ECMAScript intrinsics. Everything else, including identity,
          // observes the fully initialized original global before reading it.
          if (key !== "window" && key !== "self" && key !== "globalThis" &&
              key !== "parent" && key !== "top" && key !== "opener" &&
              key !== "frames" && key !== "length" && key !== "postMessage" &&
              key !== Symbol.toStringTag)
            frameScope(state.scope, true);
          if (key in state.scope) return state.scope[key];
          return state.sameOrigin ? globalThis[key] : undefined;
        },
        set(target, key, value) {
          if (key === "location") {
            frameParts().sendFrame(handle, value);
            return true;
          }
          if (!state.sameOrigin) return false;
          // The document adapter installs these host bindings without running
          // child script. Neither collides with a deferred ECMAScript global.
          if (key !== "getComputedStyle" && key !== "customElements")
            frameScope(state.scope, true);
          state.scope[key] = value;
          return true;
        },
        getOwnPropertyDescriptor(target, key) {
          if (!state.sameOrigin) throw new FrameTypeError("cross-origin frame");
          frameScope(state.scope, true);
          /* The page window's interface objects and members are the
             frame's own too (frame_scope_keys); they are the same objects. */
          const descriptor = reflectDescriptor(state.scope, key) ||
            (frameScope(state.scope, true, key)
              ? reflectDescriptor(globalThis, key)
              : undefined);
          return descriptor ? { ...descriptor, configurable: true } : undefined;
        },
        ownKeys(target) {
          if (!state.sameOrigin) throw new FrameTypeError("cross-origin frame");
          return frameScope(state.scope, true, true);
        },
        defineProperty(target, key, descriptor) {
          if (!state.sameOrigin) return false;
          frameScope(state.scope, true);
          return reflectDefine(state.scope, key, {
            ...descriptor,
            configurable: true,
          });
        },
        deleteProperty(target, key) {
          if (!state.sameOrigin) return false;
          frameScope(state.scope, true);
          return reflectDelete(state.scope, key);
        },
        getPrototypeOf(target) {
          if (!state.sameOrigin) throw new FrameTypeError("cross-origin frame");
          frameScope(state.scope, true);
          return reflectPrototype(state.scope);
        },
        setPrototypeOf(target, prototype) {
          if (!state.sameOrigin) return false;
          frameScope(state.scope, true);
          return reflectSetPrototype(state.scope, prototype);
        },
        preventExtensions(target) {
          return false;
        },
      });
      state.proxy = proxy;
      initializeFrameRealm(state, handle, proxy);
      keepFrameDocument(state.scope.document, state, handle);
      /* The frame element's slot outlives its wrapper while this names it. */
      __tilefinchKeepNodeHandle(handle);
      frameWindows.set(handle, state);
      } catch (error) {
        if (state?.scope) {
          stopFrameCrypto(state, false);
          frameScope(state.scope);
        }
        throw error;
      }
    } else if (!state.managed) state.active = !!element?.isConnected;
    return state.proxy;
  };
  /* `reading`: contentDocument was asked for, which loads nothing. */
  globalThis.__tilefinchLoadLocalFrame = (
    element, explicitNavigation = false, reading = false,
  ) => {
    if (element instanceof HTMLIFrameElement)
      loadLocalFrame(element, explicitNavigation, reading);
  };
  /* `to`: an address the frame is sent to instead of its attributes'. */
  let loadingFrame = false; // Making a window reads its document.
  const loadLocalFrame = (element, explicitNavigation, reading, to) => {
    const outer = loadingFrame;
    loadingFrame = true;
    try {
      loadFrameContent(element, explicitNavigation, reading, to);
    } finally { loadingFrame = outer; }
  };
  const loadFrameContent = (element, explicitNavigation, reading, to) => {
    if (!element.isConnected) return;
    const srcdoc = to === undefined ? element.getAttribute("srcdoc") : null,
      fallbackSource = to ?? (String.prototype.trim.call(
        element.getAttribute("src") || "") ? String(element.src || "") : ""),
      source = srcdoc === null ? fallbackSource : "",
      blob = blobForURL(source), blobAddress = source.startsWith("blob:"),
      local =
        srcdoc !== null ||
        source === "" ||
        source === "about:blank" ||
        blobAddress;
    const proxy = globalThis.__tilefinchFrameWindow(element.__handle),
      state = frameWindows.get(Number(element.__handle));
    /* What a frame was sent to is no longer what its attributes say. */
    if (state.sent && !explicitNavigation) return;
    state.sent = to !== undefined;
    if (!local || (blobAddress && !blob)) {
      /* A queued load of the blank document, or of the page's own markup,
         must not win over the address assigned after it. */
      if (state.localSource !== null && to === undefined && !blobAddress)
        navigateFrame(element.__handle, FRAME_ATTRIBUTES);
      state.localSource = null;
      state.localSrcdoc = null;
      state.loadGeneration++;
      return;
    }
    const sandboxPolicy = frameSandboxPolicy(element),
      normalizedSrcdoc = srcdoc === null ? null : String(srcdoc);
    if (!explicitNavigation &&
      state.localSource === source &&
      state.localSrcdoc === normalizedSrcdoc &&
      state.localSandboxScripts === sandboxPolicy.scripts &&
      state.localSandboxSameOrigin === sandboxPolicy.sameOrigin
    )
      return;
    state.managed = false;
    state.active = true;
    state.localSource = source;
    state.localSrcdoc = normalizedSrcdoc;
    state.localSandboxScripts = sandboxPolicy.scripts;
    state.localSandboxSameOrigin = sandboxPolicy.sameOrigin;
    state.opaqueOrigin = sandboxPolicy.present && !sandboxPolicy.sameOrigin;
    state.sameOrigin = !state.opaqueOrigin;
    /* A srcdoc document is never in quirks mode; native loads it so too. */
    const text = normalizedSrcdoc
        ? "<!doctype html>" + normalizedSrcdoc
        : blob ? new TextDecoder().decode(blobBytes(blob)) : "",
      frameDocument = text
        ? domShared.parseHTMLString(text)
        : globalThis.__tilefinchCreateFrameDocument(srcdoc !== null),
      handle = Number(element.__handle);
    const frameHref =
        srcdoc !== null ? "about:srcdoc" : source || "about:blank",
      frameLocation = frameParts().locationOf(handle, frameHref);
    if (state.initialAboutBlank && state.sameOrigin)
      adoptInitialFrameDocument(state, proxy, frameDocument, frameLocation);
    else
      replaceFrameRealm(state, handle, proxy, frameDocument, frameLocation);
    keepFrameDocument(frameDocument, state, handle);
    state.scripted = frameParts().runsScript(text);
    /* Connecting an iframe without a src merely materializes its initial
     * about:blank Document; it does not consume the first navigation which
     * is required to retain the initial Window global. */
    const initialMaterialization = !explicitNavigation &&
      normalizedSrcdoc === null &&
      (source === "" || source === "about:blank");
    if (!initialMaterialization)
      state.initialAboutBlank = false;
    /* What the page only reads is loading, or loaded, already, but for a
       blob:, which only this realm can hand over. A pending load event of
       its own stays pending. */
    if (reading && !blob && nativeNavigateFrame(0, FRAME_BLANK) !== null) return;
    if (blob
      ? navigateFrame(handle, FRAME_DOCUMENT, source, text,
          (String(blob.type) || "text/plain") + ";charset=utf-8")
      : text && navigateFrame(handle, FRAME_ATTRIBUTES)) {
      state.loadGeneration++;
      return;
    }
    navigateFrame(handle, FRAME_BLANK);
    fireLoad(element, state);
  };
  globalThis.__tilefinchSetFrameWindowState = (
    handle,
    active,
    sameOrigin,
    opaqueOrigin,
    committedURL = null,
    documentCommitted = false,
  ) => {
    handle = Number(handle);
    const proxy = globalThis.__tilefinchFrameWindow(handle),
      state = frameWindows.get(handle);
    state.active = !!active;
    state.managed = true;
    if (!state.active) {
      stopFrameCrypto(state, true);
      state.scope.document = null;
      state.scope.location = null;
      state.localSource = null;
      state.localSrcdoc = null;
      state.loadGeneration++;
      return proxy;
    }
    if (state.active && documentCommitted) {
      state.sameOrigin = !!sameOrigin;
      state.opaqueOrigin = !!opaqueOrigin;
    }
    if (state.active && documentCommitted && committedURL !== null) {
      try {
        if (state.sameOrigin) {
          const frameLocation = frameParts().locationOf(handle, String(committedURL));
          const frameDocument =
            globalThis.__tilefinchCreateFrameDocument(true);
          if (state.initialAboutBlank)
            adoptInitialFrameDocument(
              state, proxy, frameDocument, frameLocation);
          else
            replaceFrameRealm(
              state, handle, proxy, frameDocument, frameLocation);
        } else stopFrameCrypto(state, true);
        state.initialAboutBlank = false;
      } catch (_) {}
    } else if (committedURL !== null && state.sameOrigin &&
        !state.initialAboutBlank && state.scope.document) {
      /* Another fragment of the document that is there. */
      const past = (url) => url.replace(/#.*/s, "");
      committedURL = String(committedURL);
      if (committedURL.includes("#") &&
          past(committedURL) === past(String(state.scope.location)))
        adoptInitialFrameDocument(state, proxy, state.scope.document,
          frameParts().locationOf(handle, committedURL));
    }
    return proxy;
  };
  const runMessageTask = globalThis.__tilefinchRunTask,
    receiveMessage = (readData, origin, sourceHandle) =>
    runMessageTask(
      "window-message:source=" + String(sourceHandle),
      () => {
        const source =
          Number(sourceHandle) === -1
            ? globalThis
            : Number(sourceHandle) === -2
            ? null
            : Number(sourceHandle) === 0
            ? globalThis.parent
            : __tilefinchFrameWindow(Number(sourceHandle));
        /* HTML: a message that fails to deserialize fires messageerror
           (data null) instead; it never fails the receiving document. */
        let type = "message", data = null;
        try {
          data = readData();
        } catch (_) {
          type = "messageerror";
        }
        /* compat.js installs this private factory after frames.js has been
           initialized, but before any author task can deliver a message. */
        const event = trustedEvent(
          globalThis.__tilefinchCreateMessageEvent(
          type, data, String(origin), source, []));
        globalThis.__tilefinchDispatchWindowEventCheckpointed(event);
      },
    );
  globalThis.__tilefinchReceiveMessage = (wire, origin, sourceHandle) =>
    receiveMessage(() => decodeFrameMessage(wire), origin, sourceHandle);
  /* Native captures and removes this separate entry point during bootstrap.
     Hydration is synchronous: native erases its buffer on return, and only
     the reconstructed value can reach the public event machinery. */
  globalThis.__tilefinchReceiveKeyMessage = (wire, origin, sourceHandle, keys) => {
    let read;
    try {
      const data = decodeFrameMessage(wire, keys);
      read = () => data;
    } catch (error) {
      read = () => { throw error; };
    }
    return receiveMessage(read, origin, sourceHandle);
  };
  const { postMessage } = { postMessage(data, targetOrigin = "/") {
    const senderOrigin = documentOrigin(),
      normalizedTarget = normalizePostMessageTarget(
      targetOrigin,
      senderOrigin,
      arguments.length,
    ),
      encoded = encodeFrameMessage(data),
      keyed = typeof encoded !== "string";
    if (
      normalizedTarget !== "*" &&
      normalizedTarget !== "/" &&
      normalizedTarget !== String(senderOrigin)
    ) {
      if (keyed) discardFrameKeyBytes(encoded.keys, 0);
      return;
    }
    if (keyed) {
      const copied = decodeFrameMessage(encoded.wire, encoded.keys);
      /* The scheduler is installed after frames and its task entry point
         is protected before author script runs. Only the opaque clone
         survives until the scheduled task. */
      __tilefinchRealmGlobal.__tilefinchScheduleTask(
        () => receiveMessage(() => copied, senderOrigin, -1), 0);
      return;
    }
    __tilefinchRealmGlobal.__tilefinchScheduleTask(
      () =>
        __tilefinchReceiveMessage(
          encoded,
          senderOrigin,
          -1,
        ),
      0,
    );
  } };
  globalThis.postMessage = postMessage;
  /* Window child navigables (HTML: the document-tree child navigables).
     Every <iframe> and <frame> in this document's tree has a nested
     browsing context from the moment it is connected, whether or not
     Tilefinch ever loads it (display:none, sandboxed, past the child
     document budget, or never navigated from its initial about:blank):
     window.length counts them in tree order, and window[i] and
     window[name] (window.frames is window) answer the same WindowProxy
     contentWindow returns. A consent stub that looks for its locator frame
     by name therefore finds the one it inserted instead of inserting
     another forever.

     Counting reads native handles only. A WindowProxy (and the frame realm
     contentWindow already creates for it, at most 16 per page with the
     oldest inactive one evicted) is created when one is read, never per
     counted frame, so a page full of hidden frames costs no realms until
     a script asks for one. Indexed and named properties are own accessors
     of the global object kept in step with insertions, removals and
     renames (dom.js reports them; parser insertions are caught before each
     script runs), and every accessor reads the live tree. */
  const nativeFrameHandles = globalThis.__tilefinchFrameHandles,
    nativeDomVersion = globalThis.__tilefinchDomVersion,
    exposeNamed = globalThis.__tilefinchExposeNamedProperty,
    childFrameMemo = { task: 0, version: -1, handles: null },
    /* Within one task only script mutations change the tree, and each
       moves the DOM version; between tasks the parser may have run. */
    childFrameHandles = () => {
      const task = globalThis.__tilefinchActiveTaskSequence,
        version = nativeDomVersion();
      if (
        task !== 0 &&
        childFrameMemo.handles !== null &&
        childFrameMemo.task === task &&
        childFrameMemo.version === version
      )
        return childFrameMemo.handles;
      const handles = nativeFrameHandles();
      childFrameMemo.task = task;
      childFrameMemo.version = version;
      childFrameMemo.handles = handles;
      return handles;
    },
    childNavigableWindow = (handle) =>
      globalThis.__tilefinchFrameWindow(handle),
    namedChildNavigable = (name) => {
      const handles = childFrameHandles();
      for (let index = 0; index < handles.length; index++) {
        const handle = handles[index];
        if (frameTargetName(frameWindows.get(handle), handle) === name)
          return childNavigableWindow(handle);
      }
      return undefined;
    },
    retireNamed = globalThis.__tilefinchBindNamedChildNavigables(
      namedChildNavigable,
    ),
    indexGetters = [],
    indexGetter = (index) =>
      indexGetters[index] ||
      (indexGetters[index] = () => {
        const handles = childFrameHandles();
        return index < handles.length
          ? childNavigableWindow(handles[index])
          : undefined;
      }),
    frameNames = new Set();
  let indexedCount = 0, syncedHandles = null;
  const syncChildNavigables = (handles = childFrameHandles(), force = false) => {
    const count = handles.length;
    /* The task/DOM-version memo gives the same immutable handle list
       until the tree changes. A length read must not repeat all name
       lookups and allocate another set for that unchanged list. */
    if (!force && handles === syncedHandles) return count;
    for (let index = indexedCount; index < count; index++)
      reflectDefine(globalThis, String(index), {
        configurable: true,
        enumerable: true,
        get: indexGetter(index),
      });
    for (let index = count; index < indexedCount; index++) {
      const descriptor = reflectDescriptor(globalThis, String(index));
      if (descriptor?.get === indexGetters[index])
        reflectDelete(globalThis, String(index));
    }
    indexedCount = count;
    const present = new Set();
    for (let index = 0; index < count; index++) {
      const name = frameTargetName(frameWindows.get(handles[index]),
        handles[index]);
      if (!name || present.has(name)) continue;
      present.add(name);
      if (exposeNamed(name)) frameNames.add(name);
    }
    for (const name of frameNames)
      if (!present.has(name)) {
        frameNames.delete(name);
        retireNamed(name);
      }
    syncedHandles = handles;
    return count;
  };
  globalThis.__tilefinchChildNavigablesChanged = (renamed) => {
    /* Setting the name attribute renames the child browsing context. */
    if (renamed?.__handle !== undefined) {
      const state = frameWindows.get(Number(renamed.__handle));
      if (state) state.targetName = null;
    }
    for (const entry of frameWindows) {
      const state = entry[1];
      if (!wrap(entry[0])?.isConnected) {
        /* Invalidate pending load events immediately, but allow outstanding
           promises to report cancellation. Retire this bounded inactive
           realm on reconnection or eviction, never reuse its window. */
        if (state.active && !state.managed) {
          state.active = false;
          state.loadGeneration++;
        }
        stopFrameCrypto(state, true);
      } else if (state.active && state.sameOrigin) stopFrameCrypto(state, null);
    }
    /* A child Window.name assignment changes names without changing the
       DOM version, so notifications always force name synchronization. */
    syncChildNavigables(childFrameHandles(), true);
  };
  reflectDefine(globalThis, "length", reflectDescriptor({
    get length() {
      return syncChildNavigables();
    },
    set length(value) {
      reflectDefine(globalThis, "length", {
        configurable: true,
        enumerable: true,
        writable: true,
        value,
      });
    },
  }, "length"));
  domShared.scrollIntoView = (target, options) => {
    const dictionary = options && typeof options === "object" ? options : {},
      behavior = dictionary.behavior || "auto",
      block =
        options === false ? "end" : dictionary.block || "start",
      inline = dictionary.inline || "nearest",
      targetStyle = getComputedStyle(target),
      targetFont = parseFloat(targetStyle.fontSize) || 16,
      length = (style, name, font, reference) =>
        domShared.cssLengthPixels(style.getPropertyValue(name), font, reference) || 0,
      marginTop = length(targetStyle, "scroll-margin-top", targetFont),
      marginBottom = length(targetStyle, "scroll-margin-bottom", targetFont),
      marginLeft = length(targetStyle, "scroll-margin-left", targetFont),
      marginRight = length(targetStyle, "scroll-margin-right", targetFont);
    /* Both edges outside means the scrollport is already within a
       large target. With just one outside edge the target size selects
       which edge to align. */
    const nearest = (current, start, end) => {
      const before = start < current, after = end > current;
      if (before === after) return current;
      const large = end > start;
      return before !== large ? start : end;
    };
    /* Nothing outside a box fixed to the screen moves it. */
    let fixed = targetStyle.position === "fixed";
    const container = (node) => node.parentElement || node.getRootNode().host;
    for (const at of fixed ? [] : domShared.boundedAncestorPath(
      container(target), container)) {
      if (at === document.scrollingElement) continue;
      const style = getComputedStyle(at);
      if (fixed) break;
      fixed = style.position === "fixed";
      const scrollsX = ["auto", "scroll", "hidden"].includes(
          style.overflowX,
        ),
        scrollsY = ["auto", "scroll", "hidden"].includes(style.overflowY);
      if (!scrollsX && !scrollsY)
        continue;
      const targetRect = target.getBoundingClientRect(),
        containerRect = at.getBoundingClientRect(),
        containerFont = parseFloat(style.fontSize) || 16,
        paddingTop = length(style, "scroll-padding-top", containerFont,
                            containerRect.height),
        paddingBottom = length(style, "scroll-padding-bottom",
                               containerFont, containerRect.height),
        paddingLeft = length(style, "scroll-padding-left", containerFont,
                             containerRect.width),
        paddingRight = length(style, "scroll-padding-right", containerFont,
                              containerRect.width),
        start =
          at.scrollTop +
          targetRect.top -
          containerRect.top -
          paddingTop -
          marginTop,
        end =
          at.scrollTop +
          targetRect.bottom -
          containerRect.bottom +
          paddingBottom +
          marginBottom,
        startX =
          at.scrollLeft +
          targetRect.left -
          containerRect.left -
          paddingLeft -
          marginLeft,
        endX =
          at.scrollLeft +
          targetRect.right -
          containerRect.right +
          paddingRight +
          marginRight;
      let top = at.scrollTop,
        left = at.scrollLeft;
      if (block === "end") top = end;
      else if (block === "center") top = (start + end) / 2;
      else if (block === "start") top = start;
      else if (block === "nearest")
        top = nearest(at.scrollTop, start, end);
      if (inline === "end") left = endX;
      else if (inline === "center") left = (startX + endX) / 2;
      else if (inline === "start") left = startX;
      else if (inline === "nearest")
        left = nearest(at.scrollLeft, startX, endX);
      at.scrollTo({
        left: scrollsX ? left : at.scrollLeft,
        top: scrollsY ? top : at.scrollTop,
        behavior,
      });
    }
    const root = document.scrollingElement;
    if (!fixed && root && typeof __tilefinchRealmGlobal.scrollTo === "function") {
      const rootStyle = getComputedStyle(root),
        rect = target.getBoundingClientRect(),
        rootFont = parseFloat(rootStyle.fontSize) || 16,
        paddingTop = length(rootStyle, "scroll-padding-top", rootFont,
                            Number(__tilefinchRealmGlobal.innerHeight) || 0),
        paddingBottom = length(rootStyle, "scroll-padding-bottom", rootFont,
                               Number(__tilefinchRealmGlobal.innerHeight) || 0),
        viewportHeight =
          Number(__tilefinchRealmGlobal.innerHeight) ||
          Number(__tilefinchRealmGlobal.visualViewport?.height) ||
          0,
        start = __tilefinchRealmGlobal.scrollY + rect.top - paddingTop - marginTop,
        end =
          __tilefinchRealmGlobal.scrollY +
          rect.bottom -
          viewportHeight +
          paddingBottom +
          marginBottom;
      let top = start;
      if (block === "end") top = end;
      else if (block === "center") top = (start + end) / 2;
      else if (block === "nearest")
        top = nearest(__tilefinchRealmGlobal.scrollY, start, end);
      __tilefinchRealmGlobal.scrollTo({ top, behavior });
    }
  };
  syncChildNavigables();
  return Object.freeze({
    frameWindowCount: () => frameWindows.size,
  });
};

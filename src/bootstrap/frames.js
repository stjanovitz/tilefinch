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
    HTMLIFrameElement, URL, TextDecoder, queueMicrotask } = globalThis;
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
      scope.location = frameLocation || {
        href: "about:blank",
        protocol: "about:",
        origin: location.origin,
      };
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
        configurable: false,
        enumerable: true,
        writable: false,
        value: null,
      });
      scope.frames = proxy;
      scope.length = 0;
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
      __tilefinchBindFrameRealm(scope, proxy, handle);
      /* A WebIDL operation: named, length 1, not a constructor. */
      scope.postMessage = { postMessage(data, targetOrigin = "/") {
        const normalizedTarget = normalizePostMessageTarget(
          targetOrigin,
          location.origin,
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
        localSource: null,
        localSrcdoc: null,
        localSandboxScripts: false,
        localSandboxSameOrigin: false,
        proxy: null,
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
          if (key === "document" || key === "location")
            return state.sameOrigin
              ? key in state.scope
                ? state.scope[key]
                : globalThis[key]
              : undefined;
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
  globalThis.__tilefinchLoadLocalFrame = (element, explicitNavigation = false) => {
    if (element instanceof HTMLIFrameElement)
      loadLocalFrame(element, explicitNavigation);
  };
  const loadLocalFrame = (element, explicitNavigation) => {
    if (!element.isConnected) return;
    const srcdoc = element.getAttribute("srcdoc"),
      fallbackSource = String(element.src || ""),
      source = srcdoc === null ? fallbackSource : "",
      blob = blobForURL(source),
      local =
        srcdoc !== null ||
        source === "" ||
        source === "about:blank" ||
        source.startsWith("blob:");
    const proxy = globalThis.__tilefinchFrameWindow(element.__handle),
      state = frameWindows.get(Number(element.__handle));
    if (!local || (source.startsWith("blob:") && !blob)) {
      /* A queued initial about:blank load must not win a race with a
         synchronous navigation assigned before its microtask runs. */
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
    state.localSource = source;
    state.localSrcdoc = normalizedSrcdoc;
    state.localSandboxScripts = sandboxPolicy.scripts;
    state.localSandboxSameOrigin = sandboxPolicy.sameOrigin;
    state.opaqueOrigin = sandboxPolicy.present && !sandboxPolicy.sameOrigin;
    state.sameOrigin = !state.opaqueOrigin;
    const text =
        normalizedSrcdoc !== null ? normalizedSrcdoc
        : blob ? new TextDecoder().decode(blobBytes(blob)) : "",
      standards = /^\s*<!doctype\s+html(?:\s|>)/i.test(text),
      frameDocument = text
        ? domShared.parseHTMLString(text)
        : globalThis.__tilefinchCreateFrameDocument(standards),
      generation = ++state.loadGeneration;
    const frameHref =
        srcdoc !== null ? "about:srcdoc" : source || "about:blank",
      protocolMatch = frameHref.match(/^([A-Za-z][A-Za-z0-9+.-]*:)/);
    const frameLocation = {
      href: frameHref,
      protocol: protocolMatch ? protocolMatch[1].toLowerCase() : "",
      origin: state.opaqueOrigin ? "null" : location.origin,
    };
    if (state.initialAboutBlank && state.sameOrigin)
      adoptInitialFrameDocument(state, proxy, frameDocument, frameLocation);
    else
      replaceFrameRealm(state, Number(element.__handle), proxy,
        frameDocument, frameLocation);
    /* Connecting an iframe without a src merely materializes its initial
     * about:blank Document; it does not consume the first navigation which
     * is required to retain the initial Window global. */
    const initialMaterialization = !explicitNavigation &&
      normalizedSrcdoc === null &&
      (source === "" || source === "about:blank");
    if (!initialMaterialization)
      state.initialAboutBlank = false;
    queueMicrotask(() => {
      if (element.isConnected && state.loadGeneration === generation)
        browserDispatch(element, trustedEvent(newEvent("load")));
    });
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
        const parsed = new URL(String(committedURL), location.href);
        const frameLocation = {
          href: parsed.href,
          protocol: parsed.protocol,
          origin: state.opaqueOrigin ? "null" : parsed.origin,
          host: parsed.host,
          hostname: parsed.hostname,
          port: parsed.port,
          pathname: parsed.pathname,
          search: parsed.search,
          hash: parsed.hash,
        };
        if (state.sameOrigin) {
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
    const senderOrigin = location.origin,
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
          location.origin,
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
  syncChildNavigables();
  return Object.freeze({
    frameWindowCount: () => frameWindows.size,
  });
};

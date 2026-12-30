(() => {
  const nativeOwnKeys = Reflect.ownKeys,
    ownPropertyNames = Object.getOwnPropertyNames,
    ownPropertyDescriptors = Object.getOwnPropertyDescriptors,
    deleteProperty = Reflect.deleteProperty,
    getDescriptor = Object.getOwnPropertyDescriptor,
    defineProperty = Object.defineProperty,
    freeze = Object.freeze;
  //#if TEST_PROBES
  /* Set by the host for host and validation realms only; the probes it
     enabled are published by now. */
  deleteProperty(globalThis, "__tilefinchTestProbes");
  //#endif
  /* The ensure natives of the lazy modules whose eager consumer loads
     them itself (all but traversal hand it a factory on the global): every
     consumer captured its own while the bootstrap ran. A page that could
     call one would choose when the module loads, and could replace a
     factory it parked on a name the page created first, which stays
     shared, before the consumer reads it (see Interface snapshot in
     docs/engineering/JS_RUNTIME.md). */
  /* The constructors EventSource, FileReader and WebGPU's modules publish
     (below), for the table a Worker reads shared names from: loaded on
     the first read through these, never through a page's global. */
  const lateEnsure = { __proto__: null,
      EventSource: globalThis.__tilefinchEnsureEventSourceBootstrap,
      FileReader: globalThis.__tilefinchEnsureFileReaderBootstrap,
      WebSocket: globalThis.__tilefinchEnsureWebSocketBootstrap,
      GPU: globalThis.__tilefinchEnsureGPUBootstrap,
      WGSLLanguageFeatures: globalThis.__tilefinchEnsureGPUBootstrap },
    late = { __proto__: null };
  for (const name of ["Shadow", "Documents", "Forms", "Traversal", "Rule",
    "FrameClone", "Geometry", "Validation", "DetachedDocuments",
    "DOMAttributes", "SubtleCrypto", "Multiplayer", "GPU", "EventSource",
    "FileReader", "Navigation", "WebSocket", "Range", "FrameContent",
    "StyleValues"])
    deleteProperty(globalThis, "__tilefinchEnsure" + name + "Bootstrap");
  /* Every bootstrap module captured the trusted-event share (dom.js); the
     lazy modules get its event creator, brand check and interfaces from
     the globals published below. */
  const createEvent =
      globalThis.__tilefinchTrustedEventShare.createBrowserEvent,
    isEvent = globalThis.__tilefinchTrustedEventShare.isEvent,
    eventInterfaces = globalThis.__tilefinchTrustedEventShare.interfaces();
  deleteProperty(globalThis, "__tilefinchTrustedEventShare");
  const markNative = globalThis.__tilefinchMarkNativeFunction,
    markInterface = (constructor) => {
      if (typeof constructor !== "function") return;
      markNative(constructor);
      const prototype = constructor.prototype;
      if (!prototype) return;
      for (const key of nativeOwnKeys(prototype)) {
        const descriptor = getDescriptor(prototype, key);
        if (!descriptor) continue;
        markNative(descriptor.value);
        markNative(descriptor.get);
        markNative(descriptor.set);
      }
    };
  /* Lazy trusted modules run after author code can replace standard globals.
     Preserve only the narrow intrinsic operation they need rather than
     freezing the page-visible WeakMap constructor.  In particular, Worker
     must not invoke an author constructor while its temporary native compiler
     bridge exists. */
  const NativeWeakMap = WeakMap,
    privateWeakMapGet = Function.call.bind(WeakMap.prototype.get),
    privateWeakMapSet = Function.call.bind(WeakMap.prototype.set),
    privateWeakMapDelete = Function.call.bind(WeakMap.prototype.delete),
    createPrivateWeakMap = () => {
      const map = new NativeWeakMap();
      return freeze({
        get: (key) => privateWeakMapGet(map, key),
        set: (key, value) => {
          privateWeakMapSet(map, key, value);
          return value;
        },
        delete: (key) => privateWeakMapDelete(map, key),
      });
    };
  markNative(createPrivateWeakMap);
  defineProperty(globalThis, "__tilefinchCreatePrivateWeakMap", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: createPrivateWeakMap,
  });
  /* Lazy modules mark some of the events they build trusted, so they must
     not build them with whatever constructor the page left at
     globalThis.Event. A page that calls this gets an ordinary untrusted
     event. */
  markNative(createEvent);
  defineProperty(globalThis, "__tilefinchCreateEvent", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: createEvent,
  });
  /* A page that calls it learns only whether a value is a real Event. */
  markNative(isEvent);
  defineProperty(globalThis, "__tilefinchIsEvent", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: isEvent,
  });
  /* The interfaces lazy modules extend or construct, keyed by global
     name: compat.js's event interfaces (Event, EventTarget and the Event
     subclasses it defines), captured before author code, and DOMException
     and PerformanceEntry, captured here, still before author code. Lazy
     modules evaluate after the page may have replaced those globals, so
     they take these instead (`const { Event, EventTarget } =
     __tilefinchEventInterfaces`). Every entry is the object the page
     itself received at that global, so the table grants a page nothing it
     lacked. Navigator, Document and the element interfaces are those whose
     prototypes lazy modules add members to; the native lazy-module
     triggers find those prototypes here too (js_runtime_bootstrap.c). The
     other names in the loop below are the eagerly defined globals a Worker
     shares with its owner (worker.js): the worker reads these instead of
     whatever the owner page left at the global. The loop reads
     descriptors, so it never starts a lazy module. addListener and
     removeListener are EventTarget's own methods as call-bound functions
     (`addListener(target, type, f)`): event handler attributes and the
     browser's own listeners register through them, never through a
     page's patched EventTarget.prototype method, as in browsers; dispatch
     is dispatchEvent the same way. The ECMAScript and platform
     constructors after console are those lazy modules build errors,
     promises, collections and platform objects with: a lazy module
     destructures the ones it names, so its `new TypeError(...)` is the
     realm's whatever the page left at the global. defineProperty, apply,
     promiseThen and promiseReject are Object.defineProperty, Reflect.apply,
     Promise.prototype.then (call-bound) and Promise.reject as they were
     before author code ran; lazy modules publish their factories and
     private hooks through defineProperty. getOwnPropertyDescriptor, ownKeys
     (the realm's own, not the reflection filter installed below), construct,
     freeze and push (Array.prototype.push, call-bound: `push(array, value)`)
     are the same: what a lazy module calls while it loads must not be a
     page's patch, which would run page code inside the module's marking
     window (js_runtime_platform_window_open). */
  const captured = {
      __proto__: null,
      ...eventInterfaces,
      DOMException: globalThis.DOMException,
      PerformanceEntry: globalThis.PerformanceEntry,
    },
    eventTargetPrototype = eventInterfaces.EventTarget.prototype;
  for (const name of [
    "Navigator", "Document", "Node", "Element", "HTMLElement",
    "HTMLCanvasElement", "ShadowRoot", "StorageManager",
    "AbortController", "AbortSignal", "BroadcastChannel", "Crypto",
    "CustomEvent", "DOMRect", "File", "FileList", "FormData",
    "MessageChannel", "MessagePort", "NavigatorUAData",
    "NetworkInformation", "PerformanceMark", "PerformanceMeasure",
    "PerformanceObserverEntryList", "PerformanceResourceTiming",
    "PermissionStatus", "Permissions", "SubtleCrypto",
    "XMLHttpRequest",
    "XMLHttpRequestEventTarget", "XMLHttpRequestUpload", "console",
    "Error", "TypeError", "RangeError", "SyntaxError", "Promise", "Map",
    "Set", "WeakMap", "WeakSet", "WeakRef", "Proxy", "Array", "ArrayBuffer",
    "Uint8Array", "Uint8ClampedArray", "Int32Array", "Uint32Array",
    "Float32Array", "Float64Array", "Date", "RegExp", "URL", "Headers",
    "Request", "Response", "Blob", "TextEncoder", "TextDecoder",
    "URLSearchParams",
  ]) {
    const value = getDescriptor(globalThis, name)?.value;
    if (value !== undefined) captured[name] = value;
  }
  /* A load through one of these leaves a global the page deleted before
     the first read deleted; a failed load reads undefined. */
  for (const name in lateEnsure)
    defineProperty(captured, name, {
      __proto__: null, enumerable: true,
      get() {
        if (late[name] === undefined) {
          const ensure = lateEnsure[name], gone = { __proto__: null };
          let count = 0;
          for (const other in lateEnsure)
            if (lateEnsure[other] === ensure && !getDescriptor(globalThis, other))
              gone[count++] = other;
          try { ensure(); } catch (_) {}
          while (count) deleteProperty(globalThis, gone[--count]);
        }
        return late[name];
      },
    });
  captured.addListener = Function.call.bind(
    eventTargetPrototype.addEventListener);
  captured.removeListener = Function.call.bind(
    eventTargetPrototype.removeEventListener);
  captured.dispatch = Function.call.bind(eventTargetPrototype.dispatchEvent);
  captured.defineProperty = defineProperty;
  const nativeApply = Reflect.apply,
    stringStartsWith = String.prototype.startsWith;
  /* Native bridge entry points are implementation slots, not Web globals.
     Keep them out of author-visible global inventories both through
     Reflect.ownKeys and through captured.ownKeys so author code reading
     __tilefinchEventInterfaces.ownKeys cannot bypass the filter. */
  const authorGlobalKeys = (keys) => {
      const visible = [];
      for (let i = 0; i < keys.length; i++) {
        const key = keys[i];
        if (typeof key !== "string"
            || !nativeApply(stringStartsWith, key, ["__tilefinch"]))
          visible[visible.length] = key;
      }
      return visible;
    },
    reflectedOwnKeys = function ownKeys(target) {
      const keys = nativeOwnKeys(target);
      return target === globalThis ? authorGlobalKeys(keys) : keys;
    };
  captured.getOwnPropertyDescriptor = getDescriptor;
  captured.ownKeys = reflectedOwnKeys;
  captured.construct = Reflect.construct;
  captured.freeze = freeze;
  captured.push = Function.call.bind(Array.prototype.push);
  captured.shift = Function.call.bind(Array.prototype.shift);
  captured.unshift = Function.call.bind(Array.prototype.unshift);
  captured.splice = Function.call.bind(Array.prototype.splice);
  captured.u8Set = Function.call.bind(Uint8Array.prototype.set);
  captured.u8Subarray = Function.call.bind(Uint8Array.prototype.subarray);
  captured.u8Slice = Function.call.bind(Uint8Array.prototype.slice);
  captured.regExpTest = Function.call.bind(RegExp.prototype.test);
  captured.stringSplit = Function.call.bind(String.prototype.split);
  captured.mathMin = Math.min;
  captured.mathTrunc = Math.trunc;
  captured.mathFloor = Math.floor;
  captured.mathRound = Math.round;
  captured.mathAbs = Math.abs;
  captured.typedArrayTag = Function.call.bind(
    getDescriptor(
      Object.getPrototypeOf(Uint8ClampedArray.prototype),
      Symbol.toStringTag,
    ).get,
  );
  captured.isInteger = Number.isInteger;
  captured.isFinite = Number.isFinite;
  captured.objectIs = Object.is;
  captured.String = String;
  captured.Number = Number;
  captured.Object = Object;
  captured.Math = Math;
  captured.queueMicrotask = globalThis.queueMicrotask;
  /* AbortController's own abort() and signal getter, and AbortSignal's
     reason getter, call-bound: worker.js ends a worker's lifetime signal
     with these, never with a page's patch of them. */
  const controllerPrototype = globalThis.AbortController.prototype;
  captured.abortController = Function.call.bind(controllerPrototype.abort);
  captured.fetch = globalThis.fetch;
  captured.setTimeout = globalThis.setTimeout;
  const setFontRules = globalThis.__tilefinchSetFontRules;
  deleteProperty(globalThis, "__tilefinchSetFontRules");
  const createElement = document.createElement;
  const nativeWebglRender = globalThis.__tilefinchWebGLRender;
  const nativeWebglPremultiply = globalThis.__tilefinchWebGLPremultiplyUpload;
  const nativeWebglDrawingLimits = globalThis.__tilefinchWebGLDrawingLimits;
  const isLibraryProfile = Boolean(globalThis.__tilefinchPlatformProfile);
  deleteProperty(globalThis, "__tilefinchWebGLPremultiplyUpload");
  deleteProperty(globalThis, "__tilefinchWebGLDrawingLimits");
  deleteProperty(globalThis, "__tilefinchPlatformProfile");
  const bitmapFinalization = typeof FinalizationRegistry === "function" ? {
    __proto__: null,
    FinalizationRegistry,
    registerFinalizer: Function.call.bind(FinalizationRegistry.prototype.register),
    unregisterFinalizer: Function.call.bind(FinalizationRegistry.prototype.unregister),
  } : null;
  captured.controllerSignal = Function.call.bind(
    getDescriptor(controllerPrototype, "signal").get);
  captured.signalReason = Function.call.bind(
    getDescriptor(globalThis.AbortSignal.prototype, "reason").get);
  captured.apply = Reflect.apply;
  captured.promiseThen = Function.call.bind(Promise.prototype.then);
  captured.promiseReject = Promise.reject.bind(Promise);
  captured.setForEach = Function.call.bind(Set.prototype.forEach);
  captured.setClear = Function.call.bind(Set.prototype.clear);
  captured.setDelete = Function.call.bind(Set.prototype.delete);
  captured.setHas = Function.call.bind(Set.prototype.has);
  captured.setAdd = Function.call.bind(Set.prototype.add);
  captured.setSize = Function.call.bind(getDescriptor(Set.prototype, "size").get);
  captured.weakRefDeref = Function.call.bind(WeakRef.prototype.deref);
  captured.arrayIndexOf = Function.call.bind(Array.prototype.indexOf);
  captured.nodeCompareDocumentPosition = Function.call.bind(
    globalThis.Node.prototype.compareDocumentPosition);
  captured.nodeContains = Function.call.bind(globalThis.Node.prototype.contains);
  /* The private hooks lazy modules publish for eager modules and native
     code to call by name, reserved before author code as getters: a page
     can neither define one before its module loads (so its function is
     never called in the module's place) nor set or replace one. A module
     sets its own feature's hooks through the publisher claimHooks() gives
     it as its first statement: the host hands each load one claim
     (__tilefinchLazyLoading), so page code that runs while the module
     loads gets none, and a publisher works only while its load lasts.
     The indices are the host's LazyBootstrapFeature values. A hook with a
     sink is no global: its publisher hands it to the eager module's setter,
     captured here (dom.js's for the traversal module's NodeIterator
     hooks), so a page can neither call the setter nor read the hooks. */
  const lazyLoading = globalThis.__tilefinchLazyLoading,
    sinks = { __proto__: null,
      __tilefinchCanvasUploads: (value) => { canvasUploads = value; },
      __tilefinchNodeIteratorHooks: globalThis.__tilefinchSetNodeIteratorHooks,
      __tilefinchIndexedDBKeySizeReader: globalThis.__tilefinchSetIndexedDBKeySizeReader,
      __tilefinchDOMAttributesFactory: globalThis.__tilefinchSetDOMAttributesFactory,
      __tilefinchNavigationFactory: globalThis.__tilefinchSetNavigationFactory,
      __tilefinchLocaleFormat: globalThis.__tilefinchSetLocaleFormat,
      __tilefinchEventSourceInterface: (value) => { late.EventSource = value; },
      __tilefinchFileReaderInterface: (value) => { late.FileReader = value; },
      __tilefinchWebSocketInterface: (value) => { late.WebSocket = value; },
      __tilefinchGPUHooks: ((setGPUHooks) => (hooks) => {
        setGPUHooks(hooks);
        late.GPU = hooks.GPU;
        late.WGSLLanguageFeatures = hooks.WGSLLanguageFeatures;
      })(globalThis.__tilefinchSetGPUHooks) };
  let canvasUploads;
  deleteProperty(globalThis, "__tilefinchLazyLoading");
  deleteProperty(globalThis, "__tilefinchSetNodeIteratorHooks");
  deleteProperty(globalThis, "__tilefinchSetDOMAttributesFactory");
  deleteProperty(globalThis, "__tilefinchSetNavigationFactory");
  deleteProperty(globalThis, "__tilefinchSetIndexedDBKeySizeReader");
  deleteProperty(globalThis, "__tilefinchSetGPUHooks");
  deleteProperty(globalThis, "__tilefinchSetLocaleFormat");
  if (typeof lazyLoading === "function") {
    const hooks = { __proto__: null }, owner = { __proto__: null },
      features = [
        [0, "CanvasAttributeChanged", "CanvasConnected", "CanvasDimension",
          "CanvasReadbackState", "CanvasUploads", "FlushCanvasSurfaces", "SetCanvasDimension"],
        [1, "AbortIndexedDBForWorker", "IndexedDBKeySizeReader"],
        [2, "MotionRecheck", "TransitionSettled", "TransitionsDirty",
          "WatchTransitions"],
        [5, "CreateWebGLContext", "FlushWebGLSurfaces", "WebGLConnected",
          "WebGLMethods", "WebGLReadback", "WebGLResize"],
        [7, "CloneWasmModule"],
        [8, "CanvasAuthorFontMatch"],
        [9, "LocaleFormat"],
        [11, "NodeIteratorHooks"],
        [16, "MediaStreamInterface"],
        [19, "WebGLInterfaces"],
        [23, "DOMAttributesFactory"],
        [25, "DeliverEventSource", "EventSourceInterface"],
        [26, "AbortFileReaderForWorker", "FileReaderInterface"],
        [27, "DeliverMultiplayer"],
        [28, "GPUHooks"],
        [29, "NavigationFactory"],
        [30, "DeliverWebSocket", "CloseWebSocketForWorker",
          "WebSocketInterface"],
      ];
    for (let group = 0; group < features.length; group++)
      for (let at = 1; at < features[group].length; at++) {
        const name = "__tilefinch" + features[group][at];
        if (getDescriptor(globalThis, name)) continue;
        owner[name] = features[group][0];
        if (sinks[name]) continue;
        defineProperty(globalThis, name, {
          __proto__: null, configurable: false, enumerable: false,
          get: () => hooks[name], set() {},
        });
      }
    captured.claimHooks = () => {
      const feature = lazyLoading();
      if (feature < 0) return null;
      const publish = (name, value) => {
        if (owner[name] === feature && hooks[name] === undefined
            && lazyLoading(feature)) {
          hooks[name] = value;
          sinks[name]?.(value);
        }
      };
      /* WebGL gets the private bitmap reader once, during its load. Do not
         publish a page-callable hook that exposes a bitmap's live storage. */
      if (feature === 5) {
        defineProperty(publish, "canvasUploads", { __proto__: null, value: canvasUploads });
        defineProperty(publish, "webglRender", { __proto__: null, value: nativeWebglRender });
        defineProperty(publish, "webglPremultiply", { __proto__: null, value: nativeWebglPremultiply });
        if (nativeWebglDrawingLimits)
          defineProperty(publish, "webglDrawingLimits", { __proto__: null, value: nativeWebglDrawingLimits });
        if (isLibraryProfile)
          defineProperty(publish, "libraryMode", { __proto__: null, value: true });
      }
      if (feature === 8 && setFontRules)
        defineProperty(publish, "setFontRules", { __proto__: null, value: setFontRules });
      if (feature === 16 && isLibraryProfile)
        defineProperty(publish, "libraryMode", { __proto__: null, value: true });
      if (feature === 0)
        defineProperty(publish, "createElement", { __proto__: null, value: createElement });
      if (feature === 0 && bitmapFinalization)
        defineProperty(publish, "bitmapFinalization", { __proto__: null, value: bitmapFinalization });
      return publish;
    };
  }
  /* Reuse the frozen, null-prototype Safe* collection subclasses built by
     cssom.js before author code ran (zero duplicate prototypes/shapes).
     Exposed non-enumerably on __tilefinchEventInterfaces so Object.keys() and
     globalThis stay untouched. */
  const primordials = globalThis.__tilefinchSafeCollections;
  deleteProperty(globalThis, "__tilefinchSafeCollections");
  if (primordials)
    defineProperty(captured, "primordials", { __proto__: null, value: primordials });
  defineProperty(globalThis, "__tilefinchEventInterfaces", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: freeze(captured),
  });
  for (const name of [
    "Blob", "DOMImplementation", "MutationObserver", "Navigator", "NavigatorUAData",
    "UserActivation",
    "PluginArray", "MimeTypeArray", "Plugin", "MimeType", "Clipboard",
    "Performance", "PerformanceObserver", "VisibilityStateEntry",
    "Screen", "ScreenOrientation",
    "TrustedHTML", "TrustedScript", "TrustedScriptURL",
    "TrustedTypePolicy", "TrustedTypePolicyFactory",
  ])
    markInterface(globalThis[name]);
  for (const [owner, names] of [
    [globalThis.URL, ["createObjectURL", "revokeObjectURL"]],
    [globalThis.crypto, ["getRandomValues", "randomUUID"]],
    [globalThis.history, ["pushState", "replaceState"]],
    [globalThis.performance, [
      "clearMarks", "clearMeasures", "getEntries", "getEntriesByName",
      "getEntriesByType", "mark", "measure", "now",
    ]],
  ])
    for (const name of names) markNative(owner?.[name]);
  /* The temporary trusted channel applies the same descriptor flags without
     allocating a page-visible array and descriptor objects for every hook. */
  globalThis.__tilefinchHostChannel.hardenGlobalHooks();
  /* WebIDL puts Document members on Document.prototype: in browsers the
     document's only own property is the [LegacyUnforgeable] location, and
     document.createElement === Document.prototype.createElement. The
     bootstrap modules build the main document's members as own properties
     beside the native bridge; move them here, once, after the last module,
     named as WebIDL names them ("createElement", "get body"). Lookups then
     cost one more prototype hop (unmeasurable next to the bridge call).
     Secondary documents (DOMParser, createHTMLDocument, frames) are separate
     objects whose own members predate this move; the prototype returned by
     __tilefinchSecondaryDocumentPrototype keeps every moved name resolving
     for them exactly as it did before, instead of to the main document's
     closures. */
  {
    const mainDocument = globalThis.document,
      DocumentPrototype = globalThis.Document?.prototype,
      getPrototypeOf = Object.getPrototypeOf,
      createObject = Object.create,
      moved = [],
      inheritedDescriptor = (key) => {
        for (let at = DocumentPrototype; at; at = getPrototypeOf(at)) {
          const descriptor = getDescriptor(at, key);
          if (descriptor) return descriptor;
        }
        return undefined;
      },
      rename = (value, name) => {
        if (typeof value === "function" && value.name !== name)
          defineProperty(value, "name", { value: name, configurable: true });
      };
    if (mainDocument && DocumentPrototype)
      for (const key of nativeOwnKeys(mainDocument)) {
        if (typeof key !== "string" || key === "location") continue;
        const own = getDescriptor(mainDocument, key);
        if (!own || !own.configurable) continue;
        const previous =
          key in DocumentPrototype ? inheritedDescriptor(key) : undefined;
        if (
          previous &&
          ("value" in own
            ? own.value === previous.value
            : own.get === previous.get && own.set === previous.set)
        ) {
          /* Already the prototype's own function (getElementById). */
          deleteProperty(mainDocument, key);
          continue;
        }
        let descriptor;
        if (!("value" in own)) {
          rename(own.get, "get " + key);
          rename(own.set, "set " + key);
          descriptor = {
            get: own.get,
            set: own.set,
            enumerable: true,
            configurable: true,
          };
        } else if (typeof own.value === "function") {
          rename(own.value, key);
          descriptor = {
            value: own.value,
            writable: true,
            enumerable: true,
            configurable: true,
          };
        } else {
          /* Constant attributes (nodeType, compatMode...) become getters. */
          const value = own.value;
          descriptor = getDescriptor({ get [key]() { return value; } }, key);
        }
        defineProperty(DocumentPrototype, key, descriptor);
        deleteProperty(mainDocument, key);
        moved.push(key, previous);
      }
    const secondaryPrototypes = new NativeWeakMap();
    defineProperty(globalThis, "__tilefinchSecondaryDocumentPrototype", {
      configurable: false,
      enumerable: false,
      writable: false,
      value: (base) => {
        let prototype = privateWeakMapGet(secondaryPrototypes, base);
        if (!prototype) {
          prototype = createObject(base);
          for (let at = 0; at < moved.length; at += 2)
            defineProperty(
              prototype,
              moved[at],
              moved[at + 1]
                ? { __proto__: null, ...moved[at + 1] }
                : {
                    __proto__: null,
                    value: undefined,
                    writable: true,
                    configurable: true,
                  },
            );
          privateWeakMapSet(secondaryPrototypes, base, prototype);
        }
        return prototype;
      },
    });
  }
  /* Reuse authorGlobalKeys / reflectedOwnKeys captured above for the
     global-inventory reflection filters. */
  const reflectedOwnPropertyNames = function getOwnPropertyNames(target) {
      const keys = ownPropertyNames(target);
      return target === globalThis ? authorGlobalKeys(keys) : keys;
    },
    reflectedOwnPropertyDescriptors = function getOwnPropertyDescriptors(
      target,
    ) {
      const descriptors = ownPropertyDescriptors(target);
      if (target === globalThis) {
        const keys = nativeOwnKeys(descriptors);
        for (let i = 0; i < keys.length; i++) {
          const key = keys[i];
          if (typeof key === "string"
              && nativeApply(stringStartsWith, key, ["__tilefinch"]))
            deleteProperty(descriptors, key);
        }
      }
      return descriptors;
    };
  for (const value of [
    reflectedOwnKeys,
    reflectedOwnPropertyNames,
    reflectedOwnPropertyDescriptors,
  ]) markNative(value);
  defineProperty(Reflect, "ownKeys", {
    configurable: true,
    enumerable: false,
    writable: true,
    value: reflectedOwnKeys,
  });
  defineProperty(Object, "getOwnPropertyNames", {
    configurable: true,
    enumerable: false,
    writable: true,
    value: reflectedOwnPropertyNames,
  });
  defineProperty(Object, "getOwnPropertyDescriptors", {
    configurable: true,
    enumerable: false,
    writable: true,
    value: reflectedOwnPropertyDescriptors,
  });
})();

(() => {
  const Object = __tilefinchObject;
  /* Bound before author code runs: what this module converts, collects,
     checks and throws with stays the realm's own when a page replaces the
     global. DOMException is compat.js's, bound when compat.js defines it. */
  const { String, Number, Map, Set, Error, TypeError, RangeError, Node,
    Document, HTMLDocument, XMLDocument, DocumentType, Element, HTMLElement,
    SVGElement, SVGSVGElement, Text, CDATASection, Comment, ProcessingInstruction,
    ShadowRoot, NodeList, HTMLCollection, HTMLBodyElement,
    HTMLFrameSetElement, HTMLIFrameElement, HTMLStyleElement, HTMLImageElement,
    HTMLMediaElement, HTMLAudioElement, HTMLVideoElement, HTMLSourceElement,
    HTMLFormElement, HTMLInputElement, HTMLButtonElement, HTMLSelectElement,
    HTMLOptionElement, HTMLTextAreaElement, HTMLLabelElement,
    HTMLFieldSetElement, HTMLOutputElement } = globalThis;
  let DOMException;
  /* Dispatch passes Event's phase numbers (1 capturing, 2 at target,
     3 bubbling) as literals instead of reading them from the global Event,
     which a page can replace. */
  const trustedEvent =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.trustedEvent,
    newEvent =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.createBrowserEvent,
    isEvent = __tilefinchRealmGlobal.__tilefinchTrustedEventShare.isEvent,
    dispatchNode =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.dispatchNode;
  __tilefinchRealmGlobal.__tilefinchTrustedEventShare.bindDOMException(
    (value) => { DOMException = value; });
  const wrap = __tilefinchRealmGlobal.__tilefinchWrap;
  const retentionStats = __tilefinchRealmGlobal.__tilefinchRetentionStats;
  const documentListeners = __tilefinchRealmGlobal.__tilefinchDocumentListeners;
  const boundedAncestorPath = __tilefinchRealmGlobal.__tilefinchBoundedAncestorPath;
  const cssSupportsNative = __tilefinchRealmGlobal.__tilefinchCssSupports;
  /* Same cap dom.js applies, for the walks here that only need the bound. */
  const ancestorLimit = __tilefinchRealmGlobal.__tilefinchAncestorLimit;
  /* Web IDL exposes interface members as enumerable; class syntax defines
     them non-enumerable, so interfaces written as classes flip them here. */
  const domShared = __tilefinchRealmGlobal.__tilefinchDomShared,
    {
      createPrivateSlot,
      reflectString,
      reflectBoolean,
      reflectEnumerated,
      secondaryDocumentPrototype,
      checkElementName,
      checkAttributeName,
      checkQualifiedName,
      asciiLower,
      checkDoctypeName,
    } = domShared;
  const enumerateInterfaceMembers = (constructor) => {
    const prototype = constructor.prototype;
    for (const key of Reflect.ownKeys(prototype)) {
      if (key === "constructor" || key === Symbol.toStringTag) continue;
      const descriptor = Object.getOwnPropertyDescriptor(prototype, key);
      if (descriptor)
        Object.defineProperty(prototype, key, {
          ...descriptor,
          enumerable: true,
        });
    }
  };
  const trustedJSONParse = JSON.parse;
  const trustedJSONStringify = JSON.stringify;
  const decodeUtf8ValidNative = __tilefinchRealmGlobal.__tilefinchDecodeUtf8Valid;
  const encodeUtf8Native = __tilefinchRealmGlobal.__tilefinchEncodeUtf8;
  const blobFitsNative = __tilefinchRealmGlobal.__tilefinchBlobFits;
  const blobUtf8ChunkNative = __tilefinchRealmGlobal.__tilefinchBlobUtf8Chunk;
  const encodingNameNative = __tilefinchRealmGlobal.__tilefinchEncodingName;
  const decodeBytesNative = __tilefinchRealmGlobal.__tilefinchDecodeBytes;
  const cryptoRandomFillNative = __tilefinchRealmGlobal.__tilefinchCryptoRandomFill;
  delete __tilefinchRealmGlobal.__tilefinchDecodeUtf8Valid;
  delete __tilefinchRealmGlobal.__tilefinchEncodeUtf8;
  delete __tilefinchRealmGlobal.__tilefinchBlobFits;
  delete __tilefinchRealmGlobal.__tilefinchBlobUtf8Chunk;
  delete __tilefinchRealmGlobal.__tilefinchEncodingName;
  delete __tilefinchRealmGlobal.__tilefinchDecodeBytes;
  const trustedString = String,
    trustedStringToWellFormed = Function.call.bind(
      String.prototype.toWellFormed,
    ),
    trustedWebIDLString = value => {
      /* String(Symbol()) is an ECMAScript convenience. Web IDL DOMString
         conversion uses ToString, which rejects symbol values. */
      if (typeof value === "symbol") throw new TypeError("Symbol is not a string");
      return String(value);
    },
    trustedStringFromCodePoint = Function.call.bind(String.fromCodePoint),
    trustedTypeErrorPrototype = TypeError.prototype,
    /* dom.js's; a page can replace the global, not this prototype. */
    trustedEventTargetPrototype = EventTarget.prototype,
    TrustedUint8Array = Uint8Array;
  const TrustedMap = Map, TrustedWeakMap = WeakMap,
    trustedMapGet = Function.call.bind(Map.prototype.get),
    trustedMapSet = Function.call.bind(Map.prototype.set),
    trustedMapHas = Function.call.bind(Map.prototype.has),
    trustedMapDelete = Function.call.bind(Map.prototype.delete),
    /* forEach, not entries()/values(): an iterator's next() is a
       page-patchable prototype method. */
    trustedMapForEach = Function.call.bind(Map.prototype.forEach),
    trustedSetForEach = Function.call.bind(Set.prototype.forEach),
    trustedSetAdd = Function.call.bind(Set.prototype.add),
    trustedDateTime = Function.call.bind(Date.prototype.getTime),
    trustedRegExpSource = Function.call.bind(
      Object.getOwnPropertyDescriptor(RegExp.prototype, "source").get,
    ),
    trustedRegExpFlags = Function.call.bind(
      Object.getOwnPropertyDescriptor(RegExp.prototype, "flags").get,
    ),
    trustedArrayBufferByteLength = Function.call.bind(
      Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, "byteLength").get,
    ),
    trustedDataViewBuffer = Function.call.bind(
      Object.getOwnPropertyDescriptor(DataView.prototype, "buffer").get,
    ),
    trustedDataViewByteOffset = Function.call.bind(
      Object.getOwnPropertyDescriptor(DataView.prototype, "byteOffset").get,
    ),
    trustedDataViewByteLength = Function.call.bind(
      Object.getOwnPropertyDescriptor(DataView.prototype, "byteLength").get,
    ),
    trustedTypedArrayPrototype = Object.getPrototypeOf(Uint8Array.prototype),
    trustedTypedArrayName = Function.call.bind(
      Object.getOwnPropertyDescriptor(
        trustedTypedArrayPrototype, Symbol.toStringTag,
      ).get,
    ),
    trustedTypedArrayBuffer = Function.call.bind(
      Object.getOwnPropertyDescriptor(trustedTypedArrayPrototype, "buffer").get,
    ),
    trustedTypedArrayByteOffset = Function.call.bind(
      Object.getOwnPropertyDescriptor(
        trustedTypedArrayPrototype, "byteOffset",
      ).get,
    ),
    trustedTypedArrayLength = Function.call.bind(
      Object.getOwnPropertyDescriptor(trustedTypedArrayPrototype, "length").get,
    ),
    trustedBooleanValue = Function.call.bind(Boolean.prototype.valueOf),
    trustedNumberValue = Function.call.bind(Number.prototype.valueOf),
    trustedStringValue = Function.call.bind(String.prototype.valueOf),
    trustedMapSize = Function.call.bind(
      Object.getOwnPropertyDescriptor(Map.prototype, "size").get,
    ),
    trustedSetSize = Function.call.bind(
      Object.getOwnPropertyDescriptor(Set.prototype, "size").get,
    ),
    trustedWeakMapGet = Function.call.bind(WeakMap.prototype.get),
    trustedWeakMapSet = Function.call.bind(WeakMap.prototype.set),
    trustedWeakMapDelete = Function.call.bind(WeakMap.prototype.delete),
    trustedWeakSetHas = Function.call.bind(WeakSet.prototype.has),
    trustedWeakSetAdd = Function.call.bind(WeakSet.prototype.add),
    trustedWeakSetDelete = Function.call.bind(WeakSet.prototype.delete),
    trustedUint8ArraySet = Function.call.bind(Uint8Array.prototype.set),
    trustedObjectKeys = Object.keys,
    trustedObjectPrototype = Object.getPrototypeOf,
    trustedObjectDescriptor = Object.getOwnPropertyDescriptor,
    trustedDefineProperty = Object.defineProperty,
    trustedObjectTag = Function.call.bind(Object.prototype.toString),
    trustedObjectIs = Object.is,
    trustedArrayIsArray = Array.isArray,
    trustedArrayFrom = Array.from,
    trustedArrayBufferIsView = ArrayBuffer.isView,
    trustedNumberIsNaN = Number.isNaN,
    trustedNumberIsInteger = Number.isInteger,
    trustedStringSplit = Function.call.bind(String.prototype.split),
    trustedStringIndexOf = Function.call.bind(String.prototype.indexOf),
    trustedArrayJoin = Function.call.bind(Array.prototype.join),
    trustedFunctionApply = Function.call.bind(Function.prototype.apply);
  const trustedIsArrayBuffer = (value) => {
    try {
      trustedArrayBufferByteLength(value);
      return true;
    } catch (_) {
      return false;
    }
  };
  /* gpu.js builds WebGPU's interfaces and navigator.gpu's object on the
     first read of either and hands them, with GPU's own methods for the
     Worker bridge, to this setter, which hardening.js captures before page
     script and calls through that module's hook publisher. A module that
     failed to load leaves no hooks: navigator.gpu then reads undefined.
     A global the page deleted before this load stays deleted. */
  let gpuHooks = null;
  const ensureGPU = __tilefinchRealmGlobal.__tilefinchEnsureGPUBootstrap,
    loadedGPU = () => {
      if (gpuHooks) return gpuHooks;
      const realm = __tilefinchRealmGlobal,
        hadGPU = Object.getOwnPropertyDescriptor(realm, "GPU") !== undefined,
        hadFeatures = Object.getOwnPropertyDescriptor(
          realm, "WGSLLanguageFeatures") !== undefined;
      try { ensureGPU(); } catch (_) {}
      if (!hadGPU) delete realm.GPU;
      if (!hadFeatures) delete realm.WGSLLanguageFeatures;
      return gpuHooks;
    };
  __tilefinchRealmGlobal.__tilefinchSetGPUHooks = (hooks) => {
    gpuHooks = hooks;
  };
  let platformNavigator = null,
    platformNavigatorUAData = null;
  const platformNavigatorBrand = value => value === platformNavigator,
    platformNavigatorUADataBrand = value =>
      platformNavigatorUAData !== null
      && platformNavigatorUAData !== undefined
      && value === platformNavigatorUAData;
  const trustedStringLower = Function.call.bind(String.prototype.toLowerCase);
  const trustedStringSlice = Function.call.bind(String.prototype.slice);
  const trustedCharCodeAt = Function.call.bind(String.prototype.charCodeAt);
  const trustedEnqueueMicrotask = __tilefinchRealmGlobal.__tilefinchEnqueueMicrotask;
  const trustedQueueCheckpointContinuation =
    __tilefinchRealmGlobal.__tilefinchQueueCheckpointContinuation;
  if (__tilefinchRealmGlobal.queueMicrotask === undefined)
    /* A property definition names the function "queueMicrotask". */
    __tilefinchRealmGlobal.queueMicrotask = {
      queueMicrotask: (callback) => {
        if (typeof callback !== "function")
          throw new TypeError("callback required");
        trustedEnqueueMicrotask(() => {
          try {
            __tilefinchRealmGlobal.__tilefinchRunTask(
              "microtask",
              callback,
              __tilefinchRealmGlobal,
              [],
            );
          } catch (error) {
            __tilefinchReportUncaught(error, "microtask");
          }
        });
      },
    }.queueMicrotask;
  delete __tilefinchRealmGlobal.__tilefinchEnqueueMicrotask;
  delete __tilefinchRealmGlobal.__tilefinchQueueCheckpointContinuation;
  if (__tilefinchRealmGlobal.CSS === undefined)
    __tilefinchRealmGlobal.CSS = {
      escape(value) {
        const text = String(value);
        let output = "";
        for (let i = 0; i < text.length; i++) {
          const code = text.charCodeAt(i),
            char = text[i];
          if (code === 0) {
            output += "�";
            continue;
          }
          if (
            (code >= 1 && code <= 31) ||
            code === 127 ||
            (i === 0 && code >= 48 && code <= 57) ||
            (i === 1 && code >= 48 && code <= 57 && text[0] === "-")
          ) {
            output += "\\" + code.toString(16) + " ";
            continue;
          }
          if (i === 0 && char === "-" && text.length === 1) {
            output += "\\-";
            continue;
          }
          if (
            code >= 128 ||
            char === "-" ||
            char === "_" ||
            /[A-Za-z0-9]/.test(char)
          )
            output += char;
          else output += "\\" + char;
        }
        return output;
      },
      supports(property, value) {
        return arguments.length === 1
          ? !!cssSupportsNative(String(property))
          : !!cssSupportsNative(String(property), String(value));
      },
    };
  /* File-private helpers assigned inside the blocks below. */
  let isNativeFunction, detachNode;
  {
    /* DOM's "parse a selector": the Selectors Level 4 grammar, checked
       natively (selector_syntax.c). An invalid selector must throw
       SyntaxError rather than match nothing: jQuery and similar engines
       try querySelectorAll first and use their own matcher (":first",
       "[a!=b]") only when it throws. */
    const selectorSyntaxNative =
        __tilefinchRealmGlobal.__tilefinchSelectorSyntaxValid,
      /* CSS.supports(selector(...)) also refuses what the native matcher
         parses but does not implement. */
      selectorSupported = (value) => {
        const selector = String(value).trim();
        return (
          selectorSyntaxNative(selector) &&
          !/:host\(:(?:is|where)\([^)]*\S\s+\S[^)]*\)\)/i.test(selector) &&
          !/::part\([^)]*\):(is|where)\(\s*\[/i.test(selector)
        );
      };
    /* Pages repeat one selector in a row (a loop of matches() calls),
       so the last valid one skips the native check. */
    let lastValidSelector = "*";
    __tilefinchRealmGlobal.__tilefinchAssertSelector = (value) => {
      value = String(value);
      if (value === lastValidSelector) return value;
      if (!selectorSyntaxNative(value, true))
        throw new DOMException("Invalid selector", "SyntaxError");
      return (lastValidSelector = value);
    };
    const documentQuery = Document.prototype.querySelector,
      documentQueryAll = Document.prototype.querySelectorAll,
      elementQuery = Element.prototype.querySelector,
      elementQueryAll = Element.prototype.querySelectorAll,
      elementMatches = Element.prototype.matches,
      selectorList = (values) => {
        /* Same bound as dom.js nodeList: refuse, never truncate. */
        const length = Number(values?.length) >>> 0;
        if (length > 65536) throw new RangeError("NodeList limit exceeded");
        const result = Object.create(NodeList.prototype);
        for (let index = 0; index < length; index++)
          Object.defineProperty(result, index, {
            configurable: true,
            enumerable: true,
            value: values[index],
          });
        Object.defineProperty(result, "length", {
          configurable: true,
          value: length,
        });
        return result;
      },
      sameElement = (left, right) =>
        left === right ||
        (!!left && !!right && left.__handle === right.__handle),
      specialQuery = (root, selector) => {
        const scoped = selector.match(/^:scope\s*>\s*([\s\S]+)$/);
        if (scoped && root instanceof Element)
          return selectorList(
            trustedArrayFrom(root.children).filter((child) =>
              elementMatches.call(child, scoped[1].trim()),
            ),
          );
        return null;
      },
      wrappedDocumentQuery = function querySelector(value) {
        value = __tilefinchAssertSelector(value);
        const custom = specialQuery(this, value);
        return custom ? custom[0] || null : documentQuery.call(this, value);
      },
      wrappedDocumentQueryAll = function querySelectorAll(value) {
        value = __tilefinchAssertSelector(value);
        return specialQuery(this, value) || documentQueryAll.call(this, value);
      },
      wrappedElementQuery = function querySelector(value) {
        value = __tilefinchAssertSelector(value);
        const custom = specialQuery(this, value);
        return custom ? custom[0] || null : elementQuery.call(this, value);
      },
      wrappedElementQueryAll = function querySelectorAll(value) {
        value = __tilefinchAssertSelector(value);
        return specialQuery(this, value) || elementQueryAll.call(this, value);
      },
      invalidElement = (element) => {
        const internals =
          __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(element);
        if (internals)
          try {
            return internals.willValidate && !internals.validity.valid;
          } catch (_) {
            return false;
          }
        if (
          typeof element.checkValidity === "function" &&
          /^(?:button|input|select|textarea)$/.test(
            String(element.localName || ""),
          )
        )
          return !element.checkValidity();
        if (/^(?:fieldset|form)$/.test(String(element.localName || "")))
          return trustedArrayFrom(element.querySelectorAll("*")).some((control) => {
            const custom =
              __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(control);
            if (custom)
              try {
                return custom.willValidate && !custom.validity.valid;
              } catch (_) {
                return false;
              }
            return (
              /^(?:button|input|select|textarea)$/.test(
                String(control.localName || ""),
              ) &&
              typeof control.checkValidity === "function" &&
              !control.checkValidity()
            );
          });
        return false;
      },
      customControlDisabled = __tilefinchRealmGlobal.__tilefinchFormAssociatedCustomDisabled,
      wrappedElementMatches = function matches(value) {
        value = __tilefinchAssertSelector(value);
        return matchesValidSelector(
          this, value, value.replace(/\s+/g, "").toLowerCase(), value.trim());
      },
      /* matches() for a selector already validated, with its compact and
         trimmed forms computed once by the caller. */
      matchesValidSelector = (element, value, compact, trimmed) => {
        if (
          compact === ":defined" ||
          compact === ":not(:defined)"
        ) {
          const defined =
            __tilefinchRealmGlobal.__tilefinchCustomElementIsDefined?.(element) ?? true;
          return compact === ":defined" ? defined : !defined;
        }
        if (trimmed === ":invalid") return invalidElement(element);
        if (trimmed === ":valid") {
          const internals =
            __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(element);
          return (
              !!internals ||
              /^(?:button|fieldset|form|input|select|textarea)$/.test(
                String(element.localName || ""),
              )
            ) && !invalidElement(element);
        }
        if (trimmed === ":disabled") {
          const disabled = customControlDisabled(element);
          if (disabled !== null) return disabled;
        }
        if (trimmed === ":enabled") {
          const disabled = customControlDisabled(element);
          if (disabled !== null) return !disabled;
        }
        return elementMatches.call(element, value);
      },
      scopeMatch = (candidate, origin, selector) => {
        const value = selector.trim();
        if (value === ":scope") return sameElement(candidate, origin);
        let match = value.match(/^([\s\S]+)>\s*:scope$/);
        if (match)
          return (
            sameElement(candidate, origin) &&
            !!origin.parentElement &&
            wrappedElementMatches.call(origin.parentElement, match[1].trim())
          );
        match = value.match(/^:has\(\s*>\s*:scope\s*\)$/);
        if (match)
          return candidate.children.some((child) => sameElement(child, origin));
        return false;
      },
      /* Selectors matchesValidSelector answers in script, not natively. */
      scriptMatchedSelectors = new Set([
        ":defined", ":not(:defined)", ":invalid", ":valid", ":disabled",
        ":enabled",
      ]),
      wrappedElementClosest = function closest(value) {
        value = __tilefinchAssertSelector(value);
        const scoped = value.includes(":scope"),
          compact = value.replace(/\s+/g, "").toLowerCase(),
          trimmed = value.trim();
        let start = this;
        /* Native walk: one prepared selector and a wrapper only for the
           result, instead of a wrapper and a selector parse per ancestor.
           Script-side trees and script-answered selectors keep the loop. */
        if (
          !scoped &&
          !scriptMatchedSelectors.has(compact) &&
          !scriptMatchedSelectors.has(trimmed) &&
          !this.__tilefinchDetachedParent &&
          Number(this.__handle) > 0
        ) {
          const found = Number(__tilefinchClosest(this.__handle, value));
          if (found === Number(this.__handle)) return this;
          if (found > 0)
            return __tilefinchRealmGlobal.__tilefinchCanonicalElement(wrap(found));
          if (found === 0) return null;
          /* A parentless native root: continue through its script-side
             detached parent, as parentElement would. */
          const parent = wrap(-found)?.__tilefinchDetachedParent;
          if (!(parent instanceof Element)) return null;
          start = parent;
        }
        for (
          let at = start, steps = 0;
          at && steps < ancestorLimit;
          at = at.parentElement, steps++
        )
          if (
            scoped
              ? scopeMatch(at, this, value)
              : matchesValidSelector(at, value, compact, trimmed)
          )
            return at;
        return null;
      };
    __tilefinchRealmGlobal.__tilefinchElementMatches = (element, value) =>
      wrappedElementMatches.call(element, value);
    __tilefinchRealmGlobal.__tilefinchElementClosest = (element, value) =>
      wrappedElementClosest.call(element, value);
    Object.defineProperties(Document.prototype, {
      querySelector: {
        configurable: true,
        writable: true,
        value: wrappedDocumentQuery,
      },
      querySelectorAll: {
        configurable: true,
        writable: true,
        value: wrappedDocumentQueryAll,
      },
    });
    Object.defineProperties(Element.prototype, {
      querySelector: {
        configurable: true,
        writable: true,
        value: wrappedElementQuery,
      },
      querySelectorAll: {
        configurable: true,
        writable: true,
        value: wrappedElementQueryAll,
      },
      matches: {
        configurable: true,
        writable: true,
        value: wrappedElementMatches,
      },
      closest: {
        configurable: true,
        writable: true,
        value: wrappedElementClosest,
      },
    });
    const nativeMethodSet = new WeakSet([
        wrappedDocumentQuery,
        wrappedDocumentQueryAll,
        wrappedElementQuery,
        wrappedElementQueryAll,
        wrappedElementMatches,
        wrappedElementClosest,
      ]),
      functionToString = Function.prototype.toString,
      /* Marked functions print exactly as QuickJS prints its own natives
         (and as Safari, whose user agent we present, prints natives), so
         every platform function has one source shape. A method, like the
         native it replaces: no own `prototype` and not a constructor. */
      nativeAwareToString = {
        toString() {
          return nativeMethodSet.has(this)
            ? "function " + (this.name || "") + "() {\n    [native code]\n}"
            : functionToString.call(this);
        },
      }.toString;
    nativeMethodSet.add(nativeAwareToString);
    __tilefinchRealmGlobal.__tilefinchMarkNativeFunction = (value) => {
      if (typeof value === "function") nativeMethodSet.add(value);
      return value;
    };
    isNativeFunction = (value) =>
      typeof value === "function" && nativeMethodSet.has(value);
    Object.defineProperty(Function.prototype, "toString", {
      configurable: true,
      writable: true,
      value: nativeAwareToString,
    });
    /*
     * QuickJS records the JavaScript implementation of browser callbacks in
     * Error.stack.  Those frames are an implementation detail: Chromium stops
     * the public stack at the author callback, while exposing our
     * <browser-compat>/<browser-bootstrap> frames both fingerprints Tilefinch
     * and gives pages a non-standard view of the event machinery.
     *
     * Keep the engine's useful author frames, but interpose the public Error
     * constructors so errors created by page script receive a bounded stack
     * with browser-private and QuickJS call-adapter frames removed.  Native
     * errors thrown by the engine retain their original stack.  The facades
     * share the native prototypes and are marked native below, preserving
     * instanceof, subclassing, constructor identity and function reflection.
     */
    const sanitizePublicStack = (value) => {
        if (typeof value !== "string" || value.length > 65536) return value;
        const lines = value.split("\n"), kept = [];
        for (let index = 0; index < lines.length; index++) {
          const line = lines[index];
          if (
            line.includes("<browser-") ||
            /^\s*at (?:call|apply|construct) \(native\)\s*$/.test(line)
          ) continue;
          kept.push(line);
        }
        return kept.join("\n");
      },
      installPublicError = (name) => {
        const NativeError = __tilefinchRealmGlobal[name];
        if (typeof NativeError !== "function" || !NativeError.prototype)
          return;
        const PublicError = {
          [name]: function (...args) {
            const value = new.target
              ? Reflect.construct(
                  NativeError,
                  args,
                  new.target === PublicError ? NativeError : new.target,
                )
              : Reflect.apply(NativeError, undefined, args);
            const stack = value && value.stack;
            if (typeof stack === "string")
              Object.defineProperty(value, "stack", {
                configurable: true,
                writable: true,
                value: sanitizePublicStack(stack),
              });
            return value;
          },
        }[name];
        Object.defineProperty(PublicError, "length", {
          configurable: true,
          value: NativeError.length,
        });
        Object.defineProperty(PublicError, "prototype", {
          writable: false,
          value: NativeError.prototype,
        });
        Object.defineProperty(NativeError.prototype, "constructor", {
          configurable: true,
          writable: true,
          value: PublicError,
        });
        for (const key of Reflect.ownKeys(NativeError)) {
          if (key === "length" || key === "name" || key === "prototype")
            continue;
          const descriptor = Object.getOwnPropertyDescriptor(NativeError, key);
          if (descriptor) Object.defineProperty(PublicError, key, descriptor);
        }
        nativeMethodSet.add(PublicError);
        __tilefinchRealmGlobal[name] = PublicError;
      };
    /* Explicit Resource Management: this QuickJS has neither the syntax
       nor these intrinsics. The well-known symbols and SuppressedError are
       plain data that libraries (TypeScript's using helpers, Lit's decorator
       metadata) look up and otherwise polyfill; DisposableStack is left
       absent rather than half-done. */
    for (const name of ["dispose", "asyncDispose", "metadata"])
      if (!(name in Symbol))
        Object.defineProperty(Symbol, name, { value: Symbol("Symbol." + name) });
    if (typeof __tilefinchRealmGlobal.SuppressedError !== "function") {
      const NativeError = Error,
        SuppressedError = function SuppressedError(error, suppressed, message) {
          const value = Reflect.construct(
            NativeError,
            message === undefined ? [] : [String(message)],
            new.target || SuppressedError,
          );
          Object.defineProperty(value, "error", {
            configurable: true, writable: true, value: error,
          });
          Object.defineProperty(value, "suppressed", {
            configurable: true, writable: true, value: suppressed,
          });
          return value;
        };
      Object.setPrototypeOf(SuppressedError, NativeError);
      Object.defineProperty(SuppressedError, "prototype", {
        writable: false,
        value: Object.create(NativeError.prototype, {
          constructor: { configurable: true, writable: true, value: SuppressedError },
          name: { configurable: true, writable: true, value: "SuppressedError" },
          message: { configurable: true, writable: true, value: "" },
        }),
      });
      Object.defineProperty(__tilefinchRealmGlobal, "SuppressedError", {
        configurable: true, writable: true, value: SuppressedError,
      });
    }
    for (const name of [
      "Error", "EvalError", "RangeError", "ReferenceError", "SyntaxError",
      "TypeError", "URIError", "AggregateError", "SuppressedError",
    ]) installPublicError(name);
    const baseSupports = CSS.supports.bind(CSS);
    CSS.supports = { supports(property, value = undefined) {
      if (arguments.length === 1) {
        const text = String(property).trim(),
          match = text.match(/^selector\(([\s\S]*)\)$/);
        return match ? selectorSupported(match[1]) : baseSupports(text);
      }
      return baseSupports(property, value);
    } }.supports;
  }
  {
    const sheets = new WeakMap(),
      canonicalSelector = (value) => {
        value = String(value);
        const forgivingPart = /::part\([^)]*\):(is|where)\(/i.test(value);
        return value
          .replace(/\[\|([A-Za-z_][\w-]*)\]/g, "[$1]")
          .replace(
            /\[([^\]]*?)([~|^$*]?=)\s*'([^']*)'(\s+[iIsS])?\]/g,
            (_, prefix, operator, attributeValue, flag) =>
              forgivingPart
                ? "[" +
                  prefix +
                  operator +
                  "'" +
                  attributeValue +
                  "'" +
                  (flag || "") +
                  "]"
                : "[" +
                  prefix +
                  operator +
                  '"' +
                  attributeValue.replace(/"/g, '\\"') +
                  '"' +
                  (flag || "") +
                  "]",
          )
          .replace(
            /\[([^\]]*?)([~|^$*]?=)\s*([A-Za-z_][\w-]*)(\s+[iIsS])?\]/g,
            (_, prefix, operator, attributeValue, flag) =>
              "[" +
              prefix +
              operator +
              '"' +
              attributeValue +
              '"' +
              (flag || "") +
              "]",
          )
          .replace(/\*\|\*/g, "*")
          .replace(/\*:not\(/g, ":not(")
          .replace(/\s*>\s*/g, " > ")
          .replace(/\s*,\s*/g, ", ")
          .replace(/\s+\)/g, ")")
          .replace(/\*:has\(/g, ":has(")
          .replace(/:has\(\s*([>+~])\s*/g, ":has($1 ");
      };
    class CSSStyleRule {
      constructor(selectorText) {
        this.selectorText = selectorText;
        this.cssText = selectorText + " { }";
      }
    }
    class CSSStyleSheet {
      constructor() {
        this.cssRules = [];
      }
      insertRule(rule, index = 0) {
        rule = String(rule);
        index = Number(index);
        if (
          !Number.isInteger(index) ||
          index < 0 ||
          index > this.cssRules.length
        )
          throw new DOMException("Invalid rule index", "IndexSizeError");
        const match = rule.match(/^([\s\S]*?)\{[\s\S]*\}$/),
          selector = match ? match[1].trim() : "";
        if (!selector)
          throw new DOMException("Invalid CSS rule", "SyntaxError");
        try {
          document.querySelector(selector);
        } catch (_) {
          throw new DOMException("Invalid selector", "SyntaxError");
        }
        this.cssRules.splice(
          index,
          0,
          new CSSStyleRule(canonicalSelector(selector)),
        );
        return index;
      }
      deleteRule(index) {
        index = Number(index);
        if (
          !Number.isInteger(index) ||
          index < 0 ||
          index >= this.cssRules.length
        )
          throw new DOMException("Invalid rule index", "IndexSizeError");
        this.cssRules.splice(index, 1);
      }
    }
    Object.assign(__tilefinchRealmGlobal, { CSSStyleRule, CSSStyleSheet });
    Object.defineProperty(HTMLStyleElement.prototype, "sheet", Object.getOwnPropertyDescriptor({
      get sheet() {
        if (!this.isConnected) return null;
        let sheet = sheets.get(this);
        if (!sheet) {
          sheet = new CSSStyleSheet();
          sheets.set(this, sheet);
        }
        return sheet;
      },
    }, "sheet"));
  }
  __tilefinchRealmGlobal.__tilefinchRefreshNamedProperties = () => {
    const names = __tilefinchNamedElementIds();
    for (let index = 0; index < names.length; index++)
      __tilefinchRealmGlobal.__tilefinchExposeNamedProperty(names[index]);
    /* Parser-inserted frames: their indices and target names. */
    __tilefinchRealmGlobal.__tilefinchChildNavigablesChanged?.(null);
  };
  __tilefinchRealmGlobal.__tilefinchRefreshNamedProperties();
  const urlSearchParamLimit = 8192,
    /* Web IDL USVString: lone surrogates become U+FFFD, pairs are kept.
       The intrinsic scans natively and returns a well-formed (or 8-bit)
       string unchanged. */
    tilefinchUSVString = (value) => trustedStringToWellFormed(String(value)),
    appendURLParamUTF8 = (bytes, codePoint) => {
      if (codePoint <= 0x7f) bytes.push(codePoint);
      else if (codePoint <= 0x7ff)
        bytes.push(0xc0 | (codePoint >> 6), 0x80 | (codePoint & 0x3f));
      else if (codePoint <= 0xffff)
        bytes.push(
          0xe0 | (codePoint >> 12),
          0x80 | ((codePoint >> 6) & 0x3f),
          0x80 | (codePoint & 0x3f),
        );
      else
        bytes.push(
          0xf0 | (codePoint >> 18),
          0x80 | ((codePoint >> 12) & 0x3f),
          0x80 | ((codePoint >> 6) & 0x3f),
          0x80 | (codePoint & 0x3f),
        );
    },
    urlParamHex = (unit) =>
      unit >= 0x30 && unit <= 0x39 ? unit - 0x30
        : unit >= 0x41 && unit <= 0x46 ? unit - 0x41 + 10
          : unit >= 0x61 && unit <= 0x66 ? unit - 0x61 + 10 : -1,
    decodeURLParamBytes = (bytes) => {
      let output = "";
      for (let index = 0; index < bytes.length;) {
        const first = bytes[index];
        let codePoint, count, firstLower = 0x80, firstUpper = 0xbf;
        if (first <= 0x7f) {
          codePoint = first;
          count = 1;
        } else if (first >= 0xc2 && first <= 0xdf) {
          codePoint = first & 0x1f;
          count = 2;
        } else if (first >= 0xe0 && first <= 0xef) {
          codePoint = first & 0x0f;
          count = 3;
          if (first === 0xe0) firstLower = 0xa0;
          else if (first === 0xed) firstUpper = 0x9f;
        } else if (first >= 0xf0 && first <= 0xf4) {
          codePoint = first & 0x07;
          count = 4;
          if (first === 0xf0) firstLower = 0x90;
          else if (first === 0xf4) firstUpper = 0x8f;
        } else {
          output += "\ufffd";
          index++;
          continue;
        }
        let invalidAt = 0;
        for (let offset = 1;
             offset < count && index + offset < bytes.length; offset++) {
          const next = bytes[index + offset];
          if (next < (offset === 1 ? firstLower : 0x80)
              || next > (offset === 1 ? firstUpper : 0xbf)) {
            invalidAt = offset;
            break;
          }
          codePoint = (codePoint << 6) | (next & 0x3f);
        }
        if (invalidAt) {
          output += "\ufffd";
          index += invalidAt;
          continue;
        }
        if (index + count > bytes.length) {
          output += "\ufffd";
          index = bytes.length;
          continue;
        }
        output += trustedStringFromCodePoint(null, codePoint);
        index += count;
      }
      return output;
    },
    decodeURLParam = (value) => {
      const text = tilefinchUSVString(value).replace(/\+/g, " ");
      /* Unescaped ASCII is already its decoded UTF-8 representation. Keep
         the byte ceiling exact; non-ASCII and percent escapes use the
         bounded decoder below, including malformed UTF-8 replacement. */
      if (text.length <= 256 * 1024 && !/[%\x80-\uffff]/.test(text))
        return text;
      const bytes = [];
      for (let index = 0; index < text.length;) {
        const firstHex = text.charCodeAt(index) === 0x25 && index + 2 < text.length
            ? urlParamHex(text.charCodeAt(index + 1)) : -1,
          secondHex = firstHex >= 0 ? urlParamHex(text.charCodeAt(index + 2)) : -1;
        if (secondHex >= 0) {
          bytes.push((firstHex << 4) | secondHex);
          index += 3;
        } else {
          const first = text.charCodeAt(index);
          let codePoint = first,
            units = 1;
          if (first >= 0xd800 && first <= 0xdbff && index + 1 < text.length) {
            const second = text.charCodeAt(index + 1);
            if (second >= 0xdc00 && second <= 0xdfff) {
              codePoint = 0x10000 + ((first - 0xd800) << 10)
                + (second - 0xdc00);
              units = 2;
            }
          }
          appendURLParamUTF8(bytes, codePoint);
          index += units;
        }
        if (bytes.length > 256 * 1024)
          throw new RangeError("URLSearchParams input exceeds bounded size");
      }
      return decodeURLParamBytes(bytes);
    },
    urlParamIterator = (owner, kind) => {
      let index = 0;
      return {
        next() {
          if (index >= owner.items.length) return { done: true, value: undefined };
          const pair = owner.items[index++];
          return {
            done: false,
            value: kind === 0 ? [pair[0], pair[1]]
              : kind === 1 ? pair[0] : pair[1],
          };
        },
        [Symbol.iterator]() { return this; },
      };
    };
  /* application/x-www-form-urlencoded serialization of one pair. */
  const urlParamEncode = (value) => {
      value = encodeURIComponent(tilefinchUSVString(value));
      if (value.indexOf("%20") >= 0) value = value.replace(/%20/g, "+");
      return /[!'()~]/.test(value) ? value.replace(/[!'()~]/g,
        (char) => "%" + char.charCodeAt(0).toString(16).toUpperCase())
        : value;
    },
    urlParamPair = (key, value) =>
      urlParamEncode(key) + "=" + urlParamEncode(value);
  /* Named as the interface: the class name is what `name` and toString()
     report. */
  const paramSteps = { __proto__: null };
  const TilefinchURLSearchParams = class URLSearchParams {
    constructor(query = "", changed = null) {
      this.items = [];
      this.changed = changed;
      /* The serialized list while it is known (append extends it), so a
         URL's searchParams.append costs one pair, not the whole query. */
      this._text = null;
      this._count = 0;
      if (query === undefined) query = "";
      if (typeof query === "string") {
        for (const part of query.replace(/^\?/, "").split("&")) {
          if (!part) continue;
          const at = part.indexOf("=");
          const key = at < 0 ? part : part.slice(0, at),
            value = at < 0 ? "" : part.slice(at + 1);
          paramSteps.appendDecoded.call(this, key, value);
        }
        return;
      }
      if (query !== null && typeof query[Symbol.iterator] === "function") {
        for (const pair of query) {
          const values = trustedArrayFrom(pair);
          if (values.length !== 2)
            throw new TypeError(
              "URLSearchParams sequence pair must contain exactly two items",
            );
          paramSteps.append.call(this, tilefinchUSVString(values[0]), tilefinchUSVString(values[1]));
        }
        return;
      }
      if (query !== null && typeof query === "object") {
        for (const key of Object.keys(query))
          paramSteps.append.call(this, tilefinchUSVString(key), tilefinchUSVString(query[key]));
        return;
      }
      for (const part of String(query).replace(/^\?/, "").split("&")) {
        if (!part) continue;
        const at = part.indexOf("=");
        const key = at < 0 ? part : part.slice(0, at),
          value = at < 0 ? "" : part.slice(at + 1);
        paramSteps.appendDecoded.call(this, key, value);
      }
    }
    _append(key, value) {
      if (this.items.length >= urlSearchParamLimit)
        throw new RangeError("URLSearchParams entry limit exceeded");
      this.items.push([key, value]);
    }
    _appendDecoded(key, value) {
      paramSteps.append.call(this, decodeURLParam(key), decodeURLParam(value));
    }
    _replace(query) {
      /* Parsing can refuse the entry bound. Do not leave an already-live
         URLSearchParams half replaced when that happens. */
      const staged = new TilefinchURLSearchParams(query);
      this.items = staged.items;
      this._text = null;
    }
    append(key, value) {
      key = tilefinchUSVString(key);
      value = tilefinchUSVString(value);
      const text = this._text;
      paramSteps.append.call(this, key, value);
      if (text !== null) {
        this._text = (text ? text + "&" : "") + urlParamPair(key, value);
        this._count = this.items.length;
      }
      paramSteps.notify.call(this, );
    }
    delete(key, value = undefined) {
      key = tilefinchUSVString(key);
      const matchValue = value !== undefined,
        wanted = matchValue ? tilefinchUSVString(value) : "";
      for (let index = this.items.length - 1; index >= 0; index--)
        if (this.items[index][0] === key
            && (!matchValue || this.items[index][1] === wanted))
          this.items.splice(index, 1);
      this._text = null;
      paramSteps.notify.call(this, );
    }
    get(key) {
      key = tilefinchUSVString(key);
      const pair = this.items.find((item) => item[0] === key);
      return pair ? pair[1] : null;
    }
    getAll(key) {
      key = tilefinchUSVString(key);
      return this.items
        .filter((item) => item[0] === key)
        .map((item) => item[1]);
    }
    has(key, value = undefined) {
      key = tilefinchUSVString(key);
      const matchValue = value !== undefined,
        wanted = matchValue ? tilefinchUSVString(value) : "";
      return this.items.some((item) => item[0] === key
        && (!matchValue || item[1] === wanted));
    }
    set(key, value) {
      key = tilefinchUSVString(key);
      value = tilefinchUSVString(value);
      let seen = false;
      for (let index = 0; index < this.items.length;) {
        const pair = this.items[index];
        if (pair[0] !== key) {
          index++;
        } else if (!seen) {
          pair[1] = value;
          seen = true;
          index++;
        } else this.items.splice(index, 1);
      }
      if (!seen) paramSteps.append.call(this, key, value);
      this._text = null;
      paramSteps.notify.call(this, );
    }
    sort() {
      this.items.sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0));
      this._text = null;
      paramSteps.notify.call(this, );
    }
    forEach(callback, thisArg) {
      for (let i = 0; i < this.items.length; i++) {
        const pair = this.items[i];
        callback.call(thisArg, pair[1], pair[0], this);
      }
    }
    entries() {
      return urlParamIterator(this, 0);
    }
    keys() {
      return urlParamIterator(this, 1);
    }
    values() {
      return urlParamIterator(this, 2);
    }
    [Symbol.iterator]() {
      return this.entries();
    }
    get size() {
      return this.items.length;
    }
    notify() {
      if (this.changed) this.changed(this.toString());
    }
    toString() {
      if (this._text !== null && this._count === this.items.length)
        return this._text;
      this._count = this.items.length;
      return (this._text = this.items
        .map((pair) => urlParamPair(pair[0], pair[1])).join("&"));
    }
  };
  /* The URL Standard's first steps: strip leading and trailing C0
     controls and spaces, and remove every tab and newline. */
  const tilefinchURLTrim = (value) => {
      let text = tilefinchUSVString(value), start = 0, end = text.length;
      while (start < end && text.charCodeAt(start) <= 32) start++;
      while (end > start && text.charCodeAt(end - 1) <= 32) end--;
      if (start > 0 || end < text.length) text = text.slice(start, end);
      return text.indexOf("\t") < 0 && text.indexOf("\n") < 0 &&
        text.indexOf("\r") < 0 ? text : text.replace(/[\t\n\r]/g, "");
    },
    tilefinchURLEncode = (value, pattern) =>
      value.replace(pattern, (char) => encodeURIComponent(char)),
    tilefinchURLInput = (value) =>
      tilefinchURLEncode(tilefinchURLTrim(value), /[^\x21-\x7e]/gu),
    /* ws and wss resolve as http and https, and a backslash before the
       query is a slash, as in every special URL. */
    tilefinchURLAsHTTP = (text) => {
      if ((text.charCodeAt(0) | 32) === 119)
        text = text.replace(/^ws(s?):/i, "http$1:");
      return text.indexOf("\\") < 0 ? text :
        text.replace(/^[^?#]*/, (head) => head.replace(/\\/g, "/"));
    },
    tilefinchURLScheme = (text) => {
      const match = /^([A-Za-z][A-Za-z0-9+.-]*):/.exec(text);
      return match ? match[1].toLowerCase() : "";
    },
    /* Schemes the URL Standard calls special; ws and wss resolve as http
       and https, whose host and default port rules they share. ftp and
       file are not represented here. */
    tilefinchURLSpecial = Object.assign(Object.create(null), {
      http: "80", https: "443", ws: "80", wss: "443", ftp: "21", file: "",
    });
  const tilefinchURLPath = (value) => {
    value = tilefinchUSVString(value);
    if (!value.startsWith("/")) value = "/" + value;
    return value.replace(/[^\x21-\x7e]|[?#]/gu,
      (char) => encodeURIComponent(char));
  },
    tilefinchURLHash = (value) => {
      value = tilefinchUSVString(value);
      if (!value) return "";
      if (value[0] === "#") value = value.slice(1);
      return "#" + value.replace(/[^\x21-\x7e]/gu,
        (char) => encodeURIComponent(char));
    };
  const tilefinchURLSearch = (value) => {
    value = tilefinchUSVString(value);
    if (!value) return "";
    if (value[0] === "?") value = value.slice(1);
    return "?" + value.replace(
      /[^\x21-\x7e]|[ #]/gu, (char) => encodeURIComponent(char));
  };
  const urlSteps = { __proto__: null };
  const TilefinchURL = class URL {
    /* Defined, not assigned, so an author setter on Object.prototype
       cannot capture a URL's parts; the browser reads location, origins
       and referrers from these fields, never the replaceable getters. */
    _href = "";
    _protocol = "";
    _host = "";
    _hostname = "";
    _port = "";
    _pathname = "";
    _search = "";
    _hash = "";
    _origin = "null";
    _prefix = "";
    _opaque = false;
    _searchParams = null;
    constructor(input, base = undefined) {
      const raw = tilefinchURLTrim(input),
        scheme = tilefinchURLScheme(raw);
      /* A base passed by script must itself be an absolute URL. A
         non-special one (data:, mailto:, about:blank, blob:, x:/) is
         parsed here; special ones go to the native resolver below. */
      let baseURL = null, baseRaw = "", baseScheme = "";
      if (base !== undefined) {
        baseRaw = tilefinchURLTrim(base);
        baseScheme = tilefinchURLScheme(baseRaw);
        if (!baseScheme) throw new TypeError("Invalid URL");
        if (!(baseScheme in tilefinchURLSpecial))
          baseURL = new TilefinchURL(baseRaw);
      }
      if (scheme === "blob" || (scheme && !(scheme in tilefinchURLSpecial))) {
        urlSteps.set.call(this, scheme === "blob" ? tilefinchURLInput(raw) : raw);
        return;
      }
      if (baseURL && !scheme) {
        /* An opaque path takes only a fragment as relative input. */
        if (raw[0] !== "#" && baseURL._opaque)
          throw new TypeError("Invalid URL");
        urlSteps.set.call(this, raw[0] === "#"
          ? baseURL._prefix + baseURL._pathname + baseURL._search + raw
          : urlSteps.resolve.call(baseURL, raw));
        return;
      }
      /* http(s), ws(s), and relative input against a special base or the
         document's own URL, which keeps its fallback (a fixture file path
         or an about:blank document still resolves relative input). */
      const own = base === undefined,
        target = scheme || baseScheme,
        resolved = target !== "ftp" && target !== "file" &&
          __tilefinchResolveURL(
            tilefinchURLAsHTTP(tilefinchURLEncode(raw, /[^\x21-\x7e]/gu)),
            own
              ? __tilefinchRealmGlobal.__tilefinchLocationHref ||
                "https://example.invalid/"
              : tilefinchURLAsHTTP(
                  tilefinchURLEncode(baseRaw, /[^\x21-\x7e]/gu)), own);
      if (!resolved) throw new TypeError("Invalid URL");
      urlSteps.setSpecial.call(this, target === "ws" || target === "wss"
        ? target + resolved.slice(resolved.indexOf(":"))
        : resolved);
    }
    _setSearchParams(search) {
      if (this._searchParams) paramSteps.replace.call(this._searchParams, search);
      else
        /* A list change rewrites only the query: its serialization is
           already percent-encoded, so neither the search setter's encoding
           nor its re-parse of the list is needed. */
        this._searchParams = new TilefinchURLSearchParams(search, (value) => {
          const query = value ? "?" + value : "";
          this._search = query;
          if (this._href)
            this._href = this._prefix + this._pathname + query + this._hash;
        });
    }
    _setBlob(href) {
      const parsed = String(href).match(/^blob:([^?#]+)(\?[^#]*)?(#.*)?$/i);
      if (!parsed) throw new TypeError("Invalid URL");
      const pathname = parsed[1],
        search = parsed[2] || "",
        hash = parsed[3] || "",
        embedded = pathname.match(
          /^([A-Za-z][A-Za-z0-9+.-]*:)\/\/([^\/?#:]+)(?::([0-9]+))?/,
        ),
        origin = embedded
          ? embedded[1].toLowerCase() + "//" + embedded[2] +
            (embedded[3] ? ":" + embedded[3] : "")
          : "null";
      this._protocol = "blob:";
      this._hostname = "";
      this._port = "";
      this._host = "";
      this._pathname = pathname;
      this._search = search;
      this._hash = hash;
      this._origin = origin;
      this._prefix = "blob:";
      this._opaque = true;
      this._href = "blob:" + pathname + search + hash;
      urlSteps.setSearchParams.call(this, search);
    }
    /* A URL whose scheme is not special, by the URL Standard's rules: an
       optional //host[:port] (an opaque host; userinfo is refused, as
       everywhere in Tilefinch), then either a hierarchical path, whose dot
       segments are removed, or an opaque path such as mailto:'s. */
    _setNonSpecial(text) {
      const parsed =
          /^([A-Za-z][A-Za-z0-9+.-]*:)(?:\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#[\s\S]*)?$/
            .exec(text),
        authority = parsed ? parsed[2] : undefined,
        hostPort = authority === undefined ? null :
          /^([^\x00\t\n\r #\/:<>?@\[\\\]^|]*)(?::([0-9]*))?$/.exec(authority);
      if (!parsed || (authority !== undefined &&
          (!hostPort || Number(hostPort[2]) > 65535)))
        throw new TypeError("Invalid URL");
      const encode = (value) => tilefinchURLEncode(value, /[^\x21-\x7e]/gu),
        hostname = hostPort ? encode(hostPort[1]) : "",
        port = hostPort && hostPort[2] ? String(Number(hostPort[2])) : "",
        host = hostname + (port ? ":" + port : ""),
        search = parsed[4] && parsed[4] !== "?" ? encode(parsed[4]) : "",
        hash = parsed[5] && parsed[5] !== "#" ? encode(parsed[5]) : "";
      let path = parsed[3];
      this._opaque = authority === undefined && path[0] !== "/";
      if (this._opaque) {
        /* Spaces stay, except one just before the query or fragment. */
        if (parsed[4] || parsed[5]) path = path.replace(/ $/, "%20");
        path = tilefinchURLEncode(path, /[^\x20-\x7e]/gu);
      } else {
        const segments = encode(path).split("/"), kept = [];
        for (let at = 1; at < segments.length; at++) {
          const segment = segments[at].toLowerCase(),
            last = at === segments.length - 1;
          if (/^(?:\.|%2e){2}$/.test(segment)) kept.pop();
          if (/^(?:\.|%2e){1,2}$/.test(segment)) {
            if (last) kept.push("");
          } else kept.push(segments[at]);
        }
        path = segments.length > 1 ? "/" + kept.join("/") : "";
      }
      this._protocol = parsed[1].toLowerCase();
      this._hostname = hostname;
      this._port = port;
      this._host = host;
      this._pathname = path;
      this._search = search;
      this._hash = hash;
      this._origin = "null";
      this._prefix = this._protocol + (authority === undefined ? "" : "//" + host);
      this._href = this._prefix + path + search + hash;
      urlSteps.setSearchParams.call(this, search);
    }
    /* Relative, non-fragment input against this hierarchical non-special
       URL, as an absolute URL for _setNonSpecial. */
    _resolve(input) {
      if (!input) return this._prefix + this._pathname + this._search;
      if (input.startsWith("//")) return this._protocol + input;
      if (input[0] === "?") return this._prefix + this._pathname + input;
      return this._prefix + (input[0] === "/" ? "" :
        this._pathname.replace(/[^\/]*$/, "") || "/") + input;
    }
    _set(href) {
      href = String(href);
      const scheme = tilefinchURLScheme(href);
      if (scheme === "blob") {
        urlSteps.setBlob.call(this, href);
        return;
      }
      if (!(scheme in tilefinchURLSpecial)) urlSteps.setNonSpecial.call(this, href);
      else urlSteps.setSpecial.call(this, href);
    }
    _setSpecial(href) {
      const parsed = href.match(
        /^([^:]+:)\/\/(\[[^\]\/?#]*\]|[^\/?#:]+)(?::([0-9]+))?([^?#]*)(\?[^#]*)?(#.*)?$/,
      );
      if (!parsed) throw new TypeError("Invalid URL");
      const serialize = (value) =>
        String(value || "").replace(/[^\x21-\x7e]/gu, (char) =>
          encodeURIComponent(char),
        ),
        protocol = parsed[1],
        hostname = parsed[2],
        port = parsed[3] || "",
        host = hostname + (port ? ":" + port : ""),
        pathname = serialize(parsed[4]) || "/",
        search = serialize(parsed[5]),
        hash = serialize(parsed[6]),
        origin = protocol + "//" + host;
      this._protocol = protocol;
      this._hostname = hostname;
      this._port = port;
      this._host = host;
      this._pathname = pathname;
      this._search = search;
      this._hash = hash;
      this._origin = origin;
      this._prefix = origin;
      this._opaque = false;
      this._href = origin + pathname + search + hash;
      urlSteps.setSearchParams.call(this, search);
    }
    _setCandidate(value) {
      try {
        const next = new TilefinchURL(value, this._href);
        urlSteps.set.call(this, next._href);
        return true;
      } catch (_) {
        return false;
      }
    }
    get href() {
      return this._href;
    }
    set href(value) {
      const input = tilefinchURLTrim(value);
      if (!tilefinchURLScheme(input)) throw new TypeError("Invalid URL");
      const next = new TilefinchURL(input);
      urlSteps.set.call(this, next._href);
    }
    get protocol() { return this._protocol; }
    set protocol(value) {
      if (this._protocol === "blob:") return;
      const scheme = tilefinchURLScheme(tilefinchUSVString(value) + ":");
      /* A URL never changes between a special and a non-special scheme. */
      if (scheme && (scheme in tilefinchURLSpecial) ===
          (this._protocol.slice(0, -1) in tilefinchURLSpecial))
        urlSteps.setCandidate.call(this, 
          scheme + ":" + this._href.slice(this._protocol.length));
    }
    get hostname() { return this._hostname; }
    set hostname(value) {
      if (this._opaque) return;
      value = tilefinchUSVString(value);
      if (!value || /[\s\/?#@]/.test(value)) return;
      urlSteps.setCandidate.call(this, this._protocol + "//" + value +
        (this._port ? ":" + this._port : "") + this._pathname +
        this._search + this._hash);
    }
    get port() { return this._port; }
    set port(value) {
      if (this._opaque) return;
      value = tilefinchUSVString(value);
      if (value && (!/^[0-9]+$/.test(value) || Number(value) > 65535)) return;
      if (value === tilefinchURLSpecial[this._protocol.slice(0, -1)])
        value = "";
      urlSteps.setCandidate.call(this, this._protocol + "//" + this._hostname +
        (value ? ":" + value : "") + this._pathname +
        this._search + this._hash);
    }
    get host() { return this._host; }
    set host(value) {
      if (this._opaque) return;
      value = tilefinchUSVString(value);
      if (!value || /[\s\/?#@]/.test(value)) return;
      const colon = value.indexOf(":", value.startsWith("[")
        ? value.indexOf("]") + 1 : 0);
      if (colon === value.length - 1) value = value.slice(0, -1);
      if ((colon < 0 || colon === value.length) && this._port)
        value += ":" + this._port;
      urlSteps.setCandidate.call(this, this._protocol + "//" + value + this._pathname +
        this._search + this._hash);
    }
    get pathname() { return this._pathname; }
    set pathname(value) {
      if (this._opaque) return;
      urlSteps.setCandidate.call(this, this._prefix + tilefinchURLPath(value) +
        this._search + this._hash);
    }
    get hash() { return this._hash || ""; }
    set hash(value) {
      const hash = tilefinchURLHash(value);
      this._hash = hash;
      if (this._href)
        this._href = this._prefix + this._pathname + this._search + hash;
    }
    get origin() { return this._origin; }
    /* Tilefinch's URL layer refuses userinfo outright (src/url.c), so no URL
       it represents carries credentials: both read as empty and, as for a
       URL that cannot have credentials, setting them changes nothing. */
    get username() { return ""; }
    set username(value) { tilefinchUSVString(value); }
    get password() { return ""; }
    set password(value) { tilefinchUSVString(value); }
    get searchParams() {
      return this._searchParams;
    }
    get search() {
      return this._search || "";
    }
    set search(value) {
      const search = tilefinchURLSearch(value);
      if (this._searchParams) paramSteps.replace.call(this._searchParams, search);
      this._search = search;
      if (this._href)
        this._href = this._prefix + this._pathname + search + this._hash;
    }
    toString() {
      return this._href;
    }
    toJSON() {
      return this._href;
    }
  };
  /* The parser's own steps are not members of the interface: they leave
     the page-visible prototype for this private table. */
  for (const name of ["setSearchParams", "resolve", "setCandidate",
      "setSpecial", "setBlob", "setNonSpecial", "set"]) {
    urlSteps[name] = TilefinchURL.prototype["_" + name];
    delete TilefinchURL.prototype["_" + name];
  }
  for (const name of ["_append", "_appendDecoded", "_replace", "notify"]) {
    paramSteps[name[0] === "_" ? name.slice(1) : name] =
      TilefinchURLSearchParams.prototype[name];
    delete TilefinchURLSearchParams.prototype[name];
  }
  for (const key of Reflect.ownKeys(TilefinchURL.prototype))
    if (typeof key === "string" && key[0] === "_")
      Object.defineProperty(TilefinchURL.prototype, key, {
        configurable: false, enumerable: false, writable: false,
      });
  /* URL.parse and URL.canParse follow the URL Standard: without a base, a
     relative input fails. (The constructor still resolves such input
     against the document URL, as it always has here.) */
  const parseURL = (url, base) => {
    if (base === undefined) {
      const text = tilefinchUSVString(url).replace(/^[\x00-\x20]+/, "");
      if (!/^[A-Za-z][A-Za-z0-9+.-]*:/.test(text)) return null;
    } else if (parseURL(base) === null) return null;
    try {
      return new TilefinchURL(url, base);
    } catch (_) {
      return null;
    }
  };
  Object.defineProperties(TilefinchURL, Object.getOwnPropertyDescriptors({
    canParse(url, base = undefined) {
      if (arguments.length < 1)
        throw new TypeError("URL.canParse requires 1 argument");
      return parseURL(url, base) !== null;
    },
    parse(url, base = undefined) {
      if (arguments.length < 1)
        throw new TypeError("URL.parse requires 1 argument");
      return parseURL(url, base);
    },
  }));
  __tilefinchRealmGlobal.URL = TilefinchURL;
  /* Repeated reads of the same link (e.g. comparing it with a list of
     sheets) need only its serialization. Keep one bounded string tuple,
     never a node or mutable URL. Read the live base before every lookup. */
  {
    let lastValue, lastBase, lastHref;
    domShared.resolveLink = (value, base) => {
      if (lastHref !== undefined && lastValue === value && lastBase === base)
        return lastHref;
      const href = new TilefinchURL(value, base)._href;
      if (typeof value === "string" && typeof base === "string" &&
          value.length <= 1024 && base.length <= 1024 && href.length <= 1024) {
        lastValue = value;
        lastBase = base;
        lastHref = href;
      }
      return href;
    };
  }
  domShared.reflectSourceURL = (element, value) => {
    /* SVG and generic elements don't have HTML's URL-reflecting src. */
    if (element.namespaceURI !== "http://www.w3.org/1999/xhtml" ||
        !/^(?:audio|embed|frame|iframe|img|input|script|source|track|video)$/
          .test(element.localName)) return value;
    const text = tilefinchUSVString(value);
    try { return new TilefinchURL(text, element.baseURI).href; }
    catch { return text; }
  };
  __tilefinchRealmGlobal.URLSearchParams = TilefinchURLSearchParams;
  if (__tilefinchRealmGlobal.TextEncoder === undefined)
    __tilefinchRealmGlobal.TextEncoder = class TextEncoder {
      get encoding() {
        return "utf-8";
      }
      encode(input = "") {
        return encodeUtf8Native(trustedStringToWellFormed(String(input)));
      }
      /* Native encodes of the part that can fit, a chunk at a time (a
         64 Ki-unit chunk stays under the encoder's bound), and one copy
         per chunk. At most `room` UTF-16 units fit, since each takes a
         byte or more. A chunk that does not fit is copied up to its last
         whole sequence, and `read` counts the units those bytes came
         from. */
      encodeInto(source, destination) {
        if (!(destination instanceof TrustedUint8Array))
          throw new TypeError("Uint8Array destination required");
        const text = String(source), room = destination.length;
        let read = 0, written = 0;
        while (read < text.length && written < room) {
          let end = read + Math.min(room - written, 65536);
          const last = text.charCodeAt(end - 1);
          if (last >= 55296 && last <= 56319) end++;
          const units = text.slice(read, end),
            bytes = encodeUtf8Native(trustedStringToWellFormed(units));
          if (bytes.length <= room - written) {
            destination.set(bytes, written);
            read += units.length;
            written += bytes.length;
            continue;
          }
          let cut = room - written;
          while (cut > 0 && (bytes[cut] & 192) === 128) cut--;
          const kept = bytes.subarray(0, cut),
            decoded = decodeUtf8ValidNative
              ? decodeUtf8ValidNative(kept, false) : null;
          if (decoded !== null) read += decoded.length;
          else
            for (let at = 0; at < cut; at++)
              if ((kept[at] & 192) !== 128) read += kept[at] >= 240 ? 2 : 1;
          destination.set(kept, written);
          written += cut;
          break;
        }
        return { read, written };
      }
    };
  if (__tilefinchRealmGlobal.TextDecoder === undefined) {
    /* Matches js_utf8_decode_valid() and the buffered fetch/XHR response
       ceiling. Keeping one bound lets admitted complete responses use the
       native validation/string-construction path instead of an O(n) series
       of interpreted string appends. */
    const textDecoderMaximumBytes = 1024 * 1024;
    /* Length of a trailing UTF-8 sequence that is a valid prefix still
       missing bytes (0 when the input ends on a boundary or the tail is
       invalid, which the decoder reports as usual). */
    const utf8IncompleteTailLength = (bytes) => {
      const length = bytes.length;
      for (let back = 1; back <= 3 && back <= length; back++) {
        const lead = bytes[length - back];
        if ((lead & 0xc0) === 0x80) continue;
        const need = lead >= 0xc2 && lead <= 0xdf ? 1
          : lead >= 0xe0 && lead <= 0xef ? 2
          : lead >= 0xf0 && lead <= 0xf4 ? 3 : 0;
        if (need < back) return 0;
        if (back >= 2) {
          const second = bytes[length - back + 1];
          const lower = lead === 0xe0 ? 0xa0 : lead === 0xf0 ? 0x90 : 0x80;
          const upper = lead === 0xed ? 0x9f : lead === 0xf4 ? 0x8f : 0xbf;
          if (second < lower || second > upper) return 0;
        }
        return back;
      }
      return 0;
    };
    __tilefinchRealmGlobal.TextDecoder = class TextDecoder {
      constructor(label = "utf-8", options = {}) {
        /* The Encoding Standard's labels and single-byte tables are the
           ones the document parser uses (text_encoding.c). */
        const name = encodingNameNative(trustedString(label));
        if (name === null)
          throw new RangeError("The encoding label is not supported");
        this.encoding = trustedStringLower(name);
        this._encodingKind = this.encoding === "utf-8" ? 0
          : this.encoding === "utf-16le" ? 2
          : this.encoding === "utf-16be" ? 3 : 1;
        this.fatal = !!options.fatal;
        this.ignoreBOM = !!options.ignoreBOM;
        this._pending = new Uint8Array();
        this._bomSeen = false;
      }
      decode(input, options = {}) {
        let bytes;
        if (input === undefined) bytes = new Uint8Array();
        else if (input instanceof ArrayBuffer) bytes = new Uint8Array(input);
        else if (ArrayBuffer.isView(input))
          bytes = new Uint8Array(
            input.buffer,
            input.byteOffset,
            input.byteLength,
          );
        else throw new TypeError("BufferSource required");
        const stream = !!options.stream;
        if (this._encodingKind === 1) {
          if (bytes.length > textDecoderMaximumBytes)
            throw new RangeError("decoded input exceeds bounded size");
          const decoded = decodeBytesNative(
            this.encoding, bytes, this.fatal);
          if (decoded === null)
            throw new TypeError("invalid " + this.encoding + " data");
          return decoded;
        }
        const hadPending = this._pending.length !== 0;
        if (hadPending) {
          if (this._pending.length + bytes.length > textDecoderMaximumBytes)
            throw new RangeError("decoded input exceeds bounded size");
          const joined = new Uint8Array(this._pending.length + bytes.length);
          joined.set(this._pending);
          joined.set(bytes, this._pending.length);
          bytes = joined;
        }
        this._pending = new Uint8Array();
        if (bytes.length > textDecoderMaximumBytes)
          throw new RangeError("decoded input exceeds bounded size");
        if (this._encodingKind > 1) {
          /* UTF-16: strip a leading BOM here, carry an odd byte or a final
             high surrogate while streaming, and decode the rest natively. */
          const big = this._encodingKind === 3;
          let start = 0,
            end = bytes.length;
          if (!this.ignoreBOM && !this._bomSeen && end >= 2 &&
              bytes[0] === (big ? 0xfe : 0xff) &&
              bytes[1] === (big ? 0xff : 0xfe)) start = 2;
          if (stream) {
            end -= (end - start) & 1;
            const high = end - start >= 2 ? bytes[end - (big ? 2 : 1)] : 0;
            if (high >= 0xd8 && high <= 0xdb) end -= 2;
            if (end !== bytes.length) this._pending = bytes.slice(end);
            if (end > start || start) this._bomSeen = true;
          } else this._bomSeen = false;
          const decoded = decodeBytesNative(
            this.encoding, bytes.subarray(start, end), this.fatal);
          if (decoded === null) {
            this._pending = new Uint8Array();
            this._bomSeen = false;
            throw new TypeError("invalid " + this.encoding + " data");
          }
          return decoded;
        }
        if (!stream && !hadPending && decodeUtf8ValidNative) {
          const decoded = decodeUtf8ValidNative(
            bytes, !this.ignoreBOM && !this._bomSeen);
          if (decoded !== null) {
            this._bomSeen = false;
            return decoded;
          }
        } else if (decodeUtf8ValidNative) {
          /* Streamed chunks: decode the complete, valid prefix natively and
             carry a trailing sequence that is a valid but unfinished prefix
             to the next call, as the loop below would. Anything invalid
             falls through to the loop, so replacement characters and fatal
             errors appear in the same call as before. */
          const cut = stream
            ? bytes.length - utf8IncompleteTailLength(bytes)
            : bytes.length;
          const decoded = cut === 0
            ? ""
            : decodeUtf8ValidNative(
                cut === bytes.length ? bytes : bytes.subarray(0, cut),
                !this.ignoreBOM && !this._bomSeen);
          if (decoded !== null) {
            if (stream) {
              if (cut !== 0) this._bomSeen = true;
              if (cut !== bytes.length) this._pending = bytes.slice(cut);
            } else {
              this._bomSeen = false;
            }
            return decoded;
          }
        }
        let out = "",
          i = 0;
        const invalid = () => {
          if (this.fatal) {
            this._pending = new Uint8Array();
            this._bomSeen = false;
            throw new TypeError("invalid UTF-8");
          }
          out += trustedStringFromCodePoint(null, 65533);
          this._bomSeen = true;
        };
        while (i < bytes.length) {
          const start = i,
            a = bytes[i];
          let cp = 0,
            need = 0,
            firstLower = 128,
            firstUpper = 191;
          if (a <= 127) {
            cp = a;
            i++;
          } else if (a >= 194 && a <= 223) {
            cp = a & 31;
            need = 1;
          } else if (a >= 224 && a <= 239) {
            cp = a & 15;
            need = 2;
            if (a === 224) firstLower = 160;
            else if (a === 237) firstUpper = 159;
          } else if (a >= 240 && a <= 244) {
            cp = a & 7;
            need = 3;
            if (a === 240) firstLower = 144;
            else if (a === 244) firstUpper = 143;
          } else {
            invalid();
            i++;
            continue;
          }
          if (need) {
            let valid = true;
            let invalidAt = 0;
            for (let j = 1; j <= need && start + j < bytes.length; j++) {
              const b = bytes[i + j];
              if (
                b < (j === 1 ? firstLower : 128) ||
                b > (j === 1 ? firstUpper : 191)
              ) {
                valid = false;
                invalidAt = j;
                break;
              }
              cp = (cp << 6) | (b & 63);
            }
            if (!valid) {
              invalid();
              /* Consume the valid prefix of the malformed sequence, then
                 reconsume the first non-continuation byte as required by
                 the Encoding Standard's UTF-8 decoder state machine. */
              i = start + invalidAt;
              continue;
            }
            if (start + need >= bytes.length) {
              if (stream) {
                this._pending = bytes.slice(start);
                break;
              }
              invalid();
              i = bytes.length;
              break;
            }
            i += need + 1;
          }
          if (!this._bomSeen) {
            this._bomSeen = true;
            if (!this.ignoreBOM && cp === 65279) continue;
          }
          out += trustedStringFromCodePoint(null, cp);
        }
        if (!stream) {
          if (this._pending.length) invalid();
          this._pending = new Uint8Array();
          this._bomSeen = false;
        }
        return out;
      }
    };
  }
  const BlobTextDecoder = TextDecoder,
    decodeBlobText = TextDecoder.prototype.decode,
    blobURLs = new Map(),
    blobStates = new WeakMap(),
    fileStates = new WeakMap(),
    blobStateOf = (blob) => {
      const state = trustedWeakMapGet(blobStates, blob);
      if (!state)
        throw new TypeError("Blob method called on incompatible receiver");
      return state;
    },
    blobBytes = (blob) => blobStateOf(blob).bytes,
    blobBytesCopy = (blob) => {
      const state = blobStateOf(blob);
      const copy = new TrustedUint8Array(state.length);
      trustedUint8ArraySet(copy, state.bytes);
      return copy;
    },
    /* Stay below TextDecoder's per-call limit even with a few pending
       bytes. Reuse one decoder to preserve BOM and split code points. */
    decodeBlob = (blob, encoding) => {
      const { bytes, length } = blobStateOf(blob),
        decoder = new BlobTextDecoder(encoding);
      let text = "", at = 0;
      do {
        const end = length - at > 524288 ? at + 524288 : length;
        text += trustedFunctionApply(decodeBlobText, decoder, [
          /* TextDecoder's BufferSource handling can invoke author code;
             never expose even a view into the private Blob buffer. */
          copyBlobRange(bytes, at, end - at),
          { stream: end < length }]);
        at = end;
      } while (at < length);
      return text;
    },
    /* The view itself never escapes. Passing it to the typed-array
       constructor snapshots just its range without calling a species hook. */
    copyBlobRange = (bytes, offset, length) => new TrustedUint8Array(
      new TrustedUint8Array(trustedTypedArrayBuffer(bytes), offset, length)),
    blobIndex = (value, length) => {
      const number = +value || 0;
      /* Clamping to the Blob's smaller range gives the same endpoints
         as IDL's [Clamp] long long, including both infinities. For the
         remaining fractions round to nearest, breaking ties toward even. */
      if (number <= -length) return 0;
      if (number >= length) return length;
      const magnitude = number < 0 ? -number : number,
        integer = magnitude | 0, fraction = magnitude - integer,
        offset = fraction > 0.5 || (fraction === 0.5 && (integer & 1))
          ? integer + 1 : integer;
      return number < 0 && offset !== 0 ? length - offset : offset;
    };
  /* Blob bytes live in realm ArrayBuffers, which the realm heap limit and
     the page Budget bound, so neither Blobs nor blob: URLs have a cap of
     their own. A URL holds its Blob, not a copy. */
  const blobURLIdentifier = () => {
      const bytes = new TrustedUint8Array(16);
      cryptoRandomFillNative(bytes);
      bytes[6] = (bytes[6] & 15) | 64;
      bytes[8] = (bytes[8] & 63) | 128;
      let hex = "";
      for (let index = 0; index < bytes.length; index++)
        hex += bytes[index].toString(16).padStart(2, "0");
      return (
        hex.slice(0, 8) + "-" + hex.slice(8, 12) + "-" +
        hex.slice(12, 16) + "-" + hex.slice(16, 20) + "-" + hex.slice(20)
      );
    };
  const normalizeBlobType = (value) => {
    if (value === undefined) return "";
    const type = trustedWebIDLString(value);
    /* Reject the entire value before case folding: a non-ASCII character
       like U+212A can lowercase to ASCII. */
    for (let i = 0; i < type.length; i++) {
      const code = trustedCharCodeAt(type, i);
      if (code < 0x20 || code > 0x7e) return "";
    }
    return trustedStringLower(type);
  };
  const blobTextChunkUnits = 4096;
  const blobStringBytes = (text, buffer, offset) => {
    let written = 0;
    for (let start = 0; start < text.length;) {
      let end = text.length - start > blobTextChunkUnits
        ? start + blobTextChunkUnits : text.length;
      if (end < text.length) {
        const last = trustedCharCodeAt(text, end - 1);
        const next = trustedCharCodeAt(text, end);
        if (last >= 0xd800 && last <= 0xdbff && next >= 0xdc00 && next <= 0xdfff)
          end++;
      }
      const chunk = trustedStringToWellFormed(trustedStringSlice(text, start, end));
      written += buffer === undefined
        ? blobUtf8ChunkNative(chunk)
        : blobUtf8ChunkNative(chunk, buffer, offset + written);
      start = end;
    }
    return written;
  };
  const TilefinchBlob = class Blob {
    constructor(parts = [], options = {}) {
      if (parts === null || parts === undefined || !parts[Symbol.iterator])
        throw new TypeError("Blob parts must be iterable");
      const chunks = [];
      let size = 0, scratch = 0;
      for (const part of parts) {
        let bytes, text, byteLength;
        const blobState = trustedWeakMapGet(blobStates, part);
        if (blobState) {
          bytes = blobState.bytes;
          byteLength = blobState.length;
        } else if (trustedIsArrayBuffer(part)) {
          /* ArrayBuffer is a realm-specific constructor. Check its internal
             slot through the captured getter so Worker and frame buffers are
             copied as bytes rather than silently stringified. */
          bytes = new TrustedUint8Array(part);
          byteLength = bytes.byteLength;
        } else if (ArrayBuffer.isView(part)) {
          bytes = new Uint8Array(
            part.buffer, part.byteOffset, part.byteLength);
          byteLength = bytes.byteLength;
        } else {
          /* Coerce once, and keep the primitive rather than all encoded
             bytes. UTF-8 uses at least one byte per UTF-16 code unit. */
          text = trustedString(part);
          if (text.length) {
            const units = text.length < blobTextChunkUnits
              ? text.length : blobTextChunkUnits + 1;
            /* A UTF-16 slice, its well-formed replacement and the UTF-8
               conversion may overlap. Leave room for only one chunk. */
            const needed = units * 7 + 2048;
            if (needed > scratch) scratch = needed;
            const charge = size + text.length + scratch;
            if (!blobFitsNative(charge))
              throw new RangeError("Blob exceeds the page's memory");
            /* String.slice and charCodeAt flatten ropes. Do it at most once,
               and only when its backing and the result can both fit. */
            text = blobUtf8ChunkNative(text, charge);
          }
          byteLength = blobStringBytes(text);
        }
        chunks[chunks.length] = { bytes, text, length: byteLength };
        size += byteLength;
      }
      if (!blobFitsNative(size + scratch))
        throw new RangeError("Blob exceeds the page's memory");
      const retained = new TrustedUint8Array(size);
      const buffer = trustedTypedArrayBuffer(retained);
      let at = 0;
      for (let i = 0; i < chunks.length; i++) {
        const chunk = chunks[i];
        if (chunk.text === undefined)
          trustedUint8ArraySet(retained, chunk.bytes, at);
        else
          blobStringBytes(chunk.text, buffer, at);
        at += chunk.length;
      }
      trustedWeakMapSet(blobStates, this, {
        bytes: retained,
        length: size,
        type: normalizeBlobType(options?.type),
      });
    }
    get size() {
      return blobBytes(this).byteLength;
    }
    get type() {
      const state = trustedWeakMapGet(blobStates, this);
      if (!state) throw new TypeError("Illegal invocation");
      return state.type;
    }
    arrayBuffer() {
      return Promise.resolve(blobBytesCopy(this).buffer);
    }
    /* Decoded in streamed 512 KiB pieces, under TextDecoder's 1 MiB call
       bound, so any Blob the heap holds reads as text; a failure rejects. */
    text() {
      try {
        return Promise.resolve(decodeBlob(this, "utf-8"));
      } catch (error) {
        return Promise.reject(error);
      }
    }
    bytes() {
      return Promise.resolve(blobBytesCopy(this));
    }
    stream() {
      let { bytes } = blobStateOf(this);
      const length = trustedTypedArrayLength(bytes);
      let offset = 0;
      return new ReadableStream({
        pull(controller) {
          if (!bytes || offset >= length) {
            bytes = null;
            controller.close();
            return;
          }
          const remaining = length - offset;
          const count = remaining < 4096 ? remaining : 4096;
          try {
            const chunk = copyBlobRange(bytes, offset, count);
            offset += count;
            if (offset === length) bytes = null;
            controller.enqueue(chunk);
            if (offset === length) controller.close();
          } catch (error) {
            bytes = null;
            throw error;
          }
        },
        cancel() {
          bytes = null;
        },
      });
    }
    slice(start = 0, end = undefined, type = "") {
      const state = blobStateOf(this),
        from = blobIndex(start, state.length),
        to = end === undefined ? state.length : blobIndex(end, state.length),
        length = to > from ? to - from : 0,
        normalizedType = normalizeBlobType(type),
        result = { __proto__: TilefinchBlob.prototype };
      if (!blobFitsNative(length))
        throw new RangeError("Blob exceeds the page's memory");
      trustedWeakMapSet(blobStates, result, {
        bytes: copyBlobRange(state.bytes, from, length),
        length,
        type: normalizedType,
      });
      return result;
    }
  };
  __tilefinchRealmGlobal.Blob = TilefinchBlob;
  __tilefinchRealmGlobal.__tilefinchBlobBytes = blobBytesCopy;
  __tilefinchRealmGlobal.__tilefinchBlobText = (blob, encoding) =>
    decodeBlob(blob, trustedString(encoding || "utf-8"));
  const TilefinchFile = __tilefinchRealmGlobal.File = class File extends TilefinchBlob {
    constructor(parts, name, options = {}) {
      if (arguments.length < 2)
        throw new TypeError("File requires parts and a name");
      super(parts, options);
      const filename = trustedStringToWellFormed(trustedWebIDLString(name));
      const supplied = options?.lastModified;
      let modified;
      if (supplied === undefined) {
        modified = Date.now();
      } else {
        /* Web IDL long long: ToNumber, truncate, then wrap to 64 bits.
           Remainder keeps small negative timestamps exact. */
        const midpoint = 2 ** 63, span = 2 ** 64;
        modified = Math.trunc(+supplied) % span || 0;
        if (modified >= midpoint) modified -= span;
        else if (modified < -midpoint) modified += span;
      }
      trustedWeakMapSet(fileStates, this, {
        name: filename,
        lastModified: modified,
      });
    }
    get name() {
      const state = trustedWeakMapGet(fileStates, this);
      if (!state) throw new TypeError("Illegal invocation");
      return state.name;
    }
    get lastModified() {
      const state = trustedWeakMapGet(fileStates, this);
      if (!state) throw new TypeError("Illegal invocation");
      return state.lastModified;
    }
    get webkitRelativePath() {
      if (!trustedWeakMapGet(fileStates, this)) throw new TypeError("Illegal invocation");
      return "";
    }
  };
  domShared.fileName = (value) => trustedWeakMapGet(fileStates, value)?.name;
  __tilefinchRealmGlobal.FileList = class FileList {
    constructor(files = []) {
      const retained = trustedArrayFrom(files).slice(0, 32);
      this.length = retained.length;
      for (let index = 0; index < retained.length; index++)
        Object.defineProperty(this, index, {
          value: retained[index],
          enumerable: true,
        });
      Object.defineProperty(this, "_files", { value: retained });
    }
    item(index) {
      return this._files[Number(index)] || null;
    }
    [Symbol.iterator]() {
      return this._files[Symbol.iterator]();
    }
  };
  const inputFileLists = new WeakMap(),
    NativeFileList = __tilefinchRealmGlobal.FileList;
  /* Captured and removed before author code. Only a user-selected basename
     and bounded bytes enter the realm, never a local path. */
  __tilefinchRealmGlobal.__tilefinchSelectedFile = (handle, name, type, data) => {
    const control = wrap(handle);
    if (!control) return false;
    const file = new TilefinchFile([data], name, { type });
    trustedWeakMapSet(inputFileLists, control, new NativeFileList([file]));
    browserDispatch(control, trustedEvent(newEvent("input", { bubbles: true, composed: true })));
    browserDispatch(control, trustedEvent(newEvent("change", { bubbles: true })));
    return true;
  };
  Object.defineProperty(HTMLInputElement.prototype, "files", {
    configurable: true,
    get() {
      if (__tilefinchControlType(this) !== "file") return null;
      let files = inputFileLists.get(this);
      if (!files) {
        files = new FileList();
        inputFileLists.set(this, files);
      }
      return files;
    },
    set(value) {
      if (value !== null && !(value instanceof FileList))
        throw new TypeError("files must be a FileList or null");
      if (__tilefinchControlType(this) !== "file") return;
      inputFileLists.set(this, value || new FileList());
    },
  });
  const nativeParserFormOwner = __tilefinchRealmGlobal.__tilefinchParserFormOwner,
    nativeHasParserFormOwners =
      __tilefinchRealmGlobal.__tilefinchHasParserFormOwners,
    nativeDomVersion = __tilefinchRealmGlobal.__tilefinchDomVersion,
    formControlCache = new WeakMap(),
    parserFormOwner = (control) => {
      if (!control?.isConnected || control.__handle === undefined)
        return null;
      const handle = nativeParserFormOwner?.(control.__handle);
      return handle === null || handle === undefined
        ? null
        : __tilefinchRealmGlobal.__tilefinchWrap?.(handle) || null;
    },
    nativeFormOwner = (control) => {
      const explicit = control?.getAttribute?.("form");
      if (explicit != null && control.isConnected) {
        const candidate = explicit
          ? control.getRootNode()?.getElementById?.(explicit) : null;
        return candidate instanceof HTMLFormElement ? candidate : null;
      }
      return parserFormOwner(control) || control?.closest?.("form") || null;
    },
    /* HTML "listed elements" (image inputs excluded) owned by `form`, in
       tree order. The native selector engine finds the candidates, so only
       controls pay for the owner check; walking every descendant through
       script cost chatgpt.com 6 ms per access on the host (its composer
       reads form.elements.namedItem() on every update). */
    listedControlSelector =
      "button,fieldset,input,object,output,select,textarea",
    formControls = (form, imageSubmitter = null) => {
    const values = [],
      seen = new Set(),
      fieldsetOwner = form instanceof HTMLFieldSetElement,
      customSelector =
        __tilefinchRealmGlobal.__tilefinchFormAssociatedSelector?.() || "",
      ownerOf = (child) => {
        const internals =
          __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(child);
        if (internals) {
          try {
            return internals.form;
          } catch (_) {
            return null;
          }
        }
        return nativeFormOwner(child);
      },
      listed = (child) => {
        const tag = String(child.localName || "").toLowerCase();
        if (tag === "input")
          return child === imageSubmitter ||
            String(child.getAttribute("type") || "").toLowerCase() !==
            "image";
        return tag === "button" || tag === "fieldset" || tag === "object" ||
          tag === "output" || tag === "select" || tag === "textarea" ||
          !!__tilefinchRealmGlobal.__tilefinchFormAssociatedCustomElement?.(child);
      },
      append = (child) => {
        if (seen.has(child) || !listed(child)) return false;
        if (!fieldsetOwner && ownerOf(child) !== form) return false;
        seen.add(child);
        values.push(child);
        return true;
      },
      selector = customSelector
        ? listedControlSelector + "," + customSelector
        : listedControlSelector;
    for (const child of form.querySelectorAll(selector)) append(child);
    let outside = false;
    if (!fieldsetOwner && nativeHasParserFormOwners?.())
      for (const child of document.querySelectorAll(selector))
        if (!form.contains(child) && parserFormOwner(child) === form)
          outside = append(child) || outside;
    if (!fieldsetOwner && form.id)
      for (const child of document.querySelectorAll("[form]"))
        if (!form.contains(child) && child.getAttribute("form") === form.id)
          outside = append(child) || outside;
    if (outside)
      values.sort((left, right) => {
        if (left === right) return 0;
        const position = left.compareDocumentPosition(right);
        return position & Node.DOCUMENT_POSITION_FOLLOWING ? -1 : 1;
      });
    Object.defineProperty(values, "item", {
      value: (index) => values[Number(index)] ?? null,
    });
    Object.defineProperty(values, "namedItem", {
      value: (name) =>
        values.find(
          (control) =>
            control.name === String(name) || control.id === String(name),
        ) ?? null,
    });
    return values;
  },
    /* Membership changes only with the DOM (or a new form-associated
       definition), so a list is reused until the native structural version
       moves: tree changes and id/form/type writes, not the class and style
       churn of a framework update. Like HTMLFormControlsCollection it cannot
       be modified by the page. */
    /* The form's current cache entry, or null where there is no native
       version to key one on. */
    formControlEntry = (form) => {
      const version = nativeDomVersion?.(true),
        custom = domShared.formDefinitionCount;
      if (typeof version !== "number" || version < 0) return null;
      const cached = formControlCache.get(form);
      if (cached && cached.version === version && cached.custom === custom)
        return cached;
      const entry = {
        version,
        custom,
        values: Object.freeze(formControls(form)),
        names: null,
      };
      formControlCache.set(form, entry);
      return entry;
    },
    cachedFormControls = (form) =>
      formControlEntry(form)?.values ?? formControls(form);
  /* Set below, once the select helpers it captures exist. */
  domShared.formOwner = nativeFormOwner;
  let formCollections;
  Object.defineProperties(HTMLFormElement.prototype, {
    elements: {
      configurable: true,
      get() {
        return formCollections().publishedFormControls(this);
      },
    },
    length: {
      configurable: true,
      get() {
        return cachedFormControls(this).length;
      },
    },
  });
  /* DOM0 form access (form.user.value, form[0]): a named-properties object
     between HTMLFormElement.prototype and HTMLElement.prototype, like a
     browser's. It answers only keys nothing above it defines, so a control
     named "action" or "submit" never hides the form's own member from the
     page or from the browser's code (a browser lets it). Lookups of members
     further down pay one trap. */
  {
    const below = Object.getPrototypeOf(HTMLFormElement.prototype),
      target = Object.create(below);
    let resolving = false;
    Object.setPrototypeOf(HTMLFormElement.prototype, new Proxy(target, {
      get(object, key, receiver) {
        const value = Reflect.get(object, key, receiver);
        /* Symbols and the browser's own "__" probes are never names, and
           must not load the module. */
        if (value !== undefined || resolving || typeof key !== "string" ||
            key === "" || key.startsWith("__") || key in object ||
            !(receiver instanceof HTMLFormElement))
          return value;
        resolving = true;
        try {
          return formCollections().formNamedProperty(receiver, key);
        } finally {
          resolving = false;
        }
      },
    }));
  }
  /* The form owner's scope for an inline event handler of one of its
     controls (dom.js): HTMLFormElement's named properties (listed controls by
     id or name, LegacyOverrideBuiltIns) ahead of its members, so
     `onclick="user.value"` reads a sibling control. The name table follows
     every DOM mutation, including name and id writes; between mutations each
     identifier the handler resolves through this scope costs one map probe. */
  __tilefinchRealmGlobal.__tilefinchFormHandlerScope = (form) => {
    let version = -1,
      names = null;
    const named = (key) => {
      if (typeof key !== "string") return null;
      const current = nativeDomVersion?.(false);
      if (names === null || current !== version || !(current >= 0)) {
        names = new Map();
        for (const control of cachedFormControls(form))
          for (const name of [control.id, control.name])
            if (name && !names.has(name)) names.set(name, control);
        version = current;
      }
      return names.get(key) ?? null;
    };
    return new Proxy(form, {
      has: (target, key) => named(key) !== null || Reflect.has(target, key),
      get: (target, key) => named(key) ?? Reflect.get(target, key, target),
      set: (target, key, value) => Reflect.set(target, key, value, target),
    });
  };
  Object.defineProperties(HTMLFieldSetElement.prototype, {
    elements: {
      configurable: true,
      get() {
        return cachedFormControls(this);
      },
    },
    form: {
      configurable: true,
      get() {
        return nativeFormOwner(this);
      },
    },
  });
  /* Dirty control state (values, selectedness, checkedness defaults) is
     the script-side source of truth, so it is never evicted: a table holds
     one entry per live control that script or the user changed, keyed by
     its native handle so it outlives the wrapper. The retirement hook below
     deletes a node's entries when the native node itself is released, which
     bounds every table by the page's live nodes. Script-side (detached
     document) controls have no handle and live in a WeakMap instead. */
  /* Reads, resets and node retirement must not allocate either side.
     Capture constructors at bootstrap, not on the first author edit. */
  const controlStateTable = () => ({ handles: null, objects: null }),
    /* Stored values are never undefined, so a miss reads as undefined. */
    controlStateGet = (table, control) => {
      const handle = control?.__handle;
      return handle !== undefined
        ? (table.handles ? trustedMapGet(table.handles, handle) : undefined)
        : (table.objects ? trustedWeakMapGet(table.objects, control) : undefined);
    },
    controlStateHas = (table, control) => controlStateGet(table, control) !== undefined,
    controlStateSet = (table, control, value) => {
      const handle = control?.__handle;
      if (handle !== undefined) {
        /* The control's slot outlives its wrapper while this names it. */
        __tilefinchKeepNodeHandle(handle);
        trustedMapSet(table.handles ??= new TrustedMap(), handle, value);
      } else trustedWeakMapSet(table.objects ??= new TrustedWeakMap(), control, value);
      return value;
    },
    controlStateDelete = (table, control) => {
      const handle = control?.__handle;
      if (handle !== undefined) {
        if (table.handles) trustedMapDelete(table.handles, handle);
      } else if (table.objects) trustedWeakMapDelete(table.objects, control);
    },
    /* Runs inside native node retirement: captured intrinsic only. */
    controlStateRetire = (table, handle) => table.handles && trustedMapDelete(table.handles, handle),
    selectList = (values) => {
      Object.defineProperty(values, "item", {
        value: (index) => values[Number(index)] ?? null,
        configurable: true,
      });
      return values;
    },
    /* The list of options: one native query rather than a wrapper and a
       child collection per descendant. */
    selectOptions = (select) =>
      selectList(
        select?.__handle !== undefined
          ? trustedArrayFrom(select.querySelectorAll("option"))
          : trustedArrayFrom(select?.children || []).flatMap((child) =>
              child instanceof HTMLOptionElement
                ? [child]
                : trustedArrayFrom(child.children || []).filter(
                    (option) => option instanceof HTMLOptionElement,
                  ),
            ),
      ),
    optionOwner = (option) => option.closest("select"),
    /* Share selectedness with controller activation and history restore. */
    optionState = option => option.__handle === undefined
      ? option.getAttribute(optionMarker) : nativeGetAttribute(option.__handle, optionMarker),
    rawOptionSelected = option => {
      const dirty = optionState(option);
      return dirty == null ? option.hasAttribute("selected") : dirty === "true";
    },
    optionDisabledForSelection = (option) => {
      if (option.hasAttribute("disabled")) return true;
      const group = option.parentElement;
      return group?.localName === "optgroup" && group.hasAttribute("disabled");
    },
    nativeSelectChoice = __tilefinchRealmGlobal.__tilefinchSelectChoice,
    singleChoice = (select, options, reset) => {
      if (select.__handle !== undefined) {
        const handle = nativeSelectChoice(select.__handle, reset);
        return handle == null ? null : wrap(handle);
      }
      // Wrapper-only trees have no native option nodes yet.
      const explicit = options.filter(reset
        ? option => option.hasAttribute("selected") : rawOptionSelected);
      if (explicit.length) return explicit[explicit.length - 1];
      if (!reset && options.some(option => optionState(option) != null)) return null;
      return parseInt(select.getAttribute("size"), 10) > 1 ? null
        : options.find(option => !optionDisabledForSelection(option));
    },
    computeSelectedOptions = (select, options) => {
      if (select.multiple) return options.filter(rawOptionSelected);
      const selected = singleChoice(select, options, false);
      return selected ? [selected] : [];
    };
  /* One select's options and selection, reused while neither the DOM (the
     native version moves with every script mutation and parser growth) nor
     any selectedness changed. Reading option.selected for every option
     (FormData, a select's activation default, frameworks syncing a model)
     is then linear in the options instead of quadratic. */
  let selectionMemo = null,
    selectionEpoch = 0;
  const selectionOf = (select) => {
      const version = nativeDomVersion?.(false),
        memo = selectionMemo;
      if (
        memo !== null &&
        memo.select === select &&
        memo.epoch === selectionEpoch &&
        typeof version === "number" &&
        version >= 0 &&
        memo.version === version
      )
        return memo;
      const options = selectOptions(select),
        selected = computeSelectedOptions(select, options);
      selectionMemo = {
        select,
        version,
        epoch: selectionEpoch,
        options,
        selected,
        set: new Set(selected),
      };
      return selectionMemo;
    },
    selectedOptionSet = (select) => selectionOf(select).selected,
    selectedContentCandidates = (select) =>
      trustedArrayFrom(select.querySelectorAll("selectedcontent")).filter(
        (candidate) => {
          let at = candidate.parentElement;
          for (let depth = 0; at && depth < 64; depth++, at = at.parentElement) {
            if (at === select) return true;
            const tag = String(at.localName).toLowerCase();
            if (
              tag === "select" ||
              tag === "option" ||
              tag === "selectedcontent"
            )
              return false;
          }
          return false;
        },
      ),
    selectedContentSnapshots = new WeakMap(),
    syncSelectedContent = (select) => {
      const candidates = selectedContentCandidates(select);
      if (!candidates.length) return;
      const enabled = select.multiple ? null : candidates[0],
        selected = enabled ? selectedOptionSet(select)[0] ?? null : null;
      for (let index = 0; index < candidates.length; index++) {
        const candidate = candidates[index],
          source = candidate === enabled ? selected : null,
          signature = source ? String(source.innerHTML || "") : "",
          previous = selectedContentSnapshots.get(candidate);
        if (
          previous?.source === source &&
          previous.signature === signature
        )
          continue;
        const clones = source
          ? trustedArrayFrom(source.childNodes).map((child) => child.cloneNode(true))
          : [];
        candidate.replaceChildren(...clones);
        selectedContentSnapshots.set(candidate, { source, signature });
      }
    };
  const nativeSetAttribute = __tilefinchRealmGlobal.__tilefinchSetAttribute,
    nativeGetAttribute = __tilefinchRealmGlobal.__tilefinchGetAttribute,
    optionMarker = "data-tilefinch-option-selected";
  /* Records an option's dirty selectedness and tells native layout and the
     controller through the option's marker attribute. The marker is
     written natively: it is browser state, not an author mutation, so it
     queues no MutationObserver record, and an unchanged option is not
     rewritten (select.value on a long list touches only the options whose
     state moved). */
  const markOptionSelected = (option, selected) => {
    selectionEpoch++;

    const marker = selected ? "true" : "false";
    if (option.__handle === undefined) {
      option.setAttribute(optionMarker, marker);
      return;
    }
    if (nativeGetAttribute(option.__handle, optionMarker) !== marker)
      nativeSetAttribute(option.__handle, optionMarker, marker);
  };
  __tilefinchRealmGlobal.__tilefinchOptionSelected = (option) => {
    const select = optionOwner(option);
    return select instanceof HTMLSelectElement
      ? selectionOf(select).set.has(option)
      : rawOptionSelected(option);
  };
  __tilefinchRealmGlobal.__tilefinchSetOptionSelected = (option, selected) => {
    selected = !!selected;
    const select = optionOwner(option);
    if (select instanceof HTMLSelectElement && !select.multiple &&
        (selected || selectedOptionSet(select)[0] === option))
      for (const peer of selectionOf(select).options)
        if (peer !== option && rawOptionSelected(peer)) markOptionSelected(peer, false);
    markOptionSelected(option, selected);
    if (select instanceof HTMLSelectElement) syncSelectedContent(select);
  };
  __tilefinchRealmGlobal.__tilefinchSelectValue = (select) => {
    const option = selectedOptionSet(select)[0];
    return option ? option.value : "";
  };
  __tilefinchRealmGlobal.__tilefinchSetSelectValue = (select, value) => {
    const options = selectOptions(select),
      chosen = options.find((option) => option.value === String(value)) || null;
    for (const peer of options) markOptionSelected(peer, peer === chosen);
    syncSelectedContent(select);
  };
  domShared.selectMultipleRemoved = (select) => {
    const options = selectOptions(select);
    let kept = false;
    for (let i = options.length - 1; i >= 0; i--) {
      const option = options[i];
      if (!rawOptionSelected(option)) continue;
      if (kept) markOptionSelected(option, false);
      else kept = true;
    }
    syncSelectedContent(select);
  };
  /* The SameObject selectedOptions collection lives on the select wrapper
     (it closes over it): a handle-keyed table would pin the wrapper and so
     the node for the life of the page. */
  const selectedCollections = createPrivateSlot(),
    liveSelectedOptions = (select) => {
      let collection = selectedCollections.get(select);
      if (collection) return collection;
      const values = () => selectedOptionSet(select),
        target = {
          item(index) {
            return values()[Number(index)] ?? null;
          },
          namedItem(name) {
            name = String(name);
            if (!name) return null;
            return (
              values().find(
                (option) => option.id === name || option.name === name,
              ) ?? null
            );
          },
          [Symbol.iterator]() {
            return values()[Symbol.iterator]();
          },
        };
      collection = new Proxy(target, {
        get(object, key) {
          if (key === "length") return values().length;
          if (typeof key === "string" && /^\d+$/.test(key))
            return values()[Number(key)];
          return object[key];
        },
        has(object, key) {
          if (key === "length") return true;
          if (typeof key === "string" && /^\d+$/.test(key))
            return Number(key) < values().length;
          return key in object;
        },
      });
      selectedCollections.set(select, collection);
      return collection;
    };
  const selectedIndexOf = (select) => {
      const selection = selectionOf(select),
        selected = selection.selected[0];
      return selected ? selection.options.indexOf(selected) : -1;
    },
    setSelectedIndex = (select, value) => {
      const index = Number(value) | 0, {options, selected} = selectionOf(select),
        chosen = options[index] || null;
      for (const peer of options)
        if (peer !== chosen && (peer === selected[0] || rawOptionSelected(peer)))
          markOptionSelected(peer, false);
      if (chosen) markOptionSelected(chosen, true);
      syncSelectedContent(select);
    };
  /* The DOM0 collections live in the lazy forms.js module, built on the
     first read that needs one; what it reads is captured now. */
  const formCollectionInputs = {
      selectionOf,
      selectedIndexOf,
      setSelectedIndex,
      formControlEntry,
      formControls,
      /* Installed after this module; read when used, as above. */
      controlType: (control) => __tilefinchControlType(control),
      createPrivateSlot,
      collectionPrototype: HTMLCollection.prototype,
      doc: document,
      Node,
      HTMLInputElement,
      HTMLOptionElement,
      HTMLOptGroupElement,
      domException: (message, name) => new DOMException(message, name),
      MapType: Map,
      ownKeys: Reflect.ownKeys,
      descriptor: Object.getOwnPropertyDescriptor,
      ProxyType: Proxy,
      DateType: Date,
      objectCreate: Object.create,
      defineProperty: Object.defineProperty,
      defineProperties: Object.defineProperties,
    },
    ensureFormsBootstrap = __tilefinchRealmGlobal.__tilefinchEnsureFormsBootstrap;
  let formCollectionMembers = null;
  formCollections = () => {
    if (formCollectionMembers) return formCollectionMembers;
    ensureFormsBootstrap();
    const create = __tilefinchRealmGlobal.__tilefinchCreateFormCollections;
    delete __tilefinchRealmGlobal.__tilefinchCreateFormCollections;
    return (formCollectionMembers = create(formCollectionInputs));
  };
  domShared.formCollections = formCollections;
  domShared.removeSelectOption = (select, index) =>
    formCollections().removeOptionAt(select, index);
  Object.defineProperties(HTMLSelectElement.prototype, {
    options: {
      configurable: true,
      get() {
        return formCollections().liveOptions(this);
      },
    },
    length: {
      configurable: true,
      get() {
        return selectionOf(this).options.length;
      },
      set(value) {
        formCollections().setOptionsLength(this, value);
      },
    },
    multiple: {
      configurable: true,
      get() {
        return this.hasAttribute("multiple");
      },
      set(value) {
        this.toggleAttribute("multiple", !!value);
        if (value) syncSelectedContent(this);
      },
    },
    selectedIndex: {
      configurable: true,
      get() {
        return selectedIndexOf(this);
      },
      set(value) {
        setSelectedIndex(this, value);
      },
    },
    selectedOptions: {
      configurable: true,
      get() {
        return liveSelectedOptions(this);
      },
    },
  });
  HTMLSelectElement.prototype.item = function item(index) {
    return selectOptions(this)[Number(index)] ?? null;
  };
  HTMLSelectElement.prototype.namedItem = function namedItem(name) {
    name = String(name);
    if (!name) return null;
    return (
      selectOptions(this).find(
        (option) => option.id === name || option.name === name,
      ) ?? null
    );
  };
  HTMLSelectElement.prototype.add = function add(option, before = null) {
    formCollections().addOption(this, option, before);
  };
  Object.defineProperties(HTMLOptionElement.prototype, {
    index: {
      configurable: true,
      get() {
        const select = optionOwner(this);
        return select instanceof HTMLSelectElement
          ? selectOptions(select).indexOf(this)
          : 0;
      },
    },
    defaultSelected: {
      configurable: true,
      get() {
        return this.hasAttribute("selected");
      },
      set(value) {
        this.toggleAttribute("selected", !!value);
      },
    },
    label: {
      configurable: true,
      get() {
        const label = this.getAttributeNS(null, "label");
        return label === null
          ? String(this.textContent).replace(/\s+/g, " ").trim()
          : label;
      },
      set(value) {
        this.setAttribute("label", String(value));
      },
    },
  });
  __tilefinchRealmGlobal.Option = function Option(
    text = "",
    value,
    defaultSelected = false,
    selected = false,
  ) {
    const option = document.createElement("option");
    option.textContent = String(text);
    if (value !== undefined) option.setAttribute("value", String(value));
    if (defaultSelected) option.setAttribute("selected", "");
    if (selected) option.selected = true;
    return option;
  };
  Option.prototype = HTMLOptionElement.prototype;
  const textareaValues = controlStateTable(),
    textareaDefaultValue = (textarea) =>
      trustedArrayFrom(textarea.childNodes || [])
        .filter((node) => node.nodeType === Node.TEXT_NODE)
        .map((node) => node.data)
        .join(""),
    normalizeLineBreaks = (value) => String(value).replace(/\r\n?/g, "\n");
  __tilefinchRealmGlobal.__tilefinchTextAreaValue = (textarea) =>
    normalizeLineBreaks(
      controlStateGet(textareaValues, textarea) ??
        textareaDefaultValue(textarea),
    );
  __tilefinchRealmGlobal.__tilefinchSetTextAreaValue = (textarea, value) => {
    const text = value === null ? "" : String(value);
    controlStateDelete(userEditedValues, textarea);
    controlStateSet(textareaValues, textarea, text);
    __tilefinchSetControlValue(textarea.__handle, text);
  };
  Object.defineProperty(HTMLTextAreaElement.prototype, "defaultValue", {
    configurable: true,
    get() {
      return textareaDefaultValue(this);
    },
    set(value) {
      this.textContent = String(value);
    },
  });
  const inputTypes = new Set([
      "hidden",
      "text",
      "search",
      "tel",
      "url",
      "email",
      "password",
      "date",
      "month",
      "week",
      "time",
      "datetime-local",
      "number",
      "range",
      "color",
      "checkbox",
      "radio",
      "file",
      "submit",
      "image",
      "reset",
      "button",
    ]),
    textValueTypes = new Set([
      "text",
      "search",
      "tel",
      "url",
      "email",
      "password",
    ]),
    dateValuePatterns = {
      date: /^\d{4,}-\d{2}-\d{2}$/,
      month: /^\d{4,}-\d{2}$/,
      week: /^\d{4,}-W\d{2}$/,
      time: /^\d{2}:\d{2}(?::\d{2}(?:\.\d+)?)?$/,
      "datetime-local": /^\d{4,}-\d{2}-\d{2}T\d{2}:\d{2}(?::\d{2}(?:\.\d+)?)?$/,
    };
  const floatingPointInput = /^-?(?:[0-9]+(?:\.[0-9]+)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?$/,
    trimInputSpace = (value) => value.replace(/^[\t\n\f\r ]+|[\t\n\f\r ]+$/g, ""),
    isCalendarDate = (value) => {
      const year = value.slice(0, -6), month = Number(value.slice(-5, -3)),
        day = Number(value.slice(-2));
      if (!/[1-9]/.test(year) || month < 1 || month > 12 || day < 1)
        return false;
      /* A Gregorian cycle repeats every 400 years, even outside Date's range. */
      const cycle = Number(year.slice(-4));
      return day <= (month === 2
        ? (cycle % 4 === 0 && (cycle % 100 !== 0 || cycle % 400 === 0) ? 29 : 28)
        : (month === 4 || month === 6 || month === 9 || month === 11 ? 30 : 31));
    },
    inputNumber = value => value !== null && floatingPointInput.test(value) &&
      Number.isFinite(Number(value)) ? Number(value) : NaN,
    constraintNumber = (type, value) => {
      const pattern = dateValuePatterns[type];
      return !pattern ? inputNumber(value) : pattern.test(value)
        ? formCollections().calendarNumber(type, value, isCalendarDate) : NaN;
    },
    sanitizeInputValue = (input, type, value) => {
      if (type === "text" || type === "search" || type === "tel" ||
          type === "password")
        return /[\r\n]/.test(value) ? value.replace(/[\r\n]/g, "") : value;
      if (type === "email" || type === "url") {
        value = value.replace(/[\r\n]/g, "");
        return type === "email" && input.multiple
          ? value.split(",").map(trimInputSpace).join(",") : trimInputSpace(value);
      }
      if (dateValuePatterns[type])
        return dateValuePatterns[type].test(value) &&
          (type === "date" ? isCalendarDate(value) :
            Number.isFinite(constraintNumber(type, value)))
          ? value : "";
      if (type === "number")
        return floatingPointInput.test(value) && Number.isFinite(Number(value))
          ? value : "";
      if (type === "range") return formCollections().rangeValue(input, value, inputNumber);
      if (type === "color")
        return /^#[0-9a-f]{6}$/i.test(value) ? trustedStringLower(value) : "#000000";
      return value;
    };
  const inputType = (raw) => {
    raw = trustedStringLower(raw || "");
    return inputTypes.has(raw) ? raw : "text";
  };
  const inputValueMode = (type) =>
    type === "file" ? 2
      : type === "checkbox" || type === "radio" || type === "hidden" ||
        type === "button" || type === "submit" || type === "reset" || type === "image"
        ? 1 : 0;
  __tilefinchRealmGlobal.__tilefinchControlType = (control) => {
    const tag = String(control.tagName).toLowerCase(),
      raw = String(control.getAttribute("type") || "").toLowerCase();
    if (tag === "button")
      return ["submit", "reset", "button"].includes(raw) ? raw : "submit";
    return inputType(raw);
  };
  const inputValues = controlStateTable(), userEditedValues = controlStateTable();
  __tilefinchRealmGlobal.__tilefinchInputValue = (input) => {
    const type = __tilefinchControlType(input),
      attribute = input.getAttribute("value");
    if (type === "file") return "";
    if (inputValueMode(type) === 1)
      return attribute ?? (type === "checkbox" || type === "radio" ? "on" : "");
    const dirty = controlStateGet(inputValues, input);
    if (dirty !== undefined) return dirty;
    return sanitizeInputValue(input, type, attribute || "");
  };
  __tilefinchRealmGlobal.__tilefinchSetInputValue = (input, value) => {
    const type = __tilefinchControlType(input);
    if (inputValueMode(type) === 1) {
      input.setAttribute("value", value === null ? "" : String(value));
      return;
    }
    if (type === "file") {
      if (value === null || String(value) === "") {
        inputFileLists.delete(input);
        return;
      }
      throw new DOMException(
        "File input values may only be cleared", "InvalidStateError");
    }
    const text = sanitizeInputValue(input, type, value === null ? "" : String(value));
    controlStateDelete(userEditedValues, input);
    controlStateSet(inputValues, input, text);
    __tilefinchSetControlValue(input.__handle, text);
  };
  const resetInputValue = (input) => {
    if (__tilefinchControlType(input) === "file") inputFileLists.delete(input);
    controlStateDelete(userEditedValues, input);
    controlStateDelete(inputValues, input);
    __tilefinchSetControlValue(input.__handle, __tilefinchInputValue(input));
  };
  domShared.inputAttributeChanged = (input, name, oldValue, value) => {
    if (oldValue === value) return;
    if (name === "type") {
      const oldType = inputType(oldValue), type = inputType(value);
      if (oldType === type) return;
      const selects = /^(text|search|tel|url|password)$/;
      if (selects.test(type) && !selects.test(oldType)) {
        input.__selectionStart = input.__selectionEnd = 0;
        input.__selectionDirection = "none";
      }
      const oldMode = inputValueMode(oldType), mode = inputValueMode(type);
      if (oldMode !== mode) {
        if (oldMode === 0 && mode === 1) {
          const previous = controlStateGet(inputValues, input) ??
            sanitizeInputValue(input, oldType, input.getAttribute("value") || "");
          if (previous !== "") input.setAttribute("value", previous);
        }
        if (oldMode === 2 || mode === 2) inputFileLists.delete(input);
        resetInputValue(input);
      } else if (mode === 0) {
        const dirty = controlStateGet(inputValues, input);
        if (dirty !== undefined)
          controlStateSet(inputValues, input, sanitizeInputValue(input, type, dirty));
        __tilefinchSetControlValue(input.__handle, __tilefinchInputValue(input));
      }
    }
    if (name === "type" || name === "name" || name === "form" ||
        (name === "checked" && oldValue === null))
      domShared.radioGroupChanged(input);
  };
  __tilefinchRealmGlobal.__tilefinchSyncNativeControlValue = (control, value) => {
    const tag = String(control?.localName || control?.tagName).toLowerCase();
    if (tag === "input")
      controlStateSet(inputValues, control, String(value ?? ""));
    else if (tag === "textarea")
      controlStateSet(textareaValues, control, String(value ?? ""));
    if (tag === "input" || tag === "textarea") {
      controlStateSet(userEditedValues, control, true);
      __tilefinchSetControlValue(control.__handle, String(value ?? ""));
    }
  };
  /* A page fullscreen state is deliberately singular and presentation-only.
     Native code owns the viewport/chrome transition; JavaScript retains the
     standards-facing element identity and events. */
  let fullscreenElement = null;
  const dispatchFullscreenChange = (element) => {
      browserDispatch(element?.isConnected ? element : document,
        newEvent("fullscreenchange", { bubbles: true }));
    },
    leaveFullscreen = (fromHost = false) => {
      const previous = fullscreenElement;
      if (!previous) return true;
      if (!fromHost && !__tilefinchSetFullscreen(0, 0)) return false;
      fullscreenElement = null;
      dispatchFullscreenChange(previous);
      return true;
    };
  Object.defineProperties(document, {
    fullscreenElement: {
      configurable: true,
      enumerable: true,
      get() {
        if (fullscreenElement && !fullscreenElement.isConnected)
          leaveFullscreen(false);
        return fullscreenElement;
      },
    },
    fullscreenEnabled: {
      configurable: true,
      enumerable: true,
      get: () => true,
    },
    webkitFullscreenElement: {
      configurable: true,
      enumerable: true,
      get() { return document.fullscreenElement; },
    },
  });
  Element.prototype.requestFullscreen = function requestFullscreen() {
    return new Promise((resolve, reject) => {
      if (!this.isConnected || !__tilefinchSetFullscreen(this.__handle, 1)) {
        const error = new DOMException(
          "Fullscreen requires a connected element and user activation",
          "NotAllowedError",
        );
        browserDispatch(this,
          newEvent("fullscreenerror", { bubbles: true }));
        reject(error);
        return;
      }
      const previous = fullscreenElement;
      fullscreenElement = this;
      dispatchFullscreenChange(previous || this);
      resolve();
    });
  };
  Element.prototype.webkitRequestFullscreen =
    Element.prototype.requestFullscreen;
  /* Chrome's wording for a document with no fullscreen element. */
  const exitFullscreen = () => new Promise((resolve, reject) => {
      if (!fullscreenElement) {
        reject(new TypeError("Document not active"));
        return;
      }
      if (!leaveFullscreen(false)) {
        reject(new DOMException("Could not leave fullscreen", "InvalidStateError"));
        return;
      }
      resolve();
    }),
    /* The prefixed form returns nothing, as in Chrome. */
    webkitExitFullscreen = () => { exitFullscreen().catch(() => {}); };
  document.exitFullscreen = exitFullscreen;
  document.webkitExitFullscreen = webkitExitFullscreen;
  __tilefinchRealmGlobal.__tilefinchExitFullscreenFromHost = () => leaveFullscreen(true);
  /* Node-state cleanups run inside native node retirement (dom.js): no
     author code may run there, so the retired fullscreen element leaves
     fullscreen now and its fullscreenchange is dispatched from a task. */
  __tilefinchRealmGlobal.__tilefinchRegisterNativeNodeStateCleanup?.((handle) => {
    const previous = fullscreenElement;
    if (!previous || previous.__handle !== handle) return;
    fullscreenElement = null;
    __tilefinchRealmGlobal.__tilefinchScheduleTask?.(
      () => dispatchFullscreenChange(previous), 0);
  });

  const indeterminateState = controlStateTable(),
    detachedCheckedState = new WeakMap(),
    nativeCheckedState = __tilefinchRealmGlobal.__tilefinchControlChecked;
  delete __tilefinchRealmGlobal.__tilefinchControlChecked;
  __tilefinchRealmGlobal.__tilefinchRegisterNativeNodeStateCleanup?.((handle) => {
    controlStateRetire(textareaValues, handle);
    controlStateRetire(inputValues, handle);
    controlStateRetire(userEditedValues, handle);
    controlStateRetire(indeterminateState, handle);
  });
  delete __tilefinchRealmGlobal.__tilefinchRegisterNativeNodeStateCleanup;
  Object.defineProperty(HTMLInputElement.prototype, "indeterminate", {
    configurable: true,
    get() {
      return controlStateGet(indeterminateState, this) || false;
    },
    set(value) {
      value = !!value;
      controlStateSet(indeterminateState, this, value);
      this.toggleAttribute("data-tilefinch-indeterminate", value);
    },
  });
  __tilefinchRealmGlobal.__tilefinchCopyFormCloneState = (source, clone, deep = false) => {
    const copyControl = (from, to) => {
      if (!from || !to) return;
      const tag = String(from.localName || "").toLowerCase();
      if (tag === "input") {
        to.value = from.value;
        const state = checkedState(from);
        if (state >= 0) checkedState(to, state);
        to.indeterminate = from.indeterminate;
      } else if (tag === "textarea") {
        to.value = from.value;
      } else if (tag === "option") {
        to.selected = from.selected;
      }
    };
    copyControl(source, clone);
    /* One native query instead of six live collections per clone. */
    if (!deep || (typeof source?.querySelector === "function"
                  && !source.querySelector("input,textarea,option")))
      return;
    for (const tag of ["input", "textarea", "option"]) {
      const fromControls = source.getElementsByTagName?.(tag) || [],
        toControls = clone?.getElementsByTagName?.(tag) || [],
        count = Math.min(fromControls.length, toControls.length);
      for (let index = 0; index < count; index++)
        copyControl(fromControls[index], toControls[index]);
    }
  };
  /* Native layout, selectors and the controller share the live state.
     The content attribute remains the default exactly as authored. */
  const checkedState = (input, state = undefined) => {
    const handle = input.__handle;
    if (handle !== undefined)
      return state === undefined ? nativeCheckedState(handle)
        : nativeCheckedState(handle, state);
    if (state === undefined) return detachedCheckedState.get(input) ?? -1;
    if (state < 0) detachedCheckedState.delete(input);
    else detachedCheckedState.set(input, state);
    return true;
  },
    isChecked = (input) => {
      const state = checkedState(input);
      return state < 0 ? input.hasAttribute("checked") : (state & 1) !== 0;
    },
    /* Index names once per validation/reset, never across calls. Recheck
       structural version after author callbacks (including invalid). */
    withRadioBatch = (form, run) => {
      const outer = radioBatch;
      radioBatch = { form };
      try { return run(); } finally { radioBatch = outer; }
    },
    radioPeers = function* (input) {
      const name = input.name, root = input.getRootNode();
      if (!name || root === input) return;
      const owner = nativeFormOwner(input),
        batch = radioBatch && owner === radioBatch.form ? radioBatch : null,
        version = batch && nativeDomVersion?.(true);
      let peers;
      if (typeof version === "number" && version >= 0) {
        if (batch.version !== version || batch.root !== root) {
          peers = root.querySelectorAll("input");
          if (peers.length <= 2048) {
            const groups = new TrustedMap();
            for (const peer of peers) {
              if (!(peer instanceof HTMLInputElement) ||
                  __tilefinchControlType(peer) !== "radio" ||
                  nativeFormOwner(peer) !== owner) continue;
              const key = peer.name, group = trustedMapGet(groups, key);
              if (group) group.push(peer);
              else trustedMapSet(groups, key, [peer]);
            }
            batch.groups = groups;
            batch.root = root;
            batch.version = version;
          }
        }
        if (batch.version === version && batch.root === root) {
          const group = trustedMapGet(batch.groups, name);
          if (group) for (const peer of group) if (peer !== input) yield peer;
          return;
        }
      }
      peers ??= root?.querySelectorAll("input");
      for (let index = 0; peers && index < peers.length; index++) {
        const peer = peers[index];
        if (peer !== input && peer instanceof HTMLInputElement &&
            __tilefinchControlType(peer) === "radio" && peer.name === name &&
            nativeFormOwner(peer) === owner)
          yield peer;
      }
    },
    restoreChoices = (states, cancelled = false) => {
      for (let index = 0; index < states.length; index++) {
        const [item, state, wasChecked] = states[index];
        /* Cancellation rolls back the live toggle, not an authored change
           to the checked attribute in the click handler. The clicked
           control also remains dirty, like any other activation. */
        checkedState(item, cancelled && index === 0
          ? (wasChecked ? 3 : 2)
          : cancelled && state < 0 && item.defaultChecked !== wasChecked
            ? Number(wasChecked) : state);
      }
      /* A radio the handler checked meanwhile gives way to the restored one. */
      if (cancelled)
        for (let index = 1; index < states.length; index++)
          domShared.radioGroupChanged(states[index][0]);
    },
    setChecked = (input, checked, authored = false, keepState = false) => {
      const original = checkedState(input),
        states = [[input, original, original < 0 ? input.defaultChecked : !!(original & 1)]];
      /* Prepare the rollback records before any shared state is changed. */
      if (checked && __tilefinchControlType(input) === "radio") {
        for (const peer of radioPeers(input)) {
          if (!isChecked(peer)) continue;
          states.push([peer, checkedState(peer), true]);
        }
      }
      if (!keepState &&
          !checkedState(input, authored ? -1 : (checked ? 3 : 2))) return null;
      for (let index = 1; index < states.length; index++) {
        const [peer, prior] = states[index];
        if (!checkedState(peer, prior >= 2 ? 2 : 0)) {
          for (let rollback = 0; rollback < index; rollback++) {
            const [item, old] = states[rollback];
            checkedState(item, old);
          }
          return null;
        }
      }
      return states;
    };
  let radioBatch = null;
  domShared.setChecked = setChecked;
  domShared.isChecked = isChecked;
  domShared.restoreChoices = restoreChoices;
  const apply = Reflect.apply, readAttribute = Element.prototype.getAttribute,
    queryOne = Element.prototype.querySelector,
    queryAll = Element.prototype.querySelectorAll,
    GROUPED = "input[name][type=radio i],details[open][name]";
  domShared.radioGroupChanged = (input) => {
    if (inputType(apply(readAttribute, input, ["type"])) === "radio" && isChecked(input))
      setChecked(input, true, false, true);
  };
  /* A script insertion's node and descendants join their radio groups and
     details name groups (the inserted node itself, when a details, dom.js
     handles). It runs between the insertion and its mutation records: the
     bootstrap's own queries, one native match to skip a subtree with
     neither (no list built), and nothing thrown into the insertion. */
  domShared.groupsInserted = (node) => {
    try {
      if (node instanceof HTMLInputElement) domShared.radioGroupChanged(node);
      else if (node instanceof Element && apply(queryOne, node, [GROUPED]) !== null) {
        const items = apply(queryAll, node, [GROUPED]);
        for (let index = 0; index < items.length; index++)
          if (items[index] instanceof HTMLInputElement)
            domShared.radioGroupChanged(items[index]);
          else domShared.enforceDetailsGroup(items[index], false);
      }
    } catch (_) {}
  };
  const resetChecked = (input) => {
    setChecked(input, input.defaultChecked, true);
  };
  Object.defineProperties(HTMLInputElement.prototype, {
    list: {
      configurable: true, enumerable: true,
      get() {
        const id = this.getAttribute("list");
        if (!id || /^(hidden|password|checkbox|radio|file|submit|image|reset|button)$/
          .test(inputType(this.getAttribute("type")))) return null;
        const match = this.getRootNode().getElementById?.(id);
        return match?.localName === "datalist" ? match : null;
      },
    },
    /* Reflects the value attribute; a control the user or script has not
       edited shows it at once. */
    defaultValue: {
      configurable: true,
      enumerable: true,
      get() {
        return this.getAttribute("value") ?? "";
      },
      set(value) {
        this.setAttribute("value", String(value));
        if (this.__handle !== undefined && !controlStateHas(inputValues, this))
          __tilefinchSetControlValue(this.__handle, __tilefinchInputValue(this));
      },
    },
    defaultChecked: {
      configurable: true,
      enumerable: true,
      get() {
        return this.hasAttribute("checked");
      },
      set(value) {
        this.toggleAttribute("checked", !!value);
      },
    },
  });
  const validityToken = {}, validityObjects = new WeakMap();
  let validityOwner;
  class ValidityState {
    #control;
    constructor(token, control) {
      if (token !== validityToken) throw new TypeError("Illegal constructor");
      this.#control = control;
    }
    static {
      validityOwner = (state) => state.#control;
    }
  }
  __tilefinchRealmGlobal.ValidityState = ValidityState;
  const validityKeys = domShared.validityKeys = ["valueMissing",
    "typeMismatch", "patternMismatch", "tooLong", "tooShort",
    "rangeUnderflow", "rangeOverflow", "stepMismatch", "badInput",
    "customError"];
  /* ElementInternals' validity is a ValidityState too, over its own flags
     (flag(key) answers each key, valid included). */
  domShared.validityState = (flag) => new ValidityState(validityToken, flag);
  for (const key of [...validityKeys, "valid"]) {
    Object.defineProperty(ValidityState.prototype, key, {
      configurable: true, enumerable: true,
      get() {
        const owner = validityOwner(this);
        return typeof owner === "function" ? owner(key)
          : controlValidity(owner, key)[key];
      },
    });
  }
  const liveValidity = function validity() {
    let value = trustedWeakMapGet(validityObjects, this);
    if (!value) {
      value = new ValidityState(validityToken, this);
      trustedWeakMapSet(validityObjects, this, value);
    }
    return value;
  };
  /* Constraint validation's checks and messages are the lazy
     validation.js module, built the first time a control validates. */
  const ensureValidationBootstrap =
    __tilefinchRealmGlobal.__tilefinchEnsureValidationBootstrap;
  let validation = null;
  const constraintValidation = () => {
    if (validation) return validation;
    ensureValidationBootstrap();
    const create = __tilefinchRealmGlobal.__tilefinchCreateConstraintValidation;
    delete __tilefinchRealmGlobal.__tilefinchCreateConstraintValidation;
    return (validation = create({
      String, Number, HTMLTextAreaElement, textValueTypes, numberValueTypes,
      inputNumber, constraintNumber, controlStateHas, userEditedValues,
      isChecked, radioPeers,
    }));
  };
  const reflectedInteger = (name, fallback) => ({
      configurable: true,
      get() {
        const value = this.getAttribute(name);
        return value === null ? fallback : Number.parseInt(value, 10);
      },
      set(value) {
        this.setAttribute(name, String(Number(value)));
      },
    }),
    controlWillValidate = (control) => {
      if (control.disabled || control.readOnly) return false;
      const type = String(control.type || "text").toLowerCase();
      return !["hidden", "button", "reset", "submit", "image"].includes(type);
    },
    /* One ValidityState flag computes only its own check (`only`); valid
       and the form methods compute them all. */
    controlValidity = (control, only) =>
      constraintValidation().controlValidity(control, only),
    validationDescriptors = {
      form: {
        configurable: true,
        get() {
          return nativeFormOwner(this);
        },
      },
      required: reflectBoolean("required"),
      readOnly: reflectBoolean("readOnly"),
      minLength: reflectedInteger("minlength", -1),
      maxLength: reflectedInteger("maxlength", -1),
      pattern: {
        configurable: true,
        get() {
          return this.getAttribute("pattern") || "";
        },
        set(value) {
          this.setAttribute("pattern", String(value));
        },
      },
      min: {
        configurable: true,
        get() {
          return this.getAttribute("min") || "";
        },
        set(value) {
          this.setAttribute("min", String(value));
        },
      },
      max: {
        configurable: true,
        get() {
          return this.getAttribute("max") || "";
        },
        set(value) {
          this.setAttribute("max", String(value));
        },
      },
      step: {
        configurable: true,
        get() {
          return this.getAttribute("step") || "";
        },
        set(value) {
          this.setAttribute("step", String(value));
        },
      },
      willValidate: {
        configurable: true,
        get() {
          return controlWillValidate(this);
        },
      },
      validity: {
        configurable: true,
        get: liveValidity,
      },
      validationMessage: {
        configurable: true,
        get() {
          return constraintValidation().validationMessage(this);
        },
      },
    };
  for (const prototype of [
    HTMLInputElement.prototype,
    HTMLTextAreaElement.prototype,
    HTMLSelectElement.prototype,
  ]) {
    Object.defineProperties(prototype, validationDescriptors);
    prototype.setCustomValidity = function setCustomValidity(message) {
      this.__customValidity = String(message);
    };
    prototype.checkValidity = function checkValidity() {
      if (!this.willValidate || controlValidity(this).valid) return true;
      browserDispatch(this,
        trustedEvent(newEvent("invalid", { cancelable: true })));
      return false;
    };
    prototype.reportValidity = prototype.checkValidity;
  }
  Object.defineProperties(HTMLFieldSetElement.prototype, {
    validity: {
      configurable: true,
      get: liveValidity,
    },
    validationMessage: validationDescriptors.validationMessage,
    willValidate: {
      configurable: true,
      get() {
        return false;
      },
    },
  });
  HTMLFieldSetElement.prototype.setCustomValidity = function setCustomValidity(message) {
    this.__customValidity = String(message);
  };
  HTMLFieldSetElement.prototype.checkValidity = function checkValidity() {
    return true;
  };
  HTMLFieldSetElement.prototype.reportValidity =
    HTMLFieldSetElement.prototype.checkValidity;
  const labelableControl = (element) => {
    if (
      /^(?:button|input|meter|output|progress|select|textarea)$/.test(
        String(element?.localName || "").toLowerCase(),
      )
    )
      return true;
    const internals =
      __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(element);
    if (
      !internals &&
      !__tilefinchRealmGlobal.__tilefinchFormAssociatedCustomElement?.(element)
    )
      return false;
    if (!internals) return true;
    try {
      void internals.form;
      return true;
    } catch (_) {
      return false;
    }
  };
  Object.defineProperties(HTMLLabelElement.prototype, {
    htmlFor: {
      configurable: true,
      get() {
        return this.getAttribute("for") || "";
      },
      set(value) {
        this.setAttribute("for", String(value));
      },
    },
    control: {
      configurable: true,
      get() {
        const target = this.htmlFor
          ? this.ownerDocument?.getElementById(this.htmlFor)
          : trustedArrayFrom(this.querySelectorAll("*")).find(labelableControl);
        return labelableControl(target) ? target : null;
      },
    },
    form: {
      configurable: true,
      get() {
        const control = this.control;
        if (!control) return null;
        if ("form" in control) return control.form;
        try {
          return __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(control)?.form ||
            null;
        } catch (_) {
          return null;
        }
      },
    },
  });
  /* `labels` is a NodeList (HTML, "labelable elements"). */
  const labelsForControl = (control) => {
    const labels = Object.create(NodeList.prototype),
      id = String(control.id || "");
    let count = 0;
    for (const label of document.querySelectorAll("label")) {
      if (!(label instanceof HTMLLabelElement)) continue;
      if (label.control === control || (id && label.htmlFor === id))
        Object.defineProperty(labels, count++, {
          configurable: true, enumerable: true, value: label,
        });
    }
    Object.defineProperty(labels, "length", {
      configurable: true, value: count,
    });
    return labels;
  };
  for (const prototype of [
    HTMLInputElement.prototype,
    HTMLTextAreaElement.prototype,
    HTMLSelectElement.prototype,
    HTMLButtonElement.prototype,
    HTMLOutputElement.prototype,
  ])
    Object.defineProperty(prototype, "labels", {
      configurable: true,
      get() {
        return labelsForControl(this);
      },
    });
  const outputValues = new WeakMap();
  Object.defineProperties(HTMLOutputElement.prototype, {
    form: {
      configurable: true,
      get() {
        return nativeFormOwner(this);
      },
    },
    defaultValue: {
      configurable: true,
      get() {
        return this.textContent;
      },
      set(value) {
        this.textContent = String(value);
        if (!outputValues.has(this)) outputValues.set(this, String(value));
      },
    },
    value: {
      configurable: true,
      get() {
        return outputValues.has(this)
          ? outputValues.get(this)
          : this.textContent;
      },
      set(value) {
        outputValues.set(this, String(value));
      },
    },
    willValidate: {
      configurable: true,
      get() {
        return false;
      },
    },
  });
  const numberValueTypes = new Set([
      "date",
      "month",
      "week",
      "time",
      "datetime-local",
      "number",
      "range",
    ]),
    dateValueTypes = new Set(["date", "month", "week", "time"]);
  Object.defineProperties(HTMLInputElement.prototype, {
    valueAsNumber: {
      configurable: true,
      get() {
        const type = __tilefinchControlType(this);
        if (!numberValueTypes.has(type) || this.value === "") return NaN;
        return constraintNumber(type, this.value);
      },
      set(value) {
        const number = Number(value);
        if (!Number.isFinite(number) && !Number.isNaN(number))
          throw new TypeError("valueAsNumber requires a finite number");
        const type = __tilefinchControlType(this);
        if (!numberValueTypes.has(type))
          throw new DOMException(
            "valueAsNumber does not apply to this input type",
            "InvalidStateError",
          );
        if (Number.isNaN(number)) this.value = "";
        else if (dateValuePatterns[type])
          this.value = formCollections().dateInputString(type, number);
        else this.value = String(number);
      },
    },
    valueAsDate: {
      configurable: true,
      get() {
        const type = __tilefinchControlType(this);
        if (!dateValueTypes.has(type) || !this.value)
          return null;
        const n = constraintNumber(type, this.value);
        const date = formCollections().calendarDate(type, n);
        return Number.isFinite(date.getTime()) ? date : null;
      },
      set(value) {
        if (value !== null && !(value instanceof Date))
          throw new TypeError("valueAsDate requires a Date or null");
        const type = __tilefinchControlType(this);
        if (!dateValueTypes.has(type))
          throw new DOMException(
            "valueAsDate does not apply to this input type",
            "InvalidStateError",
          );
        if (value === null || !Number.isFinite(value.getTime())) {
          this.value = "";
          return;
        }
        this.value = formCollections().dateInputString(type,
          type === "month" ? (value.getUTCFullYear() - 1970) * 12 + value.getUTCMonth()
            : type === "time" ? ((value.getTime() % 86400000) + 86400000) % 86400000
            : value.getTime());
      },
    },
  });
  const stepInput = (input, count) =>
    formCollections().stepInput(input, __tilefinchControlType(input), count, inputNumber);
  HTMLInputElement.prototype.stepUp = function stepUp(count = 1) {
    stepInput(this, count);
  };
  HTMLInputElement.prototype.stepDown = function stepDown(count = 1) {
    stepInput(this, -Number(count));
  };
  const formEnctype = reflectEnumerated(
    "enctype",
    [
      "application/x-www-form-urlencoded",
      "multipart/form-data",
      "text/plain",
    ],
    "application/x-www-form-urlencoded",
  );
  Object.defineProperties(HTMLFormElement.prototype, {
    noValidate: reflectBoolean("noValidate"),
    method: reflectEnumerated("method", ["get", "post", "dialog"], "get"),
    enctype: formEnctype,
    encoding: formEnctype,
  });
  HTMLFormElement.prototype.checkValidity = function checkValidity() {
    return withRadioBatch(this, () => {
      let valid = true;
      for (const control of formControls(this)) {
        const internals =
          __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(control);
        if (
          (typeof control.checkValidity === "function" &&
            !control.checkValidity()) ||
          (internals && !internals.checkValidity())
        )
          valid = false;
      }
      return valid;
    });
  };
  HTMLFormElement.prototype.reportValidity =
    HTMLFormElement.prototype.checkValidity;
  const performFormReset = (form, deferCustomCallbacks) => {
    const event = trustedEvent(
      newEvent("reset", { bubbles: true, cancelable: true }),
    );
    if (!browserDispatch(form, event)) return false;
    const resetCallbacks = [];
    for (const control of formControls(form)) {
      if (control instanceof HTMLInputElement) {
        resetInputValue(control);
        if (["checkbox", "radio"].includes(control.type))
          resetChecked(control);
      } else if (control instanceof HTMLTextAreaElement)
        control.value = control.defaultValue;
      else if (control instanceof HTMLSelectElement) {
        const options = selectOptions(control), multiple = control.multiple,
          chosen = multiple ? null : singleChoice(control, options, true);
        for (const option of options)
          markOptionSelected(option, multiple ? option.hasAttribute("selected") : option === chosen);
        syncSelectedContent(control);
      } else if (control instanceof HTMLOutputElement) {
        control.value = control.defaultValue;
      } else {
        const definition = control.__tilefinchCustomElementDefinition,
          callback = definition?.callbacks?.formResetCallback;
        if (typeof callback === "function")
          resetCallbacks.push([control, callback]);
      }
    }
    const invokeCustomCallbacks = () => {
      for (const [control, callback] of resetCallbacks)
        try {
          __tilefinchRealmGlobal.__tilefinchRunTask(
            "custom-element:formResetCallback",
            callback,
            control,
            [],
          );
        } catch (error) {
          __tilefinchReportUncaught(error, "custom element form reset");
        }
    };
    if (deferCustomCallbacks && resetCallbacks.length)
      queueMicrotask(invokeCustomCallbacks);
    else invokeCustomCallbacks();
    return true;
  };
  const activeFormResets = new WeakSet();
  const resetForm = (form, deferCustomCallbacks = false) => {
    if (trustedWeakSetHas(activeFormResets, form)) return false;
    trustedWeakSetAdd(activeFormResets, form);
    try {
      return withRadioBatch(form, () => performFormReset(form, deferCustomCallbacks));
    } finally {
      trustedWeakSetDelete(activeFormResets, form);
    }
  };
  HTMLFormElement.prototype.reset = function reset() {
    resetForm(this);
  };
  __tilefinchRealmGlobal.__tilefinchResetFormFromActivation = (form) =>
    resetForm(form, true);
  Object.defineProperties(HTMLButtonElement.prototype, {
    form: {
      configurable: true,
      get() {
        return nativeFormOwner(this);
      },
    },
    formNoValidate: reflectBoolean("formNoValidate"),
  });
  Object.defineProperty(
    HTMLInputElement.prototype,
    "formNoValidate",
    reflectBoolean("formNoValidate"),
  );
  const constructingFormData = new WeakSet(),
    nativeFormDirection = __tilefinchRealmGlobal.__tilefinchFormDirection,
    directionInputTypes = new Set([
      ...textValueTypes, "hidden", "submit", "reset", "button",
    ]),
    formDirection = (control, value) => {
      for (let node = control, steps = 0; node && steps < ancestorLimit; steps++) {
        const dir = node.dir;
        if (dir === "rtl" || dir === "ltr") return dir;
        if (dir === "auto" || node.localName === "bdi") {
          const rtl = node === control
            ? nativeFormDirection(0, value) : nativeFormDirection(node.__handle);
          return rtl ? "rtl" : "ltr";
        }
        if (node instanceof HTMLInputElement && node.type === "tel")
          return "ltr";
        node = node.parentElement ?? node.parentNode?.host;
      }
      return "ltr";
    };
  delete __tilefinchRealmGlobal.__tilefinchFormDirection;
  const FormData = __tilefinchRealmGlobal.FormData = class FormData {
    #items = [];
    constructor(form, submitter) {
      if (form !== undefined) {
        if (!(form instanceof HTMLFormElement))
          throw new TypeError("FormData constructor argument must be a form");
        const imageSubmitter = domShared.validateFormSubmitter(form, submitter) === "image"
          ? submitter : null;
        if (constructingFormData.has(form))
          throw new DOMException(
            "The form's entry list is being constructed", "InvalidStateError");
        constructingFormData.add(form);
        try {
          this.#collectForm(form, submitter, imageSubmitter);
          /* Event listeners can edit the entry list before it is returned.
             The event object retains a separate FormData after dispatch. */
          const entries = new FormData();
          entries.#items = this.#items;
          browserDispatch(form, trustedEvent(newEvent("formdata", {
            bubbles: true, formData: entries,
          }, "FormDataEvent")));
          this.#items = entries.#items.map(([name, value]) => [name, value]);
        } finally {
          constructingFormData.delete(form);
        }
      }
    }
    #collectForm(form, submitter, imageSubmitter) {
        for (const control of formControls(form, imageSubmitter)) {
          const name = String(
            control.name || control.getAttribute?.("name") || "",
          );
          if (control.disabled || control.hasAttribute?.("disabled")) continue;
          if (control === imageSubmitter) {
            const prefix = name ? name + "." : "";
            this.append(prefix + "x", "0");
            this.append(prefix + "y", "0");
            continue;
          }
          if (!name) continue;
          const internals =
            __tilefinchRealmGlobal.__tilefinchElementInternalsFor?.(control);
          if (internals) {
            const value = internals.__formValue;
            if (value instanceof FormData)
              for (const [entryName, entryValue] of value)
                this.append(entryName, entryValue);
            else if (value !== null) this.append(name, value);
            continue;
          }
          const tag = String(control.tagName || "").toLowerCase(),
            type = String(control.type || "").toLowerCase();
          if (control === submitter && type !== "image") {
            this.#appendControl(name, control, tag, type);
            continue;
          }
          if (
            tag === "button" ||
            tag === "output" ||
            tag === "fieldset" ||
            tag === "object" ||
            type === "submit" ||
            type === "button" ||
            type === "reset" ||
            type === "image"
          )
            continue;
          if ((type === "checkbox" || type === "radio") && !control.checked)
            continue;
          if (tag === "select") {
            /* One selection read for the whole select, not one per option. */
            for (const option of selectionOf(control).selected)
              if (!optionDisabledForSelection(option))
                this.append(name, option.value);
            continue;
          }
          if (type === "file") {
            const files = control.files;
            if (files?.length) {
              for (const file of files) this.append(name, file);
            } else this.append(name, new TilefinchFile([], "", {
              type: "application/octet-stream",
            }));
            continue;
          }
          this.#appendControl(name, control, tag, type);
        }
    }
    #appendControl(name, control, tag, type) {
      const value = control.value;
      this.append(name, value);
      const dirname = control.getAttribute("dirname");
      if (dirname && (tag === "textarea" ||
          (tag === "input" && directionInputTypes.has(type))))
        this.append(dirname, formDirection(control, value));
    }
    #entryValue(value, filename, named) {
      const blob = trustedWeakMapGet(blobStates, value),
        file = blob && trustedWeakMapGet(fileStates, value);
      if (!blob) {
        if (named) throw new TypeError("A filename requires a Blob");
        return trustedStringToWellFormed(trustedWebIDLString(value));
      }
      /* An explicit undefined filename is an omitted one (Web IDL). */
      named &&= filename !== undefined;
      if (file && !named) return value;
      return new TilefinchFile([value],
        named ? trustedStringToWellFormed(trustedWebIDLString(filename)) : "blob",
        { type: blob.type, lastModified: file?.lastModified });
    }
    #append(name, value) {
      if (this.#items.length >= 256)
        throw new RangeError("FormData entry limit exceeded");
      this.#items.push([name, value]);
    }
    append(name, value, filename = undefined) {
      this.#append(trustedStringToWellFormed(trustedWebIDLString(name)),
        this.#entryValue(value, filename, arguments.length > 2));
    }
    delete(name) {
      name = trustedStringToWellFormed(trustedWebIDLString(name));
      this.#items = this.#items.filter((pair) => pair[0] !== name);
    }
    get(name) {
      name = trustedStringToWellFormed(trustedWebIDLString(name));
      const pair = this.#items.find((item) => item[0] === name);
      return pair ? pair[1] : null;
    }
    getAll(name) {
      name = trustedStringToWellFormed(trustedWebIDLString(name));
      return this.#items
        .filter((item) => item[0] === name)
        .map((item) => item[1]);
    }
    has(name) {
      name = trustedStringToWellFormed(trustedWebIDLString(name));
      return this.#items.some((item) => item[0] === name);
    }
    set(name, value, filename = undefined) {
      name = trustedStringToWellFormed(trustedWebIDLString(name));
      value = this.#entryValue(value, filename, arguments.length > 2);
      let found = false;
      const next = [];
      for (const pair of this.#items) {
        if (pair[0] !== name) next.push(pair);
        else if (!found) {
          next.push([name, value]);
          found = true;
        }
      }
      if (found) this.#items = next;
      else this.#append(name, value);
    }
    *entries() {
      for (let index = 0; index < this.#items.length; index++) {
        const pair = this.#items[index];
        yield [pair[0], pair[1]];
      }
    }
    *keys() {
      for (let index = 0; index < this.#items.length; index++)
        yield this.#items[index][0];
    }
    *values() {
      for (let index = 0; index < this.#items.length; index++)
        yield this.#items[index][1];
    }
    forEach(callback, thisArg) {
      for (let index = 0; index < this.#items.length; index++) {
        const [name, value] = this.#items[index];
        callback.call(thisArg, value, name, this);
      }
    }
    [Symbol.iterator]() {
      return this.entries();
    }
  };
  __tilefinchRealmGlobal.__tilefinchSubmissionBody = (form, submitter) =>
    formCollections().submissionBody(form, submitter, FormData, URLSearchParams,
      fileStates, trustedWeakMapGet, String, domShared.multipartSubmission,
      domShared.submitDialog);
  __tilefinchRealmGlobal.__tilefinchQueueFormSubmission = (form, submitter, body) =>
    formCollections().queueFormSubmission(form, submitter, body, String, document,
      location, HTMLFormElement, HTMLIFrameElement, TilefinchURL);
  /* Web IDL static operations are non-constructible built-in functions and
     do not expose an own `prototype`. Concise methods have that shape; plain
     function expressions do not. */
  const blobURLStaticOperations = {
    createObjectURL(blob) {
      if (arguments.length === 0) throw new TypeError("Blob required");
      const state = trustedWeakMapGet(blobStates, blob);
      if (!state) throw new TypeError("Blob required");
      const url = "blob:" + location.origin + "/" + blobURLIdentifier();
      trustedMapSet(blobURLs, url, blob);
      return url;
    },
    revokeObjectURL(url) {
      if (arguments.length === 0) throw new TypeError("URL required");
      trustedMapDelete(blobURLs, trustedWebIDLString(url));
    },
  };
  TilefinchURL.createObjectURL = blobURLStaticOperations.createObjectURL;
  TilefinchURL.revokeObjectURL = blobURLStaticOperations.revokeObjectURL;
  /* Worker binds policy and retained source to one WebIDL conversion. Keep
     the conversion intrinsic private and make lookup accept only its already
     converted primitive so author String replacement cannot split identity. */
  __tilefinchRealmGlobal.__tilefinchTrustedString = (value) => trustedString(value);
  __tilefinchRealmGlobal.__tilefinchBlobForURL = (url) =>
    typeof url === "string" ? trustedMapGet(blobURLs, url) || null : null;
  const workerSourceForBlob = (blob) => {
    /* Private immutable bytes need no copy. The shared decoder handles valid
       text natively and malformed sequences with the Encoding rules, rather
       than concatenating every worker source character in JavaScript. */
    return trustedFunctionApply(decodeBlobText,
      new BlobTextDecoder("utf-8", { ignoreBOM: true }), [blobBytes(blob)]);
  };
  Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchWorkerIntrinsics", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: Object.freeze({
      createPrivateSlot,
      keys: trustedObjectKeys,
      apply: trustedFunctionApply,
      charCodeAt: trustedCharCodeAt,
      indexOf: trustedStringIndexOf,
      gpu: (receiver, args) =>
        trustedFunctionApply(loadedGPU().requestAdapter, receiver, args),
      gpuFormat: (receiver) =>
        trustedFunctionApply(loadedGPU().getPreferredCanvasFormat, receiver,
          []),
      typeError: (value) => value !== null && typeof value === "object" &&
        trustedObjectPrototype(value) === trustedTypeErrorPrototype,
      join: trustedArrayJoin,
      slice: trustedStringSlice,
      sourceForBlob: workerSourceForBlob,
      split: trustedStringSplit,
    }),
  });
  /* Structured clone with a memory map: shared references stay shared,
     cycles are preserved, and every unsupported value is a DataCloneError.
     Bounds are on the total number of values and the number of distinct
     objects, so a wide shallow message and a deep narrow one both fail
     predictably instead of exhausting the 5 MiB realm. */
  /* DOMException is unbound only during the bootstrap. */
  const cloneError = (message) => DOMException
    ? new DOMException(message, "DataCloneError")
    : new TypeError(message);
  const workerCloneConstructorNames = Object.freeze([
      "Object", "Array", "ArrayBuffer", "DataView", "Date", "RegExp", "Promise",
      "Blob", "File", "MessagePort", "DOMException",
      "Map", "Set", "Error", "EvalError", "RangeError", "ReferenceError",
      "SyntaxError", "TypeError", "URIError", "Boolean", "Number", "String",
      "Int8Array", "Uint8Array", "Uint8ClampedArray", "Int16Array",
      "Uint16Array", "Int32Array", "Uint32Array", "Float32Array",
      "Float64Array", "BigInt64Array", "BigUint64Array",
    ]),
    captureWorkerCloneIntrinsics = (realm) => {
      const intrinsics = Object.create(null);
      for (const name of workerCloneConstructorNames)
        if (typeof realm[name] === "function") intrinsics[name] = realm[name];
      return Object.freeze(intrinsics);
    },
    ownerWorkerCloneIntrinsics = captureWorkerCloneIntrinsics(__tilefinchRealmGlobal);
  Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchWorkerCloneIntrinsics", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: Object.freeze({
      capture: captureWorkerCloneIntrinsics,
      owner: ownerWorkerCloneIntrinsics,
      arrayBufferByteLength: trustedArrayBufferByteLength,
      /* IndexedDB's key brands (a worker's keys are its realm's). */
      dateTime: trustedDateTime,
      isView: trustedArrayBufferIsView,
      objectTag: trustedObjectTag,
      prototypeOf: trustedObjectPrototype,
      bufferSourceBacking(value) {
        if (!trustedArrayBufferIsView(value))
          return trustedIsArrayBuffer(value) ? value : undefined;
        const buffer = trustedTypedArrayName(value) !== undefined
          ? trustedTypedArrayBuffer(value)
          : trustedDataViewBuffer(value);
        return trustedIsArrayBuffer(buffer) ? buffer : undefined;
      },
    }),
  });
  /* hardening.js captures this sink and deletes its global before page
     script runs. Only the lazy IDB bootstrap receives these storage hooks
     and its reserved task slot; it gives back the maker of a worker's
     factory, which the Worker module reads from the share. */
  __tilefinchRealmGlobal.__tilefinchSetIndexedDBKeySizeReader = (accept) => {
    domShared.workerIndexedDB = accept(
      (value) => domShared.cryptoKeySize?.(value), cloneWorkerValueForStorage,
      domShared.scheduleReservedTask);
  };
  const cloneErrorTypes = (intrinsics) => ({
    __proto__: null,
    EvalError: intrinsics.EvalError,
    RangeError: intrinsics.RangeError,
    ReferenceError: intrinsics.ReferenceError,
    SyntaxError: intrinsics.SyntaxError,
    TypeError: intrinsics.TypeError,
    URIError: intrinsics.URIError,
  }),
    ordinaryClonePrototypeKind = (first) => {
      let userTag = false;
      for (let at = first, steps = 0; steps < 32; steps++) {
        if (at === null) return userTag ? 2 : 1;
        if (at === trustedEventTargetPrototype) return 0;
        const tag = trustedObjectDescriptor(at, Symbol.toStringTag);
        if (tag) {
          const constructor = trustedObjectDescriptor(at, "constructor");
          if (isNativeFunction(constructor?.value))
            return 0;
          userTag = true;
        }
        at = trustedObjectPrototype(at);
      }
      return 0;
    };
  const storageBackingLimit = {};
  const cloneWorkerValueInternal = (value, state, depth) => {
    if (state.remaining-- <= 0)
      throw cloneError("worker message value limit");
    if (
      value === null ||
      typeof value === "string" ||
      typeof value === "number" ||
      typeof value === "boolean" ||
      typeof value === "undefined" ||
      typeof value === "bigint"
    )
      return value;
    if (typeof value === "function" || typeof value === "symbol")
      throw cloneError("value could not be cloned");
    /* Proxy is never structured-cloneable. Reject by native brand before
       prototype/key inspection so no getPrototypeOf, ownKeys, get or getter
       trap can run as a side effect of postMessage/structuredClone. */
    if (__tilefinchRealmGlobal.__tilefinchIsProxy(value))
      throw cloneError("Proxy values could not be cloned");
    /* Copies are objects, so a miss is undefined. */
    const memory = state.memory,
      seen = trustedMapGet(memory, value);
    if (seen !== undefined) return seen;
    if (depth > 64) throw cloneError("worker message nesting limit");
    if (trustedMapSize(memory) >= 16384)
      throw cloneError("worker message object limit");
    const remember = (copy) => {
      trustedMapSet(memory, value, copy);
      return copy;
    };
    const transferred = trustedMapGet(state.transferMap, value);
    if (transferred !== undefined) return remember(transferred);
    const clone = (item) => cloneWorkerValueInternal(item, state, depth + 1);
    const intrinsics = state.intrinsics;
    const cryptoKey = domShared.cloneCryptoKey?.(value);
    if (cryptoKey !== undefined) return remember(cryptoKey);
    const blobState = trustedWeakMapGet(blobStates, value);
    if (blobState) {
      const bytes = new TrustedUint8Array(blobState.length);
      trustedUint8ArraySet(bytes, blobState.bytes);
      const fileState = trustedWeakMapGet(fileStates, value);
      if (fileState && typeof intrinsics.File === "function")
        return remember(new intrinsics.File([bytes], fileState.name, {
          type: blobState.type,
          lastModified: fileState.lastModified,
        }));
      if (typeof intrinsics.Blob !== "function")
        throw cloneError("unsupported worker message blob");
      return remember(new intrinsics.Blob([bytes], { type: blobState.type }));
    }
    let arrayBufferLength;
    try {
      arrayBufferLength = trustedArrayBufferByteLength(value);
    } catch (_) {}
    if (arrayBufferLength !== undefined) {
      /* Views recurse into their full backing buffer. Charge before the
         allocation, after the memory lookup so aliases pay only once. */
      if (state.backingBytesLeft !== undefined) {
        if (arrayBufferLength > state.backingBytesLeft)
          throw storageBackingLimit;
        state.backingBytesLeft -= arrayBufferLength;
      }
      const copy = remember(new intrinsics.ArrayBuffer(arrayBufferLength));
      trustedUint8ArraySet(
        new intrinsics.Uint8Array(copy), new TrustedUint8Array(value));
      return copy;
    }
    let dataViewBuffer, dataViewOffset, dataViewLength;
    try {
      dataViewBuffer = trustedDataViewBuffer(value);
      dataViewOffset = trustedDataViewByteOffset(value);
      dataViewLength = trustedDataViewByteLength(value);
    } catch (_) {}
    if (dataViewBuffer !== undefined) {
      const buffer = clone(dataViewBuffer);
      return remember(new intrinsics.DataView(
        buffer, dataViewOffset, dataViewLength));
    }
    if (trustedArrayBufferIsView(value)) {
      /* Views over one buffer keep sharing the cloned buffer. */
      const name = trustedTypedArrayName(value),
        buffer = clone(trustedTypedArrayBuffer(value)),
        constructor = intrinsics[name];
      if (typeof constructor !== "function")
        throw cloneError("unsupported worker message view");
      return remember(
        new constructor(
          buffer, trustedTypedArrayByteOffset(value),
          trustedTypedArrayLength(value),
        ),
      );
    }
    const cloneWasmModule = __tilefinchRealmGlobal.__tilefinchCloneWasmModule;
    if (typeof cloneWasmModule === "function") {
      const module = cloneWasmModule(value);
      if (module !== null) return remember(module);
    }
    let dateTime;
    try {
      dateTime = trustedDateTime(value);
    } catch (_) {}
    if (dateTime !== undefined)
      return remember(new intrinsics.Date(dateTime));
    let regexpSource, regexpFlags;
    try {
      regexpSource = trustedRegExpSource(value);
      regexpFlags = trustedRegExpFlags(value);
    } catch (_) {}
    if (regexpSource !== undefined)
      return remember(new intrinsics.RegExp(regexpSource, regexpFlags));
    try {
      return remember(new intrinsics.Boolean(trustedBooleanValue(value)));
    } catch (_) {}
    try {
      return remember(new intrinsics.Number(trustedNumberValue(value)));
    } catch (_) {}
    try {
      return remember(new intrinsics.String(trustedStringValue(value)));
    } catch (_) {}
    let mapSize;
    try {
      mapSize = trustedMapSize(value);
    } catch (_) {}
    if (mapSize !== undefined) {
      if (mapSize > 1024) throw cloneError("worker message item limit");
      const copy = remember(new intrinsics.Map());
      let count = 0;
      trustedMapForEach(value, (item, key) => {
        if (++count > 1024) throw cloneError("worker message item limit");
        trustedMapSet(copy, clone(key), clone(item));
      });
      return copy;
    }
    let setSize;
    try {
      setSize = trustedSetSize(value);
    } catch (_) {}
    if (setSize !== undefined) {
      if (setSize > 1024) throw cloneError("worker message item limit");
      const copy = remember(new intrinsics.Set());
      let count = 0;
      trustedSetForEach(value, (item) => {
        if (++count > 1024) throw cloneError("worker message item limit");
        trustedSetAdd(copy, clone(item));
      });
      return copy;
    }
    if (trustedArrayIsArray(value)) {
      if (value.length > 1024) throw cloneError("worker message item limit");
      const copy = remember(new intrinsics.Array(value.length));
      /* Structured serialization visits enumerable own properties.  Using
         `index in value` both admitted inherited indexes and discarded named
         properties carried by framework message arrays. */
      const keys = trustedObjectKeys(value);
      if (keys.length > 1152)
        throw cloneError("worker message item limit");
      for (let at = 0; at < keys.length; at++) {
        const key = keys[at];
        trustedDefineProperty(copy, key, {
          configurable: true,
          enumerable: true,
          writable: true,
          value: clone(value[key]),
        });
      }
      return copy;
    }
    const exception = domShared.readDOMException?.(value);
    if (exception) {
      const Exception = intrinsics.DOMException || DOMException;
      return remember(new Exception(exception.message, exception.name));
    }
    const prototypeKind = ordinaryClonePrototypeKind(
      trustedObjectPrototype(value),
    );
    /* Error has no dedicated public brand getter. Object#toString is safe
       only when no page-controlled @@toStringTag exists in the chain. */
    if (prototypeKind === 1 && trustedObjectTag(value) === "[object Error]") {
      const ErrorType = cloneErrorTypes(intrinsics)[trustedString(value.name)]
        || intrinsics.Error;
      const copy = remember(new ErrorType(trustedString(value.message)));
      try {
        if (typeof value.stack === "string") copy.stack = value.stack;
      } catch (_) {}
      const cause = trustedObjectDescriptor(value, "cause");
      if (cause && trustedObjectDescriptor(cause, "value"))
        trustedDefineProperty(copy, "cause", {
          configurable: true, writable: true, value: clone(cause.value),
        });
      return copy;
    }
    if (prototypeKind !== 0) {
      const copy = remember(new intrinsics.Object());
      const keys = trustedObjectKeys(value);
      if (keys.length > 128) throw cloneError("worker message key limit");
      /* Structured serialization creates ordinary own data properties. An
         assignment here would invoke an inherited setter in the receiving
         realm and gives __proto__ its legacy mutation semantics, allowing a
         valid Worker message to arrive with fields missing or redirected. */
      for (let at = 0; at < keys.length; at++) {
        const key = keys[at];
        trustedDefineProperty(copy, key, {
          configurable: true,
          enumerable: true,
          writable: true,
          value: clone(value[key]),
        });
      }
      return copy;
    }
    throw cloneError("unsupported worker message value");
  };
  /* A separate storage entry point keeps message/transfer clones unchanged.
     Only our sentinel is a quota result. Other exceptions propagate unchanged:
     unsupported values already produce DataCloneError, and a getter can
     throw any value. */
  const cloneWorkerValueForStorage = (value, maxBackingBytes) => {
    try {
      const copy = cloneWorkerValueInternal(value, {
        memory: new TrustedMap(), remaining: 262144,
        intrinsics: ownerWorkerCloneIntrinsics, transferMap: new TrustedMap(),
        backingBytesLeft: maxBackingBytes,
      }, 0);
      return { __proto__: null, value: copy };
    } catch (error) {
      if (error === storageBackingLimit) return undefined;
      throw error;
    }
  };
  const detachArrayBuffer = __tilefinchRealmGlobal.__tilefinchDetachArrayBuffer,
    collectWorkerTransferList = (sequence) => {
      if (sequence === undefined) return [];
      let values;
      try {
        values = trustedArrayFrom(sequence);
      } catch (_) {
        throw cloneError("transfer list is not iterable");
      }
      if (values.length > 16)
        throw cloneError("worker transfer list limit");
      const entries = [];
      for (let at = 0; at < values.length; at++) {
        const value = values[at];
        let kind = 0;
        try {
          trustedArrayBufferByteLength(value);
        } catch (_) {
          kind = 1;
        }
        if (kind === 1 && typeof __tilefinchRealmGlobal
            .__tilefinchPrepareMessagePortTransfer !== "function")
          throw cloneError("unsupported transferable object");
        for (let prior = 0; prior < entries.length; prior++)
          if (entries[prior].value === value)
            throw cloneError("duplicate transferable object");
        /* A WebAssembly.Memory buffer cannot be detached; refuse the list
           before anything in it is serialized or detached. */
        if (kind === 0 && !detachArrayBuffer(value, true))
          throw cloneError("WebAssembly memory buffer is not transferable");
        entries[entries.length] = { value, kind };
      }
      return entries;
    },
    cloneWorkerValue = (
      value, intrinsics = ownerWorkerCloneIntrinsics, transfer, portsOut,
    ) => {
      /* Every list and map here is the browser's own: walked by index and
         through the captured Map functions, never a page-patchable method. */
      const transferList = collectWorkerTransferList(transfer),
        transferMap = new TrustedMap(),
        preparedPorts = [];
      for (let at = 0; at < transferList.length; at++) {
        const entry = transferList[at];
        if (entry.kind !== 1) continue;
        const prepared = __tilefinchRealmGlobal.__tilefinchPrepareMessagePortTransfer(
          entry.value, intrinsics.MessagePort?.prototype);
        if (!prepared) throw cloneError("unsupported transferable object");
        for (let prior = 0; prior < preparedPorts.length; prior++) {
          const item = preparedPorts[prior];
          if (item.original === prepared.peer || item.peer === prepared.original)
            throw cloneError("entangled message ports cannot transfer together");
        }
        preparedPorts[preparedPorts.length] = prepared;
        trustedMapSet(transferMap, entry.value, prepared.copy);
      }
      const cloneState = {
          memory: new TrustedMap(), remaining: 262144, intrinsics, transferMap,
          backingBytesLeft: undefined,
        },
        copy = cloneWorkerValueInternal(
          value, cloneState, 0);
      /* Clone is transactional: detach only after every reachable value has
         serialized successfully. The native sink repeats the class check. */
      for (let at = 0; at < preparedPorts.length; at++)
        if (!preparedPorts[at].canCommit())
          throw cloneError("message port transfer could not commit");
      for (let at = 0; at < transferList.length; at++)
        if (transferList[at].kind === 0) detachArrayBuffer(transferList[at].value);
      for (let at = 0; at < preparedPorts.length; at++) {
        const prepared = preparedPorts[at];
        if (!prepared.commit())
          throw cloneError("message port transfer could not commit");
        if (portsOut) portsOut[portsOut.length] = prepared.copy;
      }
      return copy;
    };
  __tilefinchRealmGlobal.__tilefinchCloneWorkerValue = cloneWorkerValue;
  if (__tilefinchRealmGlobal.structuredClone === undefined)
    __tilefinchRealmGlobal.structuredClone = {
      structuredClone: (value, options = undefined) =>
        cloneWorkerValue(value, ownerWorkerCloneIntrinsics, options?.transfer),
    }.structuredClone;
  const tilefinchCurrentDocumentURL =
      __tilefinchRealmGlobal.__tilefinchCurrentDocumentURL,
    tilefinchDocumentURLRevision =
      __tilefinchRealmGlobal.__tilefinchDocumentURLRevision,
    /* The document's URL as script sees it; Location reads through it. */
    locationURL = new TilefinchURL(
      String(__tilefinchRealmGlobal.__tilefinchLocationHref || "https://example.invalid/"),
    ),
    locationPartNames = [
      "protocol",
      "host",
      "hostname",
      "port",
      "pathname",
      "search",
      "hash",
    ];
  let locationRevision = tilefinchDocumentURLRevision() >>> 0,
    locationSynchronizing = false;
  const synchronizeLocation = () => {
      if (locationSynchronizing) return;
      const revision = tilefinchDocumentURLRevision() >>> 0;
      if (revision === locationRevision) return;
      const href = tilefinchCurrentDocumentURL();
      locationSynchronizing = true;
      try {
        urlSteps.set.call(locationURL, trustedString(href));
        locationRevision = revision;
      } finally {
        locationSynchronizing = false;
      }
    },
    setSynchronizedLocation = (href) => {
      locationSynchronizing = true;
      try {
        urlSteps.set.call(locationURL, trustedString(href));
        locationRevision = tilefinchDocumentURLRevision() >>> 0;
      } finally {
        locationSynchronizing = false;
      }
    },
    withoutFragment = (href) => {
      const at = href.indexOf("#");
      return at < 0 ? href : href.slice(0, at);
    },
    /* HTML "navigate" from Location: a fragment navigation (same URL apart
       from a fragment) changes the document's URL synchronously and the
       host commits the history entry and hashchange. Any other navigation
       leaves this document, and its location, at the old URL until the new
       document replaces it. */
    navigateLocation = (href, replace) => {
      synchronizeLocation();
      if (navigationHooks)
        return navigationHooks.location(href, replace, false);
      if (
        href.includes("#") &&
        withoutFragment(href) === withoutFragment(locationURL._href)
      )
        urlSteps.set.call(locationURL, href);
      __tilefinchRequestNavigation(href, replace);
    },
    resolveLocationURL = (value) =>
      new TilefinchURL(value, locationURL._href)._href;
  /* A sandboxed (opaque-origin) frame realm reports origin "null"; its
     host setup flips this once (event_loop.inc), since the unforgeable
     members cannot be redefined. */
  let locationOpaqueOrigin = false;
  Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchMarkLocationOpaque", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: () => {
      locationOpaqueOrigin = true;
    },
  });
  /* Location: every member is an own [LegacyUnforgeable] property. */
  const locationToken = {};
  class Location {
    constructor(key) {
      if (key !== locationToken) throw new TypeError("Illegal constructor");
    }
  }
  Object.defineProperty(Location.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "Location",
  });
  const location = new Location(locationToken),
    locationMembers = {
      get href() {
        synchronizeLocation();
        return locationURL._href;
      },
      set href(value) {
        navigateLocation(resolveLocationURL(value), false);
      },
      get origin() {
        if (locationOpaqueOrigin) return "null";
        synchronizeLocation();
        return locationURL._origin;
      },
      assign(url) {
        navigateLocation(resolveLocationURL(url), false);
      },
      replace(url) {
        navigateLocation(resolveLocationURL(url), true);
      },
      reload() {
        synchronizeLocation();
        if (navigationHooks)
          return navigationHooks.location(locationURL._href, true, true);
        __tilefinchRequestNavigation(locationURL._href, true);
      },
      toString() {
        synchronizeLocation();
        return locationURL._href;
      },
    };
  for (const name of locationPartNames) {
    const part = trustedObjectDescriptor(TilefinchURL.prototype, name);
    Object.defineProperty(locationMembers, name, Object.getOwnPropertyDescriptor({
      get [name]() {
        synchronizeLocation();
        return part.get.call(locationURL);
      },
      set [name](value) {
        synchronizeLocation();
        const next = new TilefinchURL(locationURL._href);
        part.set.call(next, value);
        if (next._href !== locationURL._href)
          navigateLocation(next._href, false);
      },
    }, name));
  }
  for (const key of Reflect.ownKeys(locationMembers)) {
    const descriptor = Object.getOwnPropertyDescriptor(locationMembers, key);
    descriptor.configurable = false;
    if ("value" in descriptor) descriptor.writable = false;
    Object.defineProperty(location, key, descriptor);
  }
  __tilefinchRealmGlobal.Location = Location;
  /* A live HTMLCollection, so document.forms.login finds a form by name. */
  let documentForms = null;
  Object.defineProperty(document, "forms", {
    configurable: true,
    enumerable: true,
    get() {
      return (documentForms ||= __tilefinchRealmGlobal.__tilefinchLiveHTMLCollection(
        () => trustedArrayFrom(document.querySelectorAll("form")), true));
    },
  });
  /* A change to a document's own children, checked as the DOM standard's
     pre-insertion and replace steps require before anything is inserted,
     so a refused call inserts nothing. `values` is one node, or with `many` the
     arguments of append, prepend or replaceChildren, which act as one
     fragment: they leave their parents first, so arguments that are
     children of the document no longer count as staying, a repeated
     argument takes its last place, and a string (a text node) is refused.
     `before` is the reference child (undefined: the first child that
     stays, for prepend) and `old` a child being replaced. The result may
     hold only elements, comments, processing instructions and doctypes
     (types 1, 8, 7, 10), at most one element and one doctype, the doctype
     first. Returns the nodes to insert and the child to insert them before,
     past any reference that is itself moving. Every document shares it:
     documents.js, compat.js and the detached documents below.
     As in Chromium 156 (Blink gathers the arguments into one fragment
     before checking it), a refused call still empties every fragment or
     shadow root argument and, given several arguments, takes each node
     argument out of its parent, so a refused append(root, text) loses the
     root; a lone node argument moves nothing. A documents.js document's
     child has no parentNode: planDocumentInsert.releaseChild (set by
     documents.js once it is built) takes it out of its document. */
  /* Index loops over the browser's own lists: no page patch of the Array
     methods, the array iterator or Array.from runs. A NodeList is read
     by index too. */
  const listIndex = (list, value) => {
      for (let at = 0; at < list.length; at++) if (list[at] === value) return at;
      return -1;
    },
    listCopy = (list, skip) => {
      const copy = [];
      for (let at = 0; at < list.length; at++)
        if (list[at] !== skip || skip === undefined) copy[copy.length] = list[at];
      return copy;
    },
    /* The nodes of `type` (the first one, or null, when `first`). */
    listOfType = (list, type, first) => {
      const found = [];
      for (let at = 0; at < list.length; at++)
        if (list[at].nodeType === type) {
          if (first) return list[at];
          found[found.length] = list[at];
        }
      return first ? null : found;
    },
    /* In place: drop the item at `at`, or put `value` before it. */
    listDrop = (list, at) => {
      if (at < 0 || at >= list.length) return;
      for (; at + 1 < list.length; at++) list[at] = list[at + 1];
      list.length--;
    },
    listPut = (list, at, value) => {
      for (let move = list.length; move > at; move--) list[move] = list[move - 1];
      list[at] = value;
    },
    nodesOf = (value) =>
      value.nodeType === Node.DOCUMENT_FRAGMENT_NODE
        ? listCopy(value.childNodes) : [value];
  const planDocumentInsert = (children, values, many, before, old = null) => {
    const refuse = (name = "HierarchyRequestError") => {
      if (many)
        for (let at = 0; at < values.length; at++) {
          const value = values[at];
          if (value instanceof Node && (values.length > 1 || value.nodeType === 11)) {
            const nodes = nodesOf(value);
            for (let n = 0; n < nodes.length; n++) {
              const node = nodes[n];
              node.parentNode ? node.parentNode.removeChild(node)
                : planDocumentInsert.releaseChild?.(node);
            }
          }
        }
      throw new DOMException("Invalid document child", name);
    };
    const list = many ? values : [values];
    let items = [];
    for (let at = 0; at < list.length; at++) {
      const value = list[at];
      if (!(value instanceof Node)) {
        if (many) refuse();
        throw new TypeError("Node required");
      }
      const nodes = nodesOf(value);
      for (let n = 0; n < nodes.length; n++) {
        items = listCopy(items, nodes[n]);
        items[items.length] = nodes[n];
      }
    }
    if ((before && listIndex(children, before) < 0) ||
        (old && listIndex(children, old) < 0))
      refuse("NotFoundError");
    const stay = [];
    for (let at = 0; at < children.length; at++) {
      const child = children[at];
      if (child !== old &&
          !(many && values.length > 1 && listIndex(items, child) >= 0))
        stay[stay.length] = child;
    }
    let at = before === undefined ? 0
      : old ? listIndex(children, old)
      : before === null ? stay.length : listIndex(stay, before);
    /* As slice() takes it: a negative index counts from the end. */
    at = at < 0 ? (stay.length + at < 0 ? 0 : stay.length + at)
      : at > stay.length ? stay.length : at;
    let element = -1, doctype = -1, bad = false;
    const kind = (index, type) => {
      if (type === 1) element < 0 ? element = index : bad = true;
      else if (type === 10) doctype < 0 ? doctype = index : bad = true;
    };
    for (let n = 0; n < at; n++) kind(n, stay[n].nodeType);
    for (let n = 0; n < items.length; n++) {
      const type = items[n].nodeType;
      if (type !== 1 && type !== 7 && type !== 8 && type !== 10) bad = true;
      kind(at + n, type);
    }
    for (let n = at; n < stay.length; n++)
      kind(items.length + n, stay[n].nodeType);
    if (bad || (element >= 0 && doctype > element)) refuse();
    let next = before === undefined ? stay[0] ?? null
      : old ? children[listIndex(children, old) + 1] ?? null : before;
    while (next && listIndex(items, next) >= 0)
      next = children[listIndex(children, next) + 1] ?? null;
    return { items, before: next };
  };
  domShared.planDocumentInsert = planDocumentInsert;
  domShared.listIndex = listIndex;
  domShared.listCopy = listCopy;
  domShared.listOfType = listOfType;
  domShared.listDrop = listDrop;
  /* The page's own document: the same checks, then the children that are
     not kept leave. The native document takes no new children (its
     appendChild and insertBefore refuse them too), so a call that would
     add or reorder one throws HierarchyRequestError before anything
     changes. */
  document.replaceChildren = function replaceChildren(...values) {
    if (this !== document) throw new TypeError("Illegal invocation");
    const children = listCopy(document.childNodes),
      { items } = planDocumentInsert(children, values, true, null);
    let kept = 0;
    for (let at = 0; at < children.length; at++)
      if (children[at] === items[kept]) kept++;
    if (kept < items.length)
      throw new DOMException("The document cannot take new children",
        "HierarchyRequestError");
    for (let at = 0; at < children.length; at++)
      if (listIndex(items, children[at]) < 0) children[at].remove();
  };
  {
    const htmlNamespace = "http://www.w3.org/1999/xhtml",
      detachedPrototypes = new Map(),
      adoptAttributeObjects = __tilefinchRealmGlobal.__tilefinchAdoptAttributeObjects,
      setNodeOwner = __tilefinchRealmGlobal.__tilefinchSetNodeOwner,
      collectAdoption = (node, owner, records) => {
        if (!node || node.nodeType === Node.DOCUMENT_NODE) return;
        const previousOwner = node.ownerDocument || null;
        if ("__detachedOwner" in node) node.__detachedOwner = owner;
        else setNodeOwner(node, owner);
        if (node.__handle !== undefined && adoptAttributeObjects)
          adoptAttributeObjects(node, owner);
        else
          for (let at = 0, list = node.attributes || []; at < list.length; at++)
            list[at].__tilefinchAttributeOwnerDocument = owner;
        if (previousOwner && previousOwner !== owner)
          records[records.length] = { node, oldDocument: previousOwner, newDocument: owner };
        const shadow = __tilefinchRealmGlobal.__tilefinchShadowRootForHost?.(node);
        if (shadow) {
          if ("__detachedOwner" in shadow) shadow.__detachedOwner = owner;
          else setNodeOwner(shadow, owner);
          for (let at = 0, list = shadow.childNodes || []; at < list.length; at++)
            collectAdoption(list[at], owner, records);
        }
        for (let at = 0, list = node.childNodes || []; at < list.length; at++)
          collectAdoption(list[at], owner, records);
      },
      adoptOwner = (node, owner) => {
        /* Insertion already keeps a subtree in one node document. Moving
           it within that document has no adoption steps: do not materialize
           descendant wrappers or Attr objects merely to re-stamp ownership.
           Detachment and connection reactions remain with the caller. */
        if (node?.ownerDocument === owner) return;
        const records = [];
        collectAdoption(node, owner, records);
        __tilefinchRealmGlobal.__tilefinchPrepareCustomElementAdoptions?.(records);
        try {
          for (let at = 0; at < records.length; at++)
            __tilefinchRealmGlobal.__tilefinchCustomElementAdopted?.(
              records[at].node,
              records[at].oldDocument,
              records[at].newDocument,
            );
        } finally {
          __tilefinchRealmGlobal.__tilefinchFinishCustomElementAdoptions?.();
        }
      },
      detach = (node) => {
        const parent = node?.__detachedParent;
        if (parent) {
          let connected = !!parent.isConnected;
          for (let at = parent, steps = 0; at && steps < 64; steps++) {
            if (at.nodeType === Node.DOCUMENT_NODE) {
              connected = true;
              break;
            }
            at = at.__detachedParent;
          }
          listDrop(parent.__detachedChildren, listIndex(parent.__detachedChildren, node));
          node.__detachedParent = null;
          node.__tilefinchDetachedParent = null;
          if (connected)
            __tilefinchRealmGlobal.__tilefinchCustomElementDisconnected?.(node);
          else
            __tilefinchRealmGlobal.__tilefinchResyncCustomElementFormState?.(node);
        }
        return node;
      },
      insert = (parent, node, before = null) => {
        if (!node || !trustedArrayIsArray(parent.__detachedChildren))
          throw new TypeError("Node required");
        if (node.nodeType === Node.DOCUMENT_FRAGMENT_NODE) {
          const children = listCopy(node.childNodes || []);
          for (let at = 0; at < children.length; at++)
            insert(parent, children[at], before);
          return node;
        }
        const liveParent =
          node.__detachedParent === undefined ? node.parentNode : null;
        if (liveParent?.removeChild) liveParent.removeChild(node);
        detach(node);
        const at =
          before === null
            ? parent.__detachedChildren.length
            : listIndex(parent.__detachedChildren, before);
        if (at < 0)
          throw new DOMException(
            "Reference node is not a child",
            "NotFoundError",
          );
        listPut(parent.__detachedChildren, at, node);
        node.__detachedParent = parent;
        node.__tilefinchDetachedParent = parent;
        adoptOwner(
          node,
          parent.nodeType === Node.DOCUMENT_NODE
            ? parent
            : parent.ownerDocument,
        );
        if (node instanceof HTMLIFrameElement)
          __tilefinchRealmGlobal.__tilefinchLoadLocalFrame?.(node);
        let connected = !!parent.isConnected;
        for (let at = parent, steps = 0; at && steps < 64; steps++) {
          if (at.nodeType === Node.DOCUMENT_NODE) {
            connected = true;
            break;
          }
          at = at.__detachedParent;
        }
        if (connected)
          __tilefinchRealmGlobal.__tilefinchCustomElementConnected?.(node, true);
        else
          __tilefinchRealmGlobal.__tilefinchResyncCustomElementFormState?.(node);
        return node;
      },
      sibling = (node, step) => {
        const parent = node.__detachedParent;
        if (!parent) return null;
        const at = listIndex(parent.__detachedChildren, node) + step;
        return at >= 0 && at < parent.__detachedChildren.length
          ? parent.__detachedChildren[at]
          : null;
      },
      detachedElementIn = (list, at, step) => {
        for (; at >= 0 && at < list.length; at += step)
          if (list[at].nodeType === Node.ELEMENT_NODE) return list[at];
        return null;
      },
      detachedElementSibling = (node, step) => {
        const list = node.__detachedParent?.__detachedChildren;
        return list ? detachedElementIn(list, listIndex(list, node) + step, step)
          : null;
      },
      cloneParsedNode = (owner, source, state, depth = 0) => {
        if (depth > 64 || ++state.nodes > 4096)
          throw new DOMException(
            "Detached HTML fragment exceeds implementation limits",
            "NotSupportedError",
          );
        let clone;
        if (source.nodeType === Node.TEXT_NODE)
          clone = owner.createTextNode(source.data);
        else if (source.nodeType === Node.COMMENT_NODE)
          clone = owner.createComment(source.data);
        else if (source.nodeType === Node.ELEMENT_NODE) {
          clone = owner.createElementNS(source.namespaceURI, source.localName);
          for (const attribute of source.attributes || [])
            clone.setAttributeNS(
              attribute.namespaceURI,
              attribute.name,
              attribute.value,
            );
          for (const child of source.childNodes || [])
            clone.appendChild(cloneParsedNode(owner, child, state, depth + 1));
        } else {
          return null;
        }
        return clone;
      },
      replaceDetachedHTML = (target, value) => {
        const source = String(value);
        if (source.length > 256 * 1024)
          throw new RangeError("detached HTML fragment exceeds bounded size");
        // Reuse the native fragment parser in an inert, disconnected
        // container, then copy into the detached document's ownership model.
        // This keeps createHTMLDocument useful without retaining a second
        // parser or exposing live-document nodes through the detached tree.
        // An SVG or MathML target is the context's namespace too. An XML
        // document's markup is parsed as HTML as well: there is no XML
        // fragment parser (Chromium's keeps case and default namespaces).
        const space = target.namespaceURI,
          parsed = space === "http://www.w3.org/2000/svg" ||
            space === "http://www.w3.org/1998/Math/MathML"
            ? document.createElementNS(space, target.localName)
            : document.createElement("div");
        parsed.innerHTML = source;
        const replacements = [],
          state = { nodes: 0 };
        for (const child of parsed.childNodes || []) {
          const clone = cloneParsedNode(
            target.ownerDocument,
            child,
            state,
          );
          if (clone) replacements.push(clone);
        }
        for (const child of [...target.__detachedChildren]) detach(child);
        for (const child of replacements) insert(target, child);
      },
      elementPrototype = (base) => {
        let proto = detachedPrototypes.get(base);
        if (proto) return proto;
        proto = Object.create(base);
        Object.defineProperties(proto, {
          nodeType: { configurable: true, value: Node.ELEMENT_NODE },
          /* The qualified name, upper-cased only for an HTML element of an
             HTML document. */
          tagName: {
            get() {
              return this.__detachedNamespace === htmlNamespace &&
                this.__detachedOwner?.contentType === "text/html"
                ? this.__detachedTag.toUpperCase()
                : this.__detachedTag;
            },
          },
          nodeName: {
            get() {
              return this.tagName;
            },
          },
          localName: {
            get() {
              return this.__detachedPrefix === null
                ? this.__detachedTag
                : this.__detachedTag.slice(this.__detachedPrefix.length + 1);
            },
          },
          prefix: {
            get() {
              return this.__detachedPrefix;
            },
          },
          namespaceURI: {
            get() {
              return this.__detachedNamespace;
            },
          },
          ownerDocument: {
            get() {
              return this.__detachedOwner;
            },
          },
          parentNode: {
            get() {
              return this.__detachedParent;
            },
          },
          parentElement: {
            get() {
              return this.__detachedParent?.nodeType === Node.ELEMENT_NODE
                ? this.__detachedParent
                : null;
            },
          },
          childNodes: {
            get() {
              return domShared.detachedChildNodes(this);
            },
          },
          children: {
            get() {
              if (!this.__detachedChildrenCollection)
                Object.defineProperty(
                  this,
                  "__detachedChildrenCollection",
                  {
                    value: __tilefinchLiveHTMLCollection(() =>
                      listOfType(this.__detachedChildren, Node.ELEMENT_NODE),
                    ),
                  },
                );
              return this.__detachedChildrenCollection;
            },
          },
          attributes: {
            get() {
              return __tilefinchRealmGlobal.__tilefinchNamedNodeMapFor(
                this,
                () => this.__detachedAttributeNodes.slice(),
              );
            },
          },
          firstChild: {
            get() {
              return this.__detachedChildren[0] || null;
            },
          },
          firstElementChild: {
            get() { return detachedElementIn(this.__detachedChildren, 0, 1); },
          },
          lastChild: {
            get() {
              return (
                this.__detachedChildren[this.__detachedChildren.length - 1] ||
                null
              );
            },
          },
          lastElementChild: {
            get() {
              const children = this.__detachedChildren;
              return detachedElementIn(children, children.length - 1, -1);
            },
          },
          nextSibling: {
            get() {
              return sibling(this, 1);
            },
          },
          previousSibling: {
            get() {
              return sibling(this, -1);
            },
          },
          nextElementSibling: {
            get() { return detachedElementSibling(this, 1); },
          },
          previousElementSibling: {
            get() { return detachedElementSibling(this, -1); },
          },
          childElementCount: {
            get() { return this.children.length; },
          },
          textContent: {
            get() {
              return this.__detachedChildren
                .map((node) => node.nodeType === Node.COMMENT_NODE ||
                  node.nodeType === Node.PROCESSING_INSTRUCTION_NODE
                    ? "" : node.textContent)
                .join("");
            },
            set(value) {
              for (const child of this.__detachedChildren)
                child.__detachedParent = null;
              this.__detachedChildren = [];
              const text = this.__detachedOwner.createTextNode(String(value));
              if (text.data) this.appendChild(text);
            },
          },
          innerText: {
            get() {
              return this.textContent;
            },
            set(value) {
              this.textContent = value;
            },
          },
          innerHTML: {
            get() { return domShared.markup(this, false); },
            set(value) {
              replaceDetachedHTML(this, value);
            },
          },
        });
        Object.assign(proto, {
          dispatchEvent(event) {
            const path = boundedAncestorPath(
              this,
              (at) => at.__tilefinchDetachedParent || at.parentNode,
            );
            __tilefinchRealmGlobal.__tilefinchPrepareEvent(event, this, path);
            for (
              let at = path.length - 1;
              at >= 1 && !event.__stopped;
              at--
            )
              __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
                path[at],
                event,
                true,
                1,
              );
            if (!event.__stopped) {
              __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
                this,
                event,
                true,
                2,
              );
              if (!event.__stopped)
                __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
                  this,
                  event,
                  false,
                  2,
                );
            }
            if (event.bubbles && !event.__stopped)
              for (let at = 1; at < path.length && !event.__stopped; at++)
                __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
                  path[at],
                  event,
                  false,
                  3,
                );
            __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(event);
            return !event.defaultPrevented;
          },
          appendChild(node) {
            return insert(this, node);
          },
          insertBefore(node, before) {
            return insert(this, node, before ?? null);
          },
          removeChild(node) {
            if (node?.__detachedParent !== this)
              throw new DOMException("Node is not a child", "NotFoundError");
            return detach(node);
          },
          replaceChild(node, old) {
            if (old?.__detachedParent !== this)
              throw new DOMException("Node is not a child", "NotFoundError");
            const next = old.nextSibling;
            detach(old);
            insert(this, node, next);
            return old;
          },
          remove() {
            detach(this);
          },
          cloneNode(deep = false) {
            const clone = this.__detachedOwner.createElementNS(
              this.namespaceURI,
              this.__detachedTag,
            );
            for (const attribute of this.attributes)
              clone.setAttributeNS(
                attribute.namespaceURI,
                attribute.name,
                attribute.value,
              );
            if (deep)
              for (const child of this.__detachedChildren)
                clone.appendChild(child.cloneNode(true));
            return clone;
          },
          getAttribute(name) {
            name = String(name);
            if (
              this.namespaceURI === htmlNamespace &&
              this.ownerDocument?.contentType === "text/html"
            )
              name = asciiLower(name);
            const attribute = this.__detachedAttributeNodes.find(
              (item) => item.name === name,
            );
            return attribute ? attribute.value : null;
          },
          setAttribute(name, value) {
            name = checkAttributeName(String(name));
            if (
              this.namespaceURI === htmlNamespace &&
              this.ownerDocument?.contentType === "text/html"
            )
              name = asciiLower(name);
            let attribute = this.__detachedAttributeNodes.find(
              (item) => item.namespaceURI === null && item.name === name,
            ),
              oldValue = attribute?.value ?? null;
            if (!attribute) {
              attribute = __tilefinchRealmGlobal.__tilefinchCreateAttribute(
                this.ownerDocument,
                name,
              );
              attribute.__tilefinchAttributeOwner = this;
              this.__detachedAttributeNodes.push(attribute);
            }
            attribute.__tilefinchAttributeValue = String(value);
            if (name === "style")
              __tilefinchRealmGlobal.__tilefinchInvalidateDetachedStyle?.(this);
            __tilefinchRealmGlobal.__tilefinchCustomElementAttributeChanged?.(
              this,
              name,
              oldValue,
              String(value),
              null,
            );
          },
          getAttributeNS(namespace, localName) {
            namespace =
              namespace === null || namespace === undefined || namespace === ""
                ? null
                : String(namespace);
            localName = String(localName);
            const attribute = this.__detachedAttributeNodes.find(
              (item) =>
                item.namespaceURI === namespace &&
                item.localName === localName,
            );
            return attribute ? attribute.value : null;
          },
          setAttributeNS(namespace, qualifiedName, value) {
            const checked = checkQualifiedName(namespace, qualifiedName, false),
              { prefix, localName } = checked;
            namespace = checked.namespace;
            qualifiedName = checked.name;
            let attribute = this.__detachedAttributeNodes.find(
              (item) =>
                item.namespaceURI === namespace &&
                item.localName === localName,
            ),
              oldValue = attribute?.value ?? null;
            if (!attribute) {
              attribute = __tilefinchRealmGlobal.__tilefinchCreateAttribute(
                this.ownerDocument,
                qualifiedName,
                namespace,
                true,
              );
              attribute.__tilefinchAttributeOwner = this;
              this.__detachedAttributeNodes.push(attribute);
            }
            attribute.__tilefinchAttributeName = qualifiedName;
            attribute.__tilefinchAttributeLocalName = localName;
            attribute.__tilefinchAttributePrefix = prefix;
            attribute.__tilefinchAttributeValue = String(value);
            if (namespace === null && localName === "style")
              __tilefinchRealmGlobal.__tilefinchInvalidateDetachedStyle?.(this);
            __tilefinchRealmGlobal.__tilefinchCustomElementAttributeChanged?.(
              this,
              localName,
              oldValue,
              String(value),
              namespace,
            );
          },
          hasAttribute(name) {
            return this.getAttribute(name) !== null;
          },
          hasAttributeNS(namespace, localName) {
            return this.getAttributeNS(namespace, localName) !== null;
          },
          removeAttribute(name) {
            name = String(name);
            if (
              this.namespaceURI === htmlNamespace &&
              this.ownerDocument?.contentType === "text/html"
            )
              name = asciiLower(name);
            const at = this.__detachedAttributeNodes.findIndex(
              (item) => item.name === name,
            );
            if (at >= 0) {
              const [attribute] = this.__detachedAttributeNodes.splice(at, 1);
              attribute.__tilefinchAttributeOwner = null;
              if (name === "style")
                __tilefinchRealmGlobal.__tilefinchInvalidateDetachedStyle?.(this);
              __tilefinchRealmGlobal.__tilefinchCustomElementAttributeChanged?.(
                this,
                attribute.localName,
                attribute.value,
                null,
                attribute.namespaceURI,
              );
            }
          },
          removeAttributeNS(namespace, localName) {
            namespace =
              namespace === null || namespace === undefined || namespace === ""
                ? null
                : String(namespace);
            localName = String(localName);
            const at = this.__detachedAttributeNodes.findIndex(
              (item) =>
                item.namespaceURI === namespace &&
                item.localName === localName,
            );
            if (at >= 0) {
              const [attribute] = this.__detachedAttributeNodes.splice(at, 1);
              attribute.__tilefinchAttributeOwner = null;
              if (namespace === null && localName === "style")
                __tilefinchRealmGlobal.__tilefinchInvalidateDetachedStyle?.(this);
              __tilefinchRealmGlobal.__tilefinchCustomElementAttributeChanged?.(
                this,
                attribute.localName,
                attribute.value,
                null,
                namespace,
              );
            }
          },
        });
        detachedPrototypes.set(base, proto);
        return proto;
      },
      textPrototype = (() => {
        const proto = Object.create(Text.prototype);
        Object.defineProperties(proto, {
          nodeType: { value: Node.TEXT_NODE },
          nodeName: { value: "#text" },
          ownerDocument: {
            get() {
              return this.__detachedOwner;
            },
          },
          parentNode: {
            get() {
              return this.__detachedParent;
            },
          },
          parentElement: {
            get() {
              return this.__detachedParent?.nodeType === Node.ELEMENT_NODE
                ? this.__detachedParent
                : null;
            },
          },
          nextSibling: {
            get() {
              return sibling(this, 1);
            },
          },
          previousSibling: {
            get() {
              return sibling(this, -1);
            },
          },
          textContent: {
            get() {
              return this.data;
            },
            set(value) {
              this.data = String(value);
            },
          },
          nodeValue: {
            get() {
              return this.data;
            },
            set(value) {
              this.data = String(value);
            },
          },
        });
        proto.cloneNode = function () {
          return this.__detachedOwner.createTextNode(this.data);
        };
        return proto;
      })();
    __tilefinchRealmGlobal.__tilefinchBindDetachedAttributeMethods?.((name) =>
      Object.getOwnPropertyDescriptor(elementPrototype(Element.prototype),
                                      name)?.value);
    /* The documents themselves are the lazy detached-documents.js
       module, built the first time a realm makes one. */
    const ensureDetachedDocumentsBootstrap =
      __tilefinchRealmGlobal.__tilefinchEnsureDetachedDocumentsBootstrap;
    let detachedDocumentFactory = null;
    const detachedDocument = (title, xml, suppliedDoctype, namespace,
      qualifiedName, initialize, contentType) => {
      if (!detachedDocumentFactory) {
        ensureDetachedDocumentsBootstrap();
        const create = __tilefinchRealmGlobal.__tilefinchCreateDetachedDocument;
        delete __tilefinchRealmGlobal.__tilefinchCreateDetachedDocument;
        detachedDocumentFactory = create({
          Object, String, Map, TypeError, DOMException, Node, Document,
          DocumentType, Element, HTMLDocument, XMLDocument, HTMLElement,
          CDATASection, Comment, ProcessingInstruction,
          HTMLBodyElement, HTMLFrameSetElement, SVGElement, SVGSVGElement,
          ShadowRoot,
          domShared, secondaryDocumentPrototype, elementPrototype,
          textPrototype, htmlNamespace, checkElementName, checkQualifiedName,
          checkDoctypeName, asciiLower, listCopy, listOfType,
          planDocumentInsert, insert, detach, adoptOwner,
        });
      }
      return detachedDocumentFactory(title, xml, suppliedDoctype, namespace,
        qualifiedName, initialize, contentType);
    };
    domShared.createXMLDocument = (contentType) =>
      detachedDocument(undefined, true, null, null, "", false, contentType);
    /* new Document() asks for an XML document (type "xml", as the DOM
       standard's constructor makes); the template contents owner and the
       page's createElement fallback take an HTML one. */
    __tilefinchRealmGlobal.__tilefinchNewDocument = (xml) => {
      const doc = detachedDocument(undefined, !!xml, null, null, "", false);
      if (xml) Object.setPrototypeOf(doc, secondaryDocumentPrototype(Document.prototype));
      return doc;
    };
    __tilefinchRealmGlobal.DOMImplementation = class DOMImplementation {
      constructor(token) {
        if (token !== implementationToken)
          throw new TypeError("Illegal constructor");
      }
      createHTMLDocument(title) {
        return domShared.createHTMLDocument(title);
      }
      createDocument(namespace, qualifiedName, doctype = null) {
        return detachedDocument(
          undefined,
          true,
          doctype,
          namespace,
          qualifiedName || "",
        );
      }
      createDocumentType(name, publicId, systemId) {
        return detachedDocument(undefined, true).createDocumentType(
          name,
          publicId,
          systemId,
        );
      }
      hasFeature() {
        return true;
      }
    };
    const implementationToken = {},
      implementations = new WeakMap();
    Object.defineProperty(Document.prototype, "implementation", Object.getOwnPropertyDescriptor({
      get implementation() {
        if (!(this instanceof Document)) throw new TypeError("Illegal invocation");
        let value = implementations.get(this);
        if (!value) {
          value = new __tilefinchRealmGlobal.DOMImplementation(implementationToken);
          implementations.set(this, value);
        }
        return value;
      },
    }, "implementation"));
    __tilefinchRealmGlobal.__tilefinchAdoptNodeOwner = adoptOwner;
    detachNode = detach;
  }
  document.adoptNode = (node) => {
    if (node instanceof Document)
      throw new DOMException("Documents cannot be adopted", "NotSupportedError");
    if (node instanceof ShadowRoot)
      throw new DOMException("Shadow roots cannot be adopted", "HierarchyRequestError");
    if (!(node instanceof Node)) throw new TypeError("Node required");
    if (node === document.doctype && "__detachedParent" in node)
      node.__detachedParent = null;
    else if (node.parentNode?.removeChild) node.parentNode.removeChild(node);
    else detachNode(node);
    __tilefinchAdoptNodeOwner(node, document);
    return node;
  };
  Document.prototype.importNode = function importNode(node, deep = false) {
    if (!(node instanceof Node)) throw new TypeError("Node required");
    if (node instanceof Document)
      throw new DOMException(
        "Documents cannot be imported",
        "NotSupportedError",
      );
    const clone = node.cloneNode(!!deep);
    __tilefinchRealmGlobal.__tilefinchAdoptNodeOwner?.(clone, this);
    return clone;
  };
  Object.defineProperties(document, {
    nodeType: { configurable: true, enumerable: true, value: 9 },
    nodeName: { configurable: true, enumerable: true, value: "#document" },
    ownerDocument: { configurable: true, enumerable: true, value: null },
    contentType: { configurable: true, enumerable: true, value: "text/html" },
    compatMode: { configurable: true, enumerable: true, value: "CSS1Compat" },
    defaultView: { configurable: true, enumerable: true, value: __tilefinchRealmGlobal },
  });
  /* [LegacyUnforgeable]: document.location is the document's only own
     property in browsers, an accessor onto window.location. */
  Object.defineProperty(document, "location", Object.getOwnPropertyDescriptor({
    get location() {
      return location;
    },
    set location(value) {
      location.href = value;
    },
  }, "location"));
  Object.defineProperty(document, "location", { configurable: false });
  const imagesCollections = new WeakMap();
  Object.defineProperty(Document.prototype, "images", Object.getOwnPropertyDescriptor({
    get images() {
      let collection = imagesCollections.get(this);
      if (!collection) {
        collection = __tilefinchRealmGlobal.__tilefinchLiveHTMLCollection(() =>
          trustedArrayFrom(this.querySelectorAll("img")),
          /* The document's own list is native; a detached shim's is not. */
          this === document);
        imagesCollections.set(this, collection);
      }
      return collection;
    },
  }, "images"));
  /* document.links (a and area with href) and document.anchors (a with
     name) are live collections, cached per document like images. */
  const linksCollections = new WeakMap(),
    anchorsCollections = new WeakMap();
  Object.defineProperties(Document.prototype, {
    links: Object.getOwnPropertyDescriptor({
      get links() {
        let collection = linksCollections.get(this);
        if (!collection) {
          collection = __tilefinchRealmGlobal.__tilefinchLiveHTMLCollection(() =>
            trustedArrayFrom(this.querySelectorAll("a[href],area[href]")),
            this === document);
          linksCollections.set(this, collection);
        }
        return collection;
      },
    }, "links"),
    anchors: Object.getOwnPropertyDescriptor({
      get anchors() {
        let collection = anchorsCollections.get(this);
        if (!collection) {
          collection = __tilefinchRealmGlobal.__tilefinchLiveHTMLCollection(() =>
            trustedArrayFrom(this.querySelectorAll("a[name]")),
            this === document);
          anchorsCollections.set(this, collection);
        }
        return collection;
      },
    }, "anchors"),
    /* CSSOM View: the root element in no-quirks mode, else the body. */
    scrollingElement: Object.getOwnPropertyDescriptor({
      get scrollingElement() {
        return this.compatMode === "BackCompat"
          ? this.body
          : this.documentElement;
      },
    }, "scrollingElement"),
  });
  Object.defineProperties(document, {
    URL: {
      configurable: true,
      enumerable: true,
      get() {
        return location.href;
      },
    },
    documentURI: {
      configurable: true,
      enumerable: true,
      get() {
        return location.href;
      },
    },
    baseURI: {
      configurable: true,
      enumerable: true,
      get() {
        /* A document without a network URL (a fixture file path) has no
           base of its own; its location's fallback URL serves as one. */
        const base = __tilefinchDocumentBaseURI();
        return /^[A-Za-z][A-Za-z0-9+.-]*:/.test(base) ? base : location.href;
      },
    },
    domain: {
      configurable: true,
      enumerable: true,
      get() {
        return location.hostname;
      },
      /* HTML's document.domain setter. Every agent cluster is origin-keyed
         (Chrome's default), so a valid relaxation to a parent domain is a
         no-op; an invalid value still throws. */
      set(value) {
        if (
          !__tilefinchDocumentDomainValid(
            String(value).toLowerCase(),
            String(location.hostname).toLowerCase(),
          )
        )
          throw new DOMException(
            "Not a valid document.domain for this host",
            "SecurityError",
          );
      },
    },
  });
  {
    const stats = { writes: 0, text: "" };
    __tilefinchRealmGlobal.__tilefinchClipboardStats = stats;
    const write = (value) => {
      value = String(value);
      if (value.length > 16384)
        throw new RangeError("clipboard text exceeds bounded size");
      stats.text = value;
      stats.writes++;
      return value;
    };
    document.execCommand = (command) => {
      command = String(command).toLowerCase();
      if (command !== "copy" && command !== "cut") return false;
      const control = __tilefinchRealmGlobal.__tilefinchSelectedControl,
        start = control?.selectionStart ?? control?.__selectionStart,
        end = control?.selectionEnd ?? control?.__selectionEnd;
      if (start == null || end == null) return false;
      const value = String(control.value);
      write(value.slice(start, end));
      if (command === "cut") control.value = value.slice(0, start) + value.slice(end);
      return true;
    };
    const queryCommandSupported = (command) =>
        ["copy", "cut"].includes(String(command).toLowerCase()),
      queryCommandEnabled = (command) => queryCommandSupported(command);
    document.queryCommandSupported = queryCommandSupported;
    document.queryCommandEnabled = queryCommandEnabled;
    __tilefinchRealmGlobal.__tilefinchClipboardWrite = write;
  }
  Object.defineProperty(document, "lang", {
    configurable: true,
    enumerable: true,
    get() {
      return document.documentElement?.getAttribute("lang") || "";
    },
    set(value) {
      document.documentElement?.setAttribute("lang", String(value));
    },
  });
  Object.defineProperty(document, "dir", {
    configurable: true,
    enumerable: true,
    get() {
      const value = String(
        document.documentElement?.getAttribute("dir") || "",
      ).toLowerCase();
      return value === "ltr" || value === "rtl" ? value : "";
    },
    set(value) {
      document.documentElement?.setAttribute("dir", String(value));
    },
  });
  /* readyState is read-only to pages; the loader advances it here. */
  let documentReadyState = "loading";
  Object.defineProperty(document, "readyState", {
    configurable: true,
    enumerable: true,
    get() {
      return documentReadyState;
    },
  });
  let documentChildNodes;
  Object.defineProperty(document, "childNodes", {
    configurable: true,
    get() {
      return documentChildNodes ||= domShared.liveChildNodes(null, 0);
    },
  });
  for (const [name, pick] of [
    ["firstChild", (handles) => handles[0]],
    ["lastChild", (handles) => handles[handles.length - 1]],
  ])
    Object.defineProperty(document, name, {
      configurable: true,
      get() {
        return wrap(pick(__tilefinchDocumentChildNodes()) || 0);
      },
    });
  /* Each read asks the native document; the last wrapper of each root
     element is kept here (not on the document object) so collection does
     not recreate the <html>, <head> and <body> wrappers on every read.
     documentElement and head are read-only attributes. */
  let rootElementWrapper = wrap(__tilefinchDocumentElement()),
    headWrapper = wrap(__tilefinchQuery("head")),
    bodyWrapper = wrap(__tilefinchBody());
  Object.defineProperty(document, "documentElement", {
    configurable: true,
    enumerable: true,
    get() {
      const next = wrap(__tilefinchDocumentElement());
      if (next) rootElementWrapper = next;
      return next;
    },
  });
  Object.defineProperty(document, "head", {
    configurable: true,
    enumerable: true,
    get() {
      const next = wrap(__tilefinchQuery("head"));
      if (next) headWrapper = next;
      return next;
    },
  });
  Object.defineProperty(document, "body", {
    configurable: true,
    enumerable: true,
    get() {
      const next = wrap(__tilefinchBody());
      if (next) bodyWrapper = next;
      return next;
    },
    set(value) {
      if (!(value instanceof Element))
        throw new TypeError("Body must be an element");
      if (
        !(value instanceof HTMLBodyElement) &&
        !(value instanceof HTMLFrameSetElement)
      )
        throw new DOMException(
          "Body must be body or frameset",
          "HierarchyRequestError",
        );
      if (
        value.namespaceURI !== "http://www.w3.org/1999/xhtml" ||
        !this.documentElement
      )
        throw new DOMException(
          "Invalid document body",
          "HierarchyRequestError",
        );
      const current = wrap(__tilefinchBody());
      if (current) this.documentElement.replaceChild(value, current);
      else
        this.documentElement.insertBefore(
          value,
          this.documentElement.firstChild,
        );
      bodyWrapper = value;
    },
  });
  Object.defineProperty(document, "title", {
    configurable: true,
    enumerable: true,
    get() {
      const item = this.querySelector("title");
      return item ? String(item.textContent).replace(/\s+/g, " ").trim() : "";
    },
    set(value) {
      let item = this.querySelector("title");
      if (!item) {
        const head = this.head;
        if (!head) return;
        item = this.createElement("title");
        head.appendChild(item);
      }
      item.textContent = String(value);
    },
  });
  let activeElementHandle = Number(document.body?.__handle) || 0,
    activeElementValue = document.body;
  /* The focused element is browser state, kept off the document object
     (pages see it only through document.activeElement). */
  Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchActiveElement", {
    configurable: false,
    enumerable: false,
    get() {
      if (
        activeElementValue &&
        Number(activeElementValue.__handle) === activeElementHandle
      )
        return activeElementValue;
      activeElementValue = wrap(activeElementHandle) || document.body;
      return activeElementValue;
    },
    set(value) {
      activeElementValue = value || document.body;
      activeElementHandle = Number(activeElementValue?.__handle) || 0;
      __tilefinchKeepNodeHandle(activeElementHandle);
    },
  });
  __tilefinchRealmGlobal.__tilefinchSetFocusHandle = (handle) => {
    handle = Number(handle) || 0;
    if (!handle) return false;
    if (activeElementHandle && activeElementHandle !== handle)
      __tilefinchRemoveAttribute(
        activeElementHandle,
        "data-tilefinch-focus",
      );
    activeElementHandle = handle;
    activeElementValue = null;
    __tilefinchKeepNodeHandle(handle);
    __tilefinchSetAttribute(handle, "data-tilefinch-focus", "");
    return true;
  };
  Object.defineProperty(document, "activeElement", {
    configurable: true,
    enumerable: true,
    get() {
      const active = __tilefinchRealmGlobal.__tilefinchActiveElement || document.body;
      return (
        __tilefinchRealmGlobal.__tilefinchRetargetShadowEvent?.(active, document) ||
        active
      );
    },
  });
  document.hasFocus = { hasFocus: () => true }.hasFocus;
  let selectionBackward = false, selection = null;
  const Selection = __tilefinchRealmGlobal.Selection = function Selection() {
    throw new TypeError("Illegal constructor");
  };
  Object.defineProperty(Selection.prototype, Symbol.toStringTag, {
    configurable: true, value: "Selection",
  });
  const setSelection = (range, backward = false) => {
    selection._range = range;
    selectionBackward = backward;
    selectionChanged();
  };
  const currentSelection = () => selection ||= {
    __proto__: Selection.prototype,
    _range: null,
    get rangeCount() {
      return this._range ? 1 : 0;
    },
    get anchorNode() {
      return (selectionBackward ? this._range?.endContainer
                                : this._range?.startContainer) || null;
    },
    get anchorOffset() {
      return (selectionBackward ? this._range?.endOffset
                                : this._range?.startOffset) || 0;
    },
    get focusNode() {
      return (selectionBackward ? this._range?.startContainer
                                : this._range?.endContainer) || null;
    },
    get focusOffset() {
      return (selectionBackward ? this._range?.startOffset
                                : this._range?.endOffset) || 0;
    },
    get isCollapsed() {
      return !this._range || this._range.collapsed;
    },
    get type() {
      return this._range ? (this._range.collapsed ? "Caret" : "Range") : "None";
    },
    addRange(range) {
      if (!(range instanceof domShared.Range)) throw new TypeError("Range required");
      if (!this._range && range.startContainer.getRootNode() === document)
        setSelection(range);
    },
    getRangeAt(index) {
      if (Number(index) !== 0 || !this._range)
        throw new DOMException("No range", "IndexSizeError");
      return this._range;
    },
    removeAllRanges() {
      if (this._range) setSelection(null);
    },
    empty() {
      this.removeAllRanges();
    },
    collapse(node, offset = 0) {
      if (node === null) return this.removeAllRanges();
      const range = new domShared.Range();
      range.setStart(node, offset);
      if (node.getRootNode({ composed: true }) !== document) return;
      range.collapse(true);
      setSelection(range);
    },
    setPosition(node, offset = 0) {
      this.collapse(node, offset);
    },
    selectAllChildren(node) {
      const range = new domShared.Range();
      range.selectNodeContents(node);
      setSelection(range);
    },
    setBaseAndExtent(anchorNode, anchorOffset, focusNode, focusOffset) {
      if (!(anchorNode instanceof Node) || !(focusNode instanceof Node) ||
          arguments.length < 4)
        throw new TypeError("Two selection boundary points are required");
      const anchorRoot = anchorNode.getRootNode();
      if (anchorRoot !== focusNode.getRootNode() ||
          anchorNode.getRootNode({ composed: true }) !== document)
        return;
      anchorOffset = Number(anchorOffset) >>> 0;
      focusOffset = Number(focusOffset) >>> 0;
      const range = new domShared.Range();
      range.setStart(anchorNode, anchorOffset);
      range.setEnd(focusNode, focusOffset);
      const backward = range.startContainer !== anchorNode ||
        range.startOffset !== anchorOffset;
      if (backward) range.setEnd(anchorNode, anchorOffset);
      setSelection(range, backward);
    },
    extend(node, offset = 0) {
      if (!this._range)
        throw new DOMException("No selection to extend", "InvalidStateError");
      this.setBaseAndExtent(this.anchorNode, this.anchorOffset, node, offset);
    },
    containsNode(node, allowPartial = false) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const range = this._range;
      if (!range || node.getRootNode() !== range.startContainer.getRootNode())
        return false;
      if (allowPartial) return range.intersectsNode(node);
      const length = node instanceof CharacterData ? node.length : node.childNodes.length;
      return range.comparePoint(node, 0) === 0 &&
        range.comparePoint(node, length) === 0;
    },
    toString() {
      return this._range?.toString() || "";
    },
  };
  /* The browser's own event (isTrusted), whoever moved the selection: at
     the document, or bubbling from a text control whose selection moved. */
  const selectionChanged = (control) =>
    browserDispatch(control || document, trustedEvent(
      newEvent("selectionchange", { bubbles: !!control })));
  __tilefinchRealmGlobal.__tilefinchSelectionChanged = selectionChanged;
  const createRange = () => new domShared.Range();
  document.createRange = createRange;
  /* A singleton the bootstrap keeps as a plain object (the selection,
     history, performance.timing) gets its interface: a constructor that
     throws, whose prototype the object inherits, so it has the interface's
     class string and `instanceof` holds. Its members stay its own. */
  const exposeInterface = (name, object) => {
    const constructor = { [name]: function () {
      throw new TypeError("Illegal constructor");
    } }[name];
    Object.setPrototypeOf(object, constructor.prototype);
    __tilefinchRealmGlobal[name] = constructor;
  };
  /* Window and Document each expose their own getSelection function. */
  __tilefinchRealmGlobal.getSelection = { getSelection: () => currentSelection() }.getSelection;
  document.getSelection = { getSelection: () => currentSelection() }.getSelection;
  Object.setPrototypeOf(document, HTMLDocument.prototype);
  document.createElement = (tag) => {
    tag = String(tag);
    /* The native side refuses (-1) a name the DOM standard's check does. */
    const created = __tilefinchCreate(tag, "http://www.w3.org/1999/xhtml");
    if (created === -1)
      throw new DOMException("Invalid name: " + tag, "InvalidCharacterError");
    let node = wrap(created);
    /*
     * Lexbor rejects a few valid HTML local names which its XML-oriented
     * constructor cannot represent (for example ":good:times:"). Preserve
     * their DOM identity in the bounded detached-node implementation even
     * though such names cannot participate in native layout.
     */
    if (!node && __tilefinchRealmGlobal.__tilefinchNewDocument) {
      node = __tilefinchRealmGlobal.__tilefinchNewDocument().createElement(tag);
      __tilefinchRealmGlobal.__tilefinchAdoptNodeOwner?.(node, document);
    }
    return node;
  };
  function Image(width, height) {
    const image = document.createElement("img");
    if (width !== undefined) image.width = Number(width) >>> 0;
    if (height !== undefined) image.height = Number(height) >>> 0;
    return image;
  }
  Image.prototype = HTMLImageElement.prototype;
  __tilefinchRealmGlobal.Image = Image;
  {
    Object.defineProperties(HTMLImageElement.prototype, {
      srcset: reflectString("srcset"),
      sizes: reflectString("sizes"),
      currentSrc: {
        configurable: true,
        enumerable: true,
        get() {
          const selected = __tilefinchImageProperty(this.__handle, 0);
          try {
            return selected ? new URL(selected, document.baseURI).href : "";
          } catch {
            return String(selected || "");
          }
        },
      },
      naturalWidth: {
        configurable: true,
        enumerable: true,
        get() {
          return Number(__tilefinchImageProperty(this.__handle, 1)) || 0;
        },
      },
      naturalHeight: {
        configurable: true,
        enumerable: true,
        get() {
          return Number(__tilefinchImageProperty(this.__handle, 2)) || 0;
        },
      },
      complete: {
        configurable: true,
        enumerable: true,
        get() {
          return !!__tilefinchImageProperty(this.__handle, 3);
        },
      },
    });
    Object.defineProperties(HTMLSourceElement.prototype, {
      srcset: reflectString("srcset"),
      sizes: reflectString("sizes"),
      media: reflectString("media"),
      type: reflectString("type"),
    });
    Object.defineProperties(HTMLIFrameElement.prototype, {
      srcdoc: reflectString("srcdoc"),
      referrerPolicy: reflectString("referrerPolicy"),
    });
    Object.defineProperty(HTMLVideoElement.prototype, "poster",
      reflectString("poster"));
  }
  {
    const states = new WeakMap(),
      selectedSource = (node) => {
        const own = node.getAttribute("src");
        if (own) return own;
        const children = node.children || [],
          limit = Math.min(Number(children.length) || 0, 16);
        for (let index = 0; index < limit; index++) {
          const source = children[index];
          if (!(source instanceof HTMLSourceElement)) continue;
          const value = source.getAttribute("src");
          if (!value) continue;
          const media = source.getAttribute("media");
          if (media && !matchMedia(media).matches) continue;
          const type = source.getAttribute("type");
          if (type && !node.canPlayType(type)) continue;
          return value;
        }
        return "";
      },
      stateFor = (node) => {
        let state = states.get(node);
        if (!state) {
          state = {
            paused: true,
            ended: false,
            seeking: false,
            currentTime: 0,
            duration: NaN,
            readyState: HTMLMediaElement.HAVE_NOTHING,
            networkState: HTMLMediaElement.NETWORK_EMPTY,
            volume: 1,
            muted: false,
            defaultMuted: false,
            playbackRate: 1,
            defaultPlaybackRate: 1,
            nativeState: -1,
          };
          states.set(node, state);
        }
        return state;
      };
    /* Native controls can activate a video without calling the page-visible
       play() method. The runtime captures and removes this bootstrap bridge
       before author code runs, so native state delivery can still obtain the
       same WeakMap record without trusting a mutable Window property. */
    __tilefinchRealmGlobal.__tilefinchMediaStateFor = (node) => {
      if (!(node instanceof HTMLMediaElement)) return null;
      return stateFor(node);
    };
    const requestMedia = domShared.installLocal?.(blobURLs, trustedMapGet,
      blobStateOf, blobBytes, trustedTypedArrayBuffer, TrustedUint8Array, stateFor)
      || ((node, cmd, src, time) => __tilefinchRequestMedia(node.__handle, cmd, src, time));
    Object.defineProperties(HTMLMediaElement.prototype, {
      src: reflectString("src"),
      currentSrc: {
        configurable: true,
        enumerable: true,
        get() {
          const value = selectedSource(this);
          try {
            return value ? new URL(value, location.href).href : "";
          } catch {
            return value;
          }
        },
      },
      preload: reflectString("preload"),
      autoplay: reflectBoolean("autoplay"),
      loop: reflectBoolean("loop"),
      controls: reflectBoolean("controls"),
      playsInline: reflectBoolean("playsInline"),
      paused: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).paused;
        },
      },
      ended: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).ended;
        },
      },
      seeking: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).seeking;
        },
      },
      currentTime: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).currentTime;
        },
        set(value) {
          value = Number(value);
          if (!Number.isFinite(value) || value < 0)
            throw new TypeError("Invalid media time");
          const state = stateFor(this);
          state.seeking = true;
          state.currentTime = value;
          state.ended = false;
          browserDispatch(this, newEvent("seeking"));
          if (
            !requestMedia(
              this,
              3,
              this.currentSrc,
              value,
            )
          ) {
            state.seeking = false;
            browserDispatch(this, newEvent("seeked"));
          }
        },
      },
      duration: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).duration;
        },
      },
      volume: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).volume;
        },
        set(value) {
          value = Number(value);
          if (!Number.isFinite(value) || value < 0 || value > 1)
            throw new DOMException(
              "Volume must be between 0 and 1",
              "IndexSizeError",
            );
          stateFor(this).volume = value;
          browserDispatch(this, newEvent("volumechange"));
        },
      },
      muted: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).muted;
        },
        set(value) {
          stateFor(this).muted = !!value;
          browserDispatch(this, newEvent("volumechange"));
        },
      },
      defaultMuted: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).defaultMuted || this.hasAttribute("muted");
        },
        set(value) {
          const state = stateFor(this);
          state.defaultMuted = !!value;
          this.toggleAttribute("muted", !!value);
        },
      },
      playbackRate: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).playbackRate;
        },
        set(value) {
          value = Number(value);
          if (!Number.isFinite(value) || value === 0)
            throw new DOMException(
              "Invalid playback rate",
              "NotSupportedError",
            );
          stateFor(this).playbackRate = value;
          browserDispatch(this, newEvent("ratechange"));
        },
      },
      defaultPlaybackRate: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).defaultPlaybackRate;
        },
        set(value) {
          value = Number(value);
          if (!Number.isFinite(value) || value === 0)
            throw new DOMException(
              "Invalid playback rate",
              "NotSupportedError",
            );
          stateFor(this).defaultPlaybackRate = value;
        },
      },
      readyState: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).readyState;
        },
      },
      networkState: {
        configurable: true,
        enumerable: true,
        get() {
          return stateFor(this).networkState;
        },
      },
    });
    Object.assign(HTMLMediaElement, {
      NETWORK_EMPTY: 0,
      NETWORK_IDLE: 1,
      NETWORK_LOADING: 2,
      NETWORK_NO_SOURCE: 3,
      HAVE_NOTHING: 0,
      HAVE_METADATA: 1,
      HAVE_CURRENT_DATA: 2,
      HAVE_FUTURE_DATA: 3,
      HAVE_ENOUGH_DATA: 4,
    });
    for (const name of [
      "NETWORK_EMPTY",
      "NETWORK_IDLE",
      "NETWORK_LOADING",
      "NETWORK_NO_SOURCE",
      "HAVE_NOTHING",
      "HAVE_METADATA",
      "HAVE_CURRENT_DATA",
      "HAVE_FUTURE_DATA",
      "HAVE_ENOUGH_DATA",
    ])
      Object.defineProperty(HTMLMediaElement.prototype, name, {
        value: HTMLMediaElement[name],
        enumerable: true,
      });
    HTMLMediaElement.prototype.canPlayType = function canPlayType(type) {
      type = String(type || "").toLowerCase();
      /* Without a codecs parameter the container alone cannot be
         "probably" (HTML, canPlayType). */
      if (type.startsWith("video/mp4")) {
        if (!type.includes("codecs=")) return "maybe";
        if (type.includes("avc1") || type.includes("mp4a")) return "probably";
      }
      if (type.startsWith("audio/mp4")) {
        if (!type.includes("codecs=")) return "maybe";
        if (type.includes("mp4a")) return "probably";
      }
      const base = type.split(";")[0].trim();
      if (base === "audio/mpeg" || base === "audio/mp3") return "maybe";
      return "";
    };
    HTMLMediaElement.prototype.load = function load() {
      const state = stateFor(this);
      state.paused = true;
      state.ended = false;
      state.seeking = false;
      state.currentTime = 0;
      browserDispatch(this, newEvent("emptied"));
      const source = this.currentSrc;
      if (source && requestMedia(this, 0, source, 0)) {
        state.networkState = HTMLMediaElement.NETWORK_LOADING;
      } else {
        state.networkState = source
          ? HTMLMediaElement.NETWORK_NO_SOURCE
          : HTMLMediaElement.NETWORK_EMPTY;
      }
    };
    HTMLMediaElement.prototype.play = function play() {
      const state = stateFor(this),
        source = this.currentSrc;
      if (
        !source ||
        !requestMedia(this, 1, source, 0)
      ) {
        state.paused = true;
        return Promise.reject(
          new DOMException("No supported media source", "NotSupportedError"),
        );
      }
      if (state.paused) {
        state.paused = false;
        state.ended = false;
        state.networkState = HTMLMediaElement.NETWORK_LOADING;
        browserDispatch(this, newEvent("play"));
        browserDispatch(this, newEvent("waiting"));
      }
      return Promise.resolve();
    };
    HTMLMediaElement.prototype.pause = function pause() {
      const state = stateFor(this);
      requestMedia(this, 2, this.currentSrc, 0);
      if (!state.paused) {
        state.paused = true;
        browserDispatch(this, newEvent("pause"));
      }
    };
    HTMLMediaElement.prototype.fastSeek = function fastSeek(time) {
      this.currentTime = time;
    };
    function Audio(src) {
      const audio = document.createElement("audio");
      audio.preload = "auto";
      if (src !== undefined) audio.src = String(src);
      return audio;
    }
    Audio.prototype = HTMLAudioElement.prototype;
    __tilefinchRealmGlobal.Audio = Audio;
  }
  document.createDocumentFragment = () => {
    const node = wrap(__tilefinchCreateFragment());
    return node;
  };
  document.createTextNode = (value) => {
    const node = wrap(__tilefinchCreateText(String(value)));
    return node;
  };
  document.createComment = (value) => {
    const node = wrap(__tilefinchCreateComment(String(value)));
    return node;
  };
  document.createAttribute = (name) =>
    __tilefinchCreateAttribute(document, asciiLower(name));
  document.createAttributeNS = (namespace, name) =>
    __tilefinchCreateAttribute(document, name, namespace, true);
  document.createElementNS = (namespace, tag) => {
    const qualified = checkQualifiedName(namespace, tag, true);
    const node = wrap(
      __tilefinchCreate(qualified.name, qualified.namespace, true),
    );
    if (node) node.__namespaceURI = qualified.namespace;
    return node;
  };
  __tilefinchRealmGlobal.__tilefinchMaterializeDetachedNode = (node) => {
    if (!node || node.__handle !== undefined) return node;
    /* Only something insertable has a native form. The live document has no
       handle either, and copying a made-up element over it would destroy it
       before validation could refuse the insertion. */
    const kind = node.nodeType;
    if (typeof kind !== "number" || kind === Node.DOCUMENT_NODE ||
        kind === Node.ATTRIBUTE_NODE)
      return node;
    const owner = node.ownerDocument,
      parent = node.parentNode,
      logicalType = node.nodeType,
      logicalName = node.nodeName,
      connected =
        node.nodeType === Node.TEXT_NODE
          ? document.createTextNode(node.data)
          : node.nodeType === Node.COMMENT_NODE
            ? document.createComment(node.data)
            : node.prefix || !node.localName.includes(":")
              ? document.createElementNS(node.namespaceURI,
                node.prefix ? node.prefix + ":" + node.localName : node.localName)
              /* new Document().createElement("a:b") is the local name a:b */
              : Object.assign(wrap(__tilefinchCreate(node.localName,
                node.namespaceURI, true, true)), { __namespaceURI: node.namespaceURI });
    if (
      logicalType !== Node.ELEMENT_NODE &&
      logicalType !== Node.TEXT_NODE &&
      logicalType !== Node.COMMENT_NODE
    )
      Object.defineProperties(connected, {
        nodeType: {
          configurable: true,
          enumerable: true,
          value: logicalType,
        },
        nodeName: {
          configurable: true,
          enumerable: true,
          value: logicalName,
        },
      });
    if (node.nodeType === Node.ELEMENT_NODE) {
      /* Attr nodes are the authoritative detached representation; the
         legacy attribute Map is no longer populated by the setters. */
      for (const attribute of node.attributes || [])
        connected.setAttributeNS(attribute.namespaceURI, attribute.name, attribute.value);
      for (const child of [...(node.childNodes || [])])
        connected.appendChild(__tilefinchMaterializeDetachedNode(child));
    }
    if (parent?.removeChild) parent.removeChild(node);
    // Detached shim nodes have own accessors. Materialize the native receiver
    // descriptors before copying so those accessors cannot shadow native state.
    __tilefinchRealmGlobal.__tilefinchPrepareNativePrototype?.(connected);
    for (const [key, descriptor] of Object.entries(
      Object.getOwnPropertyDescriptors(connected),
    )) {
      const existing = Object.getOwnPropertyDescriptor(node, key);
      if (!existing || existing.configurable)
        Object.defineProperty(node, key, descriptor);
    }
    Object.setPrototypeOf(node, Object.getPrototypeOf(connected));
    __tilefinchRealmGlobal.__tilefinchSetNodeOwner(node, document);
    return node;
  };
  /* compat.js builds the native-backed secondary documents
     (createHTMLDocument, DOMParser) from the page document's own node
     factories, captured here before custom-elements.js wraps them. */
  domShared.documentFactories = {
    /* Bound: they are Document.prototype members by the time they run,
       and those take only a document as their receiver. */
    createElement: document.createElement.bind(document),
    createElementNS: document.createElementNS.bind(document),
    createTextNode: document.createTextNode.bind(document),
    createComment: document.createComment.bind(document),
    createDocumentFragment: document.createDocumentFragment.bind(document),
    detach: (node) => detachNode?.(node),
  };
  const listenerCallable = (callback) =>
    typeof callback === "function" ||
    (callback !== null && typeof callback === "object");
  const listenerCapture = (options) =>
    options !== null && typeof options === "object"
      ? !!options.capture
      : !!options;
  const focusEventTypes = new Set(["blur", "focus", "focusin", "focusout"]),
    pointerMoveEventTypes = new Set(["mousemove", "pointermove"]),
    pointerHoverEventTypes = new Set([
      "mouseenter",
      "mouseleave",
      "mouseover",
      "mouseout",
      "pointerenter",
      "pointerleave",
      "pointerover",
      "pointerout",
    ]);
  let focusObserverCount = 0,
    pointerMoveObserverCount = 0,
    pointerHoverObserverCount = 0;
  __tilefinchRealmGlobal.__tilefinchEventObserverDelta = (type, delta) => {
    const key = String(type),
      amount = Number(delta || 0);
    if (focusEventTypes.has(key))
      focusObserverCount = Math.max(0, focusObserverCount + amount);
    if (pointerMoveEventTypes.has(key))
      pointerMoveObserverCount = Math.max(
        0,
        pointerMoveObserverCount + amount,
      );
    if (pointerHoverEventTypes.has(key))
      pointerHoverObserverCount = Math.max(
        0,
        pointerHoverObserverCount + amount,
      );
  };
  __tilefinchRealmGlobal.__tilefinchFocusEventsObserved = () => focusObserverCount !== 0;
  __tilefinchRealmGlobal.__tilefinchPointerMoveEventsObserved = () =>
    pointerMoveObserverCount !== 0;
  __tilefinchRealmGlobal.__tilefinchPointerHoverEventsObserved = () =>
    pointerHoverObserverCount !== 0;
  __tilefinchRealmGlobal.__tilefinchAddEventListener = (
    map,
    type,
    callback,
    options = false,
    target = null,
  ) => {
    const key = trustedString(type),
      capture = listenerCapture(options),
      once = typeof options === "object" && !!options?.once,
      explicitPassive = typeof options === "object" ? options?.passive : undefined,
      signal = typeof options === "object" ? options?.signal : null;
    if (!listenerCallable(callback)) return;
    if (key === "scrollend") domShared.observesScrollEnd = true;
    if (signal !== null && signal !== undefined) {
      const inspectSignal = __tilefinchRealmGlobal.__tilefinchAbortSignalBrand;
      if (typeof inspectSignal !== "function")
        throw new TypeError("AbortSignal required");
      if (inspectSignal(signal)) return;
    }
    if (!trustedMapHas(map, key)) trustedMapSet(map, key, []);
    const list = trustedMapGet(map, key);
    /* Large lists occur on application message buses. Keep the optional
       index on the owning list, not a global map that roots callback cycles.
       Refusal or excessive cardinality falls back to the existing scan. */
    if (list.length === 32 && list.listenerIndex === undefined) {
      try {
        const index = new Map();
        for (let i = 0; i < list.length; i++) {
          const registered = list[i], bit = registered.capture ? 2 : 1;
          index.set(registered.callback,
            (index.get(registered.callback) || 0) | bit);
        }
        list.listenerIndex = index;
      } catch (_) {
        list.listenerIndex = null;
      }
    }
    const identity = capture ? 2 : 1;
    let index = list.listenerIndex;
    if (index && (index.get(callback) || 0) & identity) return;
    /* This is internal identity lookup, not an author Array operation.
       Avoid allocating/calling a predicate for every existing listener. */
    if (!index) {
      for (let at = 0; at < list.length; at++) {
        const registered = list[at];
        if (registered.callback === callback && registered.capture === capture)
          return;
      }
    }
    const item = {
      callback,
      capture,
      once,
      passive: explicitPassive === undefined
        ? (key === "touchstart" || key === "touchmove" || key === "wheel" ||
           key === "mousewheel") && target !== null &&
          (target === __tilefinchRealmGlobal || target === document ||
           target === document.documentElement || target === document.body)
        : !!explicitPassive,
      signal,
      abort: null,
      active: true,
    };
    if (signal) {
      item.abort = () =>
        __tilefinchRealmGlobal.__tilefinchRemoveEventListener(map, key, callback, capture);
      __tilefinchRealmGlobal.__tilefinchAddAbortAlgorithm(signal, item.abort);
    }
    list.push(item);
    if (index) {
      try {
        if (index.size >= 4096 && !index.has(callback))
          list.listenerIndex = null;
        else index.set(callback, (index.get(callback) || 0) | identity);
      } catch (_) {
        list.listenerIndex = null;
      }
    }
    __tilefinchRealmGlobal.__tilefinchEventObserverDelta(key, 1);
  };
  __tilefinchRealmGlobal.__tilefinchRemoveEventListener = (
    map,
    type,
    callback,
    options = false,
  ) => {
    const capture = listenerCapture(options);
    const list = trustedMapGet(map, trustedString(type));
    if (!list) return;
    const at = list.findIndex(
        (item) => item.callback === callback && item.capture === capture,
      );
    if (at < 0) return;
    const [item] = list.splice(at, 1);
    if (list.listenerIndex) {
      const bits = (list.listenerIndex.get(callback) || 0) & ~(capture ? 2 : 1);
      if (bits) list.listenerIndex.set(callback, bits);
      else list.listenerIndex.delete(callback);
    }
    /* The DOM dispatch algorithm marks a removed listener before continuing
       the current event's cloned listener list.  Without this retained bit a
       listener removed by an earlier callback still runs once from our
       snapshot, which is observably wrong and can call stale teardown state. */
    item.active = false;
    __tilefinchRealmGlobal.__tilefinchEventObserverDelta(type, -1);
    if (item.signal && item.abort)
      try {
        __tilefinchRealmGlobal.__tilefinchRemoveAbortAlgorithm(item.signal, item.abort);
      } catch (_) {}
  };
  const invokeListenerItem = (
    map,
    list,
    target,
    event,
    item,
    errorObserver,
    deferException = false,
  ) => {
    /* DOM removes a once listener before calling it. This matters when the
       callback dispatches recursively or registers itself again: the new
       registration belongs to the next event and must not be removed by
       cleanup for the current invocation. */
    if (item.once)
      __tilefinchRealmGlobal.__tilefinchRemoveEventListener(
        map,
        event.type,
        item.callback,
        item.capture,
      );
    event.__passive = item.passive;
    try {
      if (typeof item.callback === "function") {
        __tilefinchRealmGlobal.__tilefinchRecordEventHandler();
        __tilefinchRealmGlobal.__tilefinchRunTask(
          "event:" + trustedString(event.type),
          item.callback,
          target,
          [event],
        );
      } else {
        /* Web IDL resolves an event-listener object's operation once per
           invocation. A getter may be stateful; reading it for both the type
           check and call can invoke a different value or side effect. */
        const handleEvent = item.callback.handleEvent;
        if (typeof handleEvent !== "function")
          throw new TypeError("event listener handleEvent is not callable");
        __tilefinchRealmGlobal.__tilefinchRecordEventHandler();
        __tilefinchRealmGlobal.__tilefinchRunTask(
          "event-object:" + trustedString(event.type),
          handleEvent,
          item.callback,
          [event],
        );
      }
    } catch (error) {
      if (deferException) return { error, item, list };
      let observed = false;
      if (typeof errorObserver === "function")
        try { observed = errorObserver(error, item, list) === true; } catch (_) {}
      if (!observed)
        __tilefinchReportUncaught(error,
          (target === __tilefinchRealmGlobal.visualViewport
            ? "visualViewport " : "event ") + event.type);
    } finally {
      event.__passive = false;
    }
    return null;
  };
  const reportListenerException = (pending, event, errorObserver) => {
    let observed = false;
    if (typeof errorObserver === "function")
      try {
        observed = errorObserver(
          pending.error, pending.item, pending.list) === true;
      } catch (_) {}
    if (!observed)
      __tilefinchReportUncaught(pending.error,
        (event.target === __tilefinchRealmGlobal.visualViewport
          ? "visualViewport " : "event ") + event.type);
  };
  const copyList = (list) => {
    const copy = [];
    for (let at = 0; at < list.length; at++) copy[at] = list[at];
    return copy;
  };
  __tilefinchRealmGlobal.__tilefinchInvokeListenerList = (
    map,
    target,
    event,
    capture,
    errorObserver = null,
  ) => {
    const list = trustedMapGet(map, trustedString(event.type)) || [];
    /* A snapshot, copied and walked by index: no page-patchable iterator. */
    const items = copyList(list);
    for (let index = 0; index < items.length; index++) {
      const item = items[index];
      if (!item.active || item.capture !== capture) continue;
      invokeListenerItem(map, list, target, event, item, errorObserver);
      if (event.__immediateStopped) break;
    }
  };
  __tilefinchRealmGlobal.__tilefinchPrepareEvent = (event, target, path, author) => {
    if (!isEvent(event)) throw new TypeError("Event required");
    if (!event.__initialized)
      throw new DOMException("Event is not initialized", "InvalidStateError");
    if (event.__dispatching)
      throw new DOMException("Event is already dispatching", "InvalidStateError");
    if (author) trustedEvent(event, false);
    event.__dispatching = true;
    event.type = trustedString(event.type);
    event.target = target;
    event.currentTarget = null;
    event.eventPhase = 0;
    event.__passive = false;
    event.__path = path;
  };
  __tilefinchRealmGlobal.__tilefinchFinishEventDispatch = (event) => {
    event.currentTarget = null;
    event.eventPhase = 0;
    event.__dispatching = false;
    /* Propagation flags belong to one dispatch. Keep defaultPrevented, which
       remains observable when the same Event is dispatched again. */
    event.__stopped = false;
    event.__immediateStopped = false;
    event.__passive = false;
  };
  __tilefinchRealmGlobal.__tilefinchInvokeDocumentEvent = (event, capture) => {
    event.currentTarget = document;
    event.eventPhase = document === event.target ? 2 : capture ? 1 : 3;
    __tilefinchRealmGlobal.__tilefinchInvokeListenerList(
      documentListeners,
      document,
      event,
      capture,
    );
  };
  const dispatchDocument = (event, author = false) => {
    const value = event,
      /* No global on the path of a "load" (DOM "get the parent"). */
      toWindow = value.type !== "load",
      path = toWindow ? [document, __tilefinchRealmGlobal] : [document];
    __tilefinchRealmGlobal.__tilefinchPrepareEvent(value, document, path, author);
    if (toWindow && !value.__stopped)
      __tilefinchRealmGlobal.__tilefinchInvokeWindowEvent?.(value, true);
    if (!value.__stopped) {
      __tilefinchRealmGlobal.__tilefinchInvokeDocumentEvent(value, true);
      if (!value.__stopped)
        __tilefinchRealmGlobal.__tilefinchInvokeDocumentEvent(value, false);
    }
    if (toWindow && value.bubbles && !value.__stopped)
      __tilefinchRealmGlobal.__tilefinchInvokeWindowEvent?.(value, false);
    __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(value);
    __tilefinchRecordEvent();
    return !value.defaultPrevented;
  };
  document.dispatchEvent = event => dispatchDocument(event, true);
  {
    /* The document's listeners live in the list the native dispatcher
       reads, so EventTarget.prototype's methods serve document (and window)
       directly, as in browsers. */
    /* Listener callbacks often capture their target. A global WeakMap would
       root that cycle in our collector, which marks weak-map values. Keep
       the list on its owner, including frozen targets, without exposing an
       author-mutable property. Small realms pay for the slot lazily. */
    let listenerSlot = null;
    const mapFor = (target) => {
      if (target === document) return documentListeners;
      listenerSlot ||= createPrivateSlot();
      return listenerSlot.get(target) ?? listenerSlot.set(target, new TrustedMap());
    };
    domShared.observesLifecycle = (target, type) => {
      const map = target === document ? documentListeners : listenerSlot?.get(target);
      return map != null && (trustedMapGet(map, type)?.length || 0) !== 0;
    };
    __tilefinchRealmGlobal.__tilefinchInvokeEventTarget = (
      target,
      event,
      capture,
      phase,
      errorObserver = null,
    ) => {
      event.currentTarget = target;
      event.eventPhase = phase;
      __tilefinchRealmGlobal.__tilefinchInvokeListenerList(
        mapFor(target),
        target,
        event,
        capture,
        errorObserver,
      );
    };
    /* Web IDL cleans up after each browser-invoked callback. When that leaves
       the JavaScript stack empty, HTML performs a microtask checkpoint before
       invoking the next listener. Script-called dispatchEvent() remains
       synchronous because its caller is still on the stack. Continue native
       delivery through the host's bounded checkpoint queue so long promise
       chains can yield without changing either ordering or event lifetime. */
    __tilefinchRealmGlobal.__tilefinchInvokeEventTargetCheckpointed = (
      target,
      event,
      phase,
      errorObserver,
      betweenPhases,
      complete,
      onlyCapture = null,
    ) => {
      const map = mapFor(target);
      let live = trustedMapGet(map, trustedString(event.type)) || [],
        listeners = copyList(live),
        refreshBubbleListeners = false,
        pendingException = null;
      let completed = false,
        listenerPhase = onlyCapture === false ? 2 : 0,
        index = 0;
      const finish = () => {
          if (completed) return;
          completed = true;
          if (typeof complete === "function") complete();
        },
        /* A full or refusing checkpoint queue skips the checkpoint, never
           the listeners after it (a lifecycle stage would otherwise end
           early and fail the load boundary). */
        queueResume = () => {
          try {
            trustedQueueCheckpointContinuation(resume);
            return true;
          } catch {
            return false;
          }
        },
        step = () => {
          if (pendingException) {
            const pending = pendingException;
            pendingException = null;
            reportListenerException(pending, event, errorObserver);
            return queueResume();
          }
          if (event.__immediateStopped) {
            finish();
            return;
          }
          if (listenerPhase === 1) {
            listenerPhase = 2;
            index = 0;
            refreshBubbleListeners = true;
            if (typeof betweenPhases === "function") {
              betweenPhases();
              return queueResume();
            }
          }
          if (listenerPhase === 2 && event.__stopped) {
            finish();
            return;
          }
          /* DOM invokes target capture and target bubble as separate
             listener-list invocations. A bubble listener installed by a
             capture listener therefore joins this dispatch, while a new
             capture listener waits for the next one. */
          if (refreshBubbleListeners) {
            live = trustedMapGet(map, trustedString(event.type)) || [];
            listeners = copyList(live);
            refreshBubbleListeners = false;
          }
          const capture = listenerPhase === 0;
          while (index < listeners.length) {
            const item = listeners[index++];
            if (!item.active || item.capture !== capture) continue;
            event.currentTarget = target;
            event.eventPhase = phase;
            pendingException = invokeListenerItem(
              map, live, target, event, item, errorObserver, true);
            /* The continuation is also the HTML cleanup-after-script
               checkpoint. Even a stopped event or a thrown listener keeps
               its dispatch state until that checkpoint has completed. */
            return queueResume();
          }
          if (listenerPhase === 0) {
            if (event.__stopped || onlyCapture === true) {
              finish();
              return;
            }
            listenerPhase = 1;
            return false;
          }
          finish();
        },
        resume = () => {
          try {
            /* Refused checkpoints and phase changes continue in the same
               stack frame. Each step consumes a snapshot entry, reports
               its exception, or advances the phase. */
            while (!completed && step() === false) {}
          } catch (error) {
            finish();
            throw error;
          }
        };
      try {
        if (typeof trustedQueueCheckpointContinuation !== "function")
          throw new Error("native event checkpoint unavailable");
        if (listeners.length === 0 && typeof betweenPhases !== "function")
          finish();
        else resume();
      } catch (error) {
        finish();
        throw error;
      }
    };
    __tilefinchRealmGlobal.__tilefinchDispatchEventTargetCheckpointed = (
      target,
      event,
      complete = null,
      errorObserver = null,
      handler = null,
    ) => {
      const value = event;
      __tilefinchRealmGlobal.__tilefinchPrepareEvent(value, target, [target]);
      let finished = false;
      const finish = () => {
        if (finished) return;
        if (typeof handler === "function") {
          /* A platform event-handler attribute belongs to this delivery,
             including its cleanup-after-script microtask checkpoint. */
          const callback = handler;
          handler = null;
          try {
            callback();
          } finally {
            trustedQueueCheckpointContinuation(finish);
          }
          return;
        }
        finished = true;
        __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(value);
        __tilefinchRecordEvent();
        if (typeof complete === "function") complete();
      };
      try {
        if (value.__stopped) finish();
        else __tilefinchRealmGlobal.__tilefinchInvokeEventTargetCheckpointed(
          target,
          value,
          2,
          errorObserver,
          null,
          finish,
        );
      } catch (error) {
        finish();
        throw error;
      }
    };
    EventTarget.prototype.addEventListener = function addEventListener(
      type,
      callback,
      options = false,
    ) {
      if (this === __tilefinchRealmGlobal || this === document) {
        type = trustedString(type);
        if (this === __tilefinchRealmGlobal) domShared.prepareWindowHandler(type);
        __tilefinchRealmGlobal.__tilefinchNoteTransitionListener?.(this, type);
      }
      return __tilefinchRealmGlobal.__tilefinchAddEventListener(
        mapFor(this),
        type,
        callback,
        options,
        this,
      );
    };
    EventTarget.prototype.removeEventListener = function removeEventListener(
      type,
      callback,
      options = false,
    ) {
      return __tilefinchRealmGlobal.__tilefinchRemoveEventListener(
        mapFor(this),
        type,
        callback,
        options,
      );
    };
    /* decode() binds to the image's current request in its first
       microtask, as HTML says: it takes a native ticket there, which a
       later source change cancels, so a decode waiting its turn rejects
       with EncodingError rather than decode the replacement. Sixteen run
       at once with a poll task; the rest wait with their ticket (256
       tickets in all; past them decode() rejects with QuotaExceededError). */
    let pendingImageDecodes = 0, firstImageDecode = null, lastImageDecode = null,
      promotingImageDecodes = false;
    const imageProperty = __tilefinchImageProperty,
      imageListen = Function.prototype.call.bind(EventTarget.prototype.addEventListener),
      imageUnlisten = Function.prototype.call.bind(EventTarget.prototype.removeEventListener),
      unlinkImageDecode = (waiter) => {
        const {previous, next} = waiter;
        if (previous) previous.next = next; else firstImageDecode = next;
        if (next) next.previous = previous; else lastImageDecode = previous;
        waiter.previous = waiter.next = null;
      },
      promoteImageDecodes = () => {
        if (promotingImageDecodes) return;
        promotingImageDecodes = true;
        try {
          /* A failed microtask admission settles that waiter inline; do
             not recurse through the rest of the queue on memory pressure. */
          while (firstImageDecode && pendingImageDecodes < 16)
            firstImageDecode.start();
        } finally { promotingImageDecodes = false; }
      };
    HTMLImageElement.prototype.decode = function decode() {
      const image = this;
      return new Promise((resolve, reject) => {
        const handle = image.__handle;
        let settled = false, running = false, polls = 0, ticket = 0,
          waiter = null;
        const finish = (error = null) => {
          if (settled) return;
          settled = true;
          if (waiter) {
            unlinkImageDecode(waiter);
            waiter = null;
          }
          if (ticket) {
            imageProperty(handle, 6, ticket);
            imageUnlisten(image, "load", check);
            imageUnlisten(image, "error", check);
          }
          if (error) reject(error); else resolve();
          if (running) {
            pendingImageDecodes--;
            promoteImageDecodes();
          }
        },
        failed = () => finish(new DOMException(
          "The image could not be decoded", "EncodingError")),
        check = () => {
          if (settled) return;
          if (ticket && !imageProperty(handle, 5, ticket)) { failed(); return; }
          if (imageProperty(handle, 3)) {
            if (imageProperty(handle, 1) > 0 && imageProperty(handle, 2) > 0) finish();
            else failed();
          }
        },
        poll = () => {
          check();
          if (settled) return;
          if (++polls >= 300) { failed(); return; }
          if (!__tilefinchRealmGlobal.__tilefinchScheduleTask(poll, 100)) failed();
        },
        start = () => {
          if (waiter) {
            unlinkImageDecode(waiter);
            waiter = null;
          }
          running = true;
          pendingImageDecodes++;
          try { trustedEnqueueMicrotask(poll); } catch (error) { finish(error); }
        };
        try {
          trustedEnqueueMicrotask(() => { try {
            check();
            if (settled) return;
            /* -1: every ticket is out; 0: no image request to bind. */
            ticket = imageProperty(handle, 4);
            if (ticket < 0) {
              ticket = 0;
              finish(new DOMException(
                "Too many pending image decodes", "QuotaExceededError"));
              return;
            }
            if (!ticket) { failed(); return; }
            imageListen(image, "load", check);
            imageListen(image, "error", check);
            if (pendingImageDecodes < 16) start();
            else {
              waiter = {__proto__: null, previous: lastImageDecode, next: null, start};
              if (lastImageDecode) lastImageDecode.next = waiter;
              else firstImageDecode = waiter;
              lastImageDecode = waiter;
            }
          } catch (error) { finish(error); } });
        } catch (error) { finish(error); }
      });
    };
    const nativeEventDispatch = {};
    const dispatchTarget = EventTarget.prototype.dispatchEvent =
      function dispatchEvent(event, token = null) {
      const author = token !== nativeEventDispatch;
      if (this === __tilefinchRealmGlobal) return dispatchWindowEvent(event, author);
      if (this === document) return dispatchDocument(event, author);
      const value = event,
        map = mapFor(this);
      __tilefinchRealmGlobal.__tilefinchPrepareEvent(value, this, [this], author);
      if (!value.__stopped) {
        value.currentTarget = this;
        value.eventPhase = 2;
        __tilefinchRealmGlobal.__tilefinchInvokeListenerList(map, this, value, true);
        if (!value.__stopped)
          __tilefinchRealmGlobal.__tilefinchInvokeListenerList(map, this, value, false);
      }
      __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(value);
      __tilefinchRecordEvent();
      return !value.defaultPrevented;
    };
    domShared.dispatchSimpleEvent = (target, event) =>
      trustedFunctionApply(dispatchTarget, target, [event, nativeEventDispatch]);
    /* Node inherits addEventListener/removeEventListener from
       EventTarget.prototype; only dispatch walks the node path. */
    Node.prototype.dispatchEvent = function dispatchEvent(event) {
      const path = boundedAncestorPath(
        this,
        (at) => at.__tilefinchDetachedParent || at.parentNode,
      );
      __tilefinchRealmGlobal.__tilefinchPrepareEvent(event, this, path, true);
      for (let at = path.length - 1; at >= 1 && !event.__stopped; at--)
        __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
          path[at],
          event,
          true,
          1,
        );
      if (!event.__stopped) {
        __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
          this,
          event,
          true,
          2,
        );
        if (!event.__stopped)
          __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
            this,
            event,
            false,
            2,
          );
      }
      if (event.bubbles && !event.__stopped)
        for (let at = 1; at < path.length && !event.__stopped; at++)
          __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
            path[at],
            event,
            false,
            3,
          );
      __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(event);
      return !event.defaultPrevented;
    };
  }
  headWrapper = wrap(__tilefinchQuery("head"));
  document.getElementById = __tilefinchDocumentGetElementById;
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
    const parserWrite = __tilefinchRealmGlobal.__tilefinchParserWrite;
    delete __tilefinchRealmGlobal.__tilefinchParserWrite;
    const documentWriteStates = new WeakMap(),
      stateFor = (receiver) => {
        if (!(receiver instanceof Document))
          throw new TypeError("Illegal invocation");
        let state = documentWriteStates.get(receiver);
        if (!state) {
          state = { buffer: "", pending: false, opened: false };
          documentWriteStates.set(receiver, state);
        }
        return state;
      },
      flush = (receiver, state) => {
        state.pending = false;
        if (!state.buffer) return;
        const source = state.buffer;
        state.buffer = "";
        const container = receiver.createElement("div");
        container.innerHTML = source;
        const target = receiver.body || receiver.documentElement;
        if (!target) return;
        while (container.firstChild) target.appendChild(container.firstChild);
      },
      reopen = (receiver, state) => {
        if (receiver === document && receiver.readyState === "loading") return;
        state.buffer = "";
        state.opened = true;
        receiver.body?.replaceChildren();
      };
    Object.defineProperties(Document.prototype, {
      write: {
        configurable: true,
        writable: true,
        value: function write(...parts) {
          const state = stateFor(this),
            addition = parts.map(String).join("");
          const written = this === document && parserWrite(addition);
          if (written === true) return;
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
         browser. The head (and its styles) and listeners are kept, and a
         <script> written this way does not run (Chromium runs it as a
         parser-inserted script; inserting it from here would make it a
         script-inserted one, which a CSP's 'strict-dynamic' trusts). */
      open: {
        configurable: true,
        writable: true,
        value: function open(...args) {
          if (args.length >= 3)
            return __tilefinchRealmGlobal.open(args[0], args[1], args[2]);
          const state = stateFor(this);
          if (this instanceof XMLDocument ||
              (this.contentType && this.contentType !== "text/html"))
            throw new DOMException(
              "open() is not supported on XML documents",
              "InvalidStateError",
            );
          reopen(this, state);
          return this;
        },
      },
      prerendering: {
        configurable: true,
        enumerable: true,
        get: Object.getOwnPropertyDescriptor(
          { get prerendering() { return false; } },
          "prerendering",
        ).get,
      },
    });
  }
  /* A live HTMLCollection, as document.forms is. */
  let documentScripts = null;
  Object.defineProperty(document, "scripts", {
    configurable: true,
    enumerable: true,
    get() {
      return (documentScripts ||=
        __tilefinchRealmGlobal.__tilefinchLiveHTMLCollection(
          () => trustedArrayFrom(document.querySelectorAll("script"))));
    },
  });
  let cachedDocumentStyleSheets = null,
    cachedDocumentStyleSheetsGeneration = -1;
  Object.defineProperty(document, "styleSheets", {
    configurable: true,
    enumerable: true,
    get() {
      const generation = Number(
        __tilefinchRealmGlobal.__tilefinchStyleSheetGeneration?.() || 0,
      );
      if (
        cachedDocumentStyleSheets &&
        cachedDocumentStyleSheetsGeneration === generation
      )
        return cachedDocumentStyleSheets;
      const nodes = document.querySelectorAll("style,link"),
        sheets = [];
      for (let index = 0; index < nodes.length; index++) {
        const sheet = nodes[index].sheet;
        if (sheet) sheets.push(sheet);
      }
      Object.defineProperty(sheets, "item", {
        value(index) { return this[index] || null; },
      });
      cachedDocumentStyleSheets = sheets;
      cachedDocumentStyleSheetsGeneration = generation;
      return cachedDocumentStyleSheets;
    },
  });
  const documentReferrer = String(
    __tilefinchRealmGlobal.__tilefinchDocumentReferrer || "",
  );
  delete __tilefinchRealmGlobal.__tilefinchDocumentReferrer;
  Object.defineProperty(Document.prototype, "referrer", Object.getOwnPropertyDescriptor({
    get referrer() {
      if (!(this instanceof Document)) throw new TypeError("Illegal invocation");
      return this === document ? documentReferrer : "";
    },
  }, "referrer"));
  __tilefinchRealmGlobal.window = __tilefinchRealmGlobal;
  __tilefinchRealmGlobal.self = __tilefinchRealmGlobal;
  __tilefinchRealmGlobal.top = __tilefinchRealmGlobal;
  __tilefinchRealmGlobal.parent = __tilefinchRealmGlobal;
  __tilefinchRealmGlobal.frames = __tilefinchRealmGlobal;
  Object.defineProperty(__tilefinchRealmGlobal, "frameElement", {
    configurable: false,
    enumerable: true,
    get() {
      return null;
    },
  });
  Object.defineProperty(__tilefinchRealmGlobal, "opener", {
    configurable: false,
    enumerable: true,
    writable: false,
    value: null,
  });
  /* A host may open the URL independently. Never expose an opener or a
     partial WindowProxy; still pass the URL through the popunder guard. */
  const noteNewWindow = __tilefinchRealmGlobal.__tilefinchNoteNewWindow;
  Object.defineProperty(__tilefinchRealmGlobal, "open", {
    configurable: false,
    enumerable: false,
    writable: false,
    value: {
      open: (url = undefined, target = undefined) => {
        const href = url === undefined ? "" : String(url);
        if (noteNewWindow) noteNewWindow(href, target == null ||
          !/^_(self|top|parent)$/i.test(String(target)));
        return null;
      },
    }.open,
  });
  Object.defineProperty(__tilefinchRealmGlobal, "location", Object.getOwnPropertyDescriptor({
    get location() {
      return location;
    },
    /* [PutForwards=href]. */
    set location(value) {
      location.href = value;
    },
  }, "location"));
  Object.defineProperty(__tilefinchRealmGlobal, "location", { configurable: false });
  /* [Replaceable] window.origin: the origin of the document's location. */
  Object.defineProperty(__tilefinchRealmGlobal, "origin", Object.getOwnPropertyDescriptor({
    get origin() {
      return location.origin;
    },
    set origin(value) {
      Object.defineProperty(__tilefinchRealmGlobal, "origin", {
        value,
        writable: true,
        enumerable: true,
        configurable: true,
      });
    },
  }, "origin"));
  const diagnosticMobileSafari = !!__tilefinchRealmGlobal.__tilefinchDiagnosticMobileSafari,
    tilefinchInnerWidth = Number(__tilefinchRealmGlobal.__tilefinchViewportWidth) || 480,
    tilefinchInnerHeight = Number(__tilefinchRealmGlobal.__tilefinchViewportHeight) || 272,
    tilefinchDeviceWidth = Number(__tilefinchRealmGlobal.__tilefinchDeviceWidth) || 480,
    tilefinchDeviceHeight = Number(__tilefinchRealmGlobal.__tilefinchDeviceHeight) || 272;
  __tilefinchRealmGlobal.innerWidth = diagnosticMobileSafari ? 390 : tilefinchInnerWidth;
  __tilefinchRealmGlobal.innerHeight = diagnosticMobileSafari ? 844 : tilefinchInnerHeight;
  __tilefinchRealmGlobal.outerWidth = diagnosticMobileSafari ? 390 : tilefinchDeviceWidth;
  __tilefinchRealmGlobal.outerHeight = diagnosticMobileSafari ? 844 : tilefinchDeviceHeight;
  __tilefinchRealmGlobal.devicePixelRatio = diagnosticMobileSafari ? 3 : 1;
  const orientationLandscape = innerWidth >= innerHeight,
    screenToken = {},
    screenOrientationToken = {};
  let screenHandler = null,
    screenOrientationHandler = null;
  class ScreenOrientation extends EventTarget {
    constructor(token) {
      super();
      if (token !== screenOrientationToken)
        throw new TypeError("Illegal constructor");
    }
    get type() {
      return orientationLandscape ? "landscape-primary" : "portrait-primary";
    }
    /* The PSP's natural orientation is landscape, so landscape-primary is
       unrotated. The diagnostic mobile profile likewise represents its
       natural portrait orientation rather than a rotated device. */
    get angle() { return 0; }
    get onchange() { return screenOrientationHandler; }
    set onchange(value) {
      screenOrientationHandler = typeof value === "function" ? value : null;
    }
    lock() {
      return Promise.reject(
        new DOMException("Screen orientation cannot be changed", "NotSupportedError"),
      );
    }
    unlock() {}
  }
  Object.defineProperty(ScreenOrientation.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "ScreenOrientation",
  });
  const screenOrientation = new ScreenOrientation(screenOrientationToken);
  class Screen extends EventTarget {
    constructor(token) {
      super();
      if (token !== screenToken) throw new TypeError("Illegal constructor");
    }
    get width() {
      return diagnosticMobileSafari ? innerWidth : tilefinchDeviceWidth;
    }
    get height() {
      return diagnosticMobileSafari ? innerHeight : tilefinchDeviceHeight;
    }
    get availWidth() { return this.width; }
    get availHeight() { return this.height; }
    get availLeft() { return 0; }
    get availTop() { return 0; }
    get colorDepth() { return 24; }
    get pixelDepth() { return 24; }
    get isExtended() { return false; }
    get onchange() { return screenHandler; }
    set onchange(value) {
      screenHandler = typeof value === "function" ? value : null;
    }
    get orientation() { return screenOrientation; }
  }
  Object.defineProperty(Screen.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "Screen",
  });
  enumerateInterfaceMembers(Screen);
  enumerateInterfaceMembers(ScreenOrientation);
  const screenValue = new Screen(screenToken);
  __tilefinchRealmGlobal.Screen = Screen;
  __tilefinchRealmGlobal.ScreenOrientation = ScreenOrientation;
  /* `screen` is a [Replaceable] Window attribute: assigning shadows the
     getter with an ordinary own data property for that realm. */
  Object.defineProperty(__tilefinchRealmGlobal, "screen", {
    configurable: true,
    enumerable: true,
    get() { return screenValue; },
    set(value) {
      Object.defineProperty(__tilefinchRealmGlobal, "screen", {
        configurable: true,
        enumerable: true,
        writable: true,
        value,
      });
    },
  });
  __tilefinchRealmGlobal.scrollX = __tilefinchRealmGlobal.pageXOffset = 0;
  __tilefinchRealmGlobal.scrollY = __tilefinchRealmGlobal.pageYOffset = 0;
  /* Cross-document postMessage's bounded structured-clone wire lives in
     frame-clone.js, built the first time this realm posts or receives a
     window or frame message, after page script may have replaced these
     globals. Reuse the owner constructor snapshot above; the lazy codec
     builds its own allowlists, so non-messaging pages don't pay for them. */
  const frameBigInt = BigInt,
    ensureFrameCloneBootstrap =
      __tilefinchRealmGlobal.__tilefinchEnsureFrameCloneBootstrap,
    frameCloneIsProxy = __tilefinchRealmGlobal.__tilefinchIsProxy,
    nativePostMessage = __tilefinchRealmGlobal.__tilefinchPostMessage,
    nativePostKeyMessage = __tilefinchRealmGlobal.__tilefinchPostKeyMessage,
    frameCloneZeroBytes = Function.call.bind(Uint8Array.prototype.fill);
  delete __tilefinchRealmGlobal.__tilefinchPostMessage;
  delete __tilefinchRealmGlobal.__tilefinchPostKeyMessage;
  let frameClone = null;
  const frameCloneCodec = () => {
      if (frameClone) return frameClone;
      return ensureFrameCloneBootstrap(() => {
      const create = __tilefinchRealmGlobal.__tilefinchCreateFrameClone;
      delete __tilefinchRealmGlobal.__tilefinchCreateFrameClone;
      return (frameClone = create({
        constructors: ownerWorkerCloneIntrinsics,
        BigInt: frameBigInt,
        ordinaryClonePrototypeKind,
        isProxy: frameCloneIsProxy,
        base64Encode: __tilefinchBase64EncodeBytes,
        base64Decode: __tilefinchBase64DecodeString,
        TrustedUint8Array,
        trustedCharCodeAt,
        trustedStringSlice,
        trustedNumberIsNaN,
        trustedNumberIsInteger,
        trustedObjectIs,
        trustedObjectTag,
        trustedObjectKeys,
        trustedObjectPrototype,
        trustedDefineProperty,
        trustedArrayIsArray,
        trustedArrayBufferIsView,
        trustedDateTime,
        trustedRegExpSource,
        trustedRegExpFlags,
        trustedMapForEach,
        trustedMapGet,
        trustedMapSet,
        trustedSetForEach,
        trustedSetAdd,
        trustedTypedArrayBuffer,
        trustedTypedArrayByteOffset,
        trustedTypedArrayLength,
        trustedTypedArrayName,
        trustedDataViewBuffer,
        trustedDataViewByteOffset,
        trustedDataViewByteLength,
        trustedJSONStringify,
        trustedJSONParse,
        domShared,
        zeroBytes: frameCloneZeroBytes,
      }));
      });
    },
    encodeFrameMessage = (value) => frameCloneCodec().encode(value),
    decodeFrameMessage = (wire, keys) => {
      if (keys === undefined) return frameCloneCodec().decode(wire);
      try {
        return frameCloneCodec().decode(wire, keys);
      } finally {
        frameCloneZeroBytes(keys, 0);
      }
    },
    postNativeFrameMessage = (handle, data, origin) => {
      const kind = __tilefinchRealmGlobal.__tilefinchActiveTaskKind,
        sequence = __tilefinchRealmGlobal.__tilefinchActiveTaskSequence,
        encoded = encodeFrameMessage(data);
      if (typeof encoded === "string") {
        nativePostMessage(handle, encoded, origin, kind, sequence);
      } else {
        const { wire, keys } = encoded;
        try {
          nativePostKeyMessage(handle, wire, origin, kind, sequence, keys);
        } finally {
          frameCloneZeroBytes(keys, 0);
        }
      }
    };
  const normalizePostMessageTarget = (value, senderOrigin, count = 1) => {
      /* WebIDL: the message argument is required (count is the caller's
         arguments.length). */
      if (!count)
        throw new TypeError(
          "Failed to execute 'postMessage' on 'Window': 1 argument required, but only 0 present.");
      /* HTML exposes both the legacy postMessage(message, targetOrigin)
         signature and the options-dictionary overload.  Resolve the overload
         here so top-level, parent and nested-frame senders all observe the
         same single targetOrigin getter. Transferables remain outside the
         bounded frame-message profile; an options object with no transfer
         list is still fully useful and is the form used by current web apps. */
      if (value !== null && typeof value === "object")
        value = value.targetOrigin;
      if (value === undefined || value === "/") return trustedString(senderOrigin);
      const text = trustedString(value);
      if (text === "*") return text;
      if (!/^[A-Za-z][A-Za-z0-9+.-]*:/.test(text))
        throw new DOMException("Invalid target origin", "SyntaxError");
      let parsed;
      try {
        parsed = new TilefinchURL(text, location.href);
      } catch (_) {
        throw new DOMException("Invalid target origin", "SyntaxError");
      }
      if (!parsed._origin || parsed._origin === "null")
        throw new DOMException("Invalid target origin", "SyntaxError");
      return parsed._origin;
    };
  /* A child realm's parent and top postMessage. Runtime creation takes
     both off the global before author code and hands them only to the
     child messaging set-up (script_runtime_configure_messaging). */
  __tilefinchRealmGlobal.__tilefinchPostParentMessage = (
    data, targetOrigin = "/", count,
  ) => postNativeFrameMessage(0, data,
    normalizePostMessageTarget(targetOrigin, location.origin, count));
  __tilefinchRealmGlobal.__tilefinchPostTopMessage = (
    data, targetOrigin = "/", count,
  ) => postNativeFrameMessage(-1, data,
    normalizePostMessageTarget(targetOrigin, location.origin, count));
  /* The nested-frame WindowProxy subsystem lives in frames.js. It is a
     first-use-free eager module installed here with this module's private
     helpers; the installer is removed so no privileged bridge remains on
     the global object. */
  const frames = __tilefinchRealmGlobal.__tilefinchInstallFrames({
    wrap,
    encodeFrameMessage,
    decodeFrameMessage,
    postNativeFrameMessage,
    discardFrameKeyBytes: frameCloneZeroBytes,
    trustedStringLower,
    trustedCharCodeAt,
    trustedStringSlice,
    blobForURL: (url) => trustedMapGet(blobURLs, url),
    blobBytes,
    normalizePostMessageTarget,
    location,
    browserDispatch,
    domShared,
  });
  delete __tilefinchRealmGlobal.__tilefinchInstallFrames;
  /* The native history has at most 64 entries. URL alone does not identify
     a state: a page can push the same URL repeatedly. Keep a pristine clone
     per entry and a separate, lazily materialized value for the current one. */
  const setHistoryURL = __tilefinchRealmGlobal.__tilefinchSetDocumentURL,
    historyTarget = __tilefinchRealmGlobal.__tilefinchHistoryTarget,
    copyState = value => value !== null && (typeof value === "object" ||
        typeof value === "function" || typeof value === "symbol")
      ? cloneWorkerValue(value) : value;
  // Native history decides reachability and order. The realm owns only
  // pristine snapshots, indexed by position (equal URLs are commonplace).
  // Before publication, pending edits are still private to this realm.
  let navigationHooks, navigationFactory,
    restoration = "auto", current = {__proto__:null,url:location.href, data:null, position:0},
    historyState = null, stateReady = true;
  const snapshots = {__proto__:null, 0:current};
  const readState = () => {
      if (!stateReady) {
        historyState = copyState(current.data);
        stateReady = true;
      }
      return historyState;
    },
    writeHistory = (state, url, push, native = false, operation = null) => {
      const data = copyState(state);
      const href = url == null || url === "" ? location.href
        : new TilefinchURL(url, location.href)._href;
      const from = current;
      if (!native && !operation && navigationHooks) {
        operation = navigationHooks.beforeHistory(href, push);
        if (!operation) return;
      }
      const cursor = historyTarget(0),
        position = (cursor == null ? current.position + Number(push)
          : cursor + Number(push && !native)) >>> 0,
        slot = position & 63, old = snapshots[slot],
        item = {__proto__:null, data, url:href, position};
      const disposed = navigationHooks ? {__proto__:null, count:0} : null;
      if (disposed && old) disposed[disposed.count++] = old;
      // Allocate the slot before moving native history. No author hooks
      // run between staging and publication, even on a poisoned Array.
      snapshots[slot] = item;
      try {
        if (!native && !setHistoryURL(href, push ? 1 : 0, position))
          throw new DOMException("Cannot update history", "SecurityError");
      } catch (error) {
        snapshots[slot] = old;
        if (operation) navigationHooks.fail(operation, error);
        throw error;
      }
      if (push && old?.position === position) {
        for (let i = 1; i < 64; i++) {
          const next = (position + i) >>> 0;
          if (snapshots[next & 63]?.position === next) {
            if (disposed) disposed[disposed.count++] = snapshots[next & 63];
            snapshots[next & 63] = null;
          }
        }
      }
      current = item;
      stateReady = false;
      historyState = null;
      setSynchronizedLocation(href);
      navigationHooks?.commit(operation, from, push ? "push" : "replace", disposed);
    },
    notifyHash = (oldURL, newURL) => {
      const fragment = url => {
        const i = trustedStringIndexOf(url, "#");
        return i < 0 ? "" : trustedStringSlice(url, i);
      };
      if (fragment(oldURL) !== fragment(newURL))
        dispatchWindowEvent(newEvent("hashchange", {oldURL,newURL}, "HashChangeEvent"));
    },
    restoreHistory = (url, oldURL, position, operation = null) => {
      const from = current;
      const saved = snapshots[position & 63];
      current = saved?.position === position && saved.url === url
        ? saved : (snapshots[position & 63] = {__proto__:null,position, url, data:null});
      const restored = current;
      stateReady = false;
      historyState = null;
      setSynchronizedLocation(url);
      const state = readState();
      navigationHooks?.commit(operation, from, "traverse");
      dispatchWindowEvent(newEvent("popstate", {state}, "PopStateEvent"));
      notifyHash(oldURL, url);
      // A listener may replace even a same-URL entry. Neither native
      // Back nor history.go should then apply the departed view.
      return restored === current && restoration !== "manual";
    },
    goHistory = (delta, request = null) => {
      delta = Number(delta) | 0;
      if (!delta) return location.reload();
      const queued = domShared.scheduleTraversal(() => {
        if (request) {
          delta = (request.item.position - current.position) | 0;
          if (!delta && current === request.item)
            return navigationHooks.alreadyCurrent(request);
          if (!delta || snapshots[request.item.position & 63] !== request.item)
            return navigationHooks.unavailable(request);
        }
        const target = historyTarget(delta);
        if (target === null) return navigationHooks?.unavailable(request);
        const position = target ? target[1] : (current.position + delta) >>> 0,
          staged = snapshots[position & 63];
        if ((!target && staged?.position !== position) ||
            (request && request.item !== staged))
          return navigationHooks?.unavailable(request);
        const url = target ? target[0] : staged.url, oldURL = location.href;
        const operation = navigationHooks?.beforeTraversal(url, staged, request);
        if (navigationHooks && !operation) return;
        const top = setHistoryURL(url, 2, position, restoration === "manual");
        if (top === false) {
          if (operation) navigationHooks.fail(operation,
            new DOMException("History entry unavailable", "InvalidStateError"));
          return;
        }
        if (restoreHistory(url, oldURL, position, operation))
          domShared.applyHistoryScroll(top);
      });
      if (!queued && request) navigationHooks.unavailable(request);
    };
  __tilefinchRealmGlobal.history = {
    get state() { return readState(); },
    get length() {
      const count = historyTarget();
      if (count) return count;
      let staged = 0;
      for (let i = 0; i < 64; i++) if (snapshots[i]) staged++;
      return staged;
    },
    get scrollRestoration() { return restoration; },
    set scrollRestoration(value) {
      value = String(value);
      if (value === "auto" || value === "manual") restoration = value;
    },
    replaceState(state, title, url = undefined) { writeHistory(state, url, false); },
    pushState(state, title, url = undefined) { writeHistory(state, url, true); },
    back() { goHistory(-1); },
    forward() { goHistory(1); },
    go(delta = 0) { goHistory(delta); },
  };
  exposeInterface("History", __tilefinchRealmGlobal.history);
  __tilefinchRealmGlobal.__tilefinchCommitSameDocument = (url, oldURL) => {
    writeHistory(null, url, true, true);
    notifyHash(oldURL, url);
  };
  __tilefinchRealmGlobal.__tilefinchRestoreSameDocument = restoreHistory;
  /* The Navigation API projects the same ring. Do not copy URLs, allocate
     wrappers or dispatch extra events on pages which never read it. */
  const ensureNavigation = __tilefinchRealmGlobal.__tilefinchEnsureNavigationBootstrap,
    requestNavigation = __tilefinchRealmGlobal.__tilefinchRequestNavigation,
    getBaseURL = __tilefinchRealmGlobal.__tilefinchDocumentBaseURI,
    findId = document.getElementById, scrollToElement = Element.prototype.scrollIntoView,
    decodeFragment = decodeURIComponent,
    navAttribute = Function.call.bind(Element.prototype.getAttribute);
  __tilefinchRealmGlobal.__tilefinchSetNavigationFactory = create => {
    navigationFactory = create;
  };
  for (const name of ["navigation", "Navigation", "NavigationHistoryEntry",
      "NavigationDestination", "NavigateEvent", "NavigationCurrentEntryChangeEvent"]) {
    Object.defineProperty(__tilefinchRealmGlobal, name, {
      configurable:true, enumerable:name === "navigation",
      get() {
        if (!navigationHooks) ensureNavigation(() => {
          navigationHooks = navigationFactory({
            current:()=>current, snapshots, copyState, writeHistory, goHistory,
            requestNavigation, notifyHash, browserDispatch, trustedEvent, newEvent,
            getBaseURL, navAttribute, asciiLower, eventHandlerAttribute:domShared.eventHandlerAttribute,
            indexOf:trustedStringIndexOf, slice:trustedStringSlice,
            webString:trustedWebIDLString, opaque:()=>locationOpaqueOrigin,
            scroll(fragment) {
              if (!fragment) return domShared.applyHistoryScroll(0);
              try { fragment = decodeFragment(fragment); } catch (_) {}
              const target = trustedFunctionApply(findId, document, [fragment]);
              if (target) trustedFunctionApply(scrollToElement, target, []);
              else if (asciiLower(fragment) === "top") domShared.applyHistoryScroll(0);
            },
          });
          domShared.navigateLink = navigationHooks.link;
          navigationFactory = null;
        });
        return navigationHooks.interfaces[name];
      },
    });
  }
  /* Handler attributes register through the bootstrap's own listener
     methods, never a page's replacement of them. */
  const trustedAddEventListener = Function.call.bind(
      trustedEventTargetPrototype.addEventListener),
    trustedRemoveEventListener = Function.call.bind(
      trustedEventTargetPrototype.removeEventListener),
    windowMessageHandlers = new TrustedMap(),
    setWindowMessageHandler = (type, value) => {
      let slot = trustedMapGet(windowMessageHandlers, type);
      if (!slot) {
        slot = { value: null, wrapper: null };
        trustedMapSet(windowMessageHandlers, type, slot);
      }
      const callback = typeof value === "function" ? value : null;
      if (callback === slot.value) return;
      slot.value = callback;
      if (callback !== null && slot.wrapper === null) {
        /* Event-handler attributes occupy one stable position in the shared
           listener list. Replacing a handler preserves that position; a
           null/re-add pair registers a new position at the end. */
        slot.wrapper = function (event) {
          const current = slot.value;
          if (typeof current === "function")
            return trustedFunctionApply(current, this, [event]);
        };
        trustedAddEventListener(
          __tilefinchRealmGlobal, type, slot.wrapper, false);
      } else if (callback === null && slot.wrapper !== null) {
        trustedRemoveEventListener(
          __tilefinchRealmGlobal, type, slot.wrapper, false);
        slot.wrapper = null;
      }
    };
  for (const type of ["message", "messageerror", "resize"])
    Object.defineProperty(__tilefinchRealmGlobal, "on" + type, {
      configurable: true,
      enumerable: true,
      get() { return trustedMapGet(windowMessageHandlers, type)?.value || null; },
      set(value) { setWindowMessageHandler(type, value); },
    });
  __tilefinchRealmGlobal.__tilefinchInvokeWindowEvent = (event, capture) => {
    event.currentTarget = __tilefinchRealmGlobal;
    event.eventPhase = __tilefinchRealmGlobal === event.target ? 2 : capture ? 1 : 3;
    __tilefinchRealmGlobal.__tilefinchInvokeEventTarget(
      __tilefinchRealmGlobal,
      event,
      capture,
      event.eventPhase,
    );
  };
  /* window has no own dispatchEvent: EventTarget.prototype.dispatchEvent
     routes the Window target here, as browsers expose it. */
  const dispatchWindowEvent = (event, author = false) => {
    const value = event,
      path = [__tilefinchRealmGlobal];
    __tilefinchRealmGlobal.__tilefinchPrepareEvent(
      value, __tilefinchRealmGlobal, path, author);
    domShared.prepareWindowHandler(value.type);
    if (!value.__stopped) {
      __tilefinchRealmGlobal.__tilefinchInvokeWindowEvent(value, true);
      if (!value.__stopped)
        __tilefinchRealmGlobal.__tilefinchInvokeWindowEvent(value, false);
    }
    __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(value);
    __tilefinchRecordEvent();
    return !value.defaultPrevented;
  };
  /* The browser's own events dispatch with the methods their targets
     inherit, as scheduler.js's do: a page's replacement of dispatchEvent
     sees only its own calls. dom.js reports errors through it. */
  function browserDispatch(target, event) {
    return target === document ? dispatchDocument(event)
      : target === __tilefinchRealmGlobal ? dispatchWindowEvent(event)
      : target instanceof Node ? dispatchNode(target, event)
      : domShared.dispatchSimpleEvent(target, event);
  }
  domShared.browserDispatch = browserDispatch;
  __tilefinchRealmGlobal.__tilefinchDispatchWindowEventCheckpointed = (event) => {
    const value = event,
      path = [__tilefinchRealmGlobal];
    __tilefinchRealmGlobal.__tilefinchPrepareEvent(value, __tilefinchRealmGlobal, path);
    const finish = () => {
        __tilefinchRealmGlobal.__tilefinchFinishEventDispatch(value);
        __tilefinchRecordEvent();
      },
      invokeHandler = () => {
        if (value.type === "error" || value.type === "load") return;
        if (trustedMapHas(windowMessageHandlers, trustedString(value.type))) return;
        const handler = __tilefinchRealmGlobal["on" + value.type];
        if (typeof handler !== "function") return;
        value.currentTarget = __tilefinchRealmGlobal;
        value.eventPhase = 2;
        try {
          __tilefinchRealmGlobal.__tilefinchRecordEventHandler();
          __tilefinchRealmGlobal.__tilefinchRunTask(
            "window-handler:" + trustedString(value.type),
            handler,
            __tilefinchRealmGlobal,
            [value],
          );
        } catch (error) {
          __tilefinchReportUncaught(error, "window event " + value.type);
        }
      };
    if (value.__stopped) finish();
    else __tilefinchRealmGlobal.__tilefinchInvokeEventTargetCheckpointed(
      __tilefinchRealmGlobal,
      value,
      2,
      null,
      invokeHandler,
      finish,
    );
  };
  {
    /* Navigator is a platform object, not a mutable record. Keeping its
       values in closures preserves Tilefinch's honest device identity while
       matching the prototype/brand surface feature-detection code expects. */
    const navigatorToken = {},
      uaDataToken = {},
      userActivationToken = {},
      pluginArrayToken = {},
      mimeTypeArrayToken = {},
      pluginToken = {},
      mimeTypeToken = {},
      languages = Object.freeze(["en-US", "en"]),
      readUserActivationState = __tilefinchRealmGlobal.__tilefinchUserActivationState,
      brands = Object.freeze([
        Object.freeze({
          brand: String(__tilefinchRealmGlobal.__tilefinchBrowserBrand),
          version: String(__tilefinchRealmGlobal.__tilefinchBrowserBrandVersion),
        }),
        Object.freeze({ brand: "Not.A/Brand", version: "99" }),
      ]),
      fullVersionList = Object.freeze([
        Object.freeze({
          brand: String(__tilefinchRealmGlobal.__tilefinchBrowserBrand),
          version: String(__tilefinchRealmGlobal.__tilefinchBrowserFullVersion),
        }),
        Object.freeze({ brand: "Not.A/Brand", version: "99.0.0.0" }),
      ]);
    const webIDLString = value => {
      /* String(Symbol()) is a special ECMAScript convenience. Web IDL's
         DOMString conversion uses ToString, which rejects symbol values. */
      if (typeof value === "symbol") throw new TypeError("Symbol is not a string");
      return String(value);
    };
    const queuePlatformTask = (operation, quotaLabel = "Platform") =>
      new Promise((resolve, reject) => {
        const task = __tilefinchRealmGlobal.__tilefinchScheduleTask(() => {
          try { resolve(operation()); }
          catch (error) { reject(error); }
        });
        if (task === 0)
          reject(new DOMException(
            quotaLabel + " task quota exceeded", "QuotaExceededError"));
      });
    class PluginArray {
      constructor() {
        if (arguments[0] !== pluginArrayToken)
          throw new TypeError("Illegal constructor");
      }
      refresh() {}
      get length() { return 0; }
      item() { return null; }
      namedItem() { return null; }
    }
    class MimeTypeArray {
      constructor() {
        if (arguments[0] !== mimeTypeArrayToken)
          throw new TypeError("Illegal constructor");
      }
      get length() { return 0; }
      item() { return null; }
      namedItem() { return null; }
    }
    /* These constructors are required to exist even when the browser has no
       plug-ins or PDF viewer, but no page-created instances are admitted. */
    class Plugin {
      constructor() {
        if (arguments[0] !== pluginToken)
          throw new TypeError("Illegal constructor");
      }
    }
    class MimeType {
      constructor() {
        if (arguments[0] !== mimeTypeToken)
          throw new TypeError("Illegal constructor");
      }
    }
    for (const [constructor, tag] of [
      [PluginArray, "PluginArray"],
      [MimeTypeArray, "MimeTypeArray"],
      [Plugin, "Plugin"],
      [MimeType, "MimeType"],
    ])
      Object.defineProperty(constructor.prototype, Symbol.toStringTag, {
        configurable: true,
        value: tag,
      });
    const plugins = new PluginArray(pluginArrayToken),
      mimeTypes = new MimeTypeArray(mimeTypeArrayToken);
    class UserActivation {
      constructor() {
        if (arguments[0] !== userActivationToken)
          throw new TypeError("Illegal constructor");
      }
      get hasBeenActive() {
        if (this !== userActivation) throw new TypeError("Illegal invocation");
        return (readUserActivationState() & 2) !== 0;
      }
      get isActive() {
        if (this !== userActivation) throw new TypeError("Illegal invocation");
        return (readUserActivationState() & 1) !== 0;
      }
    }
    Object.defineProperty(UserActivation.prototype, Symbol.toStringTag, {
      configurable: true,
      value: "UserActivation",
    });
    const userActivation = new UserActivation(userActivationToken);
    class NavigatorUAData {
      constructor() {
        if (arguments[0] !== uaDataToken)
          throw new TypeError("Illegal constructor");
      }
      get brands() {
        if (!platformNavigatorUADataBrand(this))
          throw new TypeError("Illegal invocation");
        return brands;
      }
      get mobile() {
        if (!platformNavigatorUADataBrand(this))
          throw new TypeError("Illegal invocation");
        return true;
      }
      get platform() {
        if (!platformNavigatorUADataBrand(this))
          throw new TypeError("Illegal invocation");
        return "PlayStation Portable";
      }
      getHighEntropyValues(hints) {
        let requested;
        try {
          if (!platformNavigatorUADataBrand(this))
            throw new TypeError("Illegal invocation");
          /* Promise-returning Web IDL operations convert arguments before
             returning, but surface conversion and receiver failures through
             the returned rejected promise. Preserve the complete observable
             iterator/string order while bounding hostile iterables. */
          requested = [];
          for (const hint of hints) {
            if (requested.length >= 64)
              throw new RangeError("UA client hint quota exceeded");
            requested.push(webIDLString(hint));
          }
        } catch (error) {
          return Promise.reject(error);
        }
        return queuePlatformTask(() => {
          const all = Object.assign(Object.create(null), {
            architecture: "MIPS",
            bitness: "32",
            formFactors: Object.freeze(["Mobile"]),
            model: "PSP-3000",
            platform: "PlayStation Portable",
            platformVersion: "6.61",
            uaFullVersion: String(__tilefinchRealmGlobal.__tilefinchBrowserFullVersion),
            fullVersionList,
            wow64: false,
          }),
            value = {
              brands,
              mobile: true,
              platform: "PlayStation Portable",
            };
          for (const hint of requested)
            if (Object.prototype.hasOwnProperty.call(all, hint))
              value[hint] = all[hint];
          return value;
        }, "UA client hints");
      }
      toJSON() {
        if (!platformNavigatorUADataBrand(this))
          throw new TypeError("Illegal invocation");
        return { brands, mobile: true, platform: "PlayStation Portable" };
      }
    }
    Object.defineProperty(NavigatorUAData.prototype, Symbol.toStringTag, {
      configurable: true,
      value: "NavigatorUAData",
    });
    platformNavigatorUAData = diagnosticMobileSafari
      ? undefined
      : new NavigatorUAData(uaDataToken);
    const values = diagnosticMobileSafari
        ? {
            userAgent:
              "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 Mobile/15E148 Safari/604.1",
            platform: "iPhone",
            maxTouchPoints: 5,
            hardwareConcurrency: 6,
            deviceMemory: undefined,
          }
        : {
            userAgent: String(__tilefinchRealmGlobal.__tilefinchBrowserUserAgent),
            platform: "PSP",
            maxTouchPoints: 0,
            hardwareConcurrency: 1,
            deviceMemory: 0.25,
          };
    class Navigator {
      constructor() {
        if (arguments[0] !== navigatorToken)
          throw new TypeError("Illegal constructor");
      }
      get userAgent() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return values.userAgent;
      }
      get appCodeName() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return "Mozilla";
      }
      get appName() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return "Netscape";
      }
      get appVersion() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return values.userAgent.startsWith("Mozilla/")
          ? values.userAgent.slice(8)
          : "";
      }
      get language() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return languages[0];
      }
      get languages() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return languages;
      }
      get platform() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return values.platform;
      }
      get product() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return "Gecko";
      }
      get productSub() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return "20030107";
      }
      get vendor() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return "";
      }
      get vendorSub() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return "";
      }
      get maxTouchPoints() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return domShared.maxTouchPoints || values.maxTouchPoints;
      }
      get cookieEnabled() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return true;
      }
      get onLine() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return true;
      }
      get hardwareConcurrency() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return values.hardwareConcurrency;
      }
      get deviceMemory() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return values.deviceMemory;
      }
      get userAgentData() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return platformNavigatorUAData;
      }
      get userActivation() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return userActivation;
      }
      get gpu() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return __tilefinchRealmGlobal.isSecureContext
          ? loadedGPU()?.gpu : undefined;
      }
      get plugins() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return plugins;
      }
      get mimeTypes() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return mimeTypes;
      }
      get pdfViewerEnabled() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return false;
      }
      get webdriver() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return false;
      }
      /* No Sec-GPC header is sent and there is no privacy setting it would
         mirror (the content blocker is a different thing), so the honest
         answer is that no signal is being sent. */
      get globalPrivacyControl() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return false;
      }
      javaEnabled() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return false;
      }
    }
    Object.defineProperty(Navigator.prototype, Symbol.toStringTag, {
      configurable: true,
      value: "Navigator",
    });
    for (const constructor of [
      Navigator,
      NavigatorUAData,
      UserActivation,
      PluginArray,
      MimeTypeArray,
      Plugin,
      MimeType,
    ])
      enumerateInterfaceMembers(constructor);
    __tilefinchRealmGlobal.Navigator = Navigator;
    __tilefinchRealmGlobal.NavigatorUAData = NavigatorUAData;
    __tilefinchRealmGlobal.UserActivation = UserActivation;
    __tilefinchRealmGlobal.PluginArray = PluginArray;
    __tilefinchRealmGlobal.MimeTypeArray = MimeTypeArray;
    __tilefinchRealmGlobal.Plugin = Plugin;
    __tilefinchRealmGlobal.MimeType = MimeType;
    platformNavigator = new Navigator(navigatorToken);
    Object.defineProperty(__tilefinchRealmGlobal, "navigator", {
      configurable: true,
      enumerable: true,
      writable: false,
      value: platformNavigator,
    });
    __tilefinchRealmGlobal.__tilefinchNavigatorBrand = platformNavigatorBrand;
    Object.defineProperty(__tilefinchRealmGlobal, "clientInformation", {
      configurable: true,
      enumerable: true,
      /* Window's two Navigator attributes expose the same associated
         Navigator object.  Do not consult the replaceable public navigator
         property here: author code may redefine it without changing the
         object associated with clientInformation. */
      get() { return platformNavigator; },
    });
    const storageManagerToken = {};
    let storageManager = null;
    const storageManagerBrand = value => value === storageManager;
    class StorageManager {
      constructor() {
        if (arguments[0] !== storageManagerToken)
          throw new TypeError("Illegal constructor");
      }
      estimate() {
        if (!storageManagerBrand(this))
          return Promise.reject(new TypeError("Illegal invocation"));
        return queuePlatformTask(() => {
          const values = __tilefinchRealmGlobal.__tilefinchStorageEstimate();
          if (!values)
            throw new TypeError("Storage is unavailable for this origin");
          return {
            usage: Math.max(0, Number(values[0]) || 0),
            quota: Math.max(0, Number(values[1]) || 0),
          };
        }, "Storage");
      }
      persisted() {
        if (!storageManagerBrand(this))
          return Promise.reject(new TypeError("Illegal invocation"));
        return queuePlatformTask(() => {
          if (!__tilefinchRealmGlobal.__tilefinchStorageAvailable())
            throw new TypeError("Storage is unavailable for this origin");
          return false;
        }, "Storage");
      }
      persist() {
        if (!storageManagerBrand(this))
          return Promise.reject(new TypeError("Illegal invocation"));
        return queuePlatformTask(() => {
          if (!__tilefinchRealmGlobal.__tilefinchStorageAvailable())
            throw new TypeError("Storage is unavailable for this origin");
          return false;
        }, "Storage");
      }
    }
    Object.defineProperty(StorageManager.prototype, Symbol.toStringTag, {
      configurable: true,
      value: "StorageManager",
    });
    for (const key of ["estimate", "persisted", "persist"])
      Object.defineProperty(StorageManager.prototype, key, {
        ...Object.getOwnPropertyDescriptor(StorageManager.prototype, key),
        enumerable: true,
      });
    storageManager = new StorageManager(storageManagerToken);
    Object.defineProperty(Navigator.prototype, "storage", Object.getOwnPropertyDescriptor({
      get storage() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return storageManager;
      },
    }, "storage"));
    __tilefinchRealmGlobal.StorageManager = StorageManager;

    /* The Keyboard Map API is exposed by Chromium even when the platform
       cannot disclose a layout: getLayoutMap() resolves to a stable empty
       map.  That is also the honest PSP result.  Instantiate the two platform
       objects only if a page asks for them so ordinary navigation pays no
       object-allocation cost. */
    const keyboardToken = {},
      keyboardLayoutMapToken = {},
      emptyKeyboardMap = new Map();
    let keyboard = null,
      keyboardLayoutMap = null;
    const keyboardBrand = value => value === keyboard,
      keyboardLayoutMapBrand = value => value === keyboardLayoutMap;
    class KeyboardLayoutMap {
      constructor() {
        if (arguments[0] !== keyboardLayoutMapToken)
          throw new TypeError("Illegal constructor");
      }
      get size() {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        return 0;
      }
      entries() {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        return emptyKeyboardMap.entries();
      }
      forEach(callback, thisArg) {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        if (typeof callback !== "function")
          throw new TypeError("callback must be a function");
        emptyKeyboardMap.forEach(callback, thisArg);
      }
      get(key) {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        return emptyKeyboardMap.get(String(key));
      }
      has(key) {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        return emptyKeyboardMap.has(String(key));
      }
      keys() {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        return emptyKeyboardMap.keys();
      }
      values() {
        if (!keyboardLayoutMapBrand(this))
          throw new TypeError("Illegal invocation");
        return emptyKeyboardMap.values();
      }
      [Symbol.iterator]() { return this.entries(); }
    }
    class Keyboard {
      constructor() {
        if (arguments[0] !== keyboardToken)
          throw new TypeError("Illegal constructor");
      }
      getLayoutMap() {
        if (!keyboardBrand(this))
          return Promise.reject(new TypeError("Illegal invocation"));
        return queuePlatformTask(() => {
          if (keyboardLayoutMap === null)
            keyboardLayoutMap = new KeyboardLayoutMap(keyboardLayoutMapToken);
          return keyboardLayoutMap;
        });
      }
      lock() {
        if (!keyboardBrand(this))
          return Promise.reject(new TypeError("Illegal invocation"));
        if (!document.fullscreenElement)
          return Promise.reject(
            new DOMException(
              "Keyboard lock requires fullscreen",
              "InvalidStateError",
            ),
          );
        return Promise.resolve();
      }
      unlock() {
        if (!keyboardBrand(this))
          throw new TypeError("Illegal invocation");
      }
    }
    for (const [constructor, tag] of [
      [Keyboard, "Keyboard"],
      [KeyboardLayoutMap, "KeyboardLayoutMap"],
    ]) {
      Object.defineProperty(constructor.prototype, Symbol.toStringTag, {
        configurable: true,
        value: tag,
      });
      enumerateInterfaceMembers(constructor);
    }
    Object.defineProperty(Navigator.prototype, "keyboard", Object.getOwnPropertyDescriptor({
      get keyboard() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        if (keyboard === null) keyboard = new Keyboard(keyboardToken);
        return keyboard;
      },
    }, "keyboard"));
    __tilefinchRealmGlobal.Keyboard = Keyboard;
    __tilefinchRealmGlobal.KeyboardLayoutMap = KeyboardLayoutMap;

  }
  {
    /* One fixed built-in controller is exposed only while the user has
       explicitly handed page input to the document. Keep the Gamepad graph
       stable and mutate bounded closure state; only the sequence snapshot
       returned by getGamepads() is fresh, as Web IDL requires. */
    const buttonValues = new Array(17).fill(0),
      axisValues = [0, 0, 0, 0],
      buttons = buttonValues.map((_, index) =>
        Object.freeze({
          get pressed() {
            return buttonValues[index] !== 0;
          },
          get touched() {
            return buttonValues[index] !== 0;
          },
          get value() {
            return buttonValues[index];
          },
          [Symbol.toStringTag]: "GamepadButton",
        }),
      ),
      axes = [];
    for (let index = 0; index < 4; index++)
      Object.defineProperty(axes, index, {
        enumerable: true,
        get: () => axisValues[index],
      });
    Object.defineProperty(axes, "length", { value: 4 });
    Object.freeze(axes);
    Object.freeze(buttons);
    let connected = false,
      timestamp = 0,
      currentButtonBits = 0;
    /* PSP analog input can change on every sampled frame. Keep that hot
       publication path allocation-free: defining this helper inside the
       host callback created a fresh closure for every nub sample, and
       rewriting all 17 buttons made axis-only movement pay unrelated work. */
    const normalizeGamepadAxis = (value) =>
      Math.max(-1, Math.min(1, Number(value) / 32767));
    const gamepad = Object.freeze({
        id: "PSP Built-in Controller",
        index: 0,
        mapping: "standard",
        get connected() {
          return connected;
        },
        get timestamp() {
          return timestamp;
        },
        axes,
        buttons,
        vibrationActuator: null,
        [Symbol.toStringTag]: "Gamepad",
      });
    class GamepadEvent {
      constructor(type, init = {}) {
        init ??= {};
        /* Event is installed by the later compatibility bootstrap. Controller
           publication begins only after the complete bootstrap, so resolve
           it at construction time rather than making platform.js depend on
           source ordering. */
        /* A page's init is a WebIDL dictionary: read its Event fields as
           Event's constructor did, inherited ones included. */
        const event = newEvent(type, {
          bubbles: init.bubbles,
          cancelable: init.cancelable,
          composed: init.composed,
        });
        if (event !== null) {
          Object.setPrototypeOf(GamepadEvent.prototype,
            Object.getPrototypeOf(event));
          Object.setPrototypeOf(event, GamepadEvent.prototype);
          event.gamepad = init.gamepad || null;
          return event;
        }
        this.type = String(type);
        this.gamepad = init.gamepad || null;
      }
    }
    __tilefinchRealmGlobal.GamepadEvent = GamepadEvent;
    Object.defineProperty(Navigator.prototype, "getGamepads", {
      configurable: true,
      enumerable: true,
      writable: true,
      value: function getGamepads() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        /* Browsers expose a stable bounded set of index slots even when no
           controller is connected. Four null entries reveal no controller
           state, retain the PSP controller's assigned index across handoffs,
           and keep each returned sequence independently mutable. */
        return [connected ? gamepad : null, null, null, null];
      },
    });
    __tilefinchRealmGlobal.__tilefinchUpdateGamepad = (
      nextConnected,
      buttonBits,
      axisX,
      axisY,
      nextTimestamp,
    ) => {
      nextConnected = !!nextConnected;
      buttonBits = Number(buttonBits) >>> 0;
      if (buttonBits !== currentButtonBits) {
        currentButtonBits = buttonBits;
        for (let index = 0; index < 17; index++)
          buttonValues[index] = buttonBits & (1 << index) ? 1 : 0;
      }
      axisValues[0] = normalizeGamepadAxis(axisX);
      axisValues[1] = normalizeGamepadAxis(axisY);
      axisValues[2] = 0;
      axisValues[3] = 0;
      timestamp = Math.max(0, Number(nextTimestamp) || 0);
      if (connected === nextConnected) return;
      connected = nextConnected;
      const type = connected ? "gamepadconnected" : "gamepaddisconnected";
      queueMicrotask(() => dispatchWindowEvent(
        new GamepadEvent(type, { __proto__: null, gamepad })));
    };
  }
  {
    const clipboardToken = {};
    let clipboard = null;
    class Clipboard extends EventTarget {
      constructor() {
        super();
        if (arguments[0] !== clipboardToken)
          throw new TypeError("Illegal constructor");
      }
      writeText(value) {
      if (this !== clipboard)
        return Promise.reject(new TypeError("Illegal invocation"));
      try {
        __tilefinchRealmGlobal.__tilefinchClipboardWrite(value);
        return Promise.resolve();
      } catch (error) {
        return Promise.reject(error);
      }
      }
      readText() {
        if (this !== clipboard)
          return Promise.reject(new TypeError("Illegal invocation"));
        return Promise.resolve(__tilefinchRealmGlobal.__tilefinchClipboardStats.text);
      }
    }
    Object.defineProperty(Clipboard.prototype, Symbol.toStringTag, {
      configurable: true,
      value: "Clipboard",
    });
    for (const key of ["writeText", "readText"])
      Object.defineProperty(Clipboard.prototype, key, {
        ...Object.getOwnPropertyDescriptor(Clipboard.prototype, key),
        enumerable: true,
      });
    clipboard = new Clipboard(clipboardToken);
    Object.defineProperty(Navigator.prototype, "clipboard", Object.getOwnPropertyDescriptor({
      get clipboard() {
        if (!platformNavigatorBrand(this)) throw new TypeError("Illegal invocation");
        return clipboard;
      },
    }, "clipboard"));
    __tilefinchRealmGlobal.Clipboard = Clipboard;
  }
  {
    /* The browser's wording: the message carries no input details. */
    const invalidBase64 = (message) => {
      throw DOMException
        ? new DOMException(message, "InvalidCharacterError")
        : new TypeError("InvalidCharacterError: " + message);
    };
    /* No length caps: each result is one string charged to the realm's
       heap, so its memory limit bounds them, as the engine's string limit
       does in other browsers. Cloudflare's challenge decodes a payload
       well over a mebibyte. */
    const btoa = (input) => {
      const text = String(input);
      /* One native pass; a number is the index of the first code unit
         above 255. */
      const encoded = __tilefinchBase64EncodeLatin1(text);
      if (typeof encoded === "string") return encoded;
      invalidBase64(
        "The string to be encoded contains characters outside of the Latin1 range.",
      );
    };
    __tilefinchRealmGlobal.btoa = btoa;
    const atob = (input) => {
      const text = String(input);
      try {
        return __tilefinchBase64DecodeString(text);
      } catch (error) {
        if (
          !(error instanceof TypeError) ||
          String(error.message || error) !== "invalid base64 input"
        )
          throw error;
        invalidBase64("The string to be decoded is not correctly encoded.");
      }
    };
    __tilefinchRealmGlobal.atob = atob;
  }
  /* Geometry Interfaces: DOMRect inherits DOMRectReadOnly, which holds
     toJSON. */
  class DOMRectReadOnly {
    constructor(x = 0, y = 0, width = 0, height = 0) {
      /* Geometry queries return mutable DOMRects. Keep their coordinate
         slots cheap; only a read-only instance needs descriptor writes. */
      if (new.target === DOMRect || this instanceof DOMRect) {
        this.x = Number(x);
        this.y = Number(y);
        this.width = Number(width);
        this.height = Number(height);
      } else {
        Object.defineProperties(this, {
          x: { value: Number(x), enumerable: true },
          y: { value: Number(y), enumerable: true },
          width: { value: Number(width), enumerable: true },
          height: { value: Number(height), enumerable: true },
        });
      }
    }
    get left() { return this.width < 0 ? this.x + this.width : this.x; }
    get top() { return this.height < 0 ? this.y + this.height : this.y; }
    get right() { return this.width < 0 ? this.x : this.x + this.width; }
    get bottom() { return this.height < 0 ? this.y : this.y + this.height; }
    toJSON() {
      return {
        x: this.x,
        y: this.y,
        width: this.width,
        height: this.height,
        top: this.top,
        right: this.right,
        bottom: this.bottom,
        left: this.left,
      };
    }
  }
  class DOMRect extends DOMRectReadOnly {}
  __tilefinchRealmGlobal.DOMRectReadOnly = DOMRectReadOnly;
  __tilefinchRealmGlobal.DOMRect = DOMRect;
  const
    /* The element's font size, read only for a value that has an em term
       to resolve: the read costs a cascade the value itself did not. */
    computedFontSize = (node) =>
      parseFloat(
        __tilefinchComputedStyleGet(node.__handle, "font-size", ""),
      ) || 16,
    computedSparseValue = (node, name, value) => {
      if (name === "flex-basis") {
        const text = String(value).trim();
        let match = text.match(
          /^calc\(\s*(-?(?:\d+(?:\.\d*)?|\.\d+))px\s*([+-])\s*((?:\d+(?:\.\d*)?|\.\d+))em\s*\)$/i,
        );
        if (match) {
          const fontSize = computedFontSize(node);
          const result = Math.max(
            0,
            Number(match[1]) +
              (match[2] === "-" ? -1 : 1) * Number(match[3]) * fontSize,
          );
          return String(Math.round(result * 1000) / 1000) + "px";
        }
        match = text.match(
          /^calc\(\s*(-?(?:\d+(?:\.\d*)?|\.\d+))%\s*\)$/i,
        );
        if (match) return String(Number(match[1])) + "%";
        match = text.match(
          /^calc\(\s*(-?(?:\d+(?:\.\d*)?|\.\d+))%\s*\+\s*0px\s*\)$/i,
        );
        if (match) return String(Number(match[1])) + "%";
        return value;
      }
      if (
        !name.startsWith("scroll-margin") &&
        !name.startsWith("scroll-padding")
      )
        return value;
      const padding = name.startsWith("scroll-padding");
      let fontSize = 0;
      return String(value).replace(
        /calc\(\s*(-?(?:\d+(?:\.\d*)?|\.\d+))px\s*([+-])\s*((?:\d+(?:\.\d*)?|\.\d+))em\s*\)/gi,
        (_match, pixels, operator, ems) => {
          if (fontSize === 0) fontSize = computedFontSize(node);
          let result =
            Number(pixels) +
            (operator === "-" ? -1 : 1) * Number(ems) * fontSize;
          if (padding && result < 0) result = 0;
          return String(Math.round(result * 1000) / 1000) + "px";
        },
      );
    };
  let computedStyleLonghandList = null;
  const computedStyleToken = {},
    computedStyleStates = new WeakMap(),
    /* Used only when the host has no cascade to ask: a node the native
       document does not hold, or a realm with no stylesheet attached. */
    computedStyleFallbacks = {
      display: "block",
      visibility: "visible",
      opacity: "1",
      contentVisibility: "visible",
      position: "static",
      transform: "none",
      perspective: "none",
      filter: "none",
      contain: "none",
      overflow: "visible",
    },
    computedStyleState = (value) => {
      const state = computedStyleStates.get(value);
      if (!state) throw new TypeError("Illegal invocation");
      return state;
    },
    /* Which properties a computed style has is one native table (see
       computed_style_properties in js_dom_bindings.c). Membership is asked of
       it directly; the enumerable longhands are fetched once per realm, and
       only if a page actually enumerates a computed style. */
    computedStyleLonghands = () =>
      computedStyleLonghandList ||
      (computedStyleLonghandList = Object.freeze(
        __tilefinchComputedStyleSupport())),
    /* CSSOM gives a declaration block no properties unless its element is
       connected. The object is live, so this is asked at every use rather
       than remembered from getComputedStyle() time. */
    computedStyleRendered = (state) => {
      const node = state.node,
        handle = node.__handle;
      /* One native parent walk settles the ordinary case. Only a node the
         native tree calls detached needs the script-side answer, which also
         knows about shadow and virtual parents. */
      return (Number.isInteger(handle) && handle > 0 &&
        __tilefinchIsConnected(handle)) || node.isConnected === true;
    },
    computedStyleCount = (state) =>
      computedStyleRendered(state) ? computedStyleLonghands().length : 0,
    computedStyleRead = (state, name) => {
      const node = state.node,
        handle = node.__handle;
      /* The common read in one native call: name, connection and value.
         Undefined leaves every other case to the path below. */
      if (typeof name === "string" && Number.isInteger(handle) && handle > 0) {
        const value = __tilefinchComputedStyleRead(handle, name, state.pseudo);
        if (value !== undefined) return value;
      }
      name = __tilefinchCssName(name);
      /* A disconnected element's declaration block is empty. */
      if (!computedStyleRendered(state)) return "";
      /* The host resolves the cascade, inheritance, var() substitution and
         custom properties. An empty custom property is meaningful
         (guaranteed-invalid). */
      const computed = Number.isInteger(handle) && handle > 0
        ? __tilefinchComputedStyleGet(handle, name, state.pseudo)
        : "";
      if (computed !== "" || name.startsWith("--"))
        return computedSparseValue(node, name, computed);
      /* A miss means the host had nothing to resolve with: the property is
         one it does not support, the node is virtual, or no stylesheet is
         attached yet. With a cascade present a supported property never
         resolves to "", so authored inline text cannot displace a resolved
         value -- it may say `inherit`, use var() or relative units, or lose
         to an !important rule. It is a best effort for this case only, and
         is read here rather than before every lookup. */
      return computedSparseValue(
        node, name,
        node.style.getPropertyValue(name) ||
          computedStyleFallbacks[name] || "");
    },
    computedStyleReadonly = () => {
      throw new DOMException(
        "Computed styles are read-only", "NoModificationAllowedError");
    };
  class CSSStyleDeclaration {
    constructor(token) {
      if (token !== computedStyleToken)
        throw new TypeError("Illegal constructor");
    }
    get cssText() { return ""; }
    set cssText(_value) { computedStyleReadonly(); }
    get length() { return computedStyleCount(computedStyleState(this)); }
    get parentRule() { computedStyleState(this); return null; }
    item(index) {
      const state = computedStyleState(this);
      index = Number(index) >>> 0;
      return index < computedStyleCount(state)
        ? computedStyleLonghands()[index] : "";
    }
    getPropertyValue(name) {
      return computedStyleRead(computedStyleState(this), name);
    }
    getPropertyPriority(_name) { computedStyleState(this); return ""; }
    [Symbol.iterator]() {
      const state = computedStyleState(this);
      return (computedStyleRendered(state)
        ? computedStyleLonghands() : [])[Symbol.iterator]();
    }
    setProperty(_name, _value, _priority) { computedStyleReadonly(); }
    removeProperty(_name) { computedStyleReadonly(); }
  }
  Object.defineProperty(CSSStyleDeclaration.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "CSSStyleDeclaration",
  });
  __tilefinchRealmGlobal.CSSStyleDeclaration = CSSStyleDeclaration;
  /* A declaration's state already lives in the private WeakMap. Share the
     traps instead of allocating six closures for every style wrapper. */
  const computedStyleHandler = {
    get(object, name, receiver) {
      /* Property names are read far more often than indices: test the
         first character before the pattern. */
      if (typeof name === "string") {
        const first = name.charCodeAt(0);
        if (first >= 48 && first <= 57 && /^\d+$/.test(name))
          return object.item(Number(name));
      }
      return name in object
        ? Reflect.get(object, name, receiver)
        : typeof name === "string"
          ? object.getPropertyValue(name) : undefined;
    },
    set() { computedStyleReadonly(); },
    deleteProperty() { computedStyleReadonly(); },
    has(object, name) {
      const state = computedStyleState(object);
      if (typeof name === "string" && /^\d+$/.test(name))
        return Number(name) < computedStyleCount(state);
      /* Supported properties are attributes of the declaration whether
         or not it currently lists any. */
      return (
        name in object ||
        (typeof name === "string" &&
          __tilefinchComputedStyleSupport(__tilefinchCssName(name)))
      );
    },
    ownKeys(object) {
      const state = computedStyleState(object);
      return computedStyleRendered(state)
        ? computedStyleLonghands().map((_name, index) => String(index))
        : [];
    },
    getOwnPropertyDescriptor(object, name) {
      const state = computedStyleState(object);
      if (typeof name === "string" && /^\d+$/.test(name)
          && Number(name) < computedStyleCount(state)) {
        return {
          configurable: true,
          enumerable: true,
          writable: false,
          value: computedStyleLonghands()[Number(name)],
        };
      }
      return undefined;
    },
  };
  const getComputedStyle = (node, pseudo = null) => {
    if (!node || !node.style)
      throw new TypeError("getComputedStyle requires an Element");
    const target = new CSSStyleDeclaration(computedStyleToken),
      state = {
        node,
        pseudo: pseudo === null ? "" : String(pseudo),
      };
    computedStyleStates.set(target, state);
    const proxy = new Proxy(target, computedStyleHandler);
    computedStyleStates.set(proxy, state);
    return proxy;
  };
  __tilefinchRealmGlobal.getComputedStyle = getComputedStyle;
  {
    const nativeMediaMatches = __tilefinchRealmGlobal.__tilefinchMediaMatches,
      canonicalCalc = (text) =>
        text
          .replace(
            /calc\(\s*(-?[0-9.]+)x\s*([+*\/-])\s*(-?[0-9.]+)(x)?\s*\)/gi,
            (all, left, operator, right, rightUnit) => {
              left = Number(left);
              right = Number(right);
              if ((operator === "+" || operator === "-") && !rightUnit)
                return all;
              const result =
                operator === "+"
                  ? left + right
                  : operator === "-"
                    ? left - right
                    : operator === "*"
                      ? left * right
                      : left / right;
              return Number.isFinite(result)
                ? "calc(" + String(result) + "dppx)"
                : all;
            },
          )
          .replace(
            /calc\(\s*(-?[0-9.]+)x\s*\)/gi,
            (_, value) => "calc(" + String(Number(value)) + "dppx)",
          ),
      canonicalMediaQuery = (query) => {
        const original = String(query);
        if (original.length > 4096) return "not all";
        if (original.trim() === "") return "";
        const clauses = [];
        let start = 0, depth = 0;
        for (let at = 0; at <= original.length; at++) {
          if (original[at] === "(") depth++;
          else if (original[at] === ")" && --depth < 0) return "not all";
          if (at === original.length || (original[at] === "," && depth === 0)) {
            clauses.push(original.slice(start, at));
            start = at + 1;
            if (clauses.length > 32) return "not all";
          }
        }
        if (depth) return "not all";
        return clauses
          .slice(0, 32)
          .map((part) => {
            let text = part.trim();
            if (!text) return "not all";
            const opens = (text.match(/\(/g) || []).length,
              closes = (text.match(/\)/g) || []).length;
            if (opens !== closes) return "not all";
            text = canonicalCalc(text);
            const simple = text.match(/^\(\s*([\w-]+)\s*\)$/);
            if (simple) return "(" + simple[1].toLowerCase() + ")";
            return text
              .toLowerCase()
              .replace(/\s+/g, " ")
              .replace(/\(\s*/g, "(")
              .replace(/\s*\)/g, ")")
              .replace(/\s*:\s*/g, ": ");
          })
          .join(", ");
      };
    class MediaQueryListEvent {
      constructor(type, init = {}) {
        init ??= {};
        const event = newEvent(type, {
          bubbles: init.bubbles,
          cancelable: init.cancelable,
          composed: init.composed,
        });
        if (event !== null) {
          Object.setPrototypeOf(
            MediaQueryListEvent.prototype,
            Object.getPrototypeOf(event),
          );
          Object.setPrototypeOf(event, MediaQueryListEvent.prototype);
          event.media = String(init.media ?? "");
          event.matches = !!init.matches;
          return event;
        }
        this.type = String(type);
        this.media = String(init.media ?? "");
        this.matches = !!init.matches;
      }
      preventDefault() {
        this.defaultPrevented = true;
      }
    }
    const liveMediaQueries = new Set(),
      registerMediaQuery = (query) => {
        if (query._registered) return;
        if (liveMediaQueries.size < 128) {
          liveMediaQueries.add(query);
          query._registered = true;
        } else retentionStats.observerDrops++;
      },
      unregisterMediaQuery = (query) => {
        if (query._listeners.size || query._onchange) return;
        liveMediaQueries.delete(query);
        query._registered = false;
      },
      /* addListener, removeListener and the browser's change delivery run
         these steps directly: a page's replacement of the public methods
         sees only its own calls. */
      mediaMatches = (query) =>
        nativeMediaMatches(query.media, innerWidth, innerHeight,
          devicePixelRatio, tilefinchDeviceWidth, tilefinchDeviceHeight),
      addMediaListener = (query, type, callback) => {
        if (
          String(type) !== "change" ||
          (typeof callback !== "function" &&
            typeof callback?.handleEvent !== "function")
        )
          return;
        if (query._listeners.size >= 64 && !query._listeners.has(callback)) {
          retentionStats.observerDrops++;
          return;
        }
        query._listeners.add(callback);
        registerMediaQuery(query);
      },
      removeMediaListener = (query, type, callback) => {
        if (String(type) === "change") query._listeners.delete(callback);
        unregisterMediaQuery(query);
      },
      deliverMediaEvent = (query, event) => {
        if (String(event?.type) !== "change") return true;
        trustedSetForEach(query._listeners, (callback) => {
          try {
            if (typeof callback === "function")
              __tilefinchRealmGlobal.__tilefinchRunTask(
                "media-query-change",
                callback,
                query,
                [event],
              );
            else
              __tilefinchRealmGlobal.__tilefinchRunTask(
                "media-query-change-object",
                callback.handleEvent,
                callback,
                [event],
              );
          } catch (error) {
            __tilefinchReportUncaught(error, "matchMedia change");
          }
        });
        if (query._onchange)
          try {
            __tilefinchRealmGlobal.__tilefinchRunTask(
              "media-query-onchange",
              query._onchange,
              query,
              [event],
            );
          } catch (error) {
            __tilefinchReportUncaught(error, "matchMedia onchange");
          }
        return !event.defaultPrevented;
      };
    class MediaQueryList {
      constructor(query) {
        this.media = canonicalMediaQuery(query);
        this._listeners = new Set();
        this._onchange = null;
        this._registered = false;
        this._lastMatch = mediaMatches(this);
      }
      get matches() {
        return mediaMatches(this);
      }
      get onchange() {
        return this._onchange;
      }
      set onchange(callback) {
        this._onchange = typeof callback === "function" ? callback : null;
        if (this._onchange) registerMediaQuery(this);
        else unregisterMediaQuery(this);
      }
      addListener(callback) {
        addMediaListener(this, "change", callback);
      }
      removeListener(callback) {
        removeMediaListener(this, "change", callback);
      }
      addEventListener(type, callback) {
        addMediaListener(this, type, callback);
      }
      removeEventListener(type, callback) {
        removeMediaListener(this, type, callback);
      }
      dispatchEvent(event) {
        return deliverMediaEvent(this, event);
      }
    }
    __tilefinchRealmGlobal.__tilefinchMediaRecheck = () => {
      trustedSetForEach(liveMediaQueries, (query) => {
        const matches = mediaMatches(query);
        if (matches === query._lastMatch) return;
        query._lastMatch = matches;
        deliverMediaEvent(query,
          new MediaQueryListEvent("change", {
            __proto__: null,
            media: query.media,
            matches,
          }));
      });
    };
    Object.setPrototypeOf(MediaQueryList.prototype,
                          trustedEventTargetPrototype);
    __tilefinchRealmGlobal.MediaQueryList = MediaQueryList;
    __tilefinchRealmGlobal.MediaQueryListEvent = MediaQueryListEvent;
    const matchMedia = (query) => new MediaQueryList(query);
    __tilefinchRealmGlobal.matchMedia = matchMedia;
  }
  /* Owner slots allow callback/detail cycles to collect; globally rooted
     WeakMap values do not have ephemeron semantics in this collector. */
  const performanceEntryState = createPrivateSlot(),
    requirePerformanceEntryState = (value) => {
      const state = performanceEntryState.get(value);
      if (!state) throw new TypeError("Illegal invocation");
      return state;
    };
  class PerformanceEntry {
    constructor(name, type, startTime = 0, duration = 0) {
      performanceEntryState.set(this, {
        base: [String(name), String(type), Number(startTime), Number(duration)],
        resource: null,
        navigation: null,
        detail: null,
      });
    }
    toJSON() {
      return {
        name: this.name,
        entryType: this.entryType,
        startTime: this.startTime,
        duration: this.duration,
      };
    }
  }
  const performanceMeasureToken = {};
  class PerformanceMark extends PerformanceEntry {
    constructor(name, options = {}) {
      name = String(name);
      if (Object.hasOwn(performanceTimingState, name))
        throw new DOMException("Reserved timing name", "SyntaxError");
      options = Object(options);
      const start = options.startTime === undefined
        ? __tilefinchPerformanceNow(4) : Number(options.startTime);
      if (!Number.isFinite(start) || start < 0)
        throw new TypeError("startTime must be a finite nonnegative number");
      super(name, "mark", start, 0);
      requirePerformanceEntryState(this).detail = cloneWorkerValue(
        options.detail === undefined ? null : options.detail,
        ownerWorkerCloneIntrinsics,
      );
    }
    get detail() {
      return requirePerformanceEntryState(this).detail;
    }
    toJSON() {
      return { ...super.toJSON(), detail: this.detail };
    }
  }
  class PerformanceMeasure extends PerformanceEntry {
    constructor(token, name, start, duration, detail) {
      if (token !== performanceMeasureToken)
        throw new TypeError("Illegal constructor");
      super(name, "measure", start, duration);
      requirePerformanceEntryState(this).detail = detail;
    }
    get detail() {
      return requirePerformanceEntryState(this).detail;
    }
    toJSON() {
      return { ...super.toJSON(), detail: this.detail };
    }
  }
  for (const [name, index] of [
    ["name", 0], ["entryType", 1], ["startTime", 2], ["duration", 3],
  ])
    Object.defineProperty(PerformanceEntry.prototype, name, {
      configurable: true,
      enumerable: true,
      get() {
        return requirePerformanceEntryState(this).base[index];
      },
    });
  const visibilityStateEntryToken = {};
  class VisibilityStateEntry extends PerformanceEntry {
    constructor(token, state, startTime) {
      if (token !== visibilityStateEntryToken)
        throw new TypeError("Illegal constructor");
      super(state === "hidden" ? "hidden" : "visible",
        "visibility-state", startTime, 0);
    }
  }
  const performanceFiniteTiming = (value, fallback) => {
    if (value === undefined) return fallback;
    const number = Number(value);
    return Number.isFinite(number) ? number : fallback;
  };
  const performanceEmptyServerTiming = Object.freeze([]);
  class PerformanceResourceTiming extends PerformanceEntry {
    constructor(name, initiatorType = "other", timing = {}) {
      const startTime = performanceFiniteTiming(timing.startTime, 0),
        responseEnd = performanceFiniteTiming(timing.responseEnd, startTime);
      super(name, "resource", startTime, Math.max(0, responseEnd - startTime));
      requirePerformanceEntryState(this).resource = {
        initiatorType: String(initiatorType),
        deliveryType: String(timing.deliveryType || ""),
        nextHopProtocol: String(timing.nextHopProtocol || ""),
        workerStart: 0,
        redirectStart: 0,
        redirectEnd: 0,
        fetchStart: startTime,
        domainLookupStart:
          performanceFiniteTiming(timing.domainLookupStart, startTime),
        domainLookupEnd:
          performanceFiniteTiming(timing.domainLookupEnd, startTime),
        connectStart: performanceFiniteTiming(timing.connectStart, startTime),
        secureConnectionStart:
          performanceFiniteTiming(timing.secureConnectionStart, 0),
        connectEnd: performanceFiniteTiming(timing.connectEnd, startTime),
        requestStart: performanceFiniteTiming(timing.requestStart, startTime),
        finalResponseHeadersStart:
          performanceFiniteTiming(timing.finalResponseHeadersStart, 0),
        firstInterimResponseStart: 0,
        responseStart: performanceFiniteTiming(timing.responseStart, startTime),
        responseEnd,
        workerRouterEvaluationStart: 0,
        workerCacheLookupStart: 0,
        workerMatchedRouterSource: "",
        workerFinalRouterSource: "",
        transferSize: Number(timing.transferSize) || 0,
        encodedBodySize: Number(timing.encodedBodySize) || 0,
        decodedBodySize: Number(timing.decodedBodySize) || 0,
        responseStatus: Math.max(0, Math.min(65535,
          Math.trunc(Number(timing.responseStatus) || 0))),
        renderBlockingStatus: timing.renderBlockingStatus === "blocking"
          ? "blocking" : "non-blocking",
        contentType: String(timing.contentType || ""),
        contentEncoding: "",
        serverTiming: performanceEmptyServerTiming,
      };
    }
    toJSON() {
      return {
        ...super.toJSON(),
        initiatorType: this.initiatorType,
        deliveryType: this.deliveryType,
        nextHopProtocol: this.nextHopProtocol,
        workerStart: this.workerStart,
        redirectStart: this.redirectStart,
        redirectEnd: this.redirectEnd,
        fetchStart: this.fetchStart,
        domainLookupStart: this.domainLookupStart,
        domainLookupEnd: this.domainLookupEnd,
        connectStart: this.connectStart,
        secureConnectionStart: this.secureConnectionStart,
        connectEnd: this.connectEnd,
        requestStart: this.requestStart,
        finalResponseHeadersStart: this.finalResponseHeadersStart,
        firstInterimResponseStart: this.firstInterimResponseStart,
        responseStart: this.responseStart,
        responseEnd: this.responseEnd,
        workerRouterEvaluationStart: this.workerRouterEvaluationStart,
        workerCacheLookupStart: this.workerCacheLookupStart,
        workerMatchedRouterSource: this.workerMatchedRouterSource,
        workerFinalRouterSource: this.workerFinalRouterSource,
        transferSize: this.transferSize,
        encodedBodySize: this.encodedBodySize,
        decodedBodySize: this.decodedBodySize,
        responseStatus: this.responseStatus,
        renderBlockingStatus: this.renderBlockingStatus,
        contentType: this.contentType,
        contentEncoding: this.contentEncoding,
        serverTiming: this.serverTiming,
      };
    }
  }
  for (const name of [
    "initiatorType", "deliveryType", "nextHopProtocol", "workerStart",
    "redirectStart", "redirectEnd", "fetchStart", "domainLookupStart",
    "domainLookupEnd", "connectStart", "secureConnectionStart", "connectEnd",
    "requestStart", "finalResponseHeadersStart", "firstInterimResponseStart",
    "responseStart", "responseEnd", "workerRouterEvaluationStart",
    "workerCacheLookupStart", "workerMatchedRouterSource",
    "workerFinalRouterSource", "transferSize", "encodedBodySize",
    "decodedBodySize", "responseStatus", "renderBlockingStatus", "contentType",
    "contentEncoding", "serverTiming",
  ])
    Object.defineProperty(PerformanceResourceTiming.prototype, name, {
      configurable: true,
      enumerable: true,
      get() {
        const state = requirePerformanceEntryState(this).resource;
        if (!state) throw new TypeError("Illegal invocation");
        return state[name];
      },
    });
  const performanceTimingConfidenceToken = {},
    performanceTimingConfidenceStates = new WeakMap();
  class PerformanceTimingConfidence {
    constructor(token, randomizedTriggerRate, value) {
      if (token !== performanceTimingConfidenceToken)
        throw new TypeError("Illegal constructor");
      performanceTimingConfidenceStates.set(this, {
        randomizedTriggerRate,
        value,
      });
    }
    get randomizedTriggerRate() {
      const state = performanceTimingConfidenceStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      return state.randomizedTriggerRate;
    }
    get value() {
      const state = performanceTimingConfidenceStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      return state.value;
    }
    toJSON() {
      return {
        randomizedTriggerRate: this.randomizedTriggerRate,
        value: this.value,
      };
    }
  }
  class PerformanceNavigationTiming extends PerformanceResourceTiming {
    constructor(name) {
      super(name, "navigation");
      const state = requirePerformanceEntryState(this);
      state.base[1] = "navigation";
      state.navigation = {
        type: "navigate",
        redirectCount: 0,
        unloadEventStart: 0,
        unloadEventEnd: 0,
        domInteractive: 0,
        domContentLoadedEventStart: 0,
        domContentLoadedEventEnd: 0,
        domComplete: 0,
        loadEventStart: 0,
        loadEventEnd: 0,
        criticalCHRestart: 0,
        notRestoredReasons: null,
        confidence: null,
      };
    }
    toJSON() {
      return {
        ...super.toJSON(),
        type: this.type,
        redirectCount: this.redirectCount,
        unloadEventStart: this.unloadEventStart,
        unloadEventEnd: this.unloadEventEnd,
        domInteractive: this.domInteractive,
        domContentLoadedEventStart: this.domContentLoadedEventStart,
        domContentLoadedEventEnd: this.domContentLoadedEventEnd,
        domComplete: this.domComplete,
        loadEventStart: this.loadEventStart,
        loadEventEnd: this.loadEventEnd,
        criticalCHRestart: this.criticalCHRestart,
        notRestoredReasons: this.notRestoredReasons,
        confidence: this.confidence,
      };
    }
  }
  for (const name of [
    "type", "redirectCount", "unloadEventStart", "unloadEventEnd",
    "domInteractive", "domContentLoadedEventStart",
    "domContentLoadedEventEnd", "domComplete", "loadEventStart",
    "loadEventEnd", "criticalCHRestart", "notRestoredReasons",
  ])
    Object.defineProperty(PerformanceNavigationTiming.prototype, name, {
      configurable: true,
      enumerable: true,
      get() {
        const state = requirePerformanceEntryState(this).navigation;
        if (!state) throw new TypeError("Illegal invocation");
        return state[name];
      },
    });
  Object.defineProperty(PerformanceNavigationTiming.prototype, "confidence", Object.getOwnPropertyDescriptor({
    get confidence() {
      const state = requirePerformanceEntryState(this).navigation;
      if (!state) throw new TypeError("Illegal invocation");
      if (state.domInteractive === 0) return null;
      if (state.confidence === null)
        state.confidence = new PerformanceTimingConfidence(
          performanceTimingConfidenceToken, 0, "high");
      return state.confidence;
    },
  }, "confidence"));
  for (const [constructor, name] of [
    [PerformanceEntry, "PerformanceEntry"],
    [PerformanceMark, "PerformanceMark"],
    [PerformanceMeasure, "PerformanceMeasure"],
    [PerformanceResourceTiming, "PerformanceResourceTiming"],
    [PerformanceNavigationTiming, "PerformanceNavigationTiming"],
    [PerformanceTimingConfidence, "PerformanceTimingConfidence"],
    [VisibilityStateEntry, "VisibilityStateEntry"],
  ]) {
    Object.defineProperty(constructor.prototype, Symbol.toStringTag, {
      configurable: true,
      value: name,
    });
  }
  const sortPerformanceEntries = entries => entries.slice().sort(
      (left, right) => left.startTime - right.startTime),
    performanceObserverEntryListState = createPrivateSlot();
  class PerformanceObserverEntryList {
    constructor(entries) {
      performanceObserverEntryListState.set(this, entries.slice());
    }
    getEntries() {
      const entries = performanceObserverEntryListState.get(this);
      if (!entries) throw new TypeError("Illegal invocation");
      return sortPerformanceEntries(entries);
    }
    getEntriesByType(type) {
      const entries = performanceObserverEntryListState.get(this);
      if (!entries) throw new TypeError("Illegal invocation");
      type = String(type);
      return sortPerformanceEntries(
        entries.filter((entry) => entry.entryType === type));
    }
    getEntriesByName(name, type = undefined) {
      const entries = performanceObserverEntryListState.get(this);
      if (!entries) throw new TypeError("Illegal invocation");
      name = String(name);
      if (type !== undefined) type = String(type);
      return sortPerformanceEntries(entries.filter(
        (entry) => entry.name === name &&
          (type === undefined || entry.entryType === type)));
    }
  }
  Object.assign(__tilefinchRealmGlobal, {
    PerformanceEntry,
    PerformanceMark,
    PerformanceMeasure,
    PerformanceResourceTiming,
    PerformanceNavigationTiming,
    PerformanceTimingConfidence,
    PerformanceObserverEntryList,
  });
  __tilefinchRealmGlobal.VisibilityStateEntry = VisibilityStateEntry;
  if (__tilefinchRealmGlobal.__tilefinchDeterministicDateFacade !== Date)
    Date.now = { now: () => __tilefinchDateNow(0) }.now;
  const performanceObserverState = createPrivateSlot(),
    performanceObservers = new Set(),
    performanceObserverLimit = 16,
    performanceObserverRecordLimit = 64,
    supportedPerformanceEntryTypes = Object.freeze([
      "mark",
      "measure",
      "resource",
      "navigation",
      "paint",
      "visibility-state",
    ]),
    schedulePerformanceObserver = (observer, state) => {
      if (state.pending || state.records.length === 0) return;
      try {
        state.pending = !!__tilefinchRealmGlobal.__tilefinchScheduleTask(() => {
          state.pending = false;
          if (!performanceObservers.has(observer) || state.records.length === 0)
            return;
          const records = state.records.splice(0),
            entries = new PerformanceObserverEntryList(records);
          try {
            state.callback(entries, observer, {
              droppedEntriesCount: state.dropped,
            });
          } catch (error) {
            __tilefinchRealmGlobal.__tilefinchReportUncaught?.(
              error,
              "PerformanceObserver",
            );
          }
          state.dropped = 0;
        });
      } finally {
        if (!state.pending) __tilefinchTimerCapacity[4] |= 1 << 0;
      }
    },
    notifyPerformanceObservers = (entry) => {
      trustedSetForEach(performanceObservers, (observer) => {
        const state = performanceObserverState.get(observer);
        if (!state || !state.types.has(entry.entryType)) return;
        if (state.records.length >= performanceObserverRecordLimit) {
          state.records.shift();
          state.dropped++;
        }
        state.records.push(entry);
        schedulePerformanceObserver(observer, state);
      });
    },
    navigationPerformanceEntry =
      new PerformanceNavigationTiming(location.href),
    /* One bounded buffer per entry type: each type drops its own oldest
       entry, so resource timings recorded between performance.mark() and
       performance.measure() never evict the mark. */
    performanceBufferLimits = {
      __proto__: null,
      mark: 256,
      measure: 64,
      resource: 128,
      "visibility-state": 50,
    },
    performanceBuffers = {
      __proto__: null,
      navigation: [navigationPerformanceEntry],
      "visibility-state": [new VisibilityStateEntry(
        visibilityStateEntryToken, document.visibilityState, 0)],
      mark: [],
      measure: [],
      resource: [],
    },
    performanceBuffer = (type) => (performanceBuffers[type] ??= []),
    allPerformanceEntries = () => {
      const entries = [];
      for (const type in performanceBuffers)
        for (const entry of performanceBuffers[type]) entries.push(entry);
      return entries;
    },
    appendPerformanceEntry = (entry) => {
      const type = entry.entryType, buffer = performanceBuffer(type);
      if (type !== "navigation" &&
          buffer.length >= (performanceBufferLimits[type] ?? 32))
        buffer.shift();
      buffer.push(entry);
      notifyPerformanceObservers(entry);
      return entry;
    },
    performanceMarkTime = (name) => {
      name = String(name);
      /* Window User Timing also accepts legacy navigation timestamps.
         These are absolute, unlike a user mark's relative startTime. */
      if (name === "navigationStart") return 0;
      if (Object.hasOwn(performanceTimingState, name)) {
        const time = performanceTimingState[name];
        if (!time)
          throw new DOMException("Timing not available", "InvalidAccessError");
        return time - performanceTimingState.navigationStart;
      }
      const marks = performanceBuffers.mark;
      for (let at = marks.length - 1; at >= 0; at--)
        if (marks[at].name === name) return marks[at].startTime;
      throw new DOMException(
        "The mark " + name + " does not exist",
        "SyntaxError",
      );
    },
    performanceTimestamp = (value) =>
      typeof value === "string" ? performanceMarkTime(value) : Number(value);
  __tilefinchRealmGlobal.__tilefinchRecordResourceTiming = (
    name,
    initiatorType,
    nameLookupUs = 0,
    connectUs = 0,
    appconnectUs = 0,
    firstByteUs = 0,
    totalUs = 0,
    encodedBodyBytes = 0,
    decodedBodyBytes = 0,
    measured = false,
    cacheHit = false,
    cacheValidated = false,
    timingAllowed = false,
    nextHopProtocol = 0,
    responseStatus = 0,
    contentType = "",
  ) => {
    const end = __tilefinchPerformanceNow(6),
      duration = measured ? Math.max(0, Number(totalUs) / 1000) : 0,
      start = Math.max(0, end - duration),
      at = (microseconds) =>
        measured
          ? Math.min(end, start + Math.max(0, Number(microseconds) / 1000))
          : start,
      encodedBytes = Math.max(0, Number(encodedBodyBytes) || 0),
      decodedBytes = Math.max(0, Number(decodedBodyBytes) || 0),
      exposedEncodedBytes = timingAllowed ? encodedBytes : 0,
      exposedDecodedBytes = timingAllowed ? decodedBytes : 0;
    return appendPerformanceEntry(
      new PerformanceResourceTiming(
        String(name),
        String(initiatorType || "other"),
        {
          startTime: start,
          nextHopProtocol: timingAllowed
            ? ["", "http/1.0", "http/1.1", "h2"][nextHopProtocol] || ""
            : "",
          deliveryType: timingAllowed && (cacheHit || cacheValidated)
            ? "cache" : "",
          domainLookupStart: timingAllowed ? start : 0,
          domainLookupEnd: timingAllowed ? at(nameLookupUs) : 0,
          connectStart: timingAllowed ? at(nameLookupUs) : 0,
          secureConnectionStart: timingAllowed ? at(connectUs) : 0,
          connectEnd: timingAllowed ? at(appconnectUs || connectUs) : 0,
          requestStart: timingAllowed ? at(appconnectUs || connectUs) : 0,
          responseStart: timingAllowed ? at(firstByteUs) : 0,
          finalResponseHeadersStart: timingAllowed ? at(firstByteUs) : 0,
          responseEnd: end,
          transferSize: !timingAllowed
            ? 0
            : cacheHit
              ? 0
              : cacheValidated
                ? 300
                : exposedEncodedBytes + 300,
          encodedBodySize: exposedEncodedBytes,
          decodedBodySize: exposedDecodedBytes,
          responseStatus,
          /* The native side has already applied Fetch's filtered-response
             rules.  TAO masks connection timing independently of status and
             response body metadata. */
          contentType,
        },
      ),
    );
  };
  __tilefinchRealmGlobal.__tilefinchRecordNavigationTiming = (
    nameLookupUs = 0,
    connectUs = 0,
    appconnectUs = 0,
    firstByteUs = 0,
    totalUs = 0,
    responseStartUs = 0,
    responseEndUs = 0,
    encodedBodyBytes = 0,
    decodedBodyBytes = 0,
    measured = false,
    responseComplete = false,
    encodedBodyBytesMeasured = false,
    responseStatus = 0,
    nextHopProtocol = "",
    contentType = "",
  ) => {
    const state = requirePerformanceEntryState(navigationPerformanceEntry),
      resource = state.resource,
      responseStart = Math.max(0, Number(responseStartUs) / 1000 || 0),
      responseEnd = responseComplete
        ? Math.max(responseStart, Number(responseEndUs) / 1000 || 0)
        : 0,
      /* The final hop started its first byte's time before the headers
         arrived (or its total time before the response ended): the same
         phases when the headers arrive and when the response completes. */
      hop = measured && (responseComplete || responseStart > 0),
      hopEnd = responseComplete ? responseEnd : responseStart,
      finalHopStart = hop ? Math.max(0, responseStart
        ? responseStart - Math.max(0, Number(firstByteUs) / 1000)
        : responseEnd - Math.max(0, Number(totalUs) / 1000)) : 0,
      at = microseconds => hop
        ? Math.min(hopEnd,
          finalHopStart + Math.max(0, Number(microseconds) / 1000))
        : 0;
    state.base[2] = 0;
    resource.fetchStart = 0;
    if (hop) {
      resource.domainLookupStart = finalHopStart;
      resource.domainLookupEnd = at(nameLookupUs);
      resource.connectStart = at(nameLookupUs);
      resource.secureConnectionStart = appconnectUs > connectUs
        ? at(connectUs) : 0;
      resource.connectEnd = at(appconnectUs || connectUs);
      resource.requestStart = at(appconnectUs || connectUs);
      resource.responseStart = responseStart || at(firstByteUs);
    } else if (responseStart > 0) resource.responseStart = responseStart;
    resource.finalResponseHeadersStart = resource.responseStart;
    resource.responseStatus = Math.max(0, Math.min(65535,
      Math.trunc(Number(responseStatus) || 0)));
    resource.nextHopProtocol = String(nextHopProtocol || "");
    resource.contentType = String(contentType || "");
    if (!responseComplete && resource.responseStatus > 0)
      resource.transferSize = 300;
    if (responseComplete) {
      resource.responseEnd = responseEnd;
      const encoded = encodedBodyBytesMeasured
        ? Math.max(0, Number(encodedBodyBytes) || 0) : 0,
        decoded = Math.max(0, Number(decodedBodyBytes) || 0);
      resource.encodedBodySize = encoded;
      resource.decodedBodySize = decoded;
      resource.transferSize = encodedBodyBytesMeasured ? encoded + 300 : 0;
    }
    const epoch = performanceTimeOrigin;
    performanceTimingState.fetchStart = epoch;
    if (hop) {
      performanceTimingState.domainLookupStart = epoch + finalHopStart;
      performanceTimingState.domainLookupEnd =
        epoch + resource.domainLookupEnd;
      performanceTimingState.connectStart = epoch + resource.connectStart;
      performanceTimingState.connectEnd = epoch + resource.connectEnd;
      performanceTimingState.secureConnectionStart =
        resource.secureConnectionStart && epoch + resource.secureConnectionStart;
      performanceTimingState.requestStart = epoch + resource.requestStart;
    }
    if (resource.responseStart > 0) {
      performanceTimingState.responseStart = epoch + resource.responseStart;
      performanceTimingState.domLoading = Math.max(
        performanceTimingState.domLoading, epoch + resource.responseStart);
    }
    if (responseComplete)
      performanceTimingState.responseEnd = epoch + resource.responseEnd;
    return navigationPerformanceEntry;
  };
  __tilefinchRealmGlobal.__tilefinchRecordVisibilityPerformance = state =>
    appendPerformanceEntry(
      new VisibilityStateEntry(
        visibilityStateEntryToken,
        state,
        __tilefinchPerformanceNow(6),
      ),
    );
  const performanceTimeOrigin = Number(
    __tilefinchRealmGlobal.__tilefinchPerformanceTimeOrigin,
  );
  delete __tilefinchRealmGlobal.__tilefinchPerformanceTimeOrigin;
  const performanceValueState = new WeakMap();
  class Performance extends EventTarget {
    constructor() {
      super();
      throw new TypeError("Illegal constructor");
    }
  }
  const requirePerformanceValue = value => {
    const state = performanceValueState.get(value);
    if (!state) throw new TypeError("Illegal invocation");
    return state;
  };
  Object.defineProperty(Performance.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "Performance",
  });
  /* Tilefinch has no process-isolated browsing-context group and therefore
     exposes the reduced-resolution timing surface.  Keep the capability fact
     explicit instead of leaving feature detection to infer it from missing
     SharedArrayBuffer APIs. */
  Object.defineProperty(__tilefinchRealmGlobal, "crossOriginIsolated", {
    value: false,
    writable: false,
    enumerable: true,
    configurable: true,
  });
  /* PerformanceTiming, in IDL order: the connection phases default to
     fetchStart, a moment that has not come yet (the response's end, the
     document's lifecycle) is 0, and domLoading is when this document
     was created. */
  const performanceTimingState = {
      navigationStart: performanceTimeOrigin,
      unloadEventStart: 0,
      unloadEventEnd: 0,
      redirectStart: 0,
      redirectEnd: 0,
      fetchStart: performanceTimeOrigin,
      domainLookupStart: performanceTimeOrigin,
      domainLookupEnd: performanceTimeOrigin,
      connectStart: performanceTimeOrigin,
      connectEnd: performanceTimeOrigin,
      secureConnectionStart: 0,
      requestStart: performanceTimeOrigin,
      responseStart: performanceTimeOrigin,
      responseEnd: 0,
      domLoading: performanceTimeOrigin + __tilefinchPerformanceSample(9),
      domInteractive: 0,
      domContentLoadedEventStart: 0,
      domContentLoadedEventEnd: 0,
      domComplete: 0,
      loadEventStart: 0,
      loadEventEnd: 0,
    },
    performanceTiming = {};
  for (const name of Object.keys(performanceTimingState))
    Object.defineProperty(performanceTiming, name, {
      enumerable: true,
      get: () => performanceTimingState[name],
    });
  exposeInterface("PerformanceTiming", performanceTiming);
  Object.freeze(performanceTiming);
  const performanceNavigation = Object.freeze({ type: 0, redirectCount: 0 });
  Object.defineProperties(Performance.prototype, {
    timeOrigin: {
      configurable: true,
      enumerable: true,
      get() { return requirePerformanceValue(this).timeOrigin; },
    },
    timing: {
      configurable: true,
      enumerable: true,
      get() { requirePerformanceValue(this); return performanceTiming; },
    },
    navigation: {
      configurable: true,
      enumerable: true,
      get() { requirePerformanceValue(this); return performanceNavigation; },
    },
  });
  /* Removes the named entries, or every entry without a name, in place. */
  const clearPerformanceEntries = (buffer, name) => {
    if (name !== undefined) name = String(name);
    for (let at = buffer.length - 1; at >= 0; at--)
      if (name === undefined || buffer[at].name === name) buffer.splice(at, 1);
  };
  const performanceOperations = {
    now() {
      requirePerformanceValue(this);
      return __tilefinchPerformanceNow(3);
    },
    mark(name, options = {}) {
      requirePerformanceValue(this);
      return appendPerformanceEntry(new PerformanceMark(name, options));
    },
    measure(name, startOrOptions = undefined, endMark = undefined) {
      requirePerformanceValue(this);
      let start = 0,
        end,
        detail = null;
      if (typeof startOrOptions === "object" && startOrOptions !== null) {
        const hasStart = startOrOptions.start !== undefined,
          hasEnd = startOrOptions.end !== undefined,
          hasDuration = startOrOptions.duration !== undefined;
        if ((hasStart && hasEnd && hasDuration)
            || (hasDuration && !hasStart && !hasEnd))
          throw new TypeError("Invalid measure options");
        start = hasStart ? performanceTimestamp(startOrOptions.start) : 0;
        end = hasEnd ? performanceTimestamp(startOrOptions.end) : undefined;
        const duration = hasDuration ? Number(startOrOptions.duration) : NaN;
        if (hasDuration && (!Number.isFinite(duration) || duration < 0))
          throw new TypeError("duration must be finite and nonnegative");
        if (!hasStart && hasDuration) start = end - duration;
        else if (!hasEnd)
          end = hasDuration ? start + duration : __tilefinchPerformanceNow(5);
        detail = cloneWorkerValue(
          startOrOptions.detail === undefined ? null : startOrOptions.detail,
          ownerWorkerCloneIntrinsics,
        );
      } else {
        if (startOrOptions !== undefined)
          start = performanceTimestamp(startOrOptions);
        end =
          endMark !== undefined
            ? performanceTimestamp(endMark)
            : __tilefinchPerformanceNow(5);
      }
      if (!Number.isFinite(start) || !Number.isFinite(end)
          || start < 0 || end < start)
        throw new TypeError("measure timestamps must be ordered and nonnegative");
      const entry = new PerformanceMeasure(
        performanceMeasureToken, String(name), start, end - start, detail,
      );
      return appendPerformanceEntry(entry);
    },
    getEntries() {
      requirePerformanceValue(this);
      return sortPerformanceEntries(allPerformanceEntries());
    },
    getEntriesByType(type) {
      requirePerformanceValue(this);
      return sortPerformanceEntries(performanceBuffers[String(type)] || []);
    },
    getEntriesByName(name, type = undefined) {
      requirePerformanceValue(this);
      name = String(name);
      const entries = type === undefined ? allPerformanceEntries()
        : performanceBuffers[String(type)] || [];
      return sortPerformanceEntries(
        entries.filter((entry) => entry.name === name));
    },
    clearMarks(name) {
      requirePerformanceValue(this);
      clearPerformanceEntries(performanceBuffers.mark, name);
    },
    clearMeasures(name) {
      requirePerformanceValue(this);
      clearPerformanceEntries(performanceBuffers.measure, name);
    },
    clearResourceTimings() {
      requirePerformanceValue(this);
      performanceBuffers.resource.length = 0;
    },
    setResourceTimingBufferSize() { requirePerformanceValue(this); },
      toJSON() {
        return { timeOrigin: requirePerformanceValue(this).timeOrigin };
      },
  };
  for (const name of Object.keys(performanceOperations))
    Object.defineProperty(Performance.prototype, name, {
      configurable: true,
      writable: true,
      value: performanceOperations[name],
    });
  const performanceValue = Object.create(Performance.prototype);
  performanceValueState.set(performanceValue, {
    timeOrigin: performanceTimeOrigin,
  });
  __tilefinchRealmGlobal.Performance = Performance;
  __tilefinchRealmGlobal.performance = performanceValue;
  /* A dedicated worker has its own performance time origin and monotonic zero.
     Keep the implementation bounded by sharing the immutable interface shape,
     while rebasing now() for the worker lifetime.  The lazy Worker bootstrap
     wraps this timing source in its own Worker-realm Performance prototype. */
  __tilefinchRealmGlobal.__tilefinchCreateWorkerPerformance = () => {
    const monotonicOrigin = __tilefinchPerformanceNow(3);
    return {
      timeOrigin: Date.now(),
      now: () => Math.max(
        0,
        __tilefinchPerformanceNow(3) - monotonicOrigin,
      ),
    };
  };
  const memoryInfoState = new WeakMap(),
    memoryInfoPrototype = Object.create(Object.prototype),
    memoryInfoValue = (object, index) => {
      const values = memoryInfoState.get(object);
      if (!values) throw new TypeError("Illegal invocation");
      return values[index];
    };
  Object.defineProperties(memoryInfoPrototype, {
    totalJSHeapSize: {
      configurable: true,
      enumerable: true,
      get() { return memoryInfoValue(this, 1); },
    },
    usedJSHeapSize: {
      configurable: true,
      enumerable: true,
      get() { return memoryInfoValue(this, 2); },
    },
    jsHeapSizeLimit: {
      configurable: true,
      enumerable: true,
      get() { return memoryInfoValue(this, 0); },
    },
    [Symbol.toStringTag]: {
      configurable: true,
      value: "MemoryInfo",
    },
  });
  Object.defineProperty(__tilefinchRealmGlobal.performance, "memory", {
    configurable: true,
    enumerable: true,
    get() {
      const values = __tilefinchRealmGlobal.__tilefinchHeapMemorySnapshot();
      const object = Object.create(memoryInfoPrototype);
      memoryInfoState.set(object, [
        Math.max(0, Number(values?.[0]) || 0),
        Math.max(0, Number(values?.[1]) || 0),
        Math.max(0, Number(values?.[2]) || 0),
      ]);
      return object;
    },
  });
  __tilefinchRealmGlobal.PerformanceObserver = class PerformanceObserver {
    constructor(callback) {
      if (typeof callback !== "function")
        throw new TypeError("callback required");
      performanceObserverState.set(this, {
        callback,
        types: new Set(),
        mode: null,
        records: [],
        pending: false,
        dropped: 0,
      });
    }
    observe(options = {}) {
      const state = performanceObserverState.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      options = Object(options);
      const hasEntryTypes = options.entryTypes !== undefined,
        hasType = options.type !== undefined;
      if (hasEntryTypes === hasType)
        throw new TypeError("Specify entryTypes or type");
      const requestedMode = hasType ? "single" : "multiple";
      if (state.mode !== null && state.mode !== requestedMode)
        throw new DOMException(
          "PerformanceObserver registration mode cannot change",
          "InvalidModificationError",
        );
      state.mode = requestedMode;
      const requested = hasType
          ? [String(options.type)]
          : trustedArrayFrom(options.entryTypes, String),
        types = new Set(
          requested.filter((type) =>
            supportedPerformanceEntryTypes.includes(type),
          ),
        );
      if (performanceObservers.size >= performanceObserverLimit &&
          !performanceObservers.has(this))
        throw new RangeError("PerformanceObserver quota exceeded");
      if (hasType) {
        for (const type of types) state.types.add(type);
      } else state.types = types;
      performanceObservers.add(this);
      if (!__tilefinchTimerCapacity[0]) __tilefinchTimerCapacity[0] = () => {
        for (const observer of performanceObservers)
          schedulePerformanceObserver(observer, performanceObserverState.get(observer));
      };
      if (hasType && options.buffered && types.has(requested[0])) {
        for (const entry of performanceBuffers[requested[0]] || []) {
          if (state.records.length >= performanceObserverRecordLimit) {
            state.records.shift();
            state.dropped++;
          }
          state.records.push(entry);
        }
        schedulePerformanceObserver(this, state);
      }
    }
    disconnect() {
      const state = performanceObserverState.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      state.types.clear();
      state.records.length = 0;
      state.pending = false;
      state.dropped = 0;
      performanceObservers.delete(this);
    }
    takeRecords() {
      const state = performanceObserverState.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      return sortPerformanceEntries(state.records.splice(0));
    }
  };
  Object.defineProperty(
    __tilefinchRealmGlobal.PerformanceObserver.prototype,
    Symbol.toStringTag,
    { configurable: true, value: "PerformanceObserver" },
  );
  Object.defineProperty(PerformanceObserver, "supportedEntryTypes", {
    value: supportedPerformanceEntryTypes,
    writable: false,
    enumerable: true,
    configurable: true,
  });
  /* Browser lifecycle dispatch has a checkpoint between callbacks, unlike
     author dispatchEvent. Window's load event has Document as its legacy
     target but its listener path contains only Window. */
  const dispatchLifecycle = (type, bubbles, onWindow, complete) => {
    const win = __tilefinchRealmGlobal;
    if (onWindow) domShared.prepareWindowHandler(type);
    /* Most documents have no lifecycle listeners. In particular, a
       pressure-shed page needs no Event, path, or listener continuations
       just to finalize its timing entry. */
    if (!domShared.observesLifecycle(win, type) &&
        (onWindow || !domShared.observesLifecycle(document, type))) {
      __tilefinchRecordEvent();
      complete();
      return;
    }
    const value = trustedEvent(newEvent(type, { bubbles })),
      path = onWindow ? [win] : [document, win],
      invoke = win.__tilefinchInvokeEventTargetCheckpointed,
      finish = () => {
        win.__tilefinchFinishEventDispatch(value);
        __tilefinchRecordEvent();
        complete();
      };
    win.__tilefinchPrepareEvent(value, document, path);
    if (onWindow) invoke(win, value, 2, null, null, finish);
    else invoke(win, value, 1, null, null, () => {
      if (value.__stopped) finish();
      else invoke(document, value, 2, null, null, () => {
        if (bubbles && !value.__stopped)
          invoke(win, value, 3, null, null, finish, false);
        else finish();
      });
    }, true);
  };
  let lifecycleStarted = false;
  __tilefinchRealmGlobal.__tilefinchDispatchDOMContentLoaded = () => {
    if (lifecycleStarted) return;
    lifecycleStarted = true;
    const nav = requirePerformanceEntryState(navigationPerformanceEntry),
      timing = nav.navigation;
    const mark = name => {
      const value = __tilefinchPerformanceNow(3);
      timing[name] = value;
      performanceTimingState[name] = performanceTimeOrigin + value;
      return value;
    };
    documentReadyState = "interactive";
    mark("domInteractive");
    dispatchLifecycle("readystatechange", false, false, () => {
      mark("domContentLoadedEventStart");
      dispatchLifecycle("DOMContentLoaded", true, false, () => {
        __tilefinchRealmGlobal.__tilefinchMaybeStartMotion?.(true);
        mark("domContentLoadedEventEnd");
        documentReadyState = "complete";
        mark("domComplete");
        dispatchLifecycle("readystatechange", false, false, () => {
          mark("loadEventStart");
          dispatchLifecycle("load", false, true, () => {
            nav.base[3] = Math.max(
              0, mark("loadEventEnd") - navigationPerformanceEntry.startTime);
            notifyPerformanceObservers(navigationPerformanceEntry);
          });
        });
      });
    });
  };
  //#if TEST_PROBES
  /* The census exists in test-probe realms only (dom.js). */
  if (__tilefinchRealmGlobal.__tilefinchRootCensus)
    Object.defineProperty(__tilefinchRealmGlobal.__tilefinchRootCensus, "frameWindows", {
      get: () => frames.frameWindowCount(),
    });
  //#endif
})();

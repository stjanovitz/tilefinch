/* EventSource, built the first time a page reads the global (a ROM-backed
   lazy module; see Module boundaries in README.md). The host lends the
   dom.js share and trusted-event marker for this evaluation only: a source's
   reconnect tasks are cancelled with the cancel that reaches every timer, and
   network-delivered events are trusted. Native code delivers a stream's open,
   chunks and end through the hook this publishes. */
(() => {
  /* Loaded after the page may have replaced these globals: build errors,
     events and platform objects with what hardening.js captured. URL is
     the platform's: its _origin field is not a page-replaceable getter. */
  const { defineProperty, dispatch, EventTarget, DOMException,
    URL, Map, Set, TextDecoder, Uint8Array, ArrayBuffer, Error, TypeError,
    claimHooks } = globalThis.__tilefinchEventInterfaces;
  const publish = claimHooks?.(),
    domShared = globalThis.__tilefinchDomShared,
    trustedEvent = globalThis.__tilefinchTrustedEvent,
    createEvent = globalThis.__tilefinchCreateEvent,
    createPrivateWeakMap = globalThis.__tilefinchCreatePrivateWeakMap;
  delete globalThis.__tilefinchDomShared;
  delete globalThis.__tilefinchTrustedEvent;
  const eventSources = new Map(),
    eventSourceLimit = 2,
    sourceStates = createPrivateWeakMap();
  const stateOf = (source) => {
    const state = sourceStates.get(source);
    if (!state) throw new TypeError("Illegal invocation");
    return state;
  };
  let deferredSources = null;
  const scheduleSourceReconnect = (source, state) => {
    if (state.closed || state.nativeId || state.reconnectTask) return true;
    state.reconnectTask = __tilefinchRealmGlobal.__tilefinchScheduleTask(() => {
      state.reconnectTask = 0;
      source._connect();
    }, Math.max(0, state.reconnectAt - __tilefinchRealmGlobal.__tilefinchSchedulerTime()));
    return !!state.reconnectTask;
  };
  const deferSourceReconnect = (source) => {
    if (!deferredSources) {
      deferredSources = new Set();
      __tilefinchTimerCapacity[5] = () => {
        let remaining = 128;
        for (const pending of deferredSources) {
          if (!remaining--) break;
          const pendingState = sourceStates.get(pending);
          if (!pendingState || scheduleSourceReconnect(pending, pendingState))
            deferredSources.delete(pending);
        }
        if (deferredSources.size) __tilefinchTimerCapacity[4] |= 16;
      };
    }
    /* Retain bounded owners, not another unbounded task queue. */
    if (deferredSources.size >= 128 && !deferredSources.has(source)) {
      source.close();
      return;
    }
    deferredSources.add(source);
    __tilefinchTimerCapacity[4] |= 16;
  };
  class EventSource extends EventTarget {
    constructor(url, options = {}) {
      super();
      if (arguments.length < 1)
        throw new TypeError("EventSource requires a URL");
      const base = options !== null && typeof options === "object" &&
        typeof options.__tilefinchBaseURL === "string"
        ? options.__tilefinchBaseURL : document.baseURI;
      const parsed = new URL(String(url), base);
      this.url = parsed.href;
      if (!/^https?:/.test(this.url))
        throw new DOMException(
          "EventSource requires HTTP or HTTPS",
          "SecurityError",
        );
      this.withCredentials = !!(options && options.withCredentials);
      this.readyState = EventSource.CONNECTING;
      this.onopen = null;
      this.onmessage = null;
      this.onerror = null;
      sourceStates.set(this, {
        __proto__: null,
        nativeId: 0,
        closed: false,
        lastEventId: "",
        origin: parsed._origin,
        retry: 3000,
        decoder: null,
        text: "",
        offset: 0,
        data: [],
        dataBytes: 0,
        eventType: "",
        idBuffer: "",
        skipLF: false,
        reconnectTask: 0,
        reconnectAt: 0,
      });
      this._connect();
    }
    _emit(event) {
      trustedEvent(event);
      dispatch(this, event);
      try {
        const handler = this["on" + event.type];
        if (typeof handler === "function")
          globalThis.__tilefinchRunTask(
            "event-source:" + String(event.type), handler, this, [event],
          );
      } catch (error) {
        globalThis.__tilefinchReportUncaught(error, "event-source:" + event.type);
      }
    }
    _resetParser(state) {
      state.decoder = null;
      state.text = "";
      state.offset = 0;
      state.data = [];
      state.dataBytes = 0;
      state.eventType = "";
      /* Keep the last event ID buffer across reconnects per HTML spec. */
      state.idBuffer = state.lastEventId;
      state.skipLF = false;
    }
    _connect() {
      const state = stateOf(this);
      if (state.closed || state.nativeId) return;
      deferredSources?.delete(this);
      const task = state.reconnectTask;
      state.reconnectTask = 0;
      domShared.cancelTimer(task);
      this._resetParser(state);
      if (eventSources.size >= eventSourceLimit) {
        this._failAndReconnect();
        return;
      }
      try {
        state.decoder = new TextDecoder();
        const id = Number(
          __tilefinchEventSourceStart(
            this.url,
            this.withCredentials,
            state.lastEventId,
          ),
        );
        if (!(id > 0)) throw new Error("EventSource admission failed");
        state.nativeId = id;
        eventSources.set(id, this);
      } catch (_) {
        this._failAndReconnect();
      }
    }
    _line(state, line) {
      if (line === "") {
        state.lastEventId = state.idBuffer;
        const data = state.data, type = state.eventType;
        /* Consume the event before author code can throw or reenter. */
        state.data = [];
        state.dataBytes = 0;
        state.eventType = "";
        if (data.length) {
          const event = createEvent(type || "message", {
            data: data.join("\n"),
            origin: state.origin,
            lastEventId: state.lastEventId,
            source: null,
          }, "MessageEvent");
          this._emit(event);
        }
        return;
      }
      if (line.startsWith(":")) return;
      const colon = line.indexOf(":"),
        field = colon < 0 ? line : line.slice(0, colon);
      let value = colon < 0 ? "" : line.slice(colon + 1);
      if (value.startsWith(" ")) value = value.slice(1);
      if (field === "data") {
        const separator = state.data.length ? 1 : 0;
        if (
          value.length > 64 * 1024 - separator ||
          state.dataBytes > 64 * 1024 - separator - value.length
        ) {
          state.data = [];
          state.dataBytes = 0;
          this.close();
          this._emit(createEvent("error"));
          return;
        }
        state.data.push(value);
        state.dataBytes += separator + value.length;
      }
      else if (field === "event") state.eventType = value;
      else if (field === "id" && !value.includes("\0"))
        state.idBuffer = value;
      else if (field === "retry" && /^\d+$/.test(value))
        state.retry = Math.min(30000, Math.max(250, Number(value)));
    }
    _chunk(bytes) {
      const state = stateOf(this);
      if (state.closed) return;
      let text =
        bytes instanceof ArrayBuffer
          ? state.decoder.decode(new Uint8Array(bytes), { stream: true })
          : String(bytes);
      if (state.skipLF && text.length) {
        if (text[0] === "\n") text = text.slice(1);
        state.skipLF = false;
      }
      state.text += text;
      for (;;) {
        let newline = -1;
        /* Only a previous scan to the end proves a prefix has no
           delimiter. The buffer may also contain unprocessed lines
           when a message handler reenters delivery. */
        for (let index = state.offset; index < state.text.length; index++) {
          if (state.text[index] === "\n" || state.text[index] === "\r") {
            newline = index;
            break;
          }
        }
        if (newline < 0) {
          state.offset = state.text.length;
          if (state.text.length > 64 * 1024) {
            this.close();
            this._emit(createEvent("error"));
          }
          return;
        }
        state.skipLF = state.text[newline] === "\r" &&
          newline + 1 === state.text.length;
        const line = state.text.slice(0, newline),
          consumed =
            state.text[newline] === "\r" &&
            state.text[newline + 1] === "\n"
              ? newline + 2
              : newline + 1;
        state.text = state.text.slice(consumed);
        state.offset = 0;
        this._line(state, line);
        if (state.closed) return;
      }
    }
    _failAndReconnect() {
      const state = stateOf(this);
      if (state.closed) return;
      this._resetParser(state);
      this.readyState = EventSource.CONNECTING;
      state.reconnectAt = __tilefinchRealmGlobal.__tilefinchSchedulerTime() + state.retry;
      if (!scheduleSourceReconnect(this, state)) deferSourceReconnect(this);
      this._emit(createEvent("error"));
    }
    close() {
      const state = stateOf(this);
      if (state.closed) return;
      state.closed = true;
      this.readyState = EventSource.CLOSED;
      deferredSources?.delete(this);
      const task = state.reconnectTask;
      state.reconnectTask = 0;
      this._resetParser(state);
      domShared.cancelTimer(task);
      if (state.nativeId) {
        eventSources.delete(state.nativeId);
        __tilefinchEventSourceClose(state.nativeId);
        state.nativeId = 0;
      }
    }
  }
  defineProperty(EventSource, "CONNECTING", { __proto__: null, value: 0 });
  defineProperty(EventSource.prototype, "CONNECTING", { __proto__: null, value: 0 });
  defineProperty(EventSource, "OPEN", { __proto__: null, value: 1 });
  defineProperty(EventSource.prototype, "OPEN", { __proto__: null, value: 1 });
  defineProperty(EventSource, "CLOSED", { __proto__: null, value: 2 });
  defineProperty(EventSource.prototype, "CLOSED", { __proto__: null, value: 2 });
//#if TEST_PROBES
  if (globalThis.__tilefinchTestProbes) {
    defineProperty(EventSource.prototype, "_closed", {
      __proto__: null, configurable: true, enumerable: false,
      get() { return stateOf(this).closed; },
    });
    defineProperty(EventSource.prototype, "_data", {
      __proto__: null, configurable: true, enumerable: false,
      get() { return stateOf(this).data; },
    });
    defineProperty(EventSource.prototype, "_dataBytes", {
      __proto__: null, configurable: true, enumerable: false,
      get() { return stateOf(this).dataBytes; },
    });
  }
//#endif
  globalThis.EventSource = EventSource;
  publish?.("__tilefinchEventSourceInterface", EventSource);
  publish?.("__tilefinchDeliverEventSource", (
    id,
    kind,
    payload,
    origin,
  ) => {
    const source = eventSources.get(Number(id));
    if (!source) return false;
    const state = sourceStates.get(source);
    if (!state || state.closed) return false;
    if (kind === "open") {
      if (typeof origin === "string" && origin.length > 0)
        state.origin = origin;
      source.readyState = EventSource.OPEN;
      source._emit(createEvent("open"));
    } else if (kind === "chunk") {
      source._chunk(payload);
    } else {
      eventSources.delete(Number(id));
      state.nativeId = 0;
      if (kind === "terminal") {
        source.close();
        source._emit(createEvent("error"));
      } else source._failAndReconnect();
    }
    return true;
  });
})();

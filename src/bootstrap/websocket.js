/* WebSocket, built the first time a page reads the global (a ROM-backed
   lazy module; see Module boundaries in README.md). Native code delivers
   frames and lifecycle transitions through the hook this publishes, and
   worker teardown closes owned sockets through its worker hook. */
(() => {
  /* Loaded after the page may have replaced these globals: build errors,
     events and platform objects with what hardening.js captured. */
  const { defineProperty, dispatch, EventTarget, Event, CloseEvent,
    MessageEvent, DOMException, URL, Map, TextEncoder, TextDecoder,
    Uint8Array, ArrayBuffer, Blob, TypeError, claimHooks } =
    globalThis.__tilefinchEventInterfaces;
  const publish = claimHooks?.(),
    tilefinchBlobBytes = globalThis.__tilefinchBlobBytes,
    httpTokenPattern = /^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/,
    webSockets = new Map(),
    webSocketLimit = 2,
    webSocketByteLimit = 64 * 1024,
    webSocketQueueLimit = 16;
  class WebSocket extends EventTarget {
    constructor(url, protocols = []) {
      super();
      if (arguments.length < 1)
        throw new TypeError("WebSocket requires a URL");
      const raw = String(url),
        mapped = raw.replace(/^ws:/i, "http:").replace(/^wss:/i, "https:"),
        parsed = new URL(mapped, document.baseURI),
        requestedWebSocketScheme = /^wss?:/i.test(raw);
      if (
        (!requestedWebSocketScheme &&
          parsed.protocol !== "http:" &&
          parsed.protocol !== "https:") ||
        (requestedWebSocketScheme &&
          parsed.protocol !== "http:" &&
          parsed.protocol !== "https:")
      )
        throw new DOMException("Invalid WebSocket scheme", "SyntaxError");
      if (parsed.hash)
        throw new DOMException("WebSocket URLs cannot have fragments", "SyntaxError");
      const list = [];
      if (typeof protocols === "string") list.push(protocols);
      else {
        const iterator = protocols?.[Symbol.iterator];
        if (typeof iterator !== "function")
          throw new TypeError("WebSocket protocols must be iterable");
        const values = iterator.call(protocols);
        try {
          while (list.length <= 16) {
            const next = values.next();
            if (next.done) break;
            list.push(String(next.value));
          }
        } finally {
          if (list.length > 16 && typeof values.return === "function")
            values.return();
        }
      }
      if (
        parsed.username ||
        parsed.password ||
        list.length > 16 ||
        list.some(
          (item, index) =>
            !httpTokenPattern.test(String(item)) ||
            list.map(String).indexOf(String(item)) !== index,
        )
      )
        throw new DOMException("Invalid WebSocket protocol", "SyntaxError");
      this.url = parsed.href.replace(
        /^https?:/,
        parsed.protocol === "https:" ? "wss:" : "ws:",
      );
      this.readyState = WebSocket.CONNECTING;
      this.bufferedAmount = 0;
      this.extensions = "";
      this.protocol = "";
      this._binaryType = "blob";
      this.onopen = null;
      this.onmessage = null;
      this.onerror = null;
      this.onclose = null;
      this._nativeId = 0;
      this._queue = [];
      this._sending = false;
      this._closeRequest = null;
      if (webSockets.size < webSocketLimit) {
        try {
          this._nativeId = Number(
            __tilefinchWebSocketStart(this.url, list.map(String).join(", ")),
          );
        } catch (_) {}
      }
      if (this._nativeId > 0) webSockets.set(this._nativeId, this);
      else if (!__tilefinchRealmGlobal.__tilefinchScheduleTask(
        () => this._fail("duplex transport unavailable"), 0)) {
        this.readyState = WebSocket.CLOSED;
        throw new DOMException("WebSocket task queue is full", "QuotaExceededError");
      }
    }
    get binaryType() {
      return this._binaryType;
    }
    set binaryType(value) {
      value = String(value);
      if (value === "blob" || value === "arraybuffer")
        this._binaryType = value;
    }
    _emit(event) {
      dispatch(this, event);
      try {
        const handler = this["on" + event.type];
        if (typeof handler === "function")
          globalThis.__tilefinchRunTask(
            "websocket:" + String(event.type), handler, this, [event],
          );
      } catch (error) {
        globalThis.__tilefinchReportUncaught(error, "websocket:" + event.type);
      }
    }
    _finish(code, reason, wasClean, withError) {
      if (this.readyState === WebSocket.CLOSED) return;
      if (this._nativeId) webSockets.delete(this._nativeId);
      this._nativeId = 0;
      this.readyState = WebSocket.CLOSED;
      this._queue = [];
      this.bufferedAmount = 0;
      if (withError) this._emit(new Event("error"));
      this._emit(new CloseEvent("close", {
        __proto__: null, code, reason, wasClean,
      }));
    }
    _fail(reason) {
      this._finish(1006, String(reason || ""), false, true);
    }
    _pump() {
      if (
        (this.readyState !== WebSocket.OPEN &&
          this.readyState !== WebSocket.CLOSING) ||
        this._sending ||
        !this._queue.length
      ) {
        if (
          !this._sending &&
          !this._queue.length &&
          this._closeRequest &&
          this._nativeId
        ) {
          const request = this._closeRequest;
          this._closeRequest = null;
          if (!__tilefinchWebSocketClose(
            this._nativeId, request.code, request.reason))
            this._fail("WebSocket close admission failed");
        }
        return;
      }
      const item = this._queue[0];
      if (__tilefinchWebSocketSend(
        this._nativeId, item.bytes.buffer, item.binary))
        this._sending = true;
    }
    send(data) {
      if (this.readyState === WebSocket.CONNECTING)
        throw new DOMException("WebSocket is connecting", "InvalidStateError");
      if (this.readyState !== WebSocket.OPEN) return;
      let bytes, binary = true;
      if (typeof data === "string") {
        bytes = new TextEncoder().encode(data);
        binary = false;
      } else if (data instanceof ArrayBuffer) {
        bytes = new Uint8Array(data.slice(0));
      } else if (ArrayBuffer.isView(data)) {
        bytes = new Uint8Array(
          data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength),
        );
      } else if (typeof Blob !== "undefined" && data instanceof Blob) {
        bytes = new Uint8Array(tilefinchBlobBytes(data));
      } else {
        throw new TypeError("Unsupported WebSocket message type");
      }
      if (
        bytes.byteLength > webSocketByteLimit - this.bufferedAmount ||
        this._queue.length >= webSocketQueueLimit
      )
        throw new DOMException("WebSocket send queue is full", "QuotaExceededError");
      this._queue.push({ bytes, binary });
      this.bufferedAmount += bytes.byteLength;
      this._pump();
    }
    close(code, reason = "") {
      const numericCode = code === undefined ? 1000 : Number(code);
      reason = String(reason);
      if (
        code !== undefined &&
        (!Number.isInteger(numericCode) ||
          (numericCode !== 1000 &&
            (numericCode < 3000 || numericCode > 4999)))
      )
        throw new DOMException("Invalid WebSocket close code", "InvalidAccessError");
      if (new TextEncoder().encode(reason).length > 123)
        throw new DOMException("WebSocket close reason is too long", "SyntaxError");
      if (this.readyState === WebSocket.CLOSED ||
          this.readyState === WebSocket.CLOSING) return;
      this.readyState = WebSocket.CLOSING;
      this._closeRequest = { code: numericCode, reason };
      this._pump();
    }
  }
  defineProperty(WebSocket, "CONNECTING", { __proto__: null, value: 0 });
  defineProperty(WebSocket.prototype, "CONNECTING", { __proto__: null, value: 0 });
  defineProperty(WebSocket, "OPEN", { __proto__: null, value: 1 });
  defineProperty(WebSocket.prototype, "OPEN", { __proto__: null, value: 1 });
  defineProperty(WebSocket, "CLOSING", { __proto__: null, value: 2 });
  defineProperty(WebSocket.prototype, "CLOSING", { __proto__: null, value: 2 });
  defineProperty(WebSocket, "CLOSED", { __proto__: null, value: 3 });
  defineProperty(WebSocket.prototype, "CLOSED", { __proto__: null, value: 3 });
  globalThis.WebSocket = WebSocket;
  publish?.("__tilefinchWebSocketInterface", WebSocket);
  publish?.("__tilefinchCloseWebSocketForWorker", (socket) => {
    if (!(socket instanceof WebSocket)) return false;
    if (socket._nativeId) {
      webSockets.delete(socket._nativeId);
      try { __tilefinchWebSocketClose(socket._nativeId, 1000, ""); }
      catch (_) {}
    }
    socket._nativeId = 0;
    socket.readyState = WebSocket.CLOSED;
    socket._queue = [];
    socket._sending = false;
    socket._closeRequest = null;
    socket.bufferedAmount = 0;
    socket.onopen = null;
    socket.onmessage = null;
    socket.onerror = null;
    socket.onclose = null;
    return true;
  });
  publish?.("__tilefinchDeliverWebSocket", (
    id,
    kind,
    payload,
    detail,
    code,
    clean,
  ) => {
    const socket = webSockets.get(Number(id));
    if (!socket || socket.readyState === WebSocket.CLOSED) return false;
    if (kind === "open") {
      if (socket.readyState !== WebSocket.CONNECTING) return false;
      socket.protocol = String(detail || "");
      socket.readyState = WebSocket.OPEN;
      socket._emit(new Event("open"));
      socket._pump();
    } else if (kind === "text" || kind === "binary") {
      if (socket.readyState !== WebSocket.OPEN) return false;
      const buffer = payload instanceof ArrayBuffer
        ? payload : new Uint8Array(payload).buffer;
      let data;
      if (kind === "text") data = new TextDecoder().decode(buffer);
      else data = socket.binaryType === "arraybuffer"
        ? buffer : new Blob([buffer]);
      socket._emit(new MessageEvent("message", {
        __proto__: null,
        data,
        origin: new URL(socket.url)._origin,
        source: null,
      }));
    } else if (kind === "drain") {
      const item = socket._queue.shift();
      socket._sending = false;
      if (item)
        socket.bufferedAmount = Math.max(
          0, socket.bufferedAmount - item.bytes.byteLength);
      socket._pump();
    } else {
      socket._finish(Number(code), String(detail || ""), !!clean, !clean);
    }
    return true;
  });
})();

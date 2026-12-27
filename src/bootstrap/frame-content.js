/* What the page sees of the frames it may reach and does to them: their
   Location and viewport, and the documents it writes itself. Built when a
   realm makes its first frame window, so one without frames pays nothing
   for it. frames.js passes the realm values it captured before page script
   ran and the frame helpers that stay there. */
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateFrameContent", {
  __proto__: null,
  configurable: true,
  value({
    Proxy, Math, URL, RangeError, DOMException, Symbol,
    queueMicrotask, parseFloat, wrap, location, frameOf, fireLoad, goFrame,
    domShared, mayGrow, reload,
    send, global,
  }) {
    const { defineProperty } = globalThis.__tilefinchEventInterfaces,
      document = global.document,
      contentSize = (handle, side, from, to) => {
        const element = wrap(handle);
        if (!element?.isConnected) return 0;
        const style = global.getComputedStyle(element);
        return Math.max(0, element["client" + side] -
          (parseFloat(style["padding" + from]) || 0) -
          (parseFloat(style["padding" + to]) || 0));
      },
      /* The frame's own viewport, not the one of the page it is in. */
      bindViewport = (scope, handle) => {
        const own = (name, get) => defineProperty(scope, name, {
          __proto__: null,
          configurable: true, enumerable: true, get,
          set(value) {
            defineProperty(scope, name, {
              __proto__: null,
              configurable: true, enumerable: true, writable: true, value });
          },
        });
        own("innerWidth", () => contentSize(handle, "Width", "Left", "Right"));
        own("innerHeight", () => contentSize(handle, "Height", "Top", "Bottom"));
        for (const name of ["scrollX", "scrollY", "pageXOffset", "pageYOffset"])
          own(name, () => 0);
      },
      /* Takes a frame elsewhere for the page around it, whatever the
         origin of what it shows. */
      sendFrame = (handle, value, again) => {
        const element = wrap(handle);
        let url;
        try {
          url = new URL("" + value, document.baseURI).href;
        } catch (_) {
          throw new DOMException("Invalid URL", "SyntaxError");
        }
        if (element?.isConnected && !/^javascript:/i.test(url))
          goFrame(element, url, undefined, undefined, undefined, again);
      },
      /* A frame's Location as the page around it reads and sets it. */
      locationOf = (handle, href) => {
        const at = new URL(href, location.href),
          go = (value) => { sendFrame(handle, value); },
          result = {
            assign: go, replace: go,
            reload() {
              const element = wrap(handle);
              if (/^https?:/.test(at.href)) sendFrame(handle, at.href, true);
              else if (element) reload(element);
            },
            toString: () => at.href,
          };
        for (const key of ["href", "origin", "protocol", "host", "hostname",
          "port", "pathname", "search", "hash"])
          defineProperty(result, key, {
            __proto__: null,
            configurable: true, enumerable: true, get: () => at[key],
            set: key === "origin" ? undefined : key === "href" ? go
              : (value) => {
                const next = new URL(at.href);
                next[key] = value;
                go(next.href);
              },
          });
        return defineProperty(result, Symbol.toStringTag, {
          __proto__: null, configurable: true, value: "Location" });
      },
      /* The Location of a frame of another origin: it can only be sent
         on. */
      foreignLocation = (handle) => {
        const go = (value) => { sendFrame(handle, value); },
          refuse = () => {
            throw new DOMException("Blocked a frame of another origin",
              "SecurityError");
          };
        return new Proxy({ __proto__: null }, {
          get: (target, key) => key === "replace" ? go
            : key === "then" || typeof key === "symbol" ? undefined
            : refuse(),
          set: (target, key, value) =>
            key === "href" ? (go(value), true) : refuse(),
          defineProperty: refuse, deleteProperty: refuse,
        });
      },
      /* A document that runs script goes its own way once it is handed
         over: sending its copy again would run it all once more. */
      runsScript = (markup) => /<script[\s\/>]|\son[a-z]+\s*=/i.test(markup),
      publish = (entry, markup, url, mute) => {
        entry.state.scripted = runsScript(markup);
        entry.state.loadGeneration++;
        return send(entry.handle, url, markup, mute);
      },
      /* Changes to the copy reach the frame together, at most a few times
         a second, and send no load event. */
      mutation = (target) => {
        const doc = target?.ownerDocument;
        if (!doc || doc === document) return;
        const entry = frameOf(doc), state = entry?.state;
        if (!state || state.changed || state.syncing || state.scripted ||
            state.writing) return;
        state.changed = true;
        global.__tilefinchScheduleTask(() => {
          state.changed = false;
          if (frameOf(doc) !== entry || state.scripted || state.writing)
            return;
          const root = doc.documentElement;
          if (!root || !wrap(entry.handle)?.isConnected) return;
          state.pause = 200;
          publish(entry, (doc.compatMode === "CSS1Compat"
            ? "<!doctype html>" : "") + root.outerHTML,
            "" + (state.scope.location?.href || "about:blank"), true);
        }, state.pause);
      },
      /* The copy as the frame's parser would have it after this markup. */
      copyMarkup = (doc, state, markup) => {
        state.syncing = true;
        try {
          const parsed = domShared.parseHTMLString(markup), nodes = [];
          for (let at = parsed.firstChild; at; at = at.nextSibling)
            nodes[nodes.length] = at;
          doc.replaceChildren();
          doc.append(...nodes);
        } finally {
          state.syncing = false;
        }
      },
      open = (doc, entry) => {
        const event = global.event;
        entry.state.writing = {
          text: "", copies: 0, sent: true,
          /* Written while its own load event is handled, the frame sends
             no other: a handler that writes would never end. */
          mute: event?.type === "load" && event.target === wrap(entry.handle),
        };
        copyMarkup(doc, entry.state, "");
      },
      sendWritten = (doc, entry, writing, mute) => {
        if (writing.sent) return false;
        writing.sent = true;
        if (writing.copies > 8) copyMarkup(doc, entry.state, writing.text);
        /* An opened document takes the address of the one that opened it. */
        return publish(entry, writing.text, location.href, mute);
      },
      write = (doc, entry, text) => {
        if (!entry.state.writing) open(doc, entry);
        const writing = entry.state.writing;
        if (!mayGrow((writing.text.length + text.length) >> 5))
          throw new RangeError(
            "document.write input exceeds the page's memory");
        writing.text += text;
        if (writing.copies++ < 8) copyMarkup(doc, entry.state, writing.text);
        if (writing.sent) {
          writing.sent = false;
          queueMicrotask(() => { sendWritten(doc, entry, writing, true); });
        }
      },
      close = (doc, entry) => {
        const writing = entry.state.writing;
        entry.state.writing = null;
        if (writing && !sendWritten(doc, entry, writing, writing.mute) &&
            !writing.mute)
          fireLoad(wrap(entry.handle), entry.state);
      };
    return { bindViewport, sendFrame, locationOf, foreignLocation,
      runsScript, mutation, open, write, close };
  },
});

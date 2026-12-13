/* Navigation for the active document. History owns the bounded list and
   actual cursor. A wrapper is created only when an entry is exposed; no
   second stack, URL lookup table or duplicate copy of history.state. */
(() => {
  const {claimHooks, EventTarget, Event, DOMException, TypeError, AbortController,
    abortController, controllerSignal, URL, defineProperty, Promise, promiseThen,
    apply} = __tilefinchRealmGlobal.__tilefinchEventInterfaces;
  claimHooks()("__tilefinchNavigationFactory", ({
    current, snapshots, copyState, writeHistory, goHistory, requestNavigation,
    notifyHash, browserDispatch, trustedEvent, newEvent, getBaseURL,
    eventHandlerAttribute, indexOf, slice, webString, opaque, scroll, navAttribute, asciiLower,
  }) => {
    const token = {}, invalid = () =>
      new DOMException("History entry unavailable", "InvalidStateError"),
      aborted = () => new DOMException("Navigation aborted", "AbortError"),
      brand = key => { if (key !== token) throw new TypeError("Illegal constructor"); },
      itemAt = position => {
        const item = snapshots[position & 63];
        return item?.position === (position >>> 0) ? item : null;
      },
      first = () => {
        let pos = current().position;
        for (let i = 1; i < 64 && itemAt(pos - 1); i++) pos--;
        return pos;
      },
      index = item => itemAt(item.position) === item ? (item.position - first()) | 0 : -1;
    let serial = 0, active = null, transition = null;
    const entry = item => {
      if (!item.entry) {
        item.id = "i" + ++serial;
        item.key ??= "k" + serial;
        item.entry = new NavigationHistoryEntry(token, item);
      }
      return item.entry;
    };
    class NavigationHistoryEntry extends EventTarget {
      #item;
      constructor(key, item) {
        super();
        brand(key);
        this.#item = item;
      }
      get url() { return this.#item.url; }
      get key() { return this.#item.key; }
      get id() { return this.#item.id; }
      get index() { return index(this.#item); }
      get sameDocument() { return true; }
      getState() { return copyState(this.#item.state); }
    }
    class NavigationDestination {
      #data;
      constructor(key, data) {
        brand(key);
        this.#data = data;
      }
      get url() { return this.#data.url; }
      get key() { return this.#data.key; }
      get id() { return this.#data.id; }
      get index() { return this.#data.index; }
      get sameDocument() { return this.#data.same; }
      getState() { return copyState(this.#data.state); }
    }
    class NavigationCurrentEntryChangeEvent extends Event {
      #from;
      #type;
      constructor(type, init) {
        super(type, init);
        if (!(init?.from instanceof NavigationHistoryEntry)) throw new TypeError("Missing entry");
        this.#from = init.from;
        this.#type = init.navigationType ?? null;
      }
      get from() { return this.#from; }
      get navigationType() { return this.#type; }
    }
    class NavigateEvent extends Event {
      #data;
      constructor(type, init) {
        super(type, init);
        if (!(init?.destination instanceof NavigationDestination) || !init.signal)
          throw new TypeError("Missing destination or signal");
        this.#data = init;
      }
      get navigationType() { return this.#data.navigationType; }
      get destination() { return this.#data.destination; }
      get canIntercept() { return !!this.#data.canIntercept; }
      get userInitiated() { return !!this.#data.userInitiated; }
      get hashChange() { return !!this.#data.hashChange; }
      get signal() { return this.#data.signal; }
      get info() { return this.#data.info; }
      get formData() { return null; }
      get downloadRequest() { return null; }
      get sourceElement() { return this.#data.sourceElement ?? null; }
      get hasUAVisualTransition() { return false; }
      intercept(options = {}) {
        const handler = options?.handler, manual = options?.scroll === "manual";
        if (handler !== undefined && typeof handler !== "function")
          throw new TypeError("Expected a navigation handler");
        if (active?.event !== this || !active.dispatching || this.defaultPrevented)
          throw invalid();
        if (!this.#data.canIntercept)
          throw new DOMException("Cannot intercept", "SecurityError");
        if (manual) active.manual = true;
        const handlers = active.handlers ??= {__proto__:null, count:0};
        if (handlers.count >= 64)
          throw new DOMException("Too many navigation handlers", "QuotaExceededError");
        if (handler) handlers[handlers.count++] = handler;
      }
    }

    // Never expose the resolvers or use page-writable result fields
    // internally. Both promises are handled even when an app awaits only one.
    function tracker(info) {
      const result = {__proto__:null, info};
      result.committed = new Promise((resolve, reject) => {
        result.commit = resolve;
        result.reject = reject;
      });
      result.finished = new Promise((resolve, reject) => {
        result.finish = resolve;
        result.fail = reject;
      });
      promiseThen(result.committed, undefined, () => {});
      promiseThen(result.finished, undefined, () => {});
      return result;
    }
    const resultOf = t => ({committed:t.committed, finished:t.finished}),
      reject = (t, error) => {
        t?.reject(error);
        t?.fail(error);
      },
      emit = (target, event) => browserDispatch(target, trustedEvent(event)),
      changed = (from, navigationType) => emit(navigation,
        new NavigationCurrentEntryChangeEvent("currententrychange",
          {__proto__:null, from, navigationType})),
      fail = (op, error) => {
        if (op !== active) return;
        active = transition = null;
        reject(op.tracker, error);
        abortController(op.controller, error);
        emit(navigation, newEvent("navigateerror", {error}, "ErrorEvent"));
      },
      succeed = op => {
        if (op !== active) return;
        active = transition = null;
        emit(navigation, newEvent("navigatesuccess"));
        op.tracker?.finish(op.committed);
      },
      hashless = url => {
        const at = indexOf(url, "#");
        return at < 0 ? url : slice(url, 0, at);
      };
    function begin(type, url, state, t, item, kind, sourceElement = null, previous = current().url) {
      if (kind === "history" && (opaque() ||
          new URL(url)._origin !== new URL(previous)._origin))
        throw new DOMException("Cannot update history", "SecurityError");
      if (active) {
        fail(active, aborted());
        // An abort handler may already have started another navigation.
        if (active) { reject(t, aborted()); return null; }
      }
      const native = kind === "native",
        sameURL = hashless(url) === hashless(previous),
        same = (kind !== "request" && kind !== "link") ||
          (type !== "reload" && sameURL && indexOf(url,"#") >= 0),
        canIntercept = !native && !opaque() &&
          (same || new URL(url)._origin === new URL(previous)._origin),
        controller = new AbortController();
      // User and Location fragment changes carry over Navigation state,
      // unlike navigate({state}), which always supplies its own snapshot.
      if (same && !t && type !== "traverse" && kind !== "history")
        state = current().state;
      if (item) entry(item);
      const destination = new NavigationDestination(token, {
        url, state, same, key:item?.key ?? "", id:item?.id ?? "", index:item ? index(item) : -1,
      });
      const event = new NavigateEvent("navigate", {
        __proto__:null, navigationType:type, destination, signal:controllerSignal(controller),
        cancelable:!native, canIntercept, userInitiated:native || kind === "link", info:t?.info,
        sourceElement,
        hashChange:kind !== "history" && sameURL && previous !== url,
      });
      const op = active = {__proto__:null, type, url, state, controller, event,
        same, tracker:t, dispatching:true};
      let allowed;
      try { allowed = emit(navigation, event); }
      finally { op.dispatching = false; }
      if (active !== op) return null;
      if (!allowed) { fail(op, aborted()); return null; }
      if (op.handlers) {
        op.tracker ??= tracker();
        transition = {navigationType:type, from:entry(current()), ...resultOf(op.tracker)};
      }
      return op;
    }
    function commit(op, from, type, disposed) {
      const to = current(), oldEntry = entry(from);
      if (!op && type === "push" && active?.link && active.url === to.url)
        op = active; // The controller has committed the accepted fragment.
      if (!op) {
        // The device's own Back/Forward and fragment callbacks are advisory:
        // native history has already moved. Never claim they are cancelable.
        if (type !== "traverse") to.state = from.state;
        op = begin(type, to.url, to.state, null, type === "traverse" ? to : null,
          "native", null, from.url);
        if (!op || to !== current()) return;
      }
      if (type === "replace") to.key = from.key;
      if (type !== "traverse") to.state = op.state;
      op.committed = entry(to);
      op.tracker?.commit(op.committed);
      changed(oldEntry, type);
      if (disposed) for (let i = 0; i < disposed.count; i++) {
        const item = disposed[i];
        item.data = null; // A retained wrapper cannot reach legacy state.
        if (item.entry) emit(item.entry, newEvent("dispose"));
      }
      if (op !== active) return;
      const handlers = op.handlers;
      if (!handlers) { succeed(op); return; }
      let remaining = handlers.count || 1;
      const done = () => { if (!--remaining) succeed(op); };
      for (let i = 0; i < (handlers.count || 1); i++) {
        const action = new Promise(resolve => resolve(
          handlers[i] && apply(handlers[i], undefined, [])));
        promiseThen(promiseThen(action), done, error => fail(op, error));
      }
    }
    function request(type, url, state, t, sourceElement = null, user = false) {
      const previous = current(), op = begin(type, url, state, t, null,
        user ? "link" : "request", sourceElement);
      if (!op) return;
      try {
        if (user && !op.handlers) {
          op.link = true;
          return true; // Let native activation handle the default exactly once.
        }
        if (!op.same && !op.handlers) {
          // A cross-document navigation cannot commit in this realm.
          requestNavigation(url, type !== "push");
          return;
        }
        if (type === "reload") {
          // Intercepted reload preserves the current entry.
          commit(op, previous, type);
          return;
        }
        writeHistory(null, url, type === "push", false, op);
        if (op.same && current().entry === op.committed) {
          if (!op.manual) scroll(slice(url, indexOf(url,"#") + 1));
          notifyHash(previous.url, url);
        }
      } catch (error) {
        fail(op, error);
        if (!t) throw error;
      }
    }
    function link(target, user) {
      // No alternate target, download, or non-HTTP scheme is routed here.
      for (let i = 0; target && i < 64; i++, target = target.parentElement) {
        if (target.localName !== "a" && target.localName !== "area") continue;
        const href = navAttribute(target, "href"), where = navAttribute(target, "target");
        if (href === null || navAttribute(target, "download") !== null ||
            (where && asciiLower(where) !== "_self") || !target.isConnected) return true;
        let url;
        try { url = new URL(href, getBaseURL())._href; } catch (_) { return true; }
        if (indexOf(url,"http://") !== 0 && indexOf(url,"https://") !== 0) return true;
        return request("push", url, undefined, null, target, user) === true;
      }
      return true;
    }
    const alreadyCurrent = t => {
      const now = entry(current());
      t.commit(now);
      t.finish(now);
    };
    function traverse(item, options) {
      const t = tracker(options?.info);
      if (!item || opaque()) reject(t, invalid());
      else if (item === current()) alreadyCurrent(t);
      else {
        t.item = item;
        goHistory(item.position - current().position, t);
      }
      return resultOf(t);
    }
    class Navigation extends EventTarget {
      constructor(key) { super(); brand(key); }
      get currentEntry() { return opaque() ? null : entry(current()); }
      get canGoBack() { return !opaque() && !!itemAt(current().position - 1); }
      get canGoForward() { return !opaque() && !!itemAt(current().position + 1); }
      get transition() { return transition; }
      get activation() { return null; }
      entries() {
        const list = [];
        if (opaque()) return list;
        const start = first();
        for (let i = 0; i < 64; i++) {
          const item = itemAt(start + i);
          if (!item) break;
          defineProperty(list, i, {__proto__:null, value:entry(item),
            writable:true, enumerable:true, configurable:true});
        }
        return list;
      }
      updateCurrentEntry(options) {
        if (opaque()) throw invalid();
        const state = options?.state;
        if (state === undefined) throw new TypeError("Missing state");
        const copy = copyState(state), item = current();
        item.state = copy;
        changed(entry(item), null);
      }
      navigate(url, options = {}) {
        if (!arguments.length) throw new TypeError("Missing URL");
        url = webString(url);
        let mode = options?.history ?? "auto";
        if (mode !== "auto" && mode !== "push" && mode !== "replace")
          throw new TypeError("Invalid navigation history behavior");
        const t = tracker(options?.info);
        try {
          let href;
          try { href = new URL(url, getBaseURL())._href; }
          catch (_) { throw new DOMException("Invalid URL", "SyntaxError"); }
          if (mode === "auto") mode = href === current().url ? "replace" : "push";
          request(mode, href, copyState(options?.state), t);
        } catch (error) { reject(t, error); }
        return resultOf(t);
      }
      reload(options = {}) {
        const t = tracker(options?.info);
        try {
          const state = options?.state;
          request("reload", current().url, state === undefined ? current().state : copyState(state), t);
        } catch (error) { reject(t, error); }
        return resultOf(t);
      }
      back(options = {}) { return traverse(itemAt(current().position - 1), options); }
      forward(options = {}) { return traverse(itemAt(current().position + 1), options); }
      traverseTo(key, options = {}) {
        key = webString(key);
        for (let i = 0; i < 64; i++) {
          const item = snapshots[i];
          if (item?.key === key) return traverse(item, options);
        }
        return traverse(null, options);
      }
    }
    const navigation = new Navigation(token);
    for (const type of ["navigate", "navigatesuccess", "navigateerror", "currententrychange"])
      defineProperty(Navigation.prototype, "on" + type, eventHandlerAttribute(type));
    defineProperty(NavigationHistoryEntry.prototype, "ondispose", eventHandlerAttribute("dispose"));
    return {
      interfaces:{navigation, Navigation, NavigationHistoryEntry, NavigationDestination,
        NavigateEvent, NavigationCurrentEntryChangeEvent},
      beforeHistory:(url,push) => begin(push ? "push" : "replace", url, undefined,
        null, null, "history"),
      beforeTraversal:(url,item,t) => begin("traverse", url, item?.state, t, item, "traverse"),
      location:(href,replace,reload) => request(reload ? "reload" : replace ? "replace" : "push",
        href, undefined, null),
      commit, fail, link, alreadyCurrent, unavailable:t => reject(t, invalid()),
    };
  });
})();

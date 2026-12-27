(() => {
  const Object = __tilefinchObject;
  /* Bound before author code runs: what this module converts, collects
     and throws with stays the realm's own when a page replaces the
     global. */
  const { String, Number, Map, Set, Error, TypeError, RangeError,
    DOMException, Promise: TaskPromise } = globalThis;
  /* WebIDL: postMessage's message argument is required. */
  const requireMessage = (count, owner) => {
    if (!count)
      throw new TypeError(
        `Failed to execute 'postMessage' on '${owner}': 1 argument required, but only 0 present.`);
  };
  /* See dom.js: the timer clock mirror is written on the first pump, which
     is well after hardening.js has taken its snapshot. */
  Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchNow", {
    enumerable: false,
    configurable: false,
    writable: true,
    value: 0,
  });
  const trustedWrap = __tilefinchRealmGlobal.__tilefinchWrap,
    pageVisible = __tilefinchRealmGlobal.__tilefinchPageVisible,
    schedulerNow = __tilefinchRealmGlobal.__tilefinchSchedulerNow,
    samplePerformance = __tilefinchRealmGlobal.__tilefinchPerformanceSample,
    createMessageEvent = __tilefinchRealmGlobal.__tilefinchCreateMessageEvent,
    //#if TEST_PROBES
    /* __tilefinchDiagnosticLookup's (below). */
    diagnosticString = String,
    diagnosticOwnDescriptor = Object.getOwnPropertyDescriptor,
    //#endif
    timerApply = Reflect.apply,
    /* MessagePort's handler attributes register through these, never
       through a page's patched EventTarget.prototype methods. */
    trustedAddListener = Function.call.bind(
      EventTarget.prototype.addEventListener),
    trustedRemoveListener = Function.call.bind(
      EventTarget.prototype.removeEventListener),
    /* The browser's own delivery (input, pointer capture, scroll,
       BroadcastChannel) dispatches with the methods targets inherit before
       author code runs, as in browsers: a page's replacement of
       dispatchEvent sees only its own calls. */
    browserDispatch =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.dispatchBrowser,
    isNode = Function.call.bind(Object.prototype.isPrototypeOf, Node.prototype),
    /* Input focuses, unfocuses and activates with the steps themselves,
       never a page's replacement of focus(), blur() or click(). */
    isElement = Function.call.bind(Object.prototype.isPrototypeOf,
      Element.prototype),
    focusSteps = Element.prototype.focus,
    blurSteps = Element.prototype.blur,
    clickSteps = HTMLElement.prototype.click,
    focusElement = (target) => {
      if (isElement(target)) timerApply(focusSteps, target, []);
    };
  /* Native memory the event loop reads every turn instead of calling into
     JS (ScriptRuntime.host_state; slot order is ScriptHostStateSlot). */
  const hostState = __tilefinchRealmGlobal.__tilefinchHostChannel.state,
    HOST_TIMERS = 0,
    HOST_EARLIEST_DUE = 1,
    HOST_NOW = 2,
    HOST_SAMPLED_CLOCK = 3,
    HOST_SCROLL_PENDING = 4,
    HOST_EARLIEST_KIND = 5,
    HOST_EARLIEST_TASK_DUE = 6,
    HOST_TIMER_EXCEPTIONS = 7;
  /* 8 and 9 carry the document's focus: compat.js markFocus. */
  /* ScriptHostTimerKind: the native loop tells frame callbacks, which run
     at a rendering opportunity, from tasks, which run once due. */
  const TIMER_KIND_CODES = Object.freeze({
    __proto__: null,
    "animation-frame": 1,
    "render-observer": 2,
    "render-fixup": 3,
    timeout: 4,
    interval: 5,
    message: 6,
    "platform-task": 7,
    idle: 8,
  });
  //#if TEST_PROBES
  /* Lab capability traces decode generated functions by name; host and
     validation realms only. */
  if (__tilefinchRealmGlobal.__tilefinchTestProbes)
    Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchDiagnosticLookup", {
      enumerable: false,
      configurable: false,
      writable: false,
      value(name) {
        const descriptor = diagnosticOwnDescriptor(
          __tilefinchRealmGlobal,
          diagnosticString(name),
        );
        if (!descriptor || typeof descriptor.value !== "function")
          throw new ReferenceError("diagnostic function is not a global export");
        return descriptor.value;
      },
    });
  //#endif
  const initialSchedulerSample = Number(schedulerNow()),
    usesSampledClock = Number.isFinite(initialSchedulerSample) &&
      initialSchedulerSample >= 0;
  let now = usesSampledClock ? initialSchedulerSample : 0,
    nextId = 1,
    lastCallbackAt = -1,
    activeTimer = null,
    activeCancelAttempts = 0,
    activeCancelHits = 0,
    timeoutCallbacks = 0,
    intervalCallbacks = 0;
  const timers = [];
  /* The wheel's size and head after every change to `timers`: the native
     loop skips the timer pump when nothing is due. */
  const publishTimers = () => {
    hostState[HOST_TIMERS] = timers.length;
    hostState[HOST_EARLIEST_DUE] = timers.length ? timers[0].due : Infinity;
    hostState[HOST_EARLIEST_KIND] = timers.length
      ? TIMER_KIND_CODES[timers[0].kind] || 9 : 0;
    /* Sorted by due time: the first timer that is not a frame callback is
       the earliest task. Frame callbacks at the head are few. */
    let taskDue = Infinity;
    for (let i = 0; i < timers.length; i++) {
      const code = TIMER_KIND_CODES[timers[i].kind] || 9;
      if (code > 3) {
        taskDue = timers[i].due;
        break;
      }
    }
    hostState[HOST_EARLIEST_TASK_DUE] = taskDue;
  };
  hostState[HOST_NOW] = now;
  hostState[HOST_SAMPLED_CLOCK] = usesSampledClock ? 1 : 0;
  publishTimers();
  /* A page can wait on a timer for each of its parts; a refused one is
     silent, and whatever waits for it never ends. */
  const limit = 256, pooled = 128,
    /* Browser-owned clocks that each keep at most one timer pending (the CSS
       transition event clock, the property-effect frame, the CSS animation
       event clock, the motion scan's next chunk, the wait for a first
       stylesheet, the PBKDF2 slice task and IndexedDB's task queue) are not
       refused, so a page that fills the table cannot strand one. */
    full = (reserved) => timers.length >= limit && !reserved
      && (timers.length >= 16384 || !__tilefinchMayGrow(timers.length));
  /* The frame loop registers an animation-frame timer every presented frame.
     Reusing retired records and one shared empty argument list keeps the
     steady game loop free of per-frame allocations, which would otherwise
     pace QuickJS's full collections onto gameplay frames. */
  const EMPTY_TIMER_ARGS = Object.freeze([]);
  const timerPool = [];
  let retryMessageDrains = () => {};
  /* Browser-owned groups retain their own bounded pending state. A
     refused timer is not a queued task: retry only when a slot is retired,
     without creating another queue or enlarging the timer table. */
  let retryingCapacity = false;
  const retryTimerCapacity = () => {
    if (retryingCapacity) return;
    retryingCapacity = true;
    try {
      retryMessageDrains();
      if (deferredTraversal || deferredScroll || deferredEnds) retryNavigationTasks();
      const ready = __tilefinchTimerCapacity[4];
      __tilefinchTimerCapacity[4] = 0;
      for (let slot = 0; slot < 5; slot++)
        if ((ready & (1 << slot)) && __tilefinchTimerCapacity[slot === 4 ? 5 : slot]) try {
          __tilefinchTimerCapacity[slot === 4 ? 5 : slot]();
        } catch (error) {
          __tilefinchReportUncaught(error, "deferred browser task");
        }
    } finally { retryingCapacity = false; }
  };
  /* HTML timer delays use Web IDL `long` conversion before negative values
     are clamped. JavaScript's ToInt32 operator is the same modulo-2^32,
     truncate-toward-zero conversion and evaluates an author coercion once. */
  const normalizeTimerDelay = (value) => {
    const signed = Number(value) >> 0;
    return signed > 0 ? signed : 0;
  };
  __tilefinchRealmGlobal.__tilefinchNormalizeTimerDelay = normalizeTimerDelay;
  const currentSchedulerTime = () => {
    if (usesSampledClock) {
      const sampled = Number(schedulerNow());
      if (Number.isFinite(sampled) && sampled >= now) now = sampled;
    }
    return now;
  };
  //#if TEST_PROBES
  /* The census exists in test-probe realms only (dom.js). */
  if (__tilefinchRealmGlobal.__tilefinchRootCensus)
    Object.defineProperty(__tilefinchRealmGlobal.__tilefinchRootCensus, "timers", {
      get: () => timers.length,
    });
  //#endif
  function schedule(callback, delay, repeat, args, kind = "timeout",
                    reserved = false, owner = 0) {
    if (typeof callback !== "function" || full(reserved)) return 0;
    const id = nextId++;
    const timerAlgorithm = kind === "timeout" || kind === "interval",
      parentNesting = timerAlgorithm && activeTimer?.nesting > 0
        ? activeTimer.nesting : 0,
      nesting = timerAlgorithm ? parentNesting + 1 : 0,
      requestedSpan = timerAlgorithm ? normalizeTimerDelay(delay)
        : Math.max(0, Math.min(0xffffffff, Number(delay) || 0)),
      span = timerAlgorithm && parentNesting > 5
        ? Math.max(4, requestedSpan) : requestedSpan,
      registeredAt = currentSchedulerTime();
    /* Delay coercion can run author code that fills the table. Recheck after
       it returns rather than publishing a record beyond the bounded wheel. */
    if (full(reserved)) return 0;
    const timer = timerPool.pop();
    if (timer) {
      timer.id = id;
      timer.callback = callback;
      timer.due = registeredAt + span;
      timer.span = span;
      timer.repeat = repeat;
      timer.args = args;
      timer.kind = kind;
      timer.owner = owner;
      timer.nesting = nesting;
      timer.requestedSpan = requestedSpan;
      insertTimer(timer);
    } else {
      insertTimer({
        id, callback, due: registeredAt + span, span, repeat, args, kind,
        owner, nesting, requestedSpan,
      });
    }
    return id;
  }
  function releaseTimer(timer) {
    timer.callback = null;
    timer.args = EMPTY_TIMER_ARGS;
    timer.owner = 0;
    if (timerPool.length < pooled) timerPool.push(timer);
  }
  /* 0 is private teardown; 1/2/3 identify Window timers/frames/idle. A Worker's
     existing timer set is its opaque author-timer owner token. Nesting > 0
     already identifies HTML timer algorithms, so ownership replaces the old
     redundant boolean rather than growing every pooled timer record. */
  function clear(id, owner = 0) {
    const numericId = Number(id);
    if (activeTimer && activeTimer.id === numericId
        && (!owner || activeTimer.owner === owner)) {
      activeCancelAttempts++;
      if (activeTimer.repeat) {
        activeTimer.repeat = false;
        activeCancelHits++;
      }
      return true;
    }
    /* From both ends: a page that clears many goes through them in order. */
    let at = timers.length, low = -1;
    while (at-- > 0 && timers[at].id !== numericId)
      if (++low >= at) at = 0;
      else if (timers[low].id === numericId) { at = low; break; }
    if (at >= 0 && (!owner || timers[at].owner === owner)) {
      releaseTimer(timers.splice(at, 1)[0]);
      publishTimers();
      retryTimerCapacity();
      return true;
    }
    return false;
  }
  const timerPriority = (timer) =>
    timer.kind === "animation-frame"
      ? 0
      : timer.kind === "render-observer"
        ? 1
        : timer.kind === "render-fixup"
          ? 2
          : 3;
  const timerOrder = (a, b) =>
    a.due - b.due || timerPriority(a) - timerPriority(b) || a.id - b.id;
  /* `timers` stays in timerOrder: every insertion lands at its sorted
     place and removals preserve order, so the pump never re-sorts. */
  function insertTimer(timer) {
    let low = 0, high = timers.length;
    while (low < high) {
      const middle = (low + high) >>> 1;
      if (timerOrder(timers[middle], timer) <= 0) low = middle + 1;
      else high = middle;
    }
    timers.splice(low, 0, timer);
    publishTimers();
  }
  let frameKey = NaN, frameTimestamp = 0;
  function invokeTimer() {
    /* Detach before calling so author callbacks never observe the reusable
       timer record as `this`. */
    const callback = this.callback;
    try {
      lastCallbackAt = now;
      if (this.kind === "interval") intervalCallbacks++;
      else timeoutCallbacks++;
      /* Animation timestamps describe the frame that is actually being
         serviced. A late browser tick therefore skips time instead of
         replaying a backlog of synthetic 16 ms frames. Visual timers
         remain queued while the owning document is hidden. */
      if (this.kind === "animation-frame") {
        /* The owner can cap elapsed ticks or pause the wheel. Public rAF
           timestamps must still share performance.now()'s time origin.
           Only sample once per frame, including in deterministic replay;
           internal animations keep using their scheduler deadlines. */
        if (this.owner === 2) {
          if (frameKey !== hostState[HOST_NOW]) {
            frameTimestamp = samplePerformance(8);
            frameKey = hostState[HOST_NOW];
          }
          callback(frameTimestamp);
        } else callback(now);
      }
      /* HTML timers invoke callable handlers with the owning Window as their
         callback this-value.  A plain call only happens to work for sloppy
         functions; strict functions observe undefined and real-world state
         machines use that distinction.  Keep animation-frame's existing
         callback contract separate. */
      else timerApply(callback, __tilefinchRealmGlobal, this.args);
    } catch (error) {
      hostState[HOST_TIMER_EXCEPTIONS]++;
      __tilefinchReportUncaught(error, "timer callback");
    }
  }
  const scheduleTimeout = (callback, delay, ...args) =>
      schedule(callback, delay, false, args, "timeout"),
    scheduleInterval = (callback, delay, ...args) =>
      schedule(callback, delay, true, args, "interval");
  /* Lazy platform groups can be installed after page code has replaced the
     public timer names. Keep the browser-owned scheduler capabilities under
     hardening-protected names so Worker/FileReader lifetime cleanup cannot be
     redirected through author code. */
  __tilefinchRealmGlobal.__tilefinchScheduleTimeout = scheduleTimeout;
  __tilefinchRealmGlobal.__tilefinchScheduleInterval = scheduleInterval;
  __tilefinchRealmGlobal.__tilefinchScheduleTask = (callback, delay = 0) =>
    schedule(callback, delay, false, EMPTY_TIMER_ARGS, "platform-task");
  /* Use the existing bounded timer wheel. Priorities occupy private owner
     codes 4..9, so Window.clearTimeout cannot cancel a pending promise. */
  let taskScheduler;
  Object.defineProperty(__tilefinchRealmGlobal, "scheduler", {
    configurable: true, enumerable: true,
    get() {
      if (taskScheduler) return taskScheduler;
      const post = (callback, options, continuation) => new TaskPromise((resolve, reject) => {
        if (typeof callback !== "function") throw new TypeError("Task callback required");
        const signal = options?.signal, requested = options?.priority,
          priority = requested === undefined ? "user-visible" : String(requested),
          rank = priority === "user-blocking" ? 4 : priority === "user-visible" ? 6 :
            priority === "background" ? 8 : 0,
          delay = Number(options?.delay ?? 0);
        if (!rank || !Number.isFinite(delay) || delay < 0 || delay > 0xffffffff)
          throw new TypeError("Invalid task options");
        const owner = continuation ? (activeTimer?.kind === "posted-task"
          ? activeTimer.owner & ~1 : 6) : rank + 1;
        let id = 0;
        const abort = () => {
          if (id) clear(id, owner);
          reject(signal.reason);
        };
        if (signal !== undefined &&
            !__tilefinchRealmGlobal.__tilefinchAddAbortAlgorithm(signal, abort))
          return abort();
        const detach = () => {
          if (signal !== undefined)
            __tilefinchRealmGlobal.__tilefinchRemoveAbortAlgorithm(signal, abort);
        };
        try {
          id = schedule(() => {
            detach();
            try { resolve(callback()); } catch (error) { reject(error); }
          }, delay, false, EMPTY_TIMER_ARGS, "posted-task", false, owner);
          if (!id) throw new DOMException("Task limit reached", "QuotaExceededError");
        } finally { if (!id) detach(); }
      });
      return taskScheduler = {
        postTask(callback, options = undefined) { return post(callback, options, false); },
        yield() { return post(() => undefined, undefined, true); },
      };
    },
  });
  __tilefinchRealmGlobal.__tilefinchScheduleOwnedTimer =
    (owner, callback, delay, repeat) => schedule(
      callback, delay, repeat, EMPTY_TIMER_ARGS, repeat ? "interval" : "timeout", false, owner);
  __tilefinchRealmGlobal.__tilefinchScheduleFrame = (callback) =>
    schedule(callback, 16, false, EMPTY_TIMER_ARGS, "animation-frame");
  __tilefinchRealmGlobal.__tilefinchSchedulerTime = currentSchedulerTime;
  /* The slots above the page's timer quota, and the cancel that reaches
     them, are the browser's alone: they go in dom.js's private share, never
     on the global, so a page cannot fill them and stall the clocks that
     need one (PBKDF2 slices, CSS transitions, motion lifecycles). */
  const domShared = __tilefinchRealmGlobal.__tilefinchDomShared;
  /* A saturated author wheel must not silently discard Back or the
     final scroll notification. Keep only refused work, not extra timers.
     A free slot queues the callback; clearTimeout never runs it inline. */
  let deferredTraversal, deferredScroll, deferredEnds = 0, ends;
  // The DOM already coalesces every element into one pending drain.
  // Losing its wakeup would also strand every subsequent scroll.
  domShared.scheduleElementScroll = drain => {
    if (!schedule(drain, 0, false, EMPTY_TIMER_ARGS, "platform-task"))
      deferredScroll = drain;
  };
  domShared.scheduleTraversal = callback => {
    if (!deferredTraversal &&
        schedule(callback, 0, false, EMPTY_TIMER_ARGS, "platform-task")) return true;
    const queue = deferredTraversal ||= {__proto__:null, head:0, count:0};
    if (queue.count >= 64) return false;
    queue[(queue.head + queue.count++) % 64] = callback;
    return true;
  };
  function retryNavigationTasks() {
    if (deferredScroll &&
        schedule(deferredScroll, 0, false, EMPTY_TIMER_ARGS, "platform-task"))
      deferredScroll = null;
    const queue = deferredTraversal;
    while (queue?.count && !full()) {
      if (!schedule(queue[queue.head], 0, false, EMPTY_TIMER_ARGS, "platform-task")) return;
      delete queue[queue.head];
      queue.head = (queue.head + 1) % 64;
      if (!--queue.count) deferredTraversal = null;
    }
    if (deferredEnds && !full()) {
      for (const end of ends.values()) {
        if (full() || !deferredEnds) break;
        if (end.id) continue;
        end.id = schedule(end.fire, end.due - currentSchedulerTime(), false,
                          EMPTY_TIMER_ARGS, "platform-task");
        if (end.id) deferredEnds--;
      }
    }
  }
  domShared.cancelTimer = clear;
  domShared.listen = trustedAddListener;
  domShared.scheduleReservedTask = (callback, delay) =>
    schedule(callback, delay, false, EMPTY_TIMER_ARGS, "platform-task", true);
  domShared.scheduleReservedFrame = (callback) =>
    schedule(callback, 16, false, EMPTY_TIMER_ARGS, "animation-frame", true);
  //#if TEST_PROBES
  /* Host and validation realms only: tests fill the reserved slots with it. */
  if (__tilefinchRealmGlobal.__tilefinchTestProbes)
    __tilefinchRealmGlobal.__tilefinchTestDomShared = domShared;
  //#endif
  /* The public timer functions are distinct objects whose name and length
     match WebIDL (the optional timeout/handle arguments do not count), as
     page scripts and fingerprinting probes read both. */
  const setTimeout = (handler, timeout = 0, ...args) =>
      schedule(handler, timeout, false, args, "timeout", false, 1),
    setInterval = (handler, timeout = 0, ...args) =>
      schedule(handler, timeout, true, args, "interval", false, 1),
    clearTimeout = (id = 0) => { clear(id, 1); },
    clearInterval = (id = 0) => { clear(id, 1); },
    requestAnimationFrame = (callback) => {
      if (typeof callback !== "function")
        throw new TypeError("callback must be a function");
      /* The dispatcher invokes animation-frame callbacks with exactly one
         timestamp argument, so the author callback needs no adapter. */
      return schedule(callback, 16, false, EMPTY_TIMER_ARGS, "animation-frame", false, 2);
    },
    cancelAnimationFrame = (handle) => { clear(handle, 2); };
  __tilefinchRealmGlobal.setTimeout = setTimeout;
  __tilefinchRealmGlobal.setInterval = setInterval;
  __tilefinchRealmGlobal.clearTimeout = clearTimeout;
  __tilefinchRealmGlobal.clearInterval = clearInterval;
  __tilefinchRealmGlobal.requestAnimationFrame = requestAnimationFrame;
  __tilefinchRealmGlobal.cancelAnimationFrame = cancelAnimationFrame;
  __tilefinchRealmGlobal.__tilefinchScheduleRenderObserver = (callback) =>
    schedule(callback, 16, false, EMPTY_TIMER_ARGS, "render-observer");
  __tilefinchRealmGlobal.__tilefinchScheduleRenderFixup = (callback) =>
    schedule(callback, 16, false, EMPTY_TIMER_ARGS, "render-fixup");
  {
    const token = {},
      portStates = new WeakMap(),
      portGet = Function.call.bind(WeakMap.prototype.get),
      portSet = Function.call.bind(WeakMap.prototype.set),
      portState = (port) => {
        const state = portGet(portStates, port);
        if (!state) throw new TypeError("Illegal invocation");
        return state;
      },
      channelLimit = 64,
      messageQueueLimit = 256,
      blockedDrains = new Set();
    let channelCount = 0;
    const scheduleEndpointDrain = (endpoint) => {
      if (endpoint.drainPending || endpoint.deliveryInProgress ||
          endpoint.queue.length === 0) return true;
      const receiver = endpoint.receiver,
        receiverState = receiver ? portGet(portStates, receiver) : null;
      if (!receiverState || receiverState.closed || !receiverState.started) {
        blockedDrains.delete(endpoint);
        return true;
      }
      const id = schedule(() => {
        endpoint.drainPending = false;
        const current = endpoint.receiver,
          currentState = current ? portGet(portStates, current) : null;
        if (!currentState || currentState.closed || !currentState.started) return;
        const item = endpoint.queue.shift();
        if (!item) return;
        endpoint.deliveryInProgress = true;
        portSteps.deliver.call(current, item.data, item.ports, () => {
          endpoint.deliveryInProgress = false;
          if (endpoint.queue.length) scheduleEndpointDrain(endpoint);
        });
      }, 0, false, EMPTY_TIMER_ARGS, "message");
      if (!id) {
        blockedDrains.add(endpoint);
        return false;
      }
      endpoint.drainPending = true;
      blockedDrains.delete(endpoint);
      return true;
    };
    /* After every retired timer: no page-patchable Set iterator. */
    const drainsForEach = Function.call.bind(Set.prototype.forEach);
    retryMessageDrains = () => {
      let blocked = false;
      drainsForEach(blockedDrains, (endpoint) => {
        if (!blocked && !scheduleEndpointDrain(endpoint)) blocked = true;
      });
    };
    const portSteps = { __proto__: null };
    class MessagePort extends EventTarget {
      constructor(key, owner, endpoint = null) {
        super();
        if (key !== token) throw new TypeError("Illegal constructor");
        /* Scheduled tasks belong to the transferable endpoint, not to one
           JavaScript wrapper. Transfer redirects the endpoint atomically so
           tasks queued before the move reach the receiving port. */
        const state = {
          owner,
          endpoint: endpoint || {
            receiver: this,
            queue: [],
            drainPending: false,
            deliveryInProgress: false,
          },
          peer: null,
          closed: false,
          transferPending: false,
          started: false,
          onmessage: null,
          onmessageerror: null,
          onmessageListener: null,
          onmessageerrorListener: null,
        };
        state.onmessageListener = (event) =>
          state.onmessage?.call(this, event);
        state.onmessageerrorListener = (event) =>
          state.onmessageerror?.call(this, event);
        portSet(portStates, this, state);
//#if TEST_PROBES
        Object.defineProperty(this, "_closed", {
          configurable: true,
          enumerable: false,
          get() { return state.closed; },
        });
//#endif
      }
      get onmessage() {
        return portState(this).onmessage;
      }
      set onmessage(callback) {
        const state = portState(this),
          next = typeof callback === "function" ? callback : null;
        if (state.onmessage === null && next !== null)
          trustedAddListener(this, "message", state.onmessageListener);
        else if (state.onmessage !== null && next === null)
          trustedRemoveListener(this, "message", state.onmessageListener);
        state.onmessage = next;
        if (state.onmessage) this.start();
      }
      get onmessageerror() {
        return portState(this).onmessageerror;
      }
      set onmessageerror(callback) {
        const state = portState(this),
          next = typeof callback === "function" ? callback : null;
        if (state.onmessageerror === null && next !== null)
          trustedAddListener(
            this, "messageerror", state.onmessageerrorListener);
        else if (state.onmessageerror !== null && next === null)
          trustedRemoveListener(
            this, "messageerror", state.onmessageerrorListener);
        state.onmessageerror = next;
      }
      start() {
        const state = portState(this);
        if (state.closed || state.started) return;
        state.started = true;
        scheduleEndpointDrain(state.endpoint);
      }
      close() {
        const state = portState(this);
        if (state.closed) return;
        state.closed = true;
        if (state.endpoint && state.endpoint.receiver === this) {
          state.endpoint.receiver = null;
          state.endpoint.queue.length = 0;
          blockedDrains.delete(state.endpoint);
        }
        if (state.onmessage !== null)
          trustedRemoveListener(this, "message", state.onmessageListener);
        if (state.onmessageerror !== null)
          trustedRemoveListener(
            this, "messageerror", state.onmessageerrorListener);
        state.onmessage = null;
        state.onmessageerror = null;
        state.owner.closed++;
        if (state.owner.closed === 2) channelCount--;
      }
      _enqueue(data, ports = []) {
        const state = portGet(portStates, this);
        if (!state || state.closed) return;
        const endpoint = state.endpoint;
        if (endpoint.queue.length >= messageQueueLimit
            && !__tilefinchMayGrow(endpoint.queue.length)) return;
        endpoint.queue.push({ data, ports });
        /* A refused scheduler slot leaves the bounded FIFO intact. The timer
           pump retries it once capacity becomes available. */
        scheduleEndpointDrain(endpoint);
      }
      _deliver(data, ports = [], complete = null) {
        const state = portGet(portStates, this);
        if (!state || state.closed || !state.started) {
          if (typeof complete === "function") complete();
          return;
        }
        const event = trusted(createMessageEvent(
          "message", data, "", null, ports));
        __tilefinchRealmGlobal.__tilefinchDispatchEventTargetCheckpointed(
          this, event, complete);
      }
      postMessage(value, transfer = []) {
        const state = portState(this);
        requireMessage(arguments.length, "MessagePort");
        if (state.closed) return;
        const ports = [],
          copied = __tilefinchRealmGlobal.__tilefinchCloneWorkerValue(
            value, __tilefinchRealmGlobal.__tilefinchWorkerCloneIntrinsics.owner,
            transfer, ports),
          target = state.peer,
          targetState = target ? portGet(portStates, target) : null;
        if (targetState && !targetState.closed)
          portSteps.enqueue.call(target, copied, ports);
      }
    }
    class MessageChannel {
      constructor() {
        if (channelCount >= channelLimit
            && !__tilefinchMayGrow(channelCount))
          throw new RangeError("message channel quota exceeded");
        channelCount++;
        const owner = { closed: 0 };
        this.port1 = new MessagePort(token, owner);
        this.port2 = new MessagePort(token, owner);
        portGet(portStates, this.port1).peer = this.port2;
        portGet(portStates, this.port2).peer = this.port1;
      }
    }
    /* Delivery steps are not members of the interface. */
    for (const name of ["enqueue", "deliver"]) {
      portSteps[name] = MessagePort.prototype["_" + name];
      delete MessagePort.prototype["_" + name];
    }
    __tilefinchRealmGlobal.MessagePort = MessagePort;
    __tilefinchRealmGlobal.MessageChannel = MessageChannel;
    /* Structured clone prepares a replacement endpoint first and commits the
       move only after the entire message has cloned successfully. This keeps
       transfer-list failures transactional. */
    Object.defineProperty(__tilefinchRealmGlobal, "__tilefinchPrepareMessagePortTransfer", {
      configurable: false,
      enumerable: false,
      writable: false,
      value(port, targetPrototype) {
        const state = portGet(portStates, port);
        if (!state || state.closed || state.transferPending)
          return null;
        const peer = state.peer,
          endpoint = state.endpoint,
          copy = new MessagePort(token, state.owner, endpoint),
          copyState = portGet(portStates, copy);
        if (targetPrototype && typeof targetPrototype === "object")
          Object.setPrototypeOf(copy, targetPrototype);
        let committed = false;
        return {
          original: port,
          peer,
          copy,
          canCommit() {
            return !committed && !state.closed && state.peer === peer;
          },
          commit() {
            if (!this.canCommit()) return false;
            committed = true;
            state.transferPending = true;
            copyState.peer = peer;
            /* Transfer creates a new receiving port whose message queue is
               disabled until onmessage is assigned or start() is called. */
            copyState.started = false;
            endpoint.receiver = copy;
            const peerState = peer ? portGet(portStates, peer) : null;
            if (peerState && peerState.peer === port) peerState.peer = copy;
            state.peer = null;
            state.endpoint = null;
            state.closed = true;
            if (state.onmessage !== null)
              trustedRemoveListener(
                port, "message", state.onmessageListener);
            if (state.onmessageerror !== null)
              trustedRemoveListener(
                port, "messageerror", state.onmessageerrorListener);
            state.onmessage = null;
            state.onmessageerror = null;
            return true;
          },
        };
      },
    });
  }
  {
    /* Delivery reads no page-patchable collection method or global. */
    const channels = new Map(),
      bcStates = new WeakMap(),
      bcGet = Function.call.bind(WeakMap.prototype.get),
      bcSet = Function.call.bind(WeakMap.prototype.set),
      bcState = (channel) => {
        const state = bcGet(bcStates, channel);
        if (!state) throw new TypeError("Illegal invocation");
        return state;
      },
      cloneMessage = structuredClone,
      channelGet = Function.call.bind(Map.prototype.get),
      channelSet = Function.call.bind(Map.prototype.set),
      channelDelete = Function.call.bind(Map.prototype.delete),
      groupAdd = Function.call.bind(Set.prototype.add),
      groupDelete = Function.call.bind(Set.prototype.delete),
      groupForEach = Function.call.bind(Set.prototype.forEach),
      groupSize = Function.call.bind(
        Object.getOwnPropertyDescriptor(Set.prototype, "size").get),
      channelLimit = 32,
      nameLimit = 256;
    let channelCount = 0;
    class BroadcastChannel extends EventTarget {
      constructor(name) {
        super();
        if (arguments.length === 0)
          throw new TypeError("Broadcast channel name required");
        name = String(name);
        if (name.length > nameLimit)
          throw new DOMException(
            "Broadcast channel name exceeds bounded length",
            "QuotaExceededError",
          );
        if (channelCount >= channelLimit
            && !__tilefinchMayGrow(channelCount))
          throw new DOMException(
            "Broadcast channel limit reached",
            "QuotaExceededError",
          );
        bcSet(bcStates, this, { name, closed: false });
        this.onmessage = null;
        this.onmessageerror = null;
        let group = channelGet(channels, name);
        if (!group) {
          group = new Set();
          channelSet(channels, name, group);
        }
        groupAdd(group, this);
        channelCount++;
      }
      get name() {
        return bcState(this).name;
      }
      postMessage(value) {
        const state = bcState(this);
        requireMessage(arguments.length, "BroadcastChannel");
        if (state.closed)
          throw new DOMException(
            "Broadcast channel is closed",
            "InvalidStateError",
          );
        if (arguments.length === 0)
          throw new TypeError("Broadcast message required");
        const group = channelGet(channels, state.name);
        if (!group) return;
        const message = cloneMessage(value), targets = [];
        groupForEach(group, (target) => { targets[targets.length] = target; });
        for (let at = 0; at < targets.length; at++) {
          const target = targets[at],
            targetState = bcGet(bcStates, target);
          if (target === this || !targetState || targetState.closed) continue;
          const data = cloneMessage(message);
          if (
            !schedule(
              () => {
                if (targetState.closed) return;
                const event = trusted(createMessageEvent(
                  "message", data,
                  String(__tilefinchRealmGlobal.location?.origin || ""), null, []));
                if (typeof target.onmessage === "function")
                  try {
                    __tilefinchRealmGlobal.__tilefinchRunTask(
                      "broadcast-channel-handler",
                      target.onmessage,
                      target,
                      [event],
                    );
                  } catch (error) {
                    __tilefinchReportUncaught(error, "broadcast channel");
                  }
                browserDispatch(target, event);
              },
              0,
              false,
              [],
              "message",
            )
          )
            throw new DOMException(
              "Message task limit reached",
              "QuotaExceededError",
            );
        }
      }
      close() {
        const state = bcState(this);
        if (state.closed) return;
        state.closed = true;
        const group = channelGet(channels, state.name);
        if (group) {
          groupDelete(group, this);
          if (groupSize(group) === 0) channelDelete(channels, state.name);
        }
        channelCount--;
      }
    }
    __tilefinchRealmGlobal.BroadcastChannel = BroadcastChannel;
  }
  const requestIdleCallback = (callback, options = {}) => {
    if (typeof callback !== "function")
      throw new TypeError("callback required");
    const requested = now,
      timeout =
        options && options.timeout !== undefined
          ? Math.max(0, Number(options.timeout) || 0)
          : Infinity;
    return schedule(
      () => {
        const started = __tilefinchPerformanceSample(11);
        __tilefinchRealmGlobal.__tilefinchRunTask(
          "idle-callback",
          callback,
          __tilefinchRealmGlobal,
          [
            {
              didTimeout: now - requested >= timeout,
              timeRemaining() {
                return Math.max(
                  0,
                  8 - (__tilefinchPerformanceNow(7) - started),
                );
              },
            },
          ],
        );
      },
      1,
      false,
      [],
      "idle",
      false,
      3,
    );
  };
  const cancelIdleCallback = (handle) => { clear(handle, 3); };
  __tilefinchRealmGlobal.requestIdleCallback = requestIdleCallback;
  __tilefinchRealmGlobal.cancelIdleCallback = cancelIdleCallback;
  const deliverViewportEvent = (viewport, event) => {
    const type = String(event.type);
    browserDispatch(viewport, event);
    const handler = viewport["on" + type];
    if (typeof handler === "function")
      try {
        __tilefinchRealmGlobal.__tilefinchRunTask(
          "visual-viewport-handler:" + type,
          handler,
          viewport,
          [event],
        );
      } catch (error) {
        __tilefinchReportUncaught(error, "visualViewport " + type);
      }
    return !event.defaultPrevented;
  };
  {
    const viewport = {
      width: innerWidth,
      height: innerHeight,
      offsetLeft: 0,
      offsetTop: 0,
      pageLeft: 0,
      pageTop: 0,
      scale: __tilefinchRealmGlobal.__tilefinchDiagnosticMobileSafari
        ? 1
        : Number(__tilefinchRealmGlobal.__tilefinchViewportScale) || 1,
      onresize: null,
      onscroll: null,
      onscrollend: null,
      dispatchEvent(event) {
        return deliverViewportEvent(viewport, event);
      },
    };
    /* CSSOM View: the viewport object is a VisualViewport. */
    class VisualViewport extends EventTarget {
      constructor() {
        throw new TypeError("Illegal constructor");
      }
    }
    Object.setPrototypeOf(viewport, VisualViewport.prototype);
    __tilefinchRealmGlobal.VisualViewport = VisualViewport;
    __tilefinchRealmGlobal.visualViewport = viewport;
  }
  {
    /* The page can replace the global and the viewport's own methods. */
    const viewport = __tilefinchRealmGlobal.visualViewport;
    let pageTop = 0,
      pending = false,
      smoothGeneration = 0;
    const apply = (value, notify = true, smoothContinuation = false) => {
      const next = Math.max(0, Math.min(2147483647, Number(value) || 0));
      /* The host reflects each accepted step: only another place is another
         scroll, which ends a smooth one. */
      if (next === pageTop) return false;
      if (!smoothContinuation) smoothGeneration++;
      pageTop = next;
      viewport.pageTop = next;
      if (notify) {
        pending = true;
        hostState[HOST_SCROLL_PENDING] = 1;
      }
      return true;
    };
    /* The setter ignores its value: strict code may assign, and the engine
       reads these for geometry, so a page cannot replace them. */
    const position = (get) => ({
        configurable: true, enumerable: true, get, set() {},
      }),
      positionX = position(() => 0), positionY = position(() => pageTop);
    Object.defineProperties(__tilefinchRealmGlobal, {
      scrollX: positionX,
      pageXOffset: positionX,
      scrollY: positionY,
      pageYOffset: positionY,
    });
    domShared.applyHistoryScroll = apply;
    __tilefinchRealmGlobal.__tilefinchApplyPageScroll = apply;
    domShared.scrollEnd = target => {
      if (!domShared.observesScrollEnd && !viewport.onscrollend &&
          !(target !== document && target.hasAttribute("onscrollend"))) return;
      ends ||= new Map();
      const previous = ends.get(target);
      if (previous) {
        ends.delete(target);
        if (previous.id) clear(previous.id);
        else deferredEnds--;
      } else if (ends.size >= limit) return;
      const fire = () => {
        ends.delete(target);
        const page = target === document;
        browserDispatch(target, trusted(newEvent("scrollend", { bubbles: page })));
        if (page) deliverViewportEvent(viewport, trusted(newEvent("scrollend")));
      };
      const id = schedule(fire, 80, false, EMPTY_TIMER_ARGS, "platform-task");
      if (!id) deferredEnds++;
      ends.set(target, {id, fire, due: id ? 0 : currentSchedulerTime() + 80});
    };
    /* The native loop calls this only while HOST_SCROLL_PENDING is set. */
    __tilefinchRealmGlobal.__tilefinchFlushPageScroll = () => {
      if (!pending) return false;
      pending = false;
      hostState[HOST_SCROLL_PENDING] = 0;
      /* Viewport scrolling targets Document and bubbles to Window. Dispatching
         directly on Window skips document listeners used by sticky controls. */
      browserDispatch(document, trusted(newEvent("scroll", { bubbles: true })));
      deliverViewportEvent(viewport, trusted(newEvent("scroll")));
      domShared.scrollEnd(document);
      return true;
    };
    const scrollTo = (xOrOptions = undefined, y = undefined) => {
      const scrollingElement = document.scrollingElement,
        top =
          typeof xOrOptions === "object" && xOrOptions !== null
            ? Number(xOrOptions.top) || 0
            : Number(y) || 0,
        requestedBehavior =
          typeof xOrOptions === "object" && xOrOptions !== null
            ? String(xOrOptions.behavior || "auto")
            : "auto",
        behavior =
          requestedBehavior === "auto" &&
          scrollingElement &&
          __tilefinchRealmGlobal.getComputedStyle &&
          getComputedStyle(scrollingElement).scrollBehavior === "smooth"
            ? "smooth"
            : requestedBehavior,
        generation = ++smoothGeneration;
      if (behavior !== "smooth" || top === pageTop) {
        const accepted = __tilefinchRequestScroll(top);
        apply(accepted, true);
        return;
      }
      const start = pageTop;
      let frame = 0;
      const step = () => {
        if (generation !== smoothGeneration) return;
        frame++;
        const elapsed = frame / 12,
          progress = 1 - (1 - elapsed) * (1 - elapsed),
          accepted = __tilefinchRequestScroll(
            start + (top - start) * progress,
          );
        apply(accepted, true, true);
        if (frame < 12) __tilefinchRealmGlobal.__tilefinchScheduleFrame(step);
      };
      __tilefinchRealmGlobal.__tilefinchScheduleFrame(step);
    };
    const scroll = (...args) => __tilefinchRealmGlobal.scrollTo(...args),
      scrollBy = (xOrOptions = undefined, y = undefined) => {
        const delta =
          typeof xOrOptions === "object" && xOrOptions !== null
            ? Number(xOrOptions.top) || 0
            : Number(y) || 0;
        __tilefinchRealmGlobal.scrollTo({
          top: pageTop + delta,
          behavior: xOrOptions?.behavior,
        });
      };
    __tilefinchRealmGlobal.scrollTo = scrollTo;
    __tilefinchRealmGlobal.scroll = scroll;
    __tilefinchRealmGlobal.scrollBy = scrollBy;
  }
  __tilefinchRealmGlobal.__tilefinchPumpTimers = (elapsed, maxCallbacks, tasksOnly) => {
    if (usesSampledClock) currentSchedulerTime();
    else now += Math.max(0, Number(elapsed) || 0);
    __tilefinchRealmGlobal.__tilefinchNow = now;
    hostState[HOST_NOW] = now;
    let ran = 0,
      visible;
    const maximum = Math.max(0, Number(maxCallbacks) || 0);
    while (ran < maximum) {
      /* `timers` is sorted by due time: when its head is not due nothing
         is, whatever the visibility, so the query waits for a due head. */
      if (!(timers[0]?.due <= now)) break;
      if (visible === undefined) visible = pageVisible();
      let timerIndex = visible && !tasksOnly
          ? (timers[0]?.due <= now ? 0 : -1)
          : timers.findIndex((candidate) =>
            candidate.due <= now && candidate.kind !== "animation-frame" &&
            candidate.kind !== "render-observer" &&
            candidate.kind !== "render-fixup");
      if (timerIndex >= 0 && timers[timerIndex].kind === "posted-task") {
        for (let i = timerIndex + 1; i < timers.length && timers[i].due <= now; i++)
          if (timers[i].kind === "posted-task" && timers[i].owner < timers[timerIndex].owner)
            timerIndex = i;
      }
      const timer = timerIndex < 0 ? null : timers[timerIndex];
      if (!timer || timer.due > now) break;
      timers.splice(timerIndex, 1);
      publishTimers();
      /* Per-frame timer kinds reuse one provenance label; author timers keep
         the id-bearing label their uncaught-error diagnostics rely on. */
      const label = timer.kind === "animation-frame"
        ? "timer:animation-frame"
        : timer.kind === "render-observer"
          ? "timer:render-observer"
          : timer.kind === "render-fixup"
            ? "timer:render-fixup"
            : "timer:" + String(timer.kind) + ":id=" + String(timer.id);
      activeTimer = timer;
      try {
        __tilefinchRealmGlobal.__tilefinchRunTask(label, invokeTimer, timer);
      } finally {
        activeTimer = null;
      }
      ran++;
      if (timer.repeat) {
        /* Repeating timers recursively run the timer initialization steps.
           Their task nesting therefore rises just like a timeout chain, and
           the same timeout/interval counter applies to combinations of both.
           Browser-internal timers never participate in this counter. */
        if (timer.nesting > 0) {
          const parentNesting = timer.nesting;
          timer.nesting = parentNesting + 1;
          timer.span = parentNesting > 5
            ? Math.max(4, timer.requestedSpan) : timer.requestedSpan;
        }
        timer.due = currentSchedulerTime() + timer.span;
        insertTimer(timer);
      } else releaseTimer(timer);
      retryTimerCapacity();
    }
    return ran;
  };
  /* Source-free native/lab liveness snapshot. Keep the returned tuple numeric
     and bounded so diagnostics never serialize callbacks, arguments, URLs, or
     challenge payloads. This is called only by the native diagnostic seam. */
  __tilefinchRealmGlobal.__tilefinchSchedulerSnapshot = () => {
    let due = 0, oldestOverdue = 0, nearestFuture = Infinity;
    for (const timer of timers) {
      const remaining = timer.due - now;
      if (remaining <= 0) {
        due++;
        if (-remaining > oldestOverdue) oldestOverdue = -remaining;
      } else if (remaining < nearestFuture) nearestFuture = remaining;
    }
    return [
      now,
      usesSampledClock ? 1 : 0,
      timers.length,
      due,
      oldestOverdue,
      Number.isFinite(nearestFuture) ? nearestFuture : -1,
      lastCallbackAt,
      activeCancelAttempts,
      activeCancelHits,
      timeoutCallbacks,
      intervalCallbacks,
    ];
  };
  const createBootstrapEvent = Document.prototype.createEvent;
  const trusted =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.trustedEvent,
    newEvent =
      __tilefinchRealmGlobal.__tilefinchTrustedEventShare.createBrowserEvent,
    nonBubblingEventTypes = new Set([
      "focus", "blur", "load", "error", "scroll", "mouseenter",
      "mouseleave", "pointerenter", "pointerleave",
    ]),
    composedEventTypes = new Set([
      "beforeinput", "click", "input", "keydown", "keypress", "keyup",
      "pointerdown", "pointermove", "pointerup", "mousedown", "mousemove",
      "mouseup", "compositionstart", "compositionupdate", "compositionend",
      "pointercancel", "pointerover", "pointerout", "mouseover", "mouseout",
    ]),
    cancelableEventTypes = new Set([
      "beforeinput", "click", "keydown", "keypress", "keyup",
      "pointerdown", "pointermove", "pointerup", "mousedown", "mousemove",
      "mouseup", "submit", "compositionstart",
    ]);
  const tilefinchEvent = (name, overrides = null) => {
    name = String(name);
    const bubbles = !nonBubblingEventTypes.has(name),
      options = {
        bubbles,
        /* User-agent-dispatched UI events cross open and closed shadow
           boundaries. Without composed=true a visually hit shadow child can
           receive pointer events while the host/controller never sees them. */
        composed: composedEventTypes.has(name),
        cancelable: cancelableEventTypes.has(name),
        ...(overrides || {}),
      };
    let event;
    if (name === "input" || name === "beforeinput")
      event = newEvent(name, {
        ...options,
        data: null,
        inputType: name === "input" ? "insertText" : "",
      }, "InputEvent");
    else if (name.startsWith("key"))
      event = newEvent(name, options, "KeyboardEvent");
    else if (name.startsWith("pointer") || name === "click") {
      const clickFromPointer =
        name === "click" && options.pointerId !== undefined;
      event = newEvent(name, {
        ...options,
        pointerType:
          name === "click" && !clickFromPointer ? "" : options.pointerType || "mouse",
        pointerId: name === "click" && !clickFromPointer ? -1 : options.pointerId,
        isPrimary: name !== "click" || clickFromPointer,
        detail:
          name === "click"
            ? clickFromPointer ? 1 : 0
            : 0,
      }, "PointerEvent");
    }
    else if (
      name === "focus" ||
      name === "blur" ||
      name === "focusin" ||
      name === "focusout"
    )
      event = newEvent(name, options, "FocusEvent");
    else if (name.startsWith("composition"))
      event = newEvent(name, options, "CompositionEvent");
    else if (name === "submit")
      event = newEvent(name, options, "SubmitEvent");
    else if (name.startsWith("mouse"))
      event = newEvent(name, {
        ...options,
        detail: 0,
      }, "MouseEvent");
    else event = newEvent(name, options);
    return trusted(event);
  };
  /* The keys a PSP user really presses. X on a highlighted element is
     Enter, as on a TV or console browser. The on-screen keyboards report
     as a phone keyboard does, key "Unidentified" with keyCode 229; their
     delete is Backspace. */
  const ENTER_KEY = { key: "Enter", code: "Enter", keyCode: 13 },
    ARROW_KEYS = [
      { key: "ArrowUp", code: "ArrowUp", keyCode: 38 },
      { key: "ArrowDown", code: "ArrowDown", keyCode: 40 },
      { key: "ArrowLeft", code: "ArrowLeft", keyCode: 37 },
      { key: "ArrowRight", code: "ArrowRight", keyCode: 39 },
    ],
    VIRTUAL_KEY = { key: "Unidentified", code: "", keyCode: 229 },
    BACKSPACE_KEY = { key: "Backspace", code: "Backspace", keyCode: 8 },
    DELETE_KEY = { key: "Delete", code: "Delete", keyCode: 46 },
    { HTMLInputElement, HTMLTextAreaElement } = globalThis,
    selectionOf = document.getSelection,
    selectionChanged = __tilefinchRealmGlobal.__tilefinchSelectionChanged,
    fireKey = (target, type, key) => browserDispatch(target,
      tilefinchEvent(type, {
        key: key.key,
        code: key.code,
        keyCode: key.keyCode,
        which: key.keyCode,
        charCode: type === "keypress" ? key.keyCode : 0,
      })),
    fireComposition = (target, type, data) => browserDispatch(target,
      tilefinchEvent(type, { data })),
    fireInput = (target, type, data, inputType, isComposing) =>
      browserDispatch(target, trusted(newEvent(type, {
        bubbles: true,
        composed: true,
        cancelable: type === "beforeinput" && !isComposing,
        data,
        inputType,
        isComposing,
      }, "InputEvent"))),
    activeElement = () => __tilefinchRealmGlobal.__tilefinchActiveElement,
    /* Keys go to the focused element. A highlighted element that cannot
       take focus leaves an unrelated earlier focus behind (a search field
       the user moved away from); its keys go to the body instead, so that
       field's Enter handler does not run. */
    bodyTarget = () => document.body || document.documentElement || document,
    keyTarget = (target) => {
      const active = activeElement();
      return active?.isConnected && (active === target ||
        (isNode(active) && active.contains(target))) ? active : bodyTarget();
    };
  /* Typing in a text field makes one change event, once Enter or leaving
     the field commits it. domShared.editing is the field with the value it
     had before; a script's own value replaces that (platform.js). */
  const commitEdit = domShared.commitEdit = () => {
    const pending = domShared.editing;
    domShared.editing = null;
    if (!pending?.target.isConnected || pending.target.value === pending.value)
      return;
    domShared.userTouched(pending.target);
    browserDispatch(pending.target, tilefinchEvent("change"));
  };
  /* One Enter press: keydown, then keypress unless keydown was cancelled.
     Cancelling either cancels what Enter does. keyup goes where focus is
     at the release, or back to the keydown target. */
  let enterTarget = null, enterFocus = null;
  const enterDown = (target) => {
      enterTarget = keyTarget(target);
      enterFocus = activeElement();
      if (!fireKey(enterTarget, "keydown", ENTER_KEY)) return false;
      /* A keydown handler that removed the focused element leaves the
         body focused. */
      if (!enterTarget.isConnected) enterTarget = bodyTarget();
      if (!fireKey(enterTarget, "keypress", ENTER_KEY)) return false;
      if (enterTarget instanceof HTMLInputElement) commitEdit();
      return true;
    },
    enterUp = (target) => {
      const active = activeElement();
      let at = enterTarget || keyTarget(target);
      if (active && active !== enterFocus && active !== document.body)
        at = active;
      else if (!at.isConnected) at = bodyTarget();
      enterTarget = enterFocus = null;
      return fireKey(at, "keyup", ENTER_KEY);
    };
  __tilefinchRealmGlobal.__tilefinchDispatchAt = (selector, type) => {
    const target = selector
        ? document.querySelector(String(selector))
        : document,
      name = String(type);
    if (!target) return false;
    if ((name === "focus" || name === "blur") && isElement(target)) {
      timerApply(name === "focus" ? focusSteps : blurSteps, target, []);
      return true;
    }
    return browserDispatch(target, tilefinchEvent(name));
  };
  __tilefinchRealmGlobal.__tilefinchDispatchHandle = (handle, type) => {
    const name = String(type);
    if (name === "focus" || name === "blur") {
      if (domShared.editing && domShared.editing.target.__handle !== handle)
        commitEdit();
    } else if (name === "change") {
      domShared.editing = null;
      const changed = trustedWrap(Number(handle));
      if (changed) domShared.userTouched(changed);
    }
    if (
      name === "focus" &&
      !__tilefinchRealmGlobal.__tilefinchFocusEventsObserved?.() &&
      __tilefinchRealmGlobal.__tilefinchSetFocusHandle?.(handle)
    )
      return true;
    const target = trustedWrap(Number(handle));
    if (!target) return false;
    if ((name === "focus" || name === "blur") && isElement(target)) {
      timerApply(name === "focus" ? focusSteps : blurSteps, target, []);
      return true;
    }
    return browserDispatch(target, tilefinchEvent(name));
  };
  /* A label activates its control for a click on the label or on a
     descendant, unless interactive content between them (the control
     itself, a link, a button) takes the click. */
  __tilefinchRealmGlobal.__tilefinchLabelDefault = (target, native = false) => {
    let label = target;
    for (; !(label instanceof HTMLLabelElement); label = label.parentElement)
      if (!label || label.matches("a[href],button,details,embed,iframe," +
          "input:not([type=hidden]),select,textarea,audio[controls]," +
          "video[controls],img[usemap]")) return false;
    const control = label.control;
    if (!control || domShared.isDisabled(control)) return false;
    domShared.pressFocus(control, true);
    if (!native) {
      timerApply(clickSteps, control, []);
      return true;
    }
    const state =
        __tilefinchRealmGlobal.__tilefinchBeginControlDefault?.(control, true) || null,
      clickEvent = tilefinchEvent("click");
    clickEvent.__tilefinchControlDefaultPrepared = true;
    const accepted = browserDispatch(control, clickEvent);
    __tilefinchRealmGlobal.__tilefinchFinishControlDefault?.(state, accepted);
    return true;
  };
  let pointerHoverTarget = null,
    pointerMoveProbeTarget = null,
    pointerCaptureTarget = null,
    /* The element that had captured the pointer when it was released: the
       click that follows is its. */
    pointerReleasedCapture = null,
    pointerMarkupPossible =
      !!__tilefinchRealmGlobal.__tilefinchPointerMarkupInitiallyPresent;
  Element.prototype.setPointerCapture = function setPointerCapture(pointerId) {
    if (Number(pointerId) !== 1)
      throw new DOMException("Unknown pointer", "NotFoundError");
    if (pointerCaptureTarget === this) return;
    if (pointerCaptureTarget)
      browserDispatch(pointerCaptureTarget,
        tilefinchEvent("lostpointercapture", { pointerId: 1 }));
    pointerCaptureTarget = this;
    browserDispatch(this, tilefinchEvent("gotpointercapture", { pointerId: 1 }));
  };
  Element.prototype.releasePointerCapture = function releasePointerCapture(pointerId) {
    if (Number(pointerId) !== 1 || pointerCaptureTarget !== this) return;
    pointerCaptureTarget = null;
    browserDispatch(this, tilefinchEvent("lostpointercapture", { pointerId: 1 }));
  };
  Element.prototype.hasPointerCapture = function hasPointerCapture(pointerId) {
    return Number(pointerId) === 1 && pointerCaptureTarget === this;
  };
  __tilefinchRealmGlobal.__tilefinchPointerMarkupChanged = () => {
    pointerMarkupPossible = true;
    pointerMoveProbeTarget = null;
  };
  const dispatchHoverTransition = (next, point) => {
    const previous = pointerHoverTarget;
    if (previous === next) return true;
    const eventPath = domShared.shadowEventPath,
      previousPath = previous ? eventPath(previous, true) : [],
      nextPath = next ? eventPath(next, true) : [];
    let shared = 0;
    while (
      shared < previousPath.length &&
      shared < nextPath.length &&
      previousPath[previousPath.length - 1 - shared] ===
        nextPath[nextPath.length - 1 - shared]
    )
      shared++;
    const fire = (target, name, relatedTarget) =>
      browserDispatch(target,
        tilefinchEvent(name, { ...point, relatedTarget }));
    let accepted = true;
    if (previous) accepted = fire(previous, "pointerout", next) && accepted;
    for (let at = 0; at < previousPath.length - shared; at++)
      accepted =
        fire(previousPath[at], "pointerleave", next) && accepted;
    if (next) accepted = fire(next, "pointerover", previous) && accepted;
    for (let at = nextPath.length - shared - 1; at >= 0; at--)
      accepted = fire(nextPath[at], "pointerenter", previous) && accepted;
    if (previous) accepted = fire(previous, "mouseout", next) && accepted;
    for (let at = 0; at < previousPath.length - shared; at++)
      accepted = fire(previousPath[at], "mouseleave", next) && accepted;
    if (next) accepted = fire(next, "mouseover", previous) && accepted;
    for (let at = nextPath.length - shared - 1; at >= 0; at--)
      accepted = fire(nextPath[at], "mouseenter", previous) && accepted;
    pointerHoverTarget = next;
    return accepted;
  };
  /* Fragment navigation and scripted link clicks, over platform.js's
     history. */
  const {
      writeHistory, notifyHash, dispatchWindowEvent, navigateLocation,
      location, navAttribute, asciiLower, trustedFunctionApply, indexOf, slice,
      resolveLink, data: historyData, hooks: navigationHooks,
    } = domShared.navigationSupport,
    findId = document.getElementById,
    findName = document.getElementsByName,
    scrollToElement = Element.prototype.scrollIntoView,
    scrollPage = __tilefinchRealmGlobal.scrollTo,
    decodeFragment = decodeURIComponent;
  delete domShared.navigationSupport;
  /* A host may open the URL independently. Never expose an opener or a
     partial WindowProxy; still pass the URL through the popunder guard. */
  const noteNewWindow = __tilefinchRealmGlobal.__tilefinchNoteNewWindow;
  const { open: openWindow } = {
    open: (url = undefined, target = undefined) => {
      const href = url === undefined ? "" : String(url);
      const name = String(target ?? "");
      target = asciiLower(name);
      const here = target === "_self" || target === "_top" || target === "_parent";
      const frame = href && domShared.targetFrame(name);
      if (frame) {
        domShared.navigateTarget(name, resolveLink(href));
        return frame.contentWindow;
      }
      if (noteNewWindow) noteNewWindow(href, !here);
      if (!here || !href || (target !== "_self" &&
          __tilefinchRealmGlobal.parent !== __tilefinchRealmGlobal)) return null;
      navigateLocation(resolveLink(href), false);
      return __tilefinchRealmGlobal;
    },
  };
  Object.defineProperty(__tilefinchRealmGlobal, "open", {
    configurable: true,
    enumerable: true,
    writable: true,
    value: openWindow,
  });
  /* The element :target matches (navigation_mark_fragment_target does this
     for the reader's own link presses). */
  const TARGET = "data-tilefinch-target",
    findMarked = document.querySelector,
    markTarget = (target) => {
      const old = trustedFunctionApply(findMarked, document, [`[${TARGET}]`]);
      if (old === target) return;
      if (old) __tilefinchRemoveAttribute(old.__handle, TARGET);
      if (target) __tilefinchSetAttribute(target.__handle, TARGET, "");
    };
  const fragmentOf = (url) => {
    const at = indexOf(url, "#");
    return at < 0 ? "" : slice(url, at + 1);
  };
  /* Marks and returns the element the URL's fragment names. */
  const markFragment = domShared.markFragment = (url) => {
    let fragment = fragmentOf(url), target = null;
    if (fragment &&
        !(target = trustedFunctionApply(findId, document, [fragment]))) {
      try { fragment = decodeFragment(fragment); } catch (_) {}
      target = trustedFunctionApply(findId, document, [fragment]) ||
        trustedFunctionApply(findName, document, [fragment])[0] || null;
    }
    markTarget(target);
    return target;
  };
  const scrollToFragment = (url) => {
    const target = markFragment(url), fragment = fragmentOf(url);
    if (!fragment) return scrollPage(0, 0);
    if (target) {
      domShared.revealTarget(target);
      trustedFunctionApply(scrollToElement, target, []);
    }
    else if (asciiLower(fragment) === "top") scrollPage(0, 0);
  };
  /* The rest of a fragment navigation, once its entry is current. */
  domShared.settleFragment = (url, oldURL, manual = false) => {
    dispatchWindowEvent(newEvent("popstate", { state: null }, "PopStateEvent"));
    if (!manual) scrollToFragment(url);
    if (url !== oldURL)
      domShared.scheduleTraversal(() => notifyHash(oldURL, url));
  };
  domShared.navigateFragment = (url, replace) => {
    const oldURL = location.href;
    writeHistory(url === oldURL ? historyData() : null, url, !replace);
    domShared.settleFragment(url, oldURL);
  };
  /* A pressed fragment link: native history has the entry already, and the
     engine scrolls. Without an old URL the page was loaded at the fragment. */
  __tilefinchRealmGlobal.__tilefinchCommitSameDocument = (url, oldURL) => {
    const target = trustedFunctionApply(findMarked, document, [`[${TARGET}]`]);
    if (target) domShared.revealTarget(target);
    if (!oldURL) return;
    if (url !== oldURL) writeHistory(null, url, true, true);
    dispatchWindowEvent(newEvent("popstate", { state: null }, "PopStateEvent"));
    notifyHash(oldURL, url);
  };
  /* A click's default on a link around `target`; false when it navigates
     from here or the page's navigate handler refuses it. The engine follows
     a user's click itself. */
  domShared.navigateLink = (target, user,
      path = domShared.shadowEventPath(target, true)) => {
    const hooks = navigationHooks();
    let link = null;
    for (let i = 0; i < path.length && !link; i++) {
      const name = path[i].localName;
      if ((name === "a" || name === "area") &&
          navAttribute(path[i], "href") !== null) link = path[i];
    }
    const own = link && navAttribute(link, "target"), name = own ??
      (link && document.querySelector("base[target]")?.getAttribute("target"));
    /* The browser follows the reader's own press, but not in a frame, nor
       into one. */
    if (user && !domShared.inFrame() && !domShared.targetFrame(name))
      return hooks ? hooks.link(target, true) : true;
    if (!link) return true;
    if (navAttribute(link, "download") !== null)
      return hooks ? hooks.link(link, false) : true;
    let url;
    try { url = resolveLink(navAttribute(link, "href")); } catch (_) { return true; }
    if (indexOf(url, "http://") !== 0 && indexOf(url, "https://") !== 0)
      return true;
    if (domShared.navigateTarget(name, url)) return false;
    /* A frame cannot send the page around it on, nor open a window: a link
       of its own that only <base> sends there stays in it. */
    const where = asciiLower((domShared.inFrame() ? own : name) || "_self");
    if (where !== "_self") openWindow(url, where);
    else if (hooks) return hooks.link(link, false);
    else navigateLocation(url, false, true);
    return false;
  };
  /* What a click on something inside it activates; the target itself when
     nothing around it does. */
  const clickOwner = domShared.clickOwner = (target) => {
    const path = target ? domShared.shadowEventPath(target, true) : [];
    for (let i = 0; i < path.length; i++) {
      const at = path[i];
      switch (at.localName) {
        case "a": case "area":
          if (at.hasAttribute("href")) return at;
          break;
        case "button": case "input": case "select": case "textarea":
        case "summary":
          return at;
      }
    }
    return target;
  };
  __tilefinchRealmGlobal.__tilefinchDispatchActivationHandle = (
    handle,
    phase = 0,
    clientX = 0,
    clientY = 0,
    offsetX = 0,
    offsetY = 0,
    buttons = 0,
  ) => {
    phase = Number(phase) | 0;
    if (phase === 9) {
      const key = ARROW_KEYS[clientX];
      if (!key) return true;
      const active = activeElement();
      const target = active?.isConnected ? active : bodyTarget();
      const accepted = fireKey(target, "keydown", key);
      const released = activeElement();
      fireKey(released?.isConnected ? released : bodyTarget(), "keyup", key);
      return accepted;
    }
    let target = trustedWrap(Number(handle));
    if (phase >= 10)
      return domShared.touchPointer(target || bodyTarget(), phase, buttons,
        clientX, clientY, offsetX, offsetY);
    const tap = phase === 5 && buttons === 2;
    if (tap) buttons = 0;
    if (pointerCaptureTarget && phase >= 1 && phase <= 4)
      target = pointerCaptureTarget;
    if (phase === 5 && !tap && pointerReleasedCapture?.isConnected)
      target = pointerReleasedCapture;
    if (phase === 2 || phase === 5) pointerReleasedCapture = null;
    const owner = phase >= 2 && phase <= 5 ? clickOwner(target) : target;
    if (phase !== 1 && (!target || domShared.isDisabled(owner)))
      return false;
    if (phase === 1 && !(buttons && domShared.dragPointer)) {
      const sameTarget = target === pointerHoverTarget,
        moveObserved =
          !!__tilefinchRealmGlobal.__tilefinchPointerMoveEventsObserved?.(),
        hoverObserved =
          !!__tilefinchRealmGlobal.__tilefinchPointerHoverEventsObserved?.();
      if (
        sameTarget &&
        pointerMoveProbeTarget === target &&
        !moveObserved
      )
        return true;
      if (!sameTarget && !hoverObserved && !pointerMarkupPossible) {
        pointerHoverTarget = target;
        pointerMoveProbeTarget = null;
        if (!moveObserved) return true;
      }
    }
    let point = null;
    if (phase && phase < 6) {
      clientX = Number(clientX) || 0;
      clientY = Number(clientY) || 0;
      if (pointerCaptureTarget && typeof target.getBoundingClientRect === "function") {
        const bounds = target.getBoundingClientRect();
        offsetX = clientX - bounds.left;
        offsetY = clientY - bounds.top;
      }
      point = {
        clientX,
        clientY,
        screenX: clientX,
        screenY: clientY,
        pageX: clientX + Number(__tilefinchRealmGlobal.scrollX || 0),
        pageY: clientY + Number(__tilefinchRealmGlobal.scrollY || 0),
        offsetX: Number(offsetX) || 0,
        offsetY: Number(offsetY) || 0,
        button: phase === 1 ? -1 : 0,
        buttons: Number(buttons) >>> 0,
        pointerId: 1,
        pressure: buttons ? 0.5 : 0,
      };
    }
    const fire = (name) => browserDispatch(target, tilefinchEvent(name, point));
    if (tap) {
      point.pointerId = 2;
      point.pointerType = "touch";
      if (fire("mousedown")) domShared.pressFocus(target);
      fire("mouseup");
    }
    if (!tap && phase !== 2 && phase > 0 && phase <= 5 &&
        domShared.dragPointer?.(phase, target, point)) return phase !== 5;
    if (phase === 1) {
      const hoverAccepted =
        target === pointerHoverTarget ||
        (!__tilefinchRealmGlobal.__tilefinchPointerHoverEventsObserved?.() &&
          !pointerMarkupPossible)
          ? true
          : dispatchHoverTransition(target, point);
      if (target !== pointerHoverTarget) pointerHoverTarget = target;
      if (!target) {
        pointerMoveProbeTarget = null;
        return hoverAccepted;
      }
      let pointerAccepted = true,
        mouseAccepted = true;
      if (
        __tilefinchRealmGlobal.__tilefinchPointerMoveEventsObserved?.() ||
        pointerMarkupPossible
      ) {
        pointerAccepted = fire("pointermove");
        mouseAccepted = fire("mousemove");
      }
      pointerMoveProbeTarget = target;
      return hoverAccepted && pointerAccepted && mouseAccepted;
    }
    if (phase === 2) {
      const pointerAccepted = fire("pointerdown"),
        mouseAccepted = fire("mousedown");
      const accepted = pointerAccepted && mouseAccepted;
      if (accepted) domShared.pressFocus(target);
      // An application with pointer capture owns this gesture (e.g. map
      // panning). Also clear any previous drag on a cancelled press.
      domShared.dragPointer?.(phase, accepted && !pointerCaptureTarget ? target : null, point);
      return accepted;
    }
    if (phase === 3) {
      const pointerAccepted = fire("pointerup"),
        mouseAccepted = fire("mouseup");
      domShared.lightDismiss(target, true);
      if (pointerCaptureTarget) {
        const captured = pointerReleasedCapture = pointerCaptureTarget;
        pointerCaptureTarget = null;
        browserDispatch(captured,
          tilefinchEvent("lostpointercapture", { pointerId: 1 }));
      }
      return pointerAccepted && mouseAccepted;
    }
    if (phase === 4) {
      const accepted = fire("pointercancel");
      if (pointerCaptureTarget) {
        const captured = pointerCaptureTarget;
        pointerCaptureTarget = null;
        browserDispatch(captured,
          tilefinchEvent("lostpointercapture", { pointerId: 1 }));
      }
      return accepted;
    }
    const clickDefault = () => {
      const controlState =
          __tilefinchRealmGlobal.__tilefinchBeginControlDefault?.(owner, true) || null,
        clickEvent = tilefinchEvent("click", point);
      clickEvent.__tilefinchControlDefaultPrepared = true;
      let accepted = false,
        completed = false;
      try {
        accepted = browserDispatch(target, clickEvent);
        completed = true;
        if (accepted && owner.localName === "a" && domShared.localAction?.(owner))
          return false;
        const form = accepted && domShared.inFrame() && owner.form;
        if (form && domShared.submitButtonType(owner)) {
          form.requestSubmit(owner);
          return false;
        }
        if (
          accepted &&
          !controlState &&
          !__tilefinchRealmGlobal.__tilefinchDetailsDefault?.(
            owner, point || { offsetY: 0 }) &&
          !__tilefinchRealmGlobal.__tilefinchLabelDefault(target, true) &&
          domShared.navigateLink
        ) accepted = domShared.navigateLink(owner, true);
        return accepted;
      } finally {
        /* A watchdog can interrupt an author handler after the bootstrap has
           staged checkbox/radio selectedness but before dispatchEvent
           returns its cancellation bit. Roll the staged default back on
           every incomplete dispatch; C then classifies the admitted handler
           as RUNTIME_FAILED and must not replay it. */
        __tilefinchRealmGlobal.__tilefinchFinishControlDefault?.(
          controlState,
          completed && accepted,
        );
      }
    };
    if (phase === 5) return clickDefault();
    /* X on a highlighted element is an Enter press (6): keydown and
       keypress, the keyboard-style click (Pointer Events: pointerId -1, an
       empty pointerType, detail 0), keyup. 7 and 8 are the press and the
       release around a default C performs itself (a field's implicit
       submission). 0 is the click alone, for the default button that
       implicit submission clicks; it takes no focus. Pointer and mouse
       events belong to the cursor path above. */
    if (phase === 0) return clickDefault();
    if (phase === 6 || phase === 7) {
      focusElement(target);
      const accepted = enterDown(target);
      if (phase === 7) return accepted;
      let clicked = false;
      try {
        clicked = accepted && clickDefault();
      } finally {
        enterUp(target);
      }
      return clicked;
    }
    if (phase === 8) return enterUp(target);
    const pointerAccepted = fire("pointerdown"),
      mouseAccepted = fire("mousedown");
    if (pointerAccepted && mouseAccepted) domShared.pressFocus(target, true);
    fire("pointerup");
    fire("mouseup");
    return clickDefault();
  };
  /* One keyboard edit, in Chrome's order. C calls "beforeinput" before
     the native change and "input" after it, or "inputabort" when the
     change does not happen after all; the key stays down in between.
     Typed text (insertText) is a phone keyboard's plain commit: keydown
     229, textInput, beforeinput, input, keyup. The keyboard session's Done
     (insertCompositionText) commits one composition: keydown 229,
     compositionstart, beforeinput (not cancelable), compositionupdate, the
     change, compositionend, input, keyup. Backspace's keydown and
     beforeinput can cancel its deletion; keyup follows either way. */
  let edit = null;
  const finishEdit = () => {
      const pending = edit;
      edit = null;
      return !pending || fireKey(pending.target.isConnected
        ? pending.target : bodyTarget(), "keyup", pending.key);
    },
    /* One number carries a selection to and from the controller: where it
       began plus SELECTION_SCALE times where the caret is, in UTF-16 units
       of the field's text (SCRIPT_INPUT_SELECTION_SCALE). */
    SELECTION_SCALE = 2097152,
    isTextControl = (target) => target instanceof HTMLInputElement ||
      target instanceof HTMLTextAreaElement,
    /* `true`, the caret at the end, for a field whose selection nothing
       has set. */
    packedSelection = (target) => {
      let from, to;
      if (isTextControl(target)) {
        from = target.__selectionStart;
        to = target.__selectionEnd;
        if (from === undefined) return true;
        if (target.__selectionDirection === "backward") [from, to] = [to, from];
      } else {
        const at = timerApply(selectionOf, document, []), root = target;
        if (domShared.restingCaret === root || !at?.rangeCount ||
            !root.contains(at.anchorNode) || !root.contains(at.focusNode))
          return true;
        const range = document.createRange(), before = (node, offset) => {
          range.setStart(root, 0);
          range.setEnd(node, offset);
          return range.toString().length;
        };
        from = before(at.anchorNode, at.anchorOffset);
        to = before(at.focusNode, at.focusOffset);
      }
      return 1 + from + to * SELECTION_SCALE;
    },
    textPoint = (root, left) => {
      let last = null, at = root.firstChild;
      while (at) {
        if (at.nodeType === 3) {
          if (left <= at.length) return [at, left];
          left -= at.length;
          last = at;
        }
        let next = at.firstChild;
        for (; !next && at !== root; at = at.parentNode) next = at.nextSibling;
        at = next;
      }
      return last ? [last, last.length] : [root, 0];
    },
    /* Stores the controller's selection, without the event; whether it
       moved. */
    storeSelection = (target, packed) => {
      const from = packed % SELECTION_SCALE,
        to = (packed - from) / SELECTION_SCALE;
      if (isTextControl(target)) {
        const start = from < to ? from : to, end = from < to ? to : from;
        if (target.__selectionStart === start && target.__selectionEnd === end)
          return false;
        target.__selectionStart = start;
        target.__selectionEnd = end;
        target.__selectionDirection = from === to ? "none"
          : from < to ? "forward" : "backward";
        return true;
      }
      if (!target.isConnected) return false;
      const point = textPoint(target, to);
      if (from !== to) {
        const start = textPoint(target, from);
        timerApply(selectionOf, document, []).setBaseAndExtent(start[0], start[1], point[0], point[1]);
        return false;
      }
      domShared.placeCaret(point[0], point[1]);
      return true;
    },
    selectionMoved = (target) =>
      selectionChanged(isTextControl(target) ? target : undefined);
  __tilefinchRealmGlobal.__tilefinchDispatchInputHandle = (
    handle,
    type,
    data,
    inputType,
    currentValue,
    selection,
  ) => {
    const name = String(type);
    if (name === "inputabort") {
      if (edit?.composing && edit.target.isConnected)
        fireComposition(edit.target, "compositionend", "");
      return finishEdit();
    }
    const target = trustedWrap(Number(handle));
    if (!target) return false;
    if (name === "selection") return packedSelection(target);
    if (name === "select") {
      if (storeSelection(target, selection)) selectionMoved(target);
      return true;
    }
    data = data === null ? null : String(data);
    inputType = String(inputType || "");
    const composing = inputType === "insertCompositionText";
    if (name === "beforeinput") {
      finishEdit();
      if (isTextControl(target) && domShared.editing?.target !== target) {
        commitEdit();
        domShared.editing = { target, value: target.value };
      }
      const key = inputType === "deleteContentBackward"
        ? BACKSPACE_KEY : inputType === "deleteContentForward"
          ? DELETE_KEY : VIRTUAL_KEY;
      edit = { target, key, composing };
      /* A phone keyboard's keydown cannot stop its text. */
      if (!fireKey(target, "keydown", key) && key !== VIRTUAL_KEY) {
        finishEdit();
        return false;
      }
      if (composing) {
        fireComposition(target, "compositionstart", "");
        fireInput(target, name, data, inputType, true);
        fireComposition(target, "compositionupdate", data ?? "");
        return packedSelection(target);
      }
      /* Typed text first fires a cancelable textInput TextEvent, as in
         Chrome; cancelling it cancels the insertion like beforeinput. */
      if (inputType === "insertText" && data !== null && data !== "") {
        const text = createBootstrapEvent.call(document, "TextEvent");
        text.initTextEvent("textInput", true, true, __tilefinchRealmGlobal, data);
        if (!browserDispatch(target, trusted(text))) {
          finishEdit();
          return false;
        }
      }
      if (fireInput(target, name, data, inputType, false))
        return packedSelection(target);
      finishEdit();
      return false;
    }
    if (name !== "input") return fireInput(target, name, data, inputType, false);
    if (currentValue !== null)
      __tilefinchRealmGlobal.__tilefinchSyncNativeControlValue?.(target, currentValue);
    /* Input handlers see the caret where the edit left it. */
    const moved = selection >= 0 && storeSelection(target, selection);
    if (edit?.composing) fireComposition(target, "compositionend", data ?? "");
    const accepted = fireInput(target, name, data, inputType, false);
    if (moved) selectionMoved(target);
    finishEdit();
    return accepted;
  };
  __tilefinchRealmGlobal.__tilefinchDispatchSubmitHandle = (formHandle, submitterHandle) => {
    const form = trustedWrap(Number(formHandle)),
      submitter = trustedWrap(Number(submitterHandle));
    if (!form) return false;
    if (!form.noValidate && !submitter?.formNoValidate &&
        !domShared.submissionValid(form))
      return false;
    const proceed = browserDispatch(form,
      trusted(
        newEvent("submit", {
          bubbles: true,
          cancelable: true,
          submitter,
        }, "SubmitEvent"),
      ),
    );
    /* Native submission sends the same entry list a script submission does:
       values native control state cannot hold, plus `formdata` additions. A
       list that fails to build must not send the stale native values. */
    if (proceed) {
      try {
        const body = __tilefinchRealmGlobal.__tilefinchSubmissionBody?.(
          form, submitter);
        if (body === null) return false; // Dialog default already ran.
        if (__tilefinchRealmGlobal.__tilefinchQueueFormSubmission(
            form, submitter, body, true)) return false;
        __tilefinchRealmGlobal.__tilefinchNativeSubmittedBody = body ?? false;
      } catch {
        __tilefinchRealmGlobal.__tilefinchNativeSubmittedBody = false;
      }
    }
    return proceed;
  };
})();

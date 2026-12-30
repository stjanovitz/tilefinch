((caps) => {
  /* Loaded after the page may have replaced these globals: build
     errors, promises and platform objects with the constructors
     hardening.js captured. */
  const { defineProperty, getOwnPropertyDescriptor, Map, Set, Array, Event,
    Element, claimHooks } = globalThis.__tilefinchEventInterfaces;
  /* Private hooks other modules call, reserved by hardening.js: this
     module's publisher, claimed before any page code can run (a realm
     without reserved hooks takes plain globals). */
  const publish = claimHooks?.()
    || ((name, value) => { globalThis[name] = value; });
  /* The loader passes private capabilities directly into this closure without
     touching globalThis. */
  const {
    __tilefinchMotionAdvance: nativeAdvance,
    hostChannel,
    domShared,
  } = caps,
    { scheduleReservedTask, cancelTimer, listen } = domShared;
  //#if TEST_PROBES
  /* The test census's counters. */
  let transitionSnapshots = 0,
    transitionSnapshotReads = 0,
    transitionDiscoveryVisits = 0;
  if (globalThis.__tilefinchTestProbes && globalThis.__tilefinchRootCensus)
    Object.defineProperties(globalThis.__tilefinchRootCensus, {
      transitionSnapshots: { get: () => transitionSnapshots },
      transitionSnapshotReads: { get: () => transitionSnapshotReads },
      transitionDiscoveryVisits: { get: () => transitionDiscoveryVisits },
    });
  //#endif

  class AnimationEvent extends Event {
    constructor(type, init = {}) {
      init ??= {};
      super(type, init);
      this.animationName = String(init.animationName || "");
      this.elapsedTime = Math.max(0, Number(init.elapsedTime) || 0);
      this.pseudoElement = String(init.pseudoElement || "");
    }
  }
  if (!getOwnPropertyDescriptor(globalThis, "AnimationEvent"))
    defineProperty(globalThis, "AnimationEvent", {
      __proto__: null,
      configurable: true,
      enumerable: false,
      writable: true,
      value: AnimationEvent,
    });

  /*
   * CSS animations. The engine finds and applies them in the cascade
   * (style_sheet/animations.c); this turns its clock and sends the events
   * it reports. It names an element, an animation and times, never a rule:
   * a sheet the page may not read can animate it too.
   */
  const ANIMATION_EVENTS = ["animationcancel", "animationstart",
      "animationiteration", "animationend"],
    PSEUDO_ELEMENTS = ["", "::before", "::after", "::placeholder",
      "::backdrop", "::marker"];
  let animationTimer = 0,
    animationDue = Infinity;
  const advanceAnimations = (deliver) => {
      const now = globalThis.__tilefinchSchedulerTime(),
        found = nativeAdvance(now, deliver, !!domShared.iterationsHeard),
        due = found[0] < 0 ? Infinity : now + found[0];
      if (due < Infinity && !(animationTimer && animationDue <= due)) {
        if (animationTimer) cancelTimer(animationTimer);
        /* A reserved slot: nothing would arm this again if a page that had
           filled the timer table got it refused. */
        animationTimer = scheduleReservedTask(() => {
          animationTimer = 0;
          for (const event of advanceAnimations(true)) sendAnimationEvent(event);
        }, Math.max(1, Math.ceil(found[0]))) || 0;
        animationDue = due;
      }
      const events = [];
      for (let at = 1; at < found.length; at += 6)
        events.push(found.slice(at, at + 6));
      /* By when they were due, and those of one moment in the engine's
         order. */
      return events.length > 1 ? events.sort((a, b) => a[5] - b[5]) : events;
    },
    sendAnimationEvent = ([type, handle, pseudo, name, elapsed]) => {
      const element = globalThis.__tilefinchWrap(handle);
      if (!element) return;
      try {
        domShared.browserDispatch(element, domShared.trustedEvent(
          new AnimationEvent(ANIMATION_EVENTS[type], {
            __proto__: null,
            bubbles: true,
            animationName: name,
            elapsedTime: elapsed,
            pseudoElement: PSEUDO_ELEMENTS[pseudo],
          })));
      } catch (error) {
        globalThis.__tilefinchReportUncaught?.(error, "CSS animation event");
      }
    };
  publish("__tilefinchMotionRecheck", () => { advanceAnimations(false); });

  /*
   * Stylesheet transitions. Layout does not animate, but a page that waits
   * for transitionend after changing a class must still get it, or its menu,
   * dialog or carousel stays half-way forever. An element is watched once
   * something listens for its transition events: after each batch of
   * attribute or inline-style changes, its transitioned properties' computed
   * values are compared with the last snapshot, and a changed one starts a
   * transition with the computed duration and delay (cssom.js owns the
   * event timeline). Elements with a listener of their own are watched while
   * memory allows; of those found below a listener, the latest 64.
   */
  const TRANSITION_WATCH_LIMIT = 64,
    selectorsTestAttribute = globalThis.__tilefinchSelectorsTestAttribute,
    /* The host reads 32 values at once: these beside TRANSITION_SAMPLE. */
    TRANSITION_EXPLICIT_LIMIT = 11,
    TRANSITION_DISCOVERY_LIMIT = 128,
    CHANGED_DISCOVERY_LIMIT = 16,
    /* For `all`: properties pages commonly transition whose computed value
       does not follow layout (a used height changing with content is not a
       transition), plus display, which cancels; display stays first. */
    TRANSITION_SAMPLE = [
      "display", "opacity", "transform", "visibility", "color",
      "background-color", "filter", "box-shadow", "max-height", "max-width",
      "top", "right", "bottom", "left", "margin-top", "margin-left",
      "translate", "scale", "rotate", "width", "height",
    ],
    transitionWatched = new Map(),
    /* This batch's changed elements (or handles) with the attribute and its
       old value, flattened in threes; past the limit, or for a change with
       no element, every watched element is rescanned. */
    TRANSITION_DIRTY_LIMIT = 16,
    transitionDirty = [];
  /* How many of the watched have a listener of their own. */
  let transitionListeners = 0,
    transitionCheckQueued = false,
    transitionDirtyAll = false,
    transitionCheckActive = false;
  const SIDES = ["top", "right", "bottom", "left"],
    CORNERS = ["top-left", "top-right", "bottom-right", "bottom-left"],
    /* A shorthand in transition-property stands for its longhands. */
    TRANSITION_SHORTHANDS = {
      __proto__: null,
      inset: SIDES,
      margin: SIDES.map((side) => "margin-" + side),
      padding: SIDES.map((side) => "padding-" + side),
      "border-color": SIDES.map((side) => "border-" + side + "-color"),
      "border-width": SIDES.map((side) => "border-" + side + "-width"),
      "border-radius": CORNERS.map((corner) => "border-" + corner + "-radius"),
      background: ["background-color", "background-position-x",
        "background-position-y", "background-size"],
      "background-position": ["background-position-x", "background-position-y"],
      flex: ["flex-grow", "flex-shrink", "flex-basis"],
      gap: ["row-gap", "column-gap"],
      outline: ["outline-color", "outline-width", "outline-offset"],
    },
    expandShorthands = (snapshot) => {
      let found = false;
      for (let at = 0; at < snapshot[0].length && !found; at++)
        found = TRANSITION_SHORTHANDS[snapshot[0][at]] !== undefined;
      if (!found) return snapshot;
      const lists = [[], [], []];
      snapshot[0].forEach((name, at) => {
        for (const longhand of TRANSITION_SHORTHANDS[name] || [name]) {
          lists[0].push(longhand);
          lists[1].push(snapshot[1][at]);
          lists[2].push(snapshot[2][at]);
        }
      });
      for (let at = 0; at < 3; at++) snapshot[at] = lists[at];
      return snapshot;
    };
  const transitionNames = (state) =>
      state.explicit.length
        ? TRANSITION_SAMPLE.concat(
            state.explicit.filter((name) => !TRANSITION_SAMPLE.includes(name)))
        : TRANSITION_SAMPLE,
    transitionSnapshot = (element, names, historical = false) => {
      //#if TEST_PROBES
      transitionSnapshots++;
      transitionSnapshotReads += names.length;
      //#endif
      try {
        const snapshot = globalThis.__tilefinchTransitionSnapshot(
          element.__handle, names, false, historical);
        return snapshot && expandShorthands(snapshot);
      } catch {
        return null;
      }
    },
    /* Records the element's current values as the baseline. The snapshot's
       own values array is kept, with the name list it answers (state.names
       only changes when a class names a new property). */
    /* Whether a background or mask size changes to or from a keyword: each
       layer has a width and a height, `auto` where it names one only. */
    layerSizesJump = (before, after) => {
      const parts = (value) => value.replace(/\([^()]*\)/g, "").split(",")
          .flatMap((layer) => (layer.trim() + " auto").split(/\s+/, 2)),
        to = parts(after);
      return parts(before).some((part, at) => at < to.length &&
        part !== to[at] && /\b(?:auto|none|cover|contain|(?:min|max|fit)-content)\b/.test(part + " " + to[at]));
    },
    transitionBaseline = (element, state, historical = false) => {
      let snapshot = transitionSnapshot(element, state.names, historical);
      if (!snapshot) return;
      /* What nothing has drawn or read yet has no style to change from. */
      state.rendered =
        !!snapshot[4] && !(snapshot[5] && state.values.length === 0);
      const explicit = snapshot[0].filter((name) =>
        name !== "all" && name !== "none" && !TRANSITION_SAMPLE.includes(name));
      if (explicit.some((name) => !state.explicit.includes(name))) {
        state.explicit = Array.from(new Set(state.explicit.concat(explicit)))
          .slice(0, TRANSITION_EXPLICIT_LIMIT);
        state.names = transitionNames(state);
        snapshot = transitionSnapshot(element, state.names, historical);
        if (!snapshot) return;
      }
      state.values = snapshot[3];
      state.valueNames = state.names;
    },
    /*
     * Where this batch's changes can reach, or null for everywhere. An
     * attribute or inline style of element T can change the computed style
     * of T, its descendants (descendant/child combinators, inheritance) and
     * the subtrees of its later siblings (sibling combinators, nth-of), all
     * inside T's parent; a shadow tree sits natively inside its host, so
     * that covers :host rules too. :has() reaches ancestors and beyond, so a
     * change the engine's :has classifier cannot rule out rescans everything
     * (and one its sibling tests rule out stays with T),
     * as does one inside a shadow tree (::slotted, :host). The scopes are
     * element handles.
     */
    transitionScopes = () => {
      const scopes = [];
      if (transitionDirtyAll) return null;
      for (let at = 0; at < transitionDirty.length; at += 3) {
        let target = transitionDirty[at];
        const name = transitionDirty[at + 1];
        if (typeof target === "number")
          target = globalThis.__tilefinchWrap?.(target);
        if (!target?.isConnected) continue;
        /* Root-level author bookkeeping otherwise reaches every watch.
           Test against the current sheet at flush time, not when queued:
           a stylesheet installed later in this task may observe it. Engine
           focus/hover markers and unknown dependency answers stay live. */
        if (typeof name === "string" && /^data-/i.test(name)
            && !/^data-tilefinch-/i.test(name)
            && typeof selectorsTestAttribute === "function"
            && selectorsTestAttribute(name) === false)
          continue;
        let scope = target;
        if (name !== null) {
          /* A newly watched element (name null) checks only itself. */
          if (target.getRootNode() !== document) return null;
          const sensitive = name === undefined
            ? __tilefinchAttributeChangeMayAffectHas("style", target.__handle)
            : __tilefinchAttributeChangeMayAffectHas(name, target.__handle,
                transitionDirty[at + 2], target.getAttribute(name));
          if (sensitive) return null;
          /* Null: no rule lets it reach a sibling. */
          if (sensitive !== null) scope = target.parentNode;
          if (!(scope?.__handle > 0)) return null;
        }
        if (!scopes.includes(scope.__handle)) {
          if (scopes.length >= TRANSITION_DIRTY_LIMIT) return null;
          scopes.push(scope.__handle);
        }
      }
      return scopes;
    },
    checkTransitions = () => {
      if (transitionCheckActive) return;
      transitionCheckActive = true;
      try {
        checkTransitionChanges();
      } finally {
        transitionCheckActive = false;
      }
    },
    checkTransitionChanges = () => {
      transitionCheckQueued = false;
      let scopes = null;
      try {
        scopes = transitionScopes();
      } catch {}
      if (transitionDirtyAll || transitionDirty.some((_, at) =>
          at % 3 === 1 && transitionDirty[at] !== null)) {
        let remaining = TRANSITION_DISCOVERY_LIMIT;
        /* The elements around the scopes: many may listen, each only to
           what is inside it. */
        const around = new Set();
        for (const handle of scopes || [])
          for (let at = globalThis.__tilefinchWrap(handle);
               at && !around.has(at); at = at.parentElement) around.add(at);
        for (const [root, state] of Array.from(transitionWatched)) {
          if (!state.observesSubtree || !root.isConnected) continue;
          if (!scopes || __tilefinchStyleReach(root.__handle, scopes)) {
            remaining -= discoverTransitionDescendants(root, remaining);
          } else if (around.has(root)) {
            for (const handle of scopes) {
              const scope = globalThis.__tilefinchWrap(handle);
              if (!scope || !root.contains(scope)) continue;
              /* The changed parent already includes inherited/sibling
                 effects. Do not restart at the listener's entire subtree;
                 that can repeatedly miss a late child beyond the bound. */
              if (transitionWatched.has(scope) ||
                  __tilefinchTransitionSnapshot(handle, null, true))
                watchTransitionElement(scope);
              remaining--;
              if (remaining > 0)
                remaining -= discoverTransitionDescendants(scope, remaining);
              if (remaining <= 0) break;
            }
          }
          if (remaining <= 0) break;
        }
        /* A listener on the document has all of a long page to search, and
           the walks above can stop before the element that actually changed,
           which is the likeliest to have started one. */
        if (transitionDocumentListener)
          for (let at = 0; at < transitionDirty.length; at += 3) {
            if (transitionDirty[at + 1] === null) continue;
            const target = typeof transitionDirty[at] === "object"
              ? transitionDirty[at]
              : globalThis.__tilefinchWrap(transitionDirty[at]);
            if (!(target?.__handle > 0)) continue;
            discoverTransitionDescendants(target, CHANGED_DISCOVERY_LIMIT);
            if (!transitionWatched.has(target) &&
                __tilefinchTransitionSnapshot(target.__handle, null, true))
              watchTransitionElement(target);
          }
      }
      transitionDirty.length = 0;
      transitionDirtyAll = false;
      for (const [element, state] of Array.from(transitionWatched)) {
        if (!element.isConnected) {
          for (const name of state.running.keys())
            globalThis.__tilefinchCancelTransition(element, name);
          forgetTransitions(element);
          continue;
        }
        if (scopes && !__tilefinchStyleReach(element.__handle, scopes))
          continue;
        const names = state.names,
          snapshot = transitionSnapshot(element, names);
        if (!snapshot) continue;
        const [properties, durations, delays, values, rendered] = snapshot,
          previous = state.values,
          previousNames = state.valueNames,
          previouslyRendered = state.rendered;
        state.values = values;
        state.valueNames = names;
        state.rendered = !!rendered;
        if (!rendered) {
          for (const name of state.running.keys())
            globalThis.__tilefinchCancelTransition(element, name);
          state.running.clear();
          continue;
        }
        /* A hidden ancestor suppresses transitions too. Revealing a subtree
           establishes its first rendered style; it is not a transition from
           values sampled while it had no boxes. */
        if (!previouslyRendered) {
          transitionBaseline(element, state);
          continue;
        }
        for (let slot = 1; slot < names.length; slot++) {
          const name = names[slot],
            at = previousNames === names ? slot : previousNames.indexOf(name);
          if (at < 0 || at >= previous.length) continue;
          /* Null: an animation decided it. */
          if (previous[at] === null || values[slot] === null) continue;
          const before = String(previous[at] ?? ""),
            after = String(values[slot] ?? "");
          if (before === after ||
              globalThis.__tilefinchInlineTransition(element.__handle, name))
            continue;
          /* No size or place lies between a length and a keyword. */
          if (/^(?:top|right|bottom|left|margin.*|.*(?:width|height|basis))$/.test(name)
              ? /^(?:auto|none|min-|max-|fit-|content)|\n(?:auto|none|min-|max-|fit-|content)/
                .test(before + "\n" + after)
              : name.endsWith("-size") && layerSizesJump(before, after)) continue;
          let index = -1;
          for (let at = 0; at < properties.length; at++)
            if (properties[at] === name || properties[at] === "all")
              index = at;
          const duration = index < 0 ? 0 : Math.max(0, durations[index]),
            delay = index < 0 ? 0 : delays[index];
          /* One that has not moved yet still shows the value it left:
             going back there ends it, with nothing to run. */
          const from = state.running.has(name) &&
              globalThis.__tilefinchTransitionWaiting(element.__handle, name)
            ? state.running.get(name) : before;
          if (duration + delay <= 0 || from === after) {
            if (state.running.delete(name))
              globalThis.__tilefinchCancelTransition(element, name);
            continue;
          }
          state.running.set(name, from);
          globalThis.__tilefinchStartTransition(
            element, name, duration, delay, "stylesheet");
        }
        /* A property a class just named in transition-property starts being
           sampled from here. */
        const explicit = properties.filter((name) =>
          name !== "all" && name !== "none" &&
          !TRANSITION_SAMPLE.includes(name) && !state.explicit.includes(name));
        if (explicit.length) {
          state.explicit = state.explicit.concat(explicit).slice(0, TRANSITION_EXPLICIT_LIMIT);
          state.names = transitionNames(state);
          transitionBaseline(element, state);
        }
      }
    },
    /* Restores this turn's logged attribute changes on the element and its
       ancestors through the host setters (which queue no mutation records),
       takes the baseline, and reapplies them: the style before the change
       that the page is about to wait on. */
    baselineBeforeRecentChanges = (element, state) => {
      let changes = globalThis.__tilefinchRecentAttributeChanges?.() || [];
      const within = ({ target }) =>
        target === element || target.contains?.(element);
      /* Without a name: the target came into the tree there. */
      for (let at = changes.length - 1; at >= 0; at--)
        if (changes[at].name === null && within(changes[at])) {
          changes = changes.slice(at + 1);
          break;
        }
      const
        /* The style attribute stays: rewriting it through the host would
           drop its CSSOM authorization under a strict CSP. */
        relevant = changes.filter((change) => change.name !== null &&
          String(change.name).toLowerCase() !== "style" && within(change));
      if (!relevant.length) {
        transitionBaseline(element, state);
        return;
      }
      const current = relevant.map((change) => ({
        handle: change.target.__handle,
        name: change.name,
        value: change.target.getAttribute(change.name),
      }));
      const write = (handle, name, value) =>
        value === null
          ? __tilefinchRemoveAttribute(handle, name)
          : __tilefinchSetAttribute(handle, name, String(value));
      try {
        for (let at = relevant.length - 1; at >= 0; at--)
          write(relevant[at].target.__handle, relevant[at].name,
            relevant[at].oldValue);
        transitionBaseline(element, state, true);
      } finally {
        for (const change of current)
          write(change.handle, change.name, change.value);
      }
    };
  /* target: the changed element or its handle; name: the changed attribute
     (with oldValue), undefined for an inline style write, or null for an
     element that has just been watched. */
  let transitionDocumentListener = false;
  publish("__tilefinchTransitionsDirty", (target, name, oldValue) => {
    if (transitionWatched.size === 0) return;
    if (!target || transitionDirty.length >= TRANSITION_DIRTY_LIMIT * 3)
      transitionDirtyAll = true;
    else if (!transitionDirtyAll)
      transitionDirty.push(target, name, oldValue);
    if (transitionCheckQueued) return;
    transitionCheckQueued = true;
    queueMicrotask(checkTransitions);
  });
  /* An inline transition ended: what the watcher sampled while it ran is not
     what the next change starts from. */
  publish("__tilefinchTransitionSettled", (element, name) => {
    const state = transitionWatched.get(element),
      slot = state?.values.length ? state.valueNames.indexOf(name) : -1;
    if (slot < 0) return;
    const snapshot = transitionSnapshot(element, state.valueNames);
    if (snapshot) state.values[slot] = snapshot[3][slot];
  });
  /* An element watched before the page has a stylesheet has no before-change
     style yet. It is taken as soon as there is one, and at the latest ahead
     of the page's own DOMContentLoaded and load handlers: without it the
     first change after them starts nothing. */
  const UNSAMPLED_RETRY_MS = 50,
    UNSAMPLED_RETRIES = 40;
  let unsampledTimer = 0,
    unsampledTries = 0,
    unsampledListening = false;
  const sampleUnsampled = () => {
      let left = false;
      for (const [element, state] of Array.from(transitionWatched)) {
        if (state.values.length) continue;
        transitionBaseline(element, state);
        if (!state.values.length) left = true;
        /* Nor could the walk below its listener tell what transitions. */
        else if (state.observesSubtree)
          discoverTransitionDescendants(element, TRANSITION_DISCOVERY_LIMIT);
      }
      return left;
    },
    retryUnsampled = () => {
      if (unsampledTimer || unsampledTries >= UNSAMPLED_RETRIES) return;
      unsampledTries++;
      unsampledTimer = scheduleReservedTask(() => {
        unsampledTimer = 0;
        if (sampleUnsampled()) retryUnsampled();
      }, UNSAMPLED_RETRY_MS) || 0;
    },
    sampleOnceStyled = () => {
      retryUnsampled();
      if (unsampledListening || document.readyState === "complete") return;
      unsampledListening = true;
      const once = { capture: true, once: true };
      listen(document, "DOMContentLoaded", sampleUnsampled, once);
      listen(globalThis, "load", sampleUnsampled, once);
    };
  const forgetTransitions = (element) => {
    if (transitionWatched.get(element)?.observesSubtree) transitionListeners--;
    transitionWatched.delete(element);
  };
  const watchTransitionElement = (target, observesSubtree = false) => {
    if (!(target instanceof Element) || !(target.__handle > 0)) return;
    const watched = transitionWatched.get(target);
    if (watched) {
      if (observesSubtree && !watched.observesSubtree) {
        watched.observesSubtree = true;
        transitionListeners++;
      }
      return;
    }
    const found = transitionWatched.size - transitionListeners;
    if (found >= TRANSITION_WATCH_LIMIT ||
        (transitionWatched.size >= TRANSITION_WATCH_LIMIT &&
          !domShared.mayGrow(transitionWatched.size))) {
      /* A listener's own element goes last: it finds the others again. */
      let evicted = transitionWatched.keys().next().value;
      if (found > 0)
        for (const [element, held] of transitionWatched)
          if (!held.observesSubtree) {
            evicted = element;
            break;
          }
      forgetTransitions(evicted);
    }
    if (observesSubtree) transitionListeners++;
    const state = {
      names: TRANSITION_SAMPLE,
      values: [],
      valueNames: TRANSITION_SAMPLE,
      explicit: [],
      /* name -> the value it left */
      running: new Map(),
      rendered: false,
      observesSubtree,
    };
    transitionWatched.set(target, state);
    baselineBeforeRecentChanges(target, state);
    if (!state.values.length) sampleOnceStyled();
  };
  /* Transition events bubble. An ancestor listener must also observe
     transitions on descendants, including a class which introduces both
     the transition and its changed value. Bound discovery independently
     of retained watches, and avoid synchronous layout during the walk. */
  const discoverTransitionDescendants = (root, limit) => {
    const found = __tilefinchTransitionDiscover(root.__handle, limit);
    for (let at = 1; at < found.length; at++)
      watchTransitionElement(globalThis.__tilefinchWrap(found[at]));
    //#if TEST_PROBES
    transitionDiscoveryVisits += found[0];
    //#endif
    return found[0];
  };
  publish("__tilefinchWatchTransitions", (target) => {
    /* The events bubble that far, so the whole document is its subtree. */
    if (target === document || target === globalThis) {
      target = document.documentElement;
      transitionDocumentListener = true;
    }
    if (!(target instanceof Element) || !(target.__handle > 0)) return;
    /* Capture/bubble listeners and the event types share one watch.
       Mutations rescan affected observer roots in checkTransitionChanges;
       registering another listener does not change descendant styles. */
    if (transitionWatched.get(target)?.observesSubtree) return;
    watchTransitionElement(target, true);
    discoverTransitionDescendants(target, TRANSITION_DISCOVERY_LIMIT);
    globalThis.__tilefinchTransitionsDirty(target, null);
  });
  /* A reveal followed by a forced geometry/style read establishes the
     before-change style immediately. A later change in this same author task
     can transition; waiting until its microtask would lose that baseline. */
  hostChannel.styleFlushed = () => {
    advanceAnimations(false);
    if (transitionCheckQueued) checkTransitions();
  };
});

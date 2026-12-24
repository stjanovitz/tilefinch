(() => {
  /* Computed-style callers usually already have a canonical CSS name. Let
     the native matcher reject ASCII capitals before entering the per-code-unit
     conversion loop. Capture exec directly so author RegExp prototype changes
     cannot alter this private test; custom-property case remains untouched. */
  const cssUppercase = RegExp.prototype.exec.bind(/[A-Z]/);
  globalThis.__tilefinchCssName = (name) => {
    const text = String(name);
    if (text.startsWith("--")) return text;
    if (text === "cssFloat") return "float";
    const uppercase = cssUppercase(text);
    if (uppercase === null) return text;
    let output = "",
      start = 0;
    for (let at = uppercase.index; at < text.length; at++) {
      const code = text.charCodeAt(at);
      if (code >= 65 && code <= 90) {
        output += text.slice(start, at) + "-" + String.fromCharCode(code + 32);
        start = at + 1;
      }
    }
    return start === 0 ? text : output + text.slice(start);
  };
  const cssName = globalThis.__tilefinchCssName,
    NativeWeakMap = WeakMap,
    defineProperties = Object.defineProperties,
    ownDescriptors = Object.getOwnPropertyDescriptors,
    createObject = Object.create;
  const activeEffects = new Map(),
    authoredTargets = new Map(),
    effectLimit = 32,
    durationLimit = 4000,
    iterationLimit = 8,
    frameLimit = 240,
    longEffectFrameInterval = 32;
  /* CSS motion (the lazy motion.js) clamps parsed timings to the same caps
     the effect scheduler applies. */
  Object.defineProperty(globalThis, "__tilefinchEffectLimits", {
    value: Object.freeze({ duration: durationLimit, iterations: iterationLimit }),
  });
  let effectFramePending = false;
  /* A declaration block is a list of property names: length, style[i],
     item(i) and iteration ([...element.style]) all expose them in order.
     chatgpt.com's streaming renderer spreads a style declaration; without
     an iterator the proxy answered "" for Symbol.iterator and threw. */
  const declaredNames = (text) => {
      const names = new Set();
      let depth = 0, start = 0, source = String(text || "");
      for (let at = 0; at <= source.length && names.size < 512; at++) {
        const character = source[at];
        if (character === "(") depth++;
        else if (character === ")" && depth > 0) depth--;
        else if (at === source.length || (character === ";" && depth === 0)) {
          const part = source.slice(start, at), colon = part.indexOf(":");
          start = at + 1;
          if (colon <= 0) continue;
          const name = cssName(part.slice(0, colon).trim());
          if (name) names.add(name);
        }
      }
      return [...names];
    },
    /* One handler serves every declaration of a kind: `names(target)`
       lists its properties. A shared method reached through the proxy
       finds its declaration under `declarationTarget`. */
    declarationTarget = Symbol(),
    declarationHandler = (names, set) => ({
      get(target, name) {
        if (typeof name === "symbol")
          return name === declarationTarget
            ? target
            : name === Symbol.iterator
              ? function* () { yield* names(target); }
              : name === Symbol.toStringTag
                ? "CSSStyleDeclaration"
                : undefined;
        if (name === "length") return names(target).length;
        const first = name.charCodeAt(0);
        if (first >= 48 && first <= 57 && /^(?:0|[1-9][0-9]*)$/.test(name))
          return names(target)[Number(name)];
        return name in target ? target[name] : target.getPropertyValue(name);
      },
      /* `prop in style` is how jQuery and Modernizr find a property and
         its vendor prefix: answer the declaration's own members, its
         indices and every property name Tilefinch implements. */
      has(target, name) {
        if (name in target) return true;
        if (typeof name !== "string") return name === Symbol.iterator;
        if (name === "length" || name === "parentRule") return true;
        if (/^(?:0|[1-9][0-9]*)$/.test(name))
          return Number(name) < names(target).length;
        return supportedStyleProperty(name);
      },
      set,
    });
  /* Property names as CSSOM exposes them: camelCase (cssFloat, webkitFoo
     and WebkitFoo for -webkit-foo) and the dashed spelling. Custom
     properties are not attributes of the declaration. Answers come from
     the stylesheet engine and are memoized, bounded. */
  const cssSupportsNative = globalThis.__tilefinchCssSupports,
    supportedStyleNames = new Map(),
    supportedStyleProperty = (name) => {
      let answer = supportedStyleNames.get(name);
      if (answer !== undefined) return answer;
      const dashed = /^[wW]ebkit[A-Z]/.test(name)
          ? "-webkit-" + cssName(name.slice(6)).slice(1)
          : /^[a-z][A-Za-z0-9]*$/.test(name)
            ? cssName(name)
            : /^-?[a-z][a-z0-9-]*$/.test(name) && !name.startsWith("--")
              ? name
              : "";
      answer = dashed !== "" && name.length <= 64 &&
        !!cssSupportsNative?.(dashed, "revert-rule");
      if (supportedStyleNames.size < 512) supportedStyleNames.set(name, answer);
      return answer;
    };
  const effectKey = (handle, property) => String(handle) + ":" + property;
  /* The style engine's colour grammar (named colours, #rgb[a], #rrggbb[aa],
     rgb()/rgba(), hsl()/hsla()...), packed as alpha << 24 | rgb. Alpha
     keeps the shortest of two decimals that maps to the same byte, as
     computed colours serialize. Captured before author code runs. */
  const parseColorNative = globalThis.__tilefinchParseColor,
    colorValue = (value) => {
      const packed = parseColorNative(String(value));
      if (packed === null) return null;
      const bits = Number(packed) >>> 0,
        alphaByte = bits >>> 24,
        alpha = Math.round((alphaByte / 255) * 100) / 100;
      return [
        (bits >>> 16) & 255,
        (bits >>> 8) & 255,
        bits & 255,
        Math.round(alpha * 255) === alphaByte
          ? alpha
          : Math.round((alphaByte / 255) * 1000) / 1000,
      ];
    };
  const valueNumbers = /-?(?:[0-9]*\.)?[0-9]+/g,
    unitPattern = /^(?:%|[a-z]*)/i;
  const interpolatorFor = (from, to) => {
    const fromColor = colorValue(from),
      toColor = colorValue(to);
    if (fromColor && toColor)
      return (progress) => {
        const values = fromColor.map(
          (value, index) => value + (toColor[index] - value) * progress,
        );
        return `rgba(${Math.round(values[0])}, ${Math.round(values[1])}, ${Math.round(values[2])}, ${Math.round(values[3] * 1000) / 1000})`;
      };
    const fromParts = String(from).split(valueNumbers),
      toParts = String(to).split(valueNumbers),
      fromNumbers = String(from).match(valueNumbers)?.map(Number) || [],
      toNumbers = String(to).match(valueNumbers)?.map(Number) || [];
    /* A zero may leave its unit out: it takes the other end's. */
    if (fromParts.length === toParts.length)
      for (let index = 0; index < fromNumbers.length; index++) {
        const fromUnit = unitPattern.exec(fromParts[index + 1])[0],
          toUnit = unitPattern.exec(toParts[index + 1])[0];
        if (!fromUnit && toUnit && fromNumbers[index] === 0)
          fromParts[index + 1] = toUnit + fromParts[index + 1];
        else if (!toUnit && fromUnit && toNumbers[index] === 0)
          toParts[index + 1] = fromUnit + toParts[index + 1];
      }
    if (
      fromNumbers.length &&
      fromNumbers.length === toNumbers.length &&
      fromParts.length === toParts.length &&
      fromParts.every((part, index) => part === toParts[index])
    ) {
      return (progress) => {
        let output = fromParts[0];
        for (let index = 0; index < fromNumbers.length; index++) {
          const value =
            fromNumbers[index] +
            (toNumbers[index] - fromNumbers[index]) * progress;
          output +=
            String(Math.round(value * 1000) / 1000) + fromParts[index + 1];
        }
        return output;
      };
    }
    return null;
  };
  /* A transform or filter list with every function at its identity, which
     `none` interpolates with; null when a function has no such form here. */
  const identityList = (value) => {
    const list = String(value);
    if (/matrix|url\(/i.test(list) || !list.includes("(")) return null;
    return list.replace(
      /([a-z0-9-]+)\(([^()]*)\)/gi,
      (whole, name, values) => name + "(" + values.replace(valueNumbers,
        /^(?:scale|brightness|contrast|opacity|saturate)/i.test(name)
          ? "1" : "0") + ")");
  };
  /* A script animation has a value at every point: what cannot be
     interpolated flips half-way, and what is shown at either end of a
     visibility or display change stays shown between them. */
  const animationInterpolator = (property, from, to) => {
    from = String(from);
    to = String(to);
    if (from === to) return () => to;
    let smooth = null;
    if (property === "transform" || property === "filter")
      smooth = from === "none" ? interpolatorFor(identityList(to) || "", to)
        : to === "none" ? interpolatorFor(from, identityList(from) || "")
        : null;
    if (!smooth) smooth = interpolatorFor(from, to);
    if (smooth)
      return (progress) =>
        progress <= 0 ? from : progress >= 1 ? to : smooth(progress);
    const hidden = property === "visibility" ? /^(?:hidden|collapse)$/
      : property === "display" ? /^none$/ : null;
    if (hidden && hidden.test(from) !== hidden.test(to)) {
      const shown = hidden.test(from) ? to : from;
      return (progress) =>
        progress <= 0 ? from : progress >= 1 ? to : shown;
    }
    return (progress) => (progress < 0.5 ? from : to);
  };
  /*
   * What script animations put in an inline declaration, kept apart from
   * what the page wrote there. A slot is one property of one element: its
   * layers are the animations in effect, in the order they started, and the
   * last one with a value is drawn. With none left, the page's own
   * declaration returns. A held (finished, forwards-filling) layer replaces
   * the held ones under it, so a slot keeps at most one beside the running
   * ones. Slots hold no element: a WeakMap value may not reach its key.
   */
  const animatedNodes = new NativeWeakMap();
  let anyAnimatedNode = false;
  const importantValue = /!\s*important\s*$/i,
    inlineValue = (handle, property) =>
      String(__tilefinchStyleGet(handle, property) ?? ""),
    slotFor = (handle, property) => {
      const node = anyAnimatedNode ? globalThis.__tilefinchWrap?.(handle) : null;
      return node ? animatedNodes.get(node)?.slots.get(property) : undefined;
    },
    openSlot = (node, property, authored) => {
      let entry = animatedNodes.get(node);
      if (!entry) {
        entry = {
          bare: __tilefinchGetAttribute(node.__handle, "style") === null,
          slots: new Map(),
        };
        animatedNodes.set(node, entry);
        anyAnimatedNode = true;
      }
      let slot = entry.slots.get(property);
      if (!slot) {
        slot = {
          authored: authored ?? inlineValue(node.__handle, property),
          source: undefined,
          drawn: undefined,
          layers: [],
        };
        entry.slots.set(property, slot);
      }
      return slot;
    },
    /* A declaration that is not the one drawn was written past the style
       object (cssText, setAttribute): it is the page's. */
    readSlot = (handle, property, slot) => {
      const current = inlineValue(handle, property);
      if (slot.drawn !== undefined && current !== slot.drawn) {
        slot.authored = current;
        slot.drawn = undefined;
      }
      return slot.authored;
    },
    drawSlot = (node, property, slot) => {
      const handle = node.__handle,
        authored = readSlot(handle, property, slot);
      let value;
      /* An important declaration outranks an animation. */
      if (!importantValue.test(authored))
        for (let at = slot.layers.length - 1; at >= 0; at--)
          if ((value = slot.layers[at].value) !== undefined) break;
      if (value === undefined) value = authored;
      if (slot.drawn === undefined || slot.source !== value) {
        __tilefinchStyleSet(handle, property, value);
        slot.source = value;
        slot.drawn = inlineValue(handle, property);
      }
      if (slot.layers.length !== 0) return;
      const entry = animatedNodes.get(node);
      if (!entry || entry.slots.get(property) !== slot) return;
      entry.slots.delete(property);
      if (entry.slots.size !== 0) return;
      animatedNodes.delete(node);
      if (entry.bare && __tilefinchGetAttribute(handle, "style") === "")
        __tilefinchRemoveAttribute(handle, "style");
    };
  /*
   * The transition lifecycle: transitionrun when a transition is created,
   * transitionstart after its delay, transitionend after its duration and
   * transitioncancel when a newer change replaces it. An inline effect's
   * frames carry its events; without one (a stylesheet transition, or a
   * value that cannot be interpolated and changes at once) one shared clock
   * does, so they arrive on time either way. Pages that wait for
   * transitionend would otherwise wait forever.
   *
   * The clock keeps a single timer, due at the earliest pending event, in a
   * slot reserved for browser clocks: a page that fills the author timer
   * table cannot strand a transition. A negative delay means the transition
   * began that long ago, so it ends delay + duration after the change.
   *
   * At most transitionRecordLimit transitions run at once. Past it the
   * oldest is completed early (its transitionend is queued) rather than
   * dropped, so no page waiting for it is stranded. Starting one re-arms
   * the clock only when it is due before the armed deadline, without
   * rescanning the others; the clock scans once when it fires.
   */
  const runningTransitions = new Map(),
    transitionEventLimit = 60000,
    transitionRecordLimit = 256,
    /* Diagnostics: records visited by clock scans, early completions,
       and the running count. */
    transitionStats = {
      transitionRecordVisits: 0,
      transitionEvictions: 0,
      get transitionsRunning() { return runningTransitions.size; },
    };
  //#if TEST_PROBES
  /* Host and validation realms only (tests read the bounds). */
  if (globalThis.__tilefinchTestProbes)
    Object.defineProperty(globalThis, "__tilefinchTransitionStats", {
      configurable: false,
      enumerable: false,
      writable: false,
      value: transitionStats,
    });
  //#endif
  /* dom.js's private share, handed over once dom.js builds it: the
     transition and effect clocks take reserved timer slots from it. */
  let domShared = null;
  globalThis.__tilefinchTakeDomShared = (share) => {
    domShared = share;
  };
  let transitionClock = 0,
    transitionClockDue = Infinity;
  const transitionNow = () => {
      const now = Number(globalThis.__tilefinchSchedulerTime?.());
      return Number.isFinite(now) ? now : 0;
    },
    dispatchTransitionEvent = (node, type, property, elapsedMs) => {
      try {
        /* Transitions run only after the bootstrap, so the hardened
           creator exists (dom.js newEvent). */
        const createEvent = globalThis.__tilefinchCreateEvent,
          init = {
            bubbles: true,
            propertyName: property,
            elapsedTime: Math.max(0, elapsedMs) / 1000,
          };
        node.dispatchEvent(createEvent(type, init, "TransitionEvent"));
        if (type === "transitionend" && node.__tilefinchWebkitTransitionEnd)
          node.dispatchEvent(
            createEvent("webkitTransitionEnd", init, "TransitionEvent"));
      } catch (error) {
        globalThis.__tilefinchReportUncaught?.(error, "CSS transition event");
      }
    },
    /* Dispatches whatever of one clocked transition is due. A handler may
       cancel or replace it, so it is looked up again after each event. */
    advanceTransition = (key, record, now) => {
      if (runningTransitions.get(key) !== record) return;
      if (!record.started && now >= record.startAt) {
        record.started = true;
        dispatchTransitionEvent(record.node, "transitionstart",
          record.property, Math.max(0, -record.delay));
        if (runningTransitions.get(key) !== record) return;
      }
      if (record.started && now >= record.endAt) {
        runningTransitions.delete(key);
        dispatchTransitionEvent(record.node, "transitionend",
          record.property, record.duration);
      }
    },
    armTransitionClock = (known = null) => {
      let due = Infinity;
      if (known !== null) {
        due = known;
      } else {
        for (const record of runningTransitions.values()) {
          transitionStats.transitionRecordVisits++;
          if (record.clocked)
            due = Math.min(due, record.started ? record.endAt : record.startAt);
        }
      }
      if (transitionClock && due >= transitionClockDue) return;
      if (transitionClock) domShared.cancelTimer(transitionClock);
      transitionClock = 0;
      transitionClockDue = Infinity;
      if (!Number.isFinite(due)) return;
      transitionClock = domShared.scheduleReservedTask(
        serviceTransitionClock, Math.max(0, Math.ceil(due - transitionNow())));
      /* Only a broken reservation refuses; the next arm retries. */
      if (transitionClock) transitionClockDue = due;
    },
    serviceTransitionClock = () => {
      transitionClock = 0;
      transitionClockDue = Infinity;
      const now = transitionNow(),
        due = [];
      /* Transitions a handler starts wait for the next service. */
      for (const [key, record] of runningTransitions) {
        transitionStats.transitionRecordVisits++;
        if (record.clocked &&
            now >= (record.started ? record.endAt : record.startAt))
          due.push(key, record);
      }
      for (let at = 0; at < due.length; at += 2)
        advanceTransition(due[at], due[at + 1], now);
      armTransitionClock();
    },
    cancelTransition = (key) => {
      const record = runningTransitions.get(key);
      if (!record) return;
      runningTransitions.delete(key);
      const elapsed = transitionNow() - record.createdAt - record.delay;
      queueMicrotask(() =>
        dispatchTransitionEvent(
          record.node, "transitioncancel", record.property,
          Math.min(record.duration, Math.max(0, elapsed))));
    },
    startTransition = (node, property, duration, delay, source,
                       effect = null) => {
      const handle = node?.__handle;
      if (!(handle > 0)) return;
      const key = effectKey(handle, property);
      cancelTransition(key);
      if (runningTransitions.size >= transitionRecordLimit) {
        const [oldestKey, oldest] = runningTransitions.entries().next().value;
        runningTransitions.delete(oldestKey);
        transitionStats.transitionEvictions++;
        queueMicrotask(() => {
          /* An inline transition's frames stop at its end value with it. */
          if (oldest.effect) finishEffectEarly(oldestKey, oldest.effect);
          if (!oldest.started)
            dispatchTransitionEvent(oldest.node, "transitionstart",
              oldest.property, Math.max(0, -oldest.delay));
          dispatchTransitionEvent(oldest.node, "transitionend",
            oldest.property, oldest.duration);
        });
      }
      duration = Math.min(transitionEventLimit, Math.max(0, duration));
      delay = Math.max(-transitionEventLimit,
        Math.min(transitionEventLimit, delay));
      const createdAt = transitionNow(),
        record = {
          node, property, duration, delay, source, createdAt,
          clocked: !effect,
          effect,
          started: false,
          startAt: createdAt + Math.max(0, delay),
          endAt: createdAt + Math.max(0, delay + duration),
        };
      runningTransitions.set(key, record);
      const current = () => runningTransitions.get(key) === record;
      queueMicrotask(() => {
        if (current())
          dispatchTransitionEvent(node, "transitionrun", property,
            Math.max(0, -delay));
      });
      if (effect) {
        effect.transition = {
          started: () => {
            if (!current() || record.started) return;
            record.started = true;
            dispatchTransitionEvent(node, "transitionstart", property,
              Math.max(0, -delay));
          },
          ended: () => {
            if (!current()) return;
            runningTransitions.delete(key);
            dispatchTransitionEvent(node, "transitionend", property, duration);
          },
        };
        return;
      }
      armTransitionClock(Math.min(record.startAt, record.endAt));
    };
  globalThis.__tilefinchStartTransition = startTransition;
  globalThis.__tilefinchCancelTransition = (node, property) => {
    if (node?.__handle > 0) cancelTransition(effectKey(node.__handle, property));
  };
  /* The watcher leaves a property to the inline path while it runs. */
  globalThis.__tilefinchInlineTransition = (handle, property) =>
    runningTransitions.get(effectKey(handle, property))?.source === "inline";
  /* One entry of each computed transition list for a property, by the list
     position that names it (or `all`), cycling shorter lists. */
  const transitionTimeList = (value) =>
      String(value || "").split(",").map((item) => {
        const match = item.trim().match(/^(-?(?:\d+(?:\.\d*)?|\.\d+))(ms|s)$/i);
        return match
          ? Number(match[1]) * (match[2].toLowerCase() === "s" ? 1000 : 1)
          : 0;
      }),
    computedTransitionTiming = (node, property) => {
      const style = getComputedStyle(node),
        properties = String(style.getPropertyValue("transition-property"))
          .split(",").map((item) => item.trim().toLowerCase()),
        durations = transitionTimeList(
          style.getPropertyValue("transition-duration")),
        delays = transitionTimeList(style.getPropertyValue("transition-delay"));
      let index = -1;
      for (let at = 0; at < properties.length; at++)
        if (properties[at] === property || properties[at] === "all")
          index = at;
      if (index < 0) return null;
      return {
        duration: durations[index % durations.length] || 0,
        delay: delays[index % delays.length] || 0,
      };
    };
  const cancelEffect = (key) => {
    const effect = activeEffects.get(key);
    if (!effect) return;
    effect.cancelled = true;
    activeEffects.delete(key);
    authoredTargets.delete(key);
    if (effect.transition) cancelTransition(key);
  };
  /* The effect frame takes a slot reserved for browser clocks, so a page
     that fills the author timer table cannot freeze every effect. */
  const requestEffectFrame = () => {
    if (
      effectFramePending ||
      activeEffects.size === 0 ||
      typeof requestAnimationFrame !== "function"
    )
      return;
    /* Only a broken reservation refuses; the next request retries. */
    effectFramePending = !!domShared.scheduleReservedFrame(runEffectFrame);
  };
  /* The frame visits the effects that were active when it began. Transition
     events run author handlers in the middle of it, and one may cancel or
     replace any effect: each is looked up again before it is touched, and a
     replacement waits for the next frame, so a handler that retargets on
     every start costs a frame per retarget rather than looping here. */
  const frameEffects = [];
  function runEffectFrame(now) {
    effectFramePending = false;
    let running = false;
    for (const [key, effect] of activeEffects) frameEffects.push(key, effect);
    try {
      for (let at = 0; at < frameEffects.length; at += 2)
        if (runEffect(frameEffects[at], frameEffects[at + 1], now))
          running = true;
    } finally {
      frameEffects.length = 0;
    }
    if (running && activeEffects.size !== 0) requestEffectFrame();
  }
  /* One effect's frame; true while it keeps running. */
  function runEffect(key, effect, now) {
    if (activeEffects.get(key) !== effect) return false;
    if (effect.cancelled || effect.state === "idle") {
      activeEffects.delete(key);
      authoredTargets.delete(key);
      return false;
    }
    if (effect.state === "paused") return false;
    /* A new, sought or resumed effect goes on from its time at the first
       frame, whose clock is not performance.now(). It is negative during
       the delay. */
    if (effect.started === undefined)
      effect.started = now - effect.currentTime / effect.rate;
    const elapsed = (now - effect.started) * effect.rate;
    effect.currentTime = elapsed;
    if (elapsed < 0) return true;
    if (effect.ticks === 0) {
      effect.transition?.started();
      if (effect.cancelled || activeEffects.get(key) !== effect)
        return false;
    }
    effect.ticks++;
    const complete =
        elapsed >= effect.duration * effect.iterations ||
        effect.ticks >= frameLimit,
      frameInterval =
        effect.duration > 64 ? longEffectFrameInterval : 0;
    /*
     * rAF remains standards-visible at the scheduler cadence, but a
     * long-running property effect only dirties style at 30 Hz. On the PSP
     * every authored style write can require a layout; avoiding duplicate
     * 16 ms samples halves that steady-state work without delaying short
     * transitions or their completion frame.
     */
    if (
      !complete &&
      effect.lastPresented !== undefined &&
      now - effect.lastPresented < frameInterval
    )
      return true;
    if (complete) {
      completeEffect(key, effect);
      effect.transition?.ended();
      return true;
    }
    effect.writeRaw(effect.property, effectValue(effect, elapsed));
    effect.frames++;
    effect.lastPresented = now;
    return true;
  }
  /* The effect's value `elapsed` into its active time. */
  function effectValue(effect, elapsed) {
    if (effect.backward)
      elapsed = Math.max(0, effect.duration * effect.iterations - elapsed);
    const cycle = Math.min(
        effect.iterations - 1,
        effect.duration > 0 ? Math.floor(elapsed / effect.duration)
          : effect.backward ? 0 : Infinity,
      ),
      linear = effect.duration > 0
        ? Math.min(1, (elapsed - cycle * effect.duration) / effect.duration)
        : effect.backward ? 0 : 1;
    let directed = linear;
    if (
      effect.direction === "reverse" ||
      (effect.direction === "alternate" && cycle % 2 === 1) ||
      (effect.direction === "alternate-reverse" && cycle % 2 === 0)
    )
      directed = 1 - directed;
    /* The effect's easing shapes the iteration's progress, then the
       starting keyframe's easing its interval (the only one: an effect
       interpolates its first and last keyframes). */
    return effect.interpolate(easeProgress(
      effect.keyframeEasing,
      easeProgress(effect.easing, directed),
    ));
  }
  /* Every easing but linear is drawn as smoothstep, which ease resembles. */
  function easeProgress(easing, progress) {
    return easing === "linear"
      ? progress
      : progress * progress * (3 - 2 * progress);
  }
  /* Draws an effect's end and retires it: its end value, or for a script
     animation without a forwards fill the page's own declaration. */
  function completeEffect(key, effect) {
    const end = effectValue(effect, effect.duration * effect.iterations);
    activeEffects.delete(key);
    authoredTargets.delete(key);
    effect.state = "finished";
    if (effect.settle) effect.settle(end);
    else effect.writeRaw(effect.property, end);
  }
  /* A transition completed early (the running-transition bound) ends its
     visual effect too; the caller dispatches its events. */
  function finishEffectEarly(key, effect) {
    if (activeEffects.get(key) !== effect || effect.cancelled) return;
    effect.transition = null;
    completeEffect(key, effect);
  }
  const scheduleEffect = ({
    handle,
    property,
    from,
    to,
    duration,
    delay = 0,
    iterations = 1,
    direction = "normal",
    easing = "ease",
    keyframeEasing = "linear",
    writeRaw,
  }) => {
    const interpolate = interpolatorFor(from, to);
    if (!interpolate || duration <= 0 ||
        typeof requestAnimationFrame !== "function")
      return null;
    const key = effectKey(handle, property);
    cancelEffect(key);
    if (activeEffects.size >= effectLimit) return null;
    const effect = {
      cancelled: false,
      frames: 0,
      ticks: 0,
      lastPresented: undefined,
      property,
      writeRaw,
      state: "running",
      currentTime: -delay,
      rate: 1,
      delay,
      duration,
      direction,
      easing,
      keyframeEasing,
      iterations,
      interpolate,
      started: undefined,
      to,
    };
    activeEffects.set(key, effect);
    authoredTargets.set(key, String(to));
    requestEffectFrame();
    return effect;
  };
  /* Animations Element.animate started and has not yet finished or
     cancelled, for getAnimations(). Bounded by effectLimit through
     scheduleEffect: an animation with no running effect is never listed. */
  const liveAnimations = new Map();
  let animationSequence = 0;
  globalThis.__tilefinchElementAnimations = (node) => {
    const listed = [];
    for (const [animation, target] of liveAnimations)
      if (node === null || target === node) listed.push(animation);
    return listed;
  };
  const keyframeMembers = new Set(["offset", "easing", "composite"]),
    keyframeLimit = 16,
    /* Keyframes as a list with an offset each, from either form: a list,
       or an object of per-property value lists. */
    keyframeList = (keyframes) => {
      if (keyframes === null || keyframes === undefined) return [];
      if (typeof keyframes !== "object")
        throw new TypeError("Keyframes must be an object or a list");
      let frames;
      if (typeof keyframes[Symbol.iterator] === "function") {
        frames = [...keyframes].map((frame) => ({ ...frame }));
        /* The first and last keyframes carry the animation. */
        if (frames.length > keyframeLimit)
          frames.splice(keyframeLimit - 1, frames.length - keyframeLimit);
      } else {
        const byOffset = new Map(),
          list = (value) => Array.isArray(value) ? value
            : value === undefined ? [] : [value],
          offsets = list(keyframes.offset),
          easings = list(keyframes.easing);
        for (const name of Object.keys(keyframes)) {
          if (keyframeMembers.has(name)) continue;
          const values = list(keyframes[name]);
          for (let at = 0; at < values.length; at++) {
            if (at >= keyframeLimit - 1 && at < values.length - 1) continue;
            const offset = typeof offsets[at] === "number" ? offsets[at]
              : values.length === 1 ? 1 : at / (values.length - 1);
            let frame = byOffset.get(offset);
            if (!frame) byOffset.set(offset, (frame = { offset }));
            frame[name] = values[at];
          }
        }
        frames = [...byOffset.values()].sort((a, b) => a.offset - b.offset);
        frames.forEach((frame, at) => {
          if (easings.length) frame.easing = easings[at % easings.length];
        });
      }
      frames.forEach((frame, at) => {
        frame.computedOffset = typeof frame.offset === "number" ? frame.offset
          : frames.length === 1 ? 1 : at / (frames.length - 1);
      });
      return frames;
    };
  keyframeMembers.add("computedOffset");
  /* A validated easing option, linear when absent; throws on an invalid
     one. */
  const timingOption = (value) => {
    const easing = __tilefinchTimingFunction(
      value === undefined ? "linear" : String(value),
    );
    if (easing === null) throw new TypeError("Invalid easing");
    return easing;
  };
  globalThis.__tilefinchAnimateElement = (node, keyframes, options = {}) => {
    options = options == null ? {} : options;
    const frames = keyframeList(keyframes),
      first = frames[0] || {},
      last = frames[frames.length - 1] || {},
      duration =
        typeof options === "number"
          ? Math.min(durationLimit, Math.max(0, Number(options)))
          : Math.min(
              durationLimit,
              Math.max(0, Number(options.duration) || 0),
            ),
      iterations = Math.min(
        iterationLimit,
        Math.max(1, Math.floor(Number(options.iterations) || 1)),
      ),
      endless = Number(options.iterations) === Infinity,
      fill = String(options.fill),
      /* The iteration bound stops an endless animation: it rests at its
         end, unfinished. */
      fillForwards = endless || fill === "forwards" || fill === "both",
      fillBackwards = fill === "backwards" || fill === "both",
      delay = Math.min(
        durationLimit,
        Math.max(0, Number(options.delay) || 0),
      ),
      direction = [
        "normal",
        "reverse",
        "alternate",
        "alternate-reverse",
      ].includes(String(options.direction))
        ? String(options.direction)
        : "normal",
      /* The native validator transition-timing-function uses, so script
         and stylesheet accept the same easings; an invalid one throws. An
         effect's easing defaults to linear (Web Animations); a CSS
         animation passes its own, ease by default. */
      easing = timingOption(options.easing),
      /* A keyframe's easing applies to the interval it starts. */
      keyframeEasing = timingOption(
        Array.isArray(first.easing) ? first.easing[0] : first.easing,
      ),
      properties = [],
      effects = [],
      length = duration * iterations;
    for (const frame of frames)
      for (const name of Object.keys(frame))
        if (!keyframeMembers.has(name) && properties.length < 8 &&
            !properties.includes(name)) properties.push(name);
    let state = "running",
      playbackRate = 1,
      backward = false,
      remaining = 0,
      resolveFinished,
      rejectFinished,
      finished;
    const renewFinished = () => {
        finished = new Promise((resolve, reject) => {
          resolveFinished = resolve;
          rejectFinished = reject;
        });
      },
      handlers = { finish: null, cancel: null },
      announce = (type) =>
        queueMicrotask(() => {
          try {
            animation.dispatchEvent(
              globalThis.__tilefinchCreateEvent(type, {}, "Event"));
          } catch (error) {
            globalThis.__tilefinchReportUncaught?.(error, "animation event");
          }
        }),
      settled = () => {
        liveAnimations.delete(animation);
        if (endless) return;
        state = "finished";
        resolveFinished(animation);
        announce("finish");
      },
      begin = () => {
        remaining = effects.length;
        for (const effect of effects) effect.begin();
        if (remaining !== 0) liveAnimations.set(animation, node);
        else if (effects.length === 0) settled();
      };
    renewFinished();
    for (const authoredName of node?.style ? properties : []) {
      const property = cssName(authoredName),
        holding = frames.filter((frame) => frame[authoredName] !== undefined),
        from = holding[0]?.computedOffset === 0
          ? holding[0][authoredName] : undefined,
        to = holding[holding.length - 1]?.computedOffset === 1
          ? holding[holding.length - 1][authoredName] : undefined;
      /* Only the first and last keyframes are drawn. */
      if (from === undefined && to === undefined) continue;
      const transitionKey = effectKey(node.__handle, property),
        transition = activeEffects.get(transitionKey),
        underlying = from === undefined || to === undefined
          ? getComputedStyle(node).getPropertyValue(property) : "",
        key = transitionKey + "#" + ++animationSequence,
        layer = { value: undefined, held: false },
        authored = transition ? String(transition.to) : undefined;
      cancelEffect(transitionKey);
      let slot = null;
      const effect = {
        ticks: 0,
        frames: 0,
        property,
        state: "running",
        currentTime: 0,
        rate: 1,
        backward: false,
        delay,
        duration,
        direction,
        easing,
        keyframeEasing,
        iterations,
        interpolate: animationInterpolator(
          property, from ?? underlying, to ?? underlying),
        writeRaw(name, value) {
          layer.value = value;
          drawSlot(node, property, slot);
        },
        begin() {
          effect.cancelled = false;
          effect.ticks = 0;
          /* Backward it starts at the end, past the delay. */
          effect.delay = backward ? 0 : delay;
          effect.currentTime = -effect.delay;
          effect.started = effect.lastPresented = undefined;
          effect.state = "running";
          effect.backward = backward;
          effect.rate = playbackRate;
          effect.leave();
          slot = openSlot(node, property, authored);
          slot.layers.push(layer);
          layer.held = false;
          layer.value = effect.delay === 0 || fillBackwards
            ? effectValue(effect, 0) : undefined;
          drawSlot(node, property, slot);
          if (duration === 0 && effect.delay === 0) completeEffect(key, effect);
          else if (activeEffects.size >= effectLimit) {
            /* Covered animations end first; else this one is not drawn. */
            for (const [other, covered] of activeEffects)
              if (covered.covered?.()) {
                completeEffect(other, covered);
                break;
              }
            if (activeEffects.size >= effectLimit) completeEffect(key, effect);
            else activeEffects.set(key, effect);
          } else activeEffects.set(key, effect);
          requestEffectFrame();
        },
        covered: () =>
          slot !== null && slot.layers[slot.layers.length - 1] !== layer,
        leave() {
          const at = slot === null ? -1 : slot.layers.indexOf(layer);
          if (at >= 0) slot.layers.splice(at, 1);
          return at >= 0;
        },
        /* The end: held, dropping the held layers it covers, or gone. */
        settle(end) {
          effect.currentTime = length;
          if (backward ? fillBackwards : fillForwards) {
            layer.value = end;
            layer.held = true;
            const at = slot.layers.indexOf(layer);
            slot.layers = slot.layers.filter(
              (other, index) => index >= at || !other.held);
          } else effect.leave();
          drawSlot(node, property, slot);
          if (--remaining === 0) settled();
        },
        commit() {
          if (layer.value === undefined || !slot) return;
          slot.authored = layer.value;
          drawSlot(node, property, slot);
        },
        /* Moves the effect to a point of its active time, also when paused:
           then what is drawn follows at once. */
        seek(time) {
          effect.currentTime = time;
          effect.started = undefined;
          if (effect.state !== "paused") return;
          const drawn = time < 0
            ? (backward ? fillForwards : fillBackwards)
            : time < length || (backward ? fillBackwards : fillForwards);
          effect.writeRaw(property, drawn
            ? effectValue(effect, Math.min(length, Math.max(0, time)))
            : undefined);
        },
        /* Its time on the animation's timeline, the delay included, and
           back: what script reads and writes. */
        get localTime() {
          return delay +
            (backward ? length - effect.currentTime : effect.currentTime);
        },
        set localTime(time) {
          effect.seek(backward ? length + delay - time : time - delay);
        },
        stop() {
          effect.state = "idle";
          effect.cancelled = true;
          activeEffects.delete(key);
          if (effect.leave()) drawSlot(node, property, slot);
        },
        finish() {
          if (activeEffects.get(key) === effect) completeEffect(key, effect);
        },
      };
      effects.push(effect);
    }
    const animation = Object.defineProperties(
      new globalThis.EventTarget(),
      ownDescriptors({
        id: options.id === undefined ? "" : String(options.id),
        replaceState: "active",
        pending: false,
        get currentTime() {
          return state === "idle" ? null : effects[0]?.localTime || 0;
        },
        set currentTime(value) {
          const time = Number(value) || 0;
          for (const effect of effects) effect.localTime = time;
        },
        get playState() {
          return state;
        },
        get playbackRate() {
          return backward ? -playbackRate : playbackRate;
        },
        set playbackRate(value) {
          this.updatePlaybackRate(value);
        },
        /* Keeps each effect's current time and changes how fast it advances
           from here, as the Web Animations model does. */
        updatePlaybackRate(value) {
          const rate = Number(value);
          if (!Number.isFinite(rate) || rate <= 0) return;
          playbackRate = rate;
          for (const effect of effects) {
            effect.rate = rate;
            effect.started = undefined;
          }
        },
        effect:
          typeof globalThis.KeyframeEffect === "function"
            ? new globalThis.KeyframeEffect(node, frames, options)
            : null,
        get finished() {
          return finished;
        },
        get ready() {
          return Promise.resolve(animation);
        },
        get onfinish() {
          return handlers.finish;
        },
        set onfinish(value) {
          setHandler("finish", value);
        },
        get oncancel() {
          return handlers.cancel;
        },
        set oncancel(value) {
          setHandler("cancel", value);
        },
        play() {
          if (state === "paused") {
            state = "running";
            for (const effect of effects) {
              if (effect.state !== "paused") continue;
              effect.started = undefined;
              effect.state = "running";
            }
            requestEffectFrame();
          } else if (state !== "running") {
            if (state === "finished") renewFinished();
            state = "running";
            begin();
          }
        },
        pause() {
          if (state !== "running") return;
          state = "paused";
          for (const effect of effects)
            if (effect.state === "running") effect.state = "paused";
        },
        /* Runs back from where it is, or from the far end when that way
           there is nothing left. */
        reverse() {
          const times = effects.map((effect) => effect.localTime);
          backward = !backward;
          if (state !== "finished" && state !== "idle")
            for (let at = 0; at < effects.length; at++) {
              const effect = effects[at], time = times[at], end = delay + length;
              effect.backward = backward;
              effect.localTime = backward
                ? (time <= 0 || time > end ? end : time)
                : (time < 0 || time >= end ? 0 : time);
            }
          this.play();
        },
        cancel() {
          if (state === "idle") return;
          const unfinished = state !== "finished";
          state = "idle";
          liveAnimations.delete(animation);
          for (const effect of effects) effect.stop();
          if (unfinished) {
            /* Marked handled: only a page that waits hears of it. */
            finished.catch(() => {});
            rejectFinished(
              new DOMException("The animation was canceled", "AbortError"));
          }
          renewFinished();
          announce("cancel");
        },
        finish() {
          if (state === "idle") {
            state = "running";
            begin();
          }
          for (const effect of effects) effect.finish();
        },
        /* Makes what is drawn now the page's own inline declarations. */
        commitStyles() {
          for (const effect of effects) effect.commit();
        },
        persist() {},
      }),
    );
    /* One listener per handler: it is listed while the handler is set. */
    const callHandler = (event) =>
        handlers[event.type]?.call(animation, event),
      setHandler = (type, value) => {
        const next = typeof value === "function" ? value : null;
        if (next === null) animation.removeEventListener(type, callHandler);
        else if (handlers[type] === null)
          animation.addEventListener(type, callHandler);
        handlers[type] = next;
      };
    if (animation.effect)
      globalThis.__tilefinchBindEffectClock?.(animation.effect, () =>
        effects.length === 0 || state === "idle"
          ? null
          : effects[0].localTime,
      );
    begin();
    return animation;
  };
  const canonicalDisplay = (value) => {
    const raw = String(value).trim().toLowerCase(),
      tokens = raw.split(/\s+/).filter(Boolean);
    if (
      tokens.length === 1 &&
      [
        "none",
        "contents",
        "inline",
        "block",
        "run-in",
        "flow-root",
        "flex",
        "grid",
        "table",
        "ruby",
        "list-item",
        "inline-block",
        "inline-flex",
        "inline-grid",
        "inline-table",
        "table-row-group",
        "table-header-group",
        "table-footer-group",
        "table-row",
        "table-column-group",
        "table-column",
        "table-cell",
        "table-caption",
        "ruby-base",
        "ruby-text",
      ].includes(tokens[0])
    )
      return tokens[0];
    if (tokens.length === 1 && tokens[0] === "flow") return "block";
    const allowed = new Set([
      "block",
      "inline",
      "run-in",
      "flow",
      "flow-root",
      "table",
      "flex",
      "grid",
      "ruby",
      "list-item",
    ]);
    if (
      !tokens.length ||
      tokens.some((token) => !allowed.has(token)) ||
      new Set(tokens).size !== tokens.length
    )
      return null;
    const outer =
        tokens.find((token) => ["block", "inline", "run-in"].includes(token)) ||
        "block",
      inner =
        tokens.find((token) =>
          ["flow", "flow-root", "table", "flex", "grid", "ruby"].includes(
            token,
          ),
        ) || "flow",
      listed = tokens.includes("list-item");
    if (
      tokens.filter((token) => ["block", "inline", "run-in"].includes(token))
        .length > 1 ||
      tokens.filter((token) =>
        ["flow", "flow-root", "table", "flex", "grid", "ruby"].includes(token),
      ).length > 1
    )
      return null;
    if (listed) {
      const prefix = outer === "block" ? "" : outer + " ",
        middle = inner === "flow" ? "" : inner + " ";
      return prefix + middle + "list-item";
    }
    if (outer === "block")
      return inner === "flow"
        ? "block"
        : inner === "flow-root"
          ? "flow-root"
          : inner === "ruby"
            ? "block ruby"
            : inner;
    if (outer === "inline")
      return inner === "flow"
        ? "inline"
        : inner === "flow-root"
          ? "inline-block"
          : inner === "flex"
            ? "inline-flex"
            : inner === "grid"
              ? "inline-grid"
              : inner === "table"
                ? "inline-table"
                : inner === "ruby"
                  ? "ruby"
                  : "inline " + inner;
    return inner === "flow" ? "run-in" : "run-in " + inner;
  };
  const splitTopLevel = (value) => {
    const output = [];
    let start = 0,
      depth = 0;
    value = String(value).trim();
    for (let at = 0; at < value.length; at++) {
      const char = value[at];
      if (char === "(" || char === "[") depth++;
      else if (char === ")" || char === "]") depth = Math.max(0, depth - 1);
      else if (/\s/.test(char) && depth === 0) {
        if (at > start) output.push(value.slice(start, at));
        while (at + 1 < value.length && /\s/.test(value[at + 1])) at++;
        start = at + 1;
      }
    }
    if (start < value.length) output.push(value.slice(start));
    return output;
  };
  const numberPattern = /^[+]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?$/i,
    canonicalNumber = (value) => {
      const number = Number(value);
      return Number.isFinite(number) && number >= 0 ? String(number) : null;
    };
  const sizingProperty = /^(?:(?:min|max)-)?(?:width|height|inline-size|block-size)$/,
    sizingKeyword = /^(?:auto|none|min-content|max-content|fit-content|stretch|contain|inherit|initial|unset|revert|revert-layer|-(?:webkit|moz|ms|o)-[a-z-]+)$/i,
    importantSuffix = /\s*!\s*important\s*$/i;
  /* An inline declaration retains authored shorthands instead of
     allocating an expanded block. Resolve a requested physical width
     when read, in declaration order and with its authored priority. */
  const borderWidthIndex = {
    __proto__: null,
    "border-top-width": 0, "border-right-width": 1,
    "border-bottom-width": 2, "border-left-width": 3,
  };
  const marginSides = ["margin-top", "margin-right", "margin-bottom", "margin-left"],
    marginSideIndex = {
      __proto__: null,
      "margin-top": 0, "margin-right": 1, "margin-bottom": 2, "margin-left": 3,
    },
    paddingSides = ["padding-top", "padding-right", "padding-bottom", "padding-left"],
    paddingSideIndex = {
      __proto__: null,
      "padding-top": 0, "padding-right": 1, "padding-bottom": 2, "padding-left": 3,
    },
    wideValue = /^(?:inherit|initial|unset|revert|revert-layer)$/i,
    marginToken = /^(?:(?:auto|[+-]?0|[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?(?:[a-z]+|%))$|(?:calc|min|max|clamp|anchor-size|env|attr)\()/i;
  /* Every name readBoxSide can match holds its group's word: a style
     attribute without it (most of them) skips the scan. */
  const boxSideWord = { __proto__: null, margin: /margin/i, padding: /padding/i, "": /border/i };
  const readBoxSide = (source, longhand, side, group = "") => {
    source = source.slice(0, 16 * 1024);
    if (!source || !boxSideWord[group].test(source)) return null;
    const shorthand = group || longhand.slice(0, -6),
      widthToken = /^(?:(?:thin|medium|thick|\+?0|\+?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?[a-z]+)$|(?:calc|min|max|clamp)\()/i;
    const valid = group === "padding"
      ? token => marginToken.test(token) && !/^(?:auto$|-(?!0$))/i.test(token)
      : token => (group ? marginToken : widthToken).test(token);
    let start = 0, depth = 0, quote = "", winner = null;
    for (let at = 0; at <= source.length; at++) {
      const ch = source[at];
      if (at < source.length) {
        if (ch === "\\") { at++; continue; }
        if (quote) {
          if (ch === quote) quote = "";
          continue;
        }
        if (ch === "'" || ch === '"') { quote = ch; continue; }
        if (ch === "(") depth++;
        else if (ch === ")" && depth) depth--;
        if (ch !== ";" || depth) continue;
      }
      const colon = source.indexOf(":", start), from = start;
      start = at + 1;
      if (colon < from || colon >= at) continue;
      const property = source.slice(from, colon).trim().toLowerCase();
      if (property !== longhand && property !== shorthand &&
          (group || property !== "border-width" && property !== "border")) continue;
      let value = source.slice(colon + 1, at).trim();
      const important = importantSuffix.test(value);
      if (!important && winner?.important) continue;
      if (important) value = value.replace(importantSuffix, "").trim();
      if (!value) continue;
      if (property !== longhand && !wideValue.test(value)) {
        if (/\bvar\(/i.test(value)) {
          /* Pending shorthand substitution cannot expose a longhand. */
          value = "";
        } else {
          const tokens = splitTopLevel(value);
          if (group || property === "border-width") {
            if (tokens.length < 1 || tokens.length > 4 ||
                !tokens.every(valid))
              continue;
            value = tokens[side] ?? tokens[side % 2] ?? tokens[0];
          } else {
            if (tokens.length > 3) continue;
            value = tokens.find(token => widthToken.test(token)) || "medium";
          }
        }
      } else if (group && !wideValue.test(value) &&
          !valid(value) && !/^var\(/i.test(value)) continue;
      winner = { value: value === "0" ? "0px" : value, important };
    }
    return winner;
  };
  /* Find only a top-level declaration delimiter, not one in a quoted
     string, comment, escape, function, or custom property's component block. */
  const declarationEnd = (text, start = 0) => {
    let depth = 0, quote = "";
    for (let at = start; at < text.length; at++) {
      const ch = text[at];
      if (ch === "\\") { at++; continue; }
      if (quote) {
        if (ch === quote) quote = "";
      } else if (ch === "'" || ch === '"') quote = ch;
      else if (ch === "/" && text[at + 1] === "*") {
        const end = text.indexOf("*/", at + 2);
        if (end < 0) return text.length;
        at = end + 1;
      } else if (ch === "(" || ch === "[" || ch === "{") depth++;
      else if ((ch === ")" || ch === "]" || ch === "}") && depth) depth--;
      else if (ch === ";" && !depth) return at;
    }
    return text.length;
  };
  const withoutBoxSide = (source, name, group, names) => {
    if (source.length > 16 * 1024) return null;
    const parts = [];
    let expanded = false;
    for (let at = 0; at < source.length;) {
      const end = declarationEnd(source, at), part = source.slice(at, end),
        colon = part.indexOf(":"), property = part.slice(0, colon).trim().toLowerCase();
      at = end + 1;
      if (property === name) continue;
      if (property !== group) {
        parts.push(part);
        continue;
      }
      const value = part.slice(colon + 1).trim(), important = importantSuffix.test(value),
        tokens = splitTopLevel(value.replace(importantSuffix, ""));
      /* Pending substitution cannot be expanded into independent values. */
      if (tokens.length < 1 || tokens.length > 4 || /\bvar\(/i.test(value)) return null;
      expanded = true;
      for (let side = 0; side < 4; side++)
        if (names[side] !== name)
          parts.push(names[side] + ": " + (tokens[side] ?? tokens[side % 2] ?? tokens[0])
            + (important ? " !important" : ""));
    }
    if (!expanded) return null;
    const updated = parts.join(";");
    return updated.length <= 16 * 1024 ? updated : null;
  };
  const canonicalFlex = (value) => {
    const raw = String(value).trim().toLowerCase();
    if (raw === "none") return { grow: "0", shrink: "0", basis: "auto" };
    const tokens = splitTopLevel(raw),
      numbers = [],
      bases = [];
    for (const token of tokens) {
      if (numberPattern.test(token) && numbers.length < 2) {
        const number = canonicalNumber(token);
        if (number === null) return null;
        numbers.push(number);
      } else bases.push(token);
    }
    if (bases.length > 1 || numbers.length > 2) return null;
    if (numbers.length === 0)
      return bases.length === 1
        ? { grow: "1", shrink: "1", basis: bases[0] }
        : null;
    return {
      grow: numbers[0],
      shrink: numbers[1] || "1",
      basis: bases[0] || "0%",
    };
  };
  const canonicalOutline = (value) => {
    const tokens = splitTopLevel(value);
    if (tokens.length === 1) return tokens[0] === "0" ? "0px" : tokens[0];
    const styles = new Set([
        "auto",
        "none",
        "dotted",
        "dashed",
        "solid",
        "double",
        "groove",
        "ridge",
        "inset",
        "outset",
      ]),
      widths = new Set(["thin", "medium", "thick"]);
    let color = "",
      style = "",
      width = "";
    for (const token of tokens) {
      if (styles.has(token) && !style) style = token;
      else if (
        (widths.has(token) ||
          token === "0" ||
          /^(?:\d*\.)?\d+(?:px|em|ex|rem|%)$/i.test(token) ||
          /^calc\(/i.test(token)) &&
        !width
      )
        width = token === "0" ? "0px" : token;
      else color = color ? color + " " + token : token;
    }
    return [color, style, width].filter(Boolean).join(" ");
  };
  const canonicalTextTransform = (value) => {
    const tokens = splitTopLevel(value);
    if (tokens.length < 2) return String(value).trim();
    const order = [
      "none",
      "capitalize",
      "uppercase",
      "lowercase",
      "math-auto",
      "full-width",
      "full-size-kana",
    ];
    return tokens
      .slice()
      .sort((left, right) => order.indexOf(left) - order.indexOf(right))
      .join(" ");
  };
  const canonicalObjectPosition = (value) => {
    const tokens = splitTopLevel(value);
    if (tokens.length === 1) {
      if (tokens[0] === "center") return "center";
      if (tokens[0] === "top" || tokens[0] === "bottom")
        return "center " + tokens[0];
      return tokens[0] + " center";
    }
    const vertical = (token) => token === "top" || token === "bottom";
    if (
      tokens.length === 2 &&
      (vertical(tokens[0]) ||
        (tokens[0] === "center" &&
          (tokens[1] === "left" || tokens[1] === "right")))
    )
      return tokens[1] + " " + tokens[0];
    if (tokens.length === 4 && vertical(tokens[0]))
      return tokens.slice(2).concat(tokens.slice(0, 2)).join(" ");
    return tokens.join(" ");
  };
  const scrollBoxLonghands = {
      "scroll-margin": [
        "scroll-margin-top",
        "scroll-margin-right",
        "scroll-margin-bottom",
        "scroll-margin-left",
      ],
      "scroll-padding": [
        "scroll-padding-top",
        "scroll-padding-right",
        "scroll-padding-bottom",
        "scroll-padding-left",
      ],
    },
    cssWideKeywords = new Set([
      "inherit",
      "initial",
      "revert",
      "revert-layer",
      "unset",
    ]),
    canonicalScrollLength = (value, padding) => {
      const text = String(value).trim().toLowerCase();
      if (cssWideKeywords.has(text)) return text;
      if (padding && text === "auto") return text;
      if (text === "0" || text === "+0" || text === "-0") return "0px";
      if (/^calc\([\s\S]+\)$/i.test(text)) return text;
      const match = text.match(
        /^(-?(?:\d+(?:\.\d*)?|\.\d+))(px|em|ex|rem|ch|vw|vh|vmin|vmax|%)$/i,
      );
      if (!match || (padding && Number(match[1]) < 0)) return null;
      if (!padding && match[2] === "%") return null;
      return String(Number(match[1])) + match[2].toLowerCase();
    },
    canonicalScrollBox = (name, value) => {
      const padding = name.startsWith("scroll-padding"),
        tokens = splitTopLevel(String(value).trim());
      if (!tokens.length || tokens.length > 4) return null;
      if (tokens.length > 1 && tokens.some((token) => cssWideKeywords.has(token)))
        return null;
      const canonical = tokens.map((token) =>
        canonicalScrollLength(token, padding),
      );
      if (canonical.some((token) => token === null)) return null;
      if (canonical.length === 4 && canonical.every((item) => item === canonical[0]))
        return canonical[0];
      return canonical.join(" ");
    },
    expandScrollBox = (value) => {
      const tokens = splitTopLevel(value);
      return [
        tokens[0],
        tokens[1] || tokens[0],
        tokens[2] || tokens[0],
        tokens[3] || tokens[1] || tokens[0],
      ];
    },
    serializeScrollBox = (values) => {
      if (values.some((value) => !value)) return "";
      if (values.every((value) => value === values[0])) return values[0];
      if (values[0] === values[2] && values[1] === values[3])
        return values[0] + " " + values[1];
      if (values[1] === values[3])
        return values[0] + " " + values[1] + " " + values[2];
      return values.join(" ");
    },
    canonicalScrollKeywordPair = (value, allowed, defaultSecond) => {
      const tokens = splitTopLevel(String(value).trim().toLowerCase());
      if (
        !tokens.length ||
        tokens.length > 2 ||
        tokens.some((token) => !allowed.has(token))
      )
        return null;
      if (tokens.length === 2 && tokens[1] === defaultSecond) return tokens[0];
      if (tokens.length === 2 && tokens[0] === tokens[1]) return tokens[0];
      return tokens.join(" ");
    },
    canonicalScrollbarColor = (value) => {
      const tokens = splitTopLevel(String(value).trim().toLowerCase());
      if (tokens.length === 1 && (tokens[0] === "auto" || cssWideKeywords.has(tokens[0])))
        return tokens[0];
      if (tokens.length !== 2 || tokens.includes("auto")) return null;
      const color = (token) => {
        const match = token.match(/^#([0-9a-f]{6})$/i);
        if (match)
          return `rgb(${parseInt(match[1].slice(0, 2), 16)}, ${parseInt(
            match[1].slice(2, 4),
            16,
          )}, ${parseInt(match[1].slice(4, 6), 16)})`;
        return /^(?:[a-z]+|rgba?\([^)]*\))$/i.test(token) ? token : null;
      };
      const first = color(tokens[0]),
        second = color(tokens[1]);
      return first && second ? first + " " + second : null;
    },
    canonicalCursor = (value) => {
      let text = String(value).trim();
      const keywords = new Set([
        "auto", "default", "none", "context-menu", "help", "pointer",
        "progress", "wait", "cell", "crosshair", "text", "vertical-text",
        "alias", "copy", "move", "no-drop", "not-allowed", "grab",
        "grabbing", "e-resize", "n-resize", "ne-resize", "nw-resize",
        "s-resize", "se-resize", "sw-resize", "w-resize", "ew-resize",
        "ns-resize", "nesw-resize", "nwse-resize", "col-resize",
        "row-resize", "all-scroll", "zoom-in", "zoom-out",
      ]);
      if (keywords.has(text.toLowerCase())) return text.toLowerCase();
      const fallback = text.match(/,\s*([a-z-]+)\s*$/i)?.[1]?.toLowerCase();
      if (!fallback || !keywords.has(fallback)) return null;
      text = text
        .replace(/calc\(\s*(-?\d+(?:\.\d+)?)\s*\+\s*0\s*\)/gi, "calc($1)")
        .replace(
          /image-set\(\s*"([^"]+)"\s+([0-9.]+x)/gi,
          'image-set(url("$1") $2',
        )
        .replace(
          /,\s*"([^"]+)"\s+([0-9.]+x)/gi,
          ', url("$1") $2',
        );
      return text;
    };
  const canonicalAlignment = (kind, value) => {
      value = splitTopLevel(String(value).trim().toLowerCase()).join(" ");
      if (!value) return null;
      if (value === "first baseline") value = "baseline";
      const baseline = value === "baseline" || value === "last baseline",
        distribution = [
          "space-between",
          "space-around",
          "space-evenly",
        ].includes(value),
        position = [
          "center",
          "start",
          "end",
          "self-start",
          "self-end",
          "flex-start",
          "flex-end",
        ].includes(value),
        contentPosition = [
          "center",
          "start",
          "end",
          "flex-start",
          "flex-end",
        ].includes(value),
        side = value === "left" || value === "right",
        overflowPosition =
          /^(?:safe|unsafe) (?:center|start|end|self-start|self-end|flex-start|flex-end)$/.test(
            value,
          ),
        overflowContentPosition =
          /^(?:safe|unsafe) (?:center|start|end|flex-start|flex-end)$/.test(
            value,
          ),
        overflowSide = /^(?:safe|unsafe) (?:left|right)$/.test(value);
      if (kind === "align-items")
        return ["normal", "stretch"].includes(value) ||
          baseline ||
          position ||
          overflowPosition
          ? value
          : null;
      if (kind === "justify-items")
        return ["normal", "stretch", "legacy"].includes(value) ||
          baseline ||
          position ||
          side ||
          overflowPosition ||
          overflowSide ||
          /^(?:legacy (?:left|right|center)|(?:left|right|center) legacy)$/.test(
            value,
          )
          ? /^(?:left|right|center) legacy$/.test(value)
            ? "legacy " + value.split(" ")[0]
            : value
          : null;
      if (kind === "align-self" || kind === "justify-self")
        return ["auto", "normal", "stretch"].includes(value) ||
          baseline ||
          position ||
          (kind === "justify-self" && side) ||
          overflowPosition ||
          (kind === "justify-self" && overflowSide)
          ? value
          : null;
      if (kind === "align-content")
        return ["normal", "stretch"].includes(value) ||
          distribution ||
          baseline ||
          contentPosition ||
          overflowContentPosition
          ? value
          : null;
      if (kind === "justify-content")
        return ["normal", "stretch"].includes(value) ||
          distribution ||
          contentPosition ||
          side ||
          overflowContentPosition ||
          overflowSide
          ? value
          : null;
      return null;
    },
    canonicalAlignmentPair = (value, firstKind, secondKind) => {
      const tokens = splitTopLevel(String(value).trim().toLowerCase());
      if (!tokens.length) return null;
      const whole = tokens.join(" "),
        firstWhole = canonicalAlignment(firstKind, whole),
        secondWhole = canonicalAlignment(secondKind, whole);
      if (firstWhole !== null && secondWhole !== null)
        return [firstWhole, secondWhole];
      if (
        firstKind === "align-content" &&
        secondKind === "justify-content" &&
        ["baseline", "last baseline"].includes(firstWhole)
      )
        return [firstWhole, "start"];
      for (let at = 1; at < tokens.length; at++) {
        const first = canonicalAlignment(firstKind, tokens.slice(0, at).join(" ")),
          second = canonicalAlignment(secondKind, tokens.slice(at).join(" "));
        if (first !== null && second !== null) return [first, second];
      }
      return null;
    };
  const modernCssWide = new Set([
      "inherit", "initial", "unset", "revert", "revert-layer",
    ]),
    canonicalModernMobile = (name, value) => {
      const lower = value.toLowerCase();
      if (modernCssWide.has(lower)) return lower;
      if (name === "-webkit-user-select") name = "user-select";
      if (name === "-webkit-text-size-adjust") name = "text-size-adjust";
      if (name === "user-select")
        return ["auto", "text", "none", "all"].includes(lower)
          ? lower : null;
      if (name === "touch-action") {
        if (["auto", "none", "manipulation", "pan-x", "pan-y"].includes(
          lower,
        )) return lower;
        const tokens = splitTopLevel(lower);
        return tokens.length === 2 && tokens.includes("pan-x")
          && tokens.includes("pan-y") ? "pan-x pan-y" : null;
      }
      if (name === "resize")
        return [
          "none", "both", "horizontal", "vertical", "block", "inline",
        ].includes(lower) ? lower : null;
      if (name === "text-size-adjust") {
        if (lower === "auto" || lower === "none") return lower;
        const match = lower.match(/^(?:0|[0-9]+(?:\.[0-9]+)?)%$/);
        return match && Number(lower.slice(0, -1)) <= 250 ? lower : null;
      }
      if (name === "text-wrap-style")
        return ["auto", "balance", "pretty"].includes(lower) ? lower : null;
      if (name === "text-wrap") {
        const tokens = splitTopLevel(lower);
        if (tokens.length === 1) {
          if (tokens[0] === "auto" || tokens[0] === "wrap") return "wrap";
          return ["balance", "pretty"].includes(tokens[0])
            ? tokens[0] : null;
        }
        if (tokens.length === 2 && tokens.includes("wrap")) {
          const style = tokens.find((token) => token !== "wrap");
          if (style === "auto") return "wrap";
          return ["balance", "pretty"].includes(style) ? style : null;
        }
        return null;
      }
      if (name === "isolation")
        return lower === "auto" || lower === "isolate" ? lower : null;
      if (name === "translate") {
        if (lower === "none") return lower;
        const tokens = splitTopLevel(lower);
        if (tokens.length === 3
            && /^(?:0|0(?:\.0+)?px)$/.test(tokens[2])) tokens.pop();
        if (tokens.length < 1 || tokens.length > 2) return null;
        for (let at = 0; at < tokens.length; at++) {
          if (/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:px|%)?$/.test(tokens[at])) {
            if (!/[a-z%]$/i.test(tokens[at])) {
              if (Number(tokens[at]) !== 0) return null;
              tokens[at] = "0px";
            }
            continue;
          }
          return null;
        }
        if (tokens.length === 2 && tokens[1] === "0px") tokens.pop();
        return tokens.join(" ");
      }
      if (name === "rotate") {
        if (lower === "none") return lower;
        const match = lower.match(
          /^([+-]?(?:\d+(?:\.\d*)?|\.\d+))(deg|turn)$/,
        );
        if (!match) return null;
        const degrees = Number(match[1]) * (match[2] === "turn" ? 360 : 1);
        return Number.isFinite(degrees) && Math.abs(degrees / 90
          - Math.round(degrees / 90)) < 1e-7 ? lower : null;
      }
      if (name === "scale") {
        if (lower === "none") return lower;
        const tokens = splitTopLevel(lower);
        if (tokens.length < 1 || tokens.length > 2
            || tokens.some((token) => !/^(?:\d+(?:\.\d*)?|\.\d+)$/.test(token))) {
          return null;
        }
        if (tokens.length === 2 && Number(tokens[0]) !== Number(tokens[1])) {
          return null;
        }
        return String(Number(tokens[0]));
      }
      if ([
        "border-start-start-radius", "border-start-end-radius",
        "border-end-start-radius", "border-end-end-radius",
      ].includes(name)) {
        if (lower === "0") return "0px";
        return /^(?:\d+(?:\.\d*)?|\.\d+)px$/.test(lower) ? lower : null;
      }
      return undefined;
    };
  const canonicalValue = (name, value) => {
    name = cssName(name);
    const raw = String(value),
      trimmed = raw.trim();
    if (trimmed.includes(";") &&
        (trimmed.length > 256 * 1024 || declarationEnd(trimmed) < trimmed.length)) return null;
    if ((name === "color" || name.endsWith("-color") && !name.startsWith("--")) &&
        /^[a-z-]+$/i.test(trimmed) && !wideValue.test(trimmed) &&
        !/^(?:currentcolor|accentcolor(?:text)?|activetext|button(?:border|face|text)|canvas(?:text)?|field(?:text)?|graytext|highlight(?:text)?|linktext|mark(?:text)?|selecteditem(?:text)?|visitedtext|invert|auto)$/i.test(trimmed) &&
        parseColorNative(trimmed) === null) return null;
    const modern = canonicalModernMobile(name, trimmed);
    if (modern !== undefined) return modern;
    if (name === "display") return canonicalDisplay(raw);
    if (name === "font-weight") {
      const lower = trimmed.toLowerCase();
      if (wideValue.test(lower) || /^(?:normal|bold|bolder|lighter)$/.test(lower)) return lower;
      if (/^(?:var|calc|min|max|clamp|env|attr)\(/.test(lower) || trimmed.includes("/*"))
        return trimmed;
      const numeric = Number(lower);
      return numberPattern.test(lower) && numeric >= 1 && numeric <= 1000
        ? String(numeric) : null;
    }
    /* Reject invalid bare sizing keywords without gating valid functions,
       CSS-wide keywords, custom properties, or unsupported length units
       on the device layout engine's feature coverage. */
    if (sizingProperty.test(name) && /^[a-z-]+$/i.test(trimmed) &&
        (!sizingKeyword.test(trimmed) ||
         trimmed.toLowerCase() === "none" && !name.startsWith("max-")))
      return null;
    if (scrollBoxLonghands[name]) return canonicalScrollBox(name, trimmed);
    if (
      name.startsWith("scroll-margin-") ||
      name.startsWith("scroll-padding-")
    )
      return canonicalScrollLength(
        trimmed,
        name.startsWith("scroll-padding-"),
      );
    if (name === "scroll-snap-type") {
      if (trimmed.toLowerCase() === "none") return "none";
      const tokens = splitTopLevel(trimmed.toLowerCase());
      if (
        !tokens.length ||
        tokens.length > 2 ||
        !["x", "y", "block", "inline", "both"].includes(tokens[0]) ||
        (tokens.length === 2 &&
          !["mandatory", "proximity"].includes(tokens[1]))
      )
        return null;
      return tokens[1] === "proximity" ? tokens[0] : tokens.join(" ");
    }
    if (name === "scroll-snap-align")
      return canonicalScrollKeywordPair(
        trimmed,
        new Set(["none", "start", "end", "center"]),
        "",
      );
    if (name === "scroll-snap-stop")
      return ["normal", "always"].includes(trimmed.toLowerCase())
        ? trimmed.toLowerCase()
        : null;
    if (name === "overscroll-behavior")
      return canonicalScrollKeywordPair(
        trimmed,
        new Set(["auto", "contain", "none", "chain"]),
        "",
      );
    if (
      [
        "overscroll-behavior-x",
        "overscroll-behavior-y",
        "overscroll-behavior-inline",
        "overscroll-behavior-block",
      ].includes(name)
    )
      return ["auto", "contain", "none", "chain"].includes(
        trimmed.toLowerCase(),
      )
        ? trimmed.toLowerCase()
        : null;
    if (name === "scrollbar-width")
      return ["auto", "thin", "none"].includes(trimmed.toLowerCase())
        ? trimmed.toLowerCase()
        : null;
    if (name === "scrollbar-color") return canonicalScrollbarColor(trimmed);
    if (name === "cursor") return canonicalCursor(trimmed);
    if (
      (name === "flex-grow" || name === "flex-shrink") &&
      numberPattern.test(trimmed)
    )
      return canonicalNumber(trimmed);
    if (
      [
        "width",
        "min-width",
        "max-width",
        "height",
        "min-height",
        "max-height",
        "flex-basis",
      ].includes(name) &&
      numberPattern.test(trimmed) &&
      Number(trimmed) === 0
    )
      return "0px";
    if (name === "gap") {
      const values = splitTopLevel(trimmed);
      return values.length === 2 && values[0] === values[1]
        ? values[0]
        : trimmed;
    }
    if (
      [
        "align-items",
        "justify-items",
        "align-self",
        "justify-self",
        "align-content",
        "justify-content",
      ].includes(name)
    )
      return canonicalAlignment(name, trimmed);
    if (
      name === "grid-template-columns" ||
      name === "grid-template-rows"
    )
      return trimmed
        .replace(/\[\s*\]\s*/g, "")
        .replace(/\s+/g, " ")
        .replace(/\s+([,)])/g, "$1")
        .trim();
    if (name === "grid-template-areas") {
      if (trimmed === "none") return "none";
      const rows = [];
      let at = 0;
      while (at < trimmed.length) {
        while (at < trimmed.length && /\s/.test(trimmed[at])) at++;
        if (at >= trimmed.length) break;
        const quote = trimmed[at];
        if ((quote !== '"' && quote !== "'") || rows.length >= 8) return null;
        at++;
        const cells = [];
        while (at < trimmed.length && trimmed[at] !== quote) {
          while (at < trimmed.length && /\s/.test(trimmed[at])) at++;
          if (trimmed[at] === quote) break;
          if (cells.length >= 12) return null;
          if (trimmed[at] === ".") {
            while (trimmed[at] === ".") at++;
            cells.push(".");
            continue;
          }
          const start = at;
          while (
            at < trimmed.length &&
            trimmed[at] !== quote &&
            trimmed[at] !== "." &&
            !/\s/.test(trimmed[at])
          ) {
            const code = trimmed.charCodeAt(at);
            if (
              !(
                (code >= 48 && code <= 57) ||
                (code >= 65 && code <= 90) ||
                (code >= 97 && code <= 122) ||
                trimmed[at] === "_" ||
                trimmed[at] === "-" ||
                code >= 128
              )
            )
              return null;
            at++;
          }
          if (start === at) return null;
          cells.push(trimmed.slice(start, at));
        }
        if (at >= trimmed.length || cells.length === 0) return null;
        at++;
        if (rows.length && cells.length !== rows[0].length) return null;
        rows.push(cells);
      }
      if (!rows.length) return null;
      const names = new Set(rows.flat().filter((cell) => cell !== "."));
      if (names.size > 12) return null;
      for (const name of names) {
        let top = rows.length,
          left = rows[0].length,
          bottom = 0,
          right = 0;
        for (let row = 0; row < rows.length; row++)
          for (let column = 0; column < rows[row].length; column++)
            if (rows[row][column] === name) {
              top = Math.min(top, row);
              left = Math.min(left, column);
              bottom = Math.max(bottom, row + 1);
              right = Math.max(right, column + 1);
            }
        for (let row = top; row < bottom; row++)
          for (let column = left; column < right; column++)
            if (rows[row][column] !== name) return null;
      }
      return rows.map((row) => `"${row.join(" ")}"`).join(" ");
    }
    if (name === "outline") return canonicalOutline(trimmed);
    if (name === "text-transform") return canonicalTextTransform(trimmed);
    if (name === "object-position") return canonicalObjectPosition(trimmed);
    if (/var\(/i.test(raw)) {
      const match = trimmed.match(
        /^var\(\s*(--[-_a-zA-Z0-9\u0080-\uFFFF]+)\s*(?:,[\s\S]*)?\)$/,
      );
      if (!match) return null;
    }
    return raw;
  };
  /* Most small documents never read an inline declaration. Keep the shared
     implementation lazy too, rather than increasing their startup heap. */
  const makeInlineStyleFactory = () => {
  const states = new NativeWeakMap(),
    placeLonghands = {
      "place-items": ["align-items", "justify-items"],
      "place-self": ["align-self", "justify-self"],
      "place-content": ["align-content", "justify-content"],
    };
  /* A style declaration retains its handle and optional fallback values,
     not a fresh collection of executable closures for every DOM element. */
  const prototype = {
    authoredStyle() {
      return __tilefinchGetAttribute(this.handle, "style") || "";
    },
      /* A CSSOM write changes the style attribute, which a custom element
         and a MutationObserver can observe. With neither, no before/after
         snapshot is taken (two attribute reads per write); undefined marks
         "not observed" for notifyStyle. Only the outermost write of a
         nested one (setProperty with "" removes) is reported. */
    observedStyle() {
      if (this.writeDepth++) return undefined;
      return globalThis.__tilefinchMutationObserved?.() ||
        (globalThis.__tilefinchCustomElementAttributeChanged &&
          globalThis.__tilefinchWrap?.(this.handle)
            ?.__tilefinchCustomElementState === "custom")
        ? __tilefinchGetAttribute(this.handle, "style")
        : undefined;
    },
    notifyStyle(oldValue) {
        this.writeDepth--;
        if (oldValue === undefined) return;
        const newValue = __tilefinchGetAttribute(this.handle, "style");
        if (newValue === oldValue) return;
        const node = globalThis.__tilefinchWrap?.(this.handle);
        globalThis.__tilefinchCustomElementAttributeChanged?.(
          node,
          "style",
          oldValue || null,
          newValue || null,
          null,
        );
        globalThis.__tilefinchQueueStyleMutation?.(node, oldValue);
    },
    writeRaw(name, value) {
        try {
          if (__tilefinchStyleSet(this.handle, name, value)) {
            this.cssomFallback?.delete(name);
            globalThis.__tilefinchQueueFocusFixup?.(this.handle);
            return true;
          }
        } catch (error) {
          if (error !== null) throw error;
        }
        if (value === "") this.cssomFallback?.delete(name);
        else (this.cssomFallback || (this.cssomFallback = new Map())).set(name, value);
        return true;
    },
    write(name, value) {
        const handle = this.handle;
        const key = effectKey(handle, name);
        cancelEffect(key);
        /* Under a script animation the page's value waits for its end. */
        const slot = slotFor(handle, name);
        if (slot) {
          /* Written, then read back as the style engine spells it; a value
             it refuses changes nothing. */
          if (!__tilefinchStyleSet(handle, name, value)) return true;
          slot.authored = inlineValue(handle, name);
          slot.drawn = undefined;
          drawSlot(globalThis.__tilefinchWrap(handle), name, slot);
          return true;
        }
        if (
          value === "" ||
          name.startsWith("transition") ||
          name.startsWith("animation")
        ) {
          const written = this.writeRaw(name, value);
          if (name.startsWith("animation")) {
            try {
              globalThis.__tilefinchEnsureMotionBootstrap?.();
            } catch {}
            globalThis.__tilefinchBeginMotionObservation?.();
            globalThis.__tilefinchMotionRecheck?.();
          }
          return written;
        }
        /* Tilefinch currently retains transition timing from inline style.
           Avoid computing the property's old value on the overwhelmingly
           common path where this element has no transition declaration. */
        /* Inline transition declarations live in the style attribute, so
           one read and a plain search (a pattern walks a long attribute many
           times slower) rule them out before the two declaration lookups. */
        const authored = this.authoredStyle(), transitionHint =
          ((authored.includes("ransition") || authored.includes("RANSITION")) &&
            (__tilefinchStyleGet(handle, "transition-duration") ||
              __tilefinchStyleGet(handle, "transition"))) ||
          this.cssomFallback?.get("transition-duration") ||
          this.cssomFallback?.get("transition");
        if (!transitionHint) {
          const written = this.writeRaw(name, value);
          globalThis.__tilefinchTransitionsDirty?.(handle);
          return written;
        }
        const node = globalThis.__tilefinchWrap?.(handle),
          before = node
            ? getComputedStyle(node).getPropertyValue(name)
            : "";
        if (!this.writeRaw(name, value) || !node) return true;
        const timing = computedTransitionTiming(node, name);
        if (
          timing &&
          Math.max(0, timing.duration) + timing.delay > 0 &&
          before &&
          String(before) !== String(value)
        ) {
          let effect = null;
          if (timing.duration > 0) {
            this.writeRaw(name, before);
            effect = scheduleEffect({
              handle,
              property: name,
              from: before,
              to: value,
              duration: Math.min(durationLimit, timing.duration),
              /* A negative delay starts the effect part-way through. */
              delay: Math.min(durationLimit, timing.delay),
              writeRaw: (property, next) => this.writeRaw(property, next),
            });
            if (!effect) this.writeRaw(name, value);
          }
          startTransition(node, name, timing.duration, timing.delay, "inline",
            effect);
        }
        globalThis.__tilefinchTransitionsDirty?.(handle);
        return true;
    },
    clearFlex() {
        this.write("flex", "");
        this.write("flex-grow", "");
        this.write("flex-shrink", "");
        this.write("flex-basis", "");
    },
    clearPlace(name) {
        const longhands = placeLonghands[name];
        this.write(name, "");
        this.write(longhands[0], "");
        this.write(longhands[1], "");
    },
  };
  const descriptors = ownDescriptors({
      item(index) {
        return declaredNames(states.get(this).authoredStyle())[
          Number(index) >>> 0] ?? "";
      },
      get cssText() {
        return states.get(this).authoredStyle();
      },
      set cssText(value) {
        const state = states.get(this), oldValue = state.observedStyle();
        try {
          /* [LegacyNullToEmptyString]: null clears, as "" does. */
          value = value === null ? "" : String(value);
          __tilefinchSetAttribute(state.handle, "style", value);
          globalThis.__tilefinchTransitionsDirty?.(state.handle);
          globalThis.__tilefinchQueueFocusFixup?.(state.handle);
        } finally {
          state.notifyStyle(oldValue);
        }
      },
      setProperty(name, value, priority = "") {
        const state = states.get(this), oldValue = state.observedStyle();
        try {
        name = cssName(name);
        if (name === "--") return;
        /* [LegacyNullToEmptyString]: `style.x = null` removes x. */
        value = value === null ? "" : String(value);
        priority = priority === null ? "" : String(priority).toLowerCase();
        if (value === "") {
          this.removeProperty(name);
          return;
        }
        if (priority !== "" && priority !== "important") return;
        const prioritized = (canonical) =>
          canonical + (priority === "important" ? " !important" : "");
        if (name === "flex") {
          const parsed = canonicalFlex(value);
          if (parsed === null) return;
          state.write("flex", "");
          (
            state.write("flex-grow", prioritized(parsed.grow)) &&
            state.write("flex-shrink", prioritized(parsed.shrink)) &&
            state.write("flex-basis", prioritized(parsed.basis))
          );
          return;
        }
        if (placeLonghands[name]) {
          const longhands = placeLonghands[name],
            parsed = canonicalAlignmentPair(
              value,
              longhands[0],
              longhands[1],
            );
          if (parsed === null) return;
          state.write(name, "");
          (
            state.write(longhands[0], prioritized(parsed[0])) &&
            state.write(longhands[1], prioritized(parsed[1]))
          );
          return;
        }
        if (scrollBoxLonghands[name]) {
          const parsed = canonicalScrollBox(name, value);
          if (parsed === null) return;
          const expanded = expandScrollBox(parsed);
          state.write(name, "");
          scrollBoxLonghands[name].every((longhand, index) =>
            state.write(longhand, prioritized(expanded[index])),
          );
          return;
        }
        const canonical = canonicalValue(name, value);
        if (canonical !== null) state.write(name, prioritized(canonical));
        } finally {
          state.notifyStyle(oldValue);
        }
      },
      getPropertyValue(name) {
        const state = states.get(this);
        name = cssName(name);
        if (name === "flex") {
          const grow = this.getPropertyValue("flex-grow"),
            shrink = this.getPropertyValue("flex-shrink"),
            basis = this.getPropertyValue("flex-basis");
          if (!grow || !shrink || !basis) return "";
          const gp = this.getPropertyPriority("flex-grow"),
            sp = this.getPropertyPriority("flex-shrink"),
            bp = this.getPropertyPriority("flex-basis");
          if (gp !== sp || gp !== bp) return "";
          return grow + " " + shrink + " " + basis;
        }
        if (placeLonghands[name]) {
          const longhands = placeLonghands[name],
            first = this.getPropertyValue(longhands[0]),
            second = this.getPropertyValue(longhands[1]);
          if (!first || !second) return "";
          return first === second ? first : first + " " + second;
        }
        if (scrollBoxLonghands[name])
          return serializeScrollBox(
            scrollBoxLonghands[name].map((longhand) =>
              this.getPropertyValue(longhand),
            ),
          );
        if (name === "margin" || name === "padding") {
          const source = state.authoredStyle();
          const sides = (name === "margin" ? marginSides : paddingSides).map((longhand, side) =>
            readBoxSide(source, longhand, side, name));
          if (sides.every(side => side && side.important === sides[0].important)) {
            const values = sides.map(side => side.value);
            if (values.every(value => !wideValue.test(value) || value === values[0]) &&
                (!wideValue.test(values[0]) || values.every(value => value === values[0]))) {
              if (values.some(Boolean)) return serializeScrollBox(values);
              return __tilefinchStyleGet(state.handle, name) ??
                state.cssomFallback?.get(name) ?? "";
            }
          }
          return "";
        }
        const slot = slotFor(state.handle, name),
          target = slot ? readSlot(state.handle, name, slot)
            : authoredTargets.get(effectKey(state.handle, name));
        const marginSide = marginSideIndex[name], paddingSide = paddingSideIndex[name],
          side = marginSide ?? paddingSide ?? borderWidthIndex[name];
        if (target === undefined && side !== undefined) {
          const declaration = readBoxSide(state.authoredStyle(), name, side,
            marginSide !== undefined ? "margin" : paddingSide !== undefined ? "padding" : "");
          if (declaration !== null) return declaration.value;
        }
        const value = (
          target ??
          __tilefinchStyleGet(state.handle, name) ??
          state.cssomFallback?.get(name) ??
          ""
        );
        return String(value).replace(/\s*!\s*important\s*$/i, "");
      },
      getPropertyPriority(name) {
        const state = states.get(this);
        name = cssName(name);
        const marginSide = marginSideIndex[name], paddingSide = paddingSideIndex[name],
          side = marginSide ?? paddingSide ?? borderWidthIndex[name];
        if (side !== undefined) {
          const declaration = readBoxSide(state.authoredStyle(), name, side,
            marginSide !== undefined ? "margin" : paddingSide !== undefined ? "padding" : "");
          if (declaration !== null) return declaration.important ? "important" : "";
        }
        const longhands = name === "flex"
          ? ["flex-grow", "flex-shrink", "flex-basis"]
          : name === "margin" ? marginSides : name === "padding" ? paddingSides
          : placeLonghands[name] || scrollBoxLonghands[name] || null;
        if (longhands)
          return longhands.every((longhand) =>
            this.getPropertyValue(longhand) !== "" &&
            this.getPropertyPriority(longhand) === "important")
            ? "important" : "";
        const escaped = name.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"),
          pattern = name.startsWith("--")
            ? new RegExp("(?:^|;)\\s*" + escaped +
                "\\s*:[^;]*!\\s*[iI][mM][pP][oO][rR][tT][aA][nN][tT]\\s*(?:;|$)")
            : new RegExp("(?:^|;)\\s*" + escaped +
                "\\s*:[^;]*!\\s*important\\s*(?:;|$)", "i"),
          match = state.authoredStyle().match(pattern);
        return match ? "important" : "";
      },
      removeProperty(name) {
        const state = states.get(this), oldStyle = state.observedStyle();
        try {
          name = cssName(name);
          const old = this.getPropertyValue(name);
          if (name === "flex") state.clearFlex();
          else if (placeLonghands[name]) state.clearPlace(name);
          else if (scrollBoxLonghands[name]) {
            state.write(name, "");
            for (const longhand of scrollBoxLonghands[name])
              state.write(longhand, "");
          }
          else if (marginSideIndex[name] !== undefined || paddingSideIndex[name] !== undefined) {
            const margin = marginSideIndex[name] !== undefined,
              updated = withoutBoxSide(state.authoredStyle(), name,
                margin ? "margin" : "padding", margin ? marginSides : paddingSides);
            if (updated === null) state.write(name, "");
            else this.cssText = updated;
          } else state.write(name, "");
          return old;
        } finally {
          state.notifyStyle(oldStyle);
        }
      },
    });
  const setDeclaration = (target, name, value) => {
    if (name === "cssText") target.cssText = value;
    else target.setProperty(name, value);
    return true;
  };
  const handler = declarationHandler(
    (target) => declaredNames(states.get(target).authoredStyle()),
    setDeclaration);
  return (handle) => {
    const state = createObject(prototype),
      base = defineProperties({}, descriptors);
    state.handle = handle;
    state.cssomFallback = null;
    state.writeDepth = 0;
    states.set(base, state);
    const proxy = new Proxy(base, handler);
    states.set(proxy, state);
    return proxy;
  };
  };
  let inlineStyleFactory;
  globalThis.__tilefinchMakeStyle = (handle) => {
    inlineStyleFactory ||= makeInlineStyleFactory();
    return inlineStyleFactory(handle);
  };
  /* A declaration block kept as text: a detached element's style
     attribute, or a stylesheet rule's block (custom-elements.js).
     `access.read(owner)` gives the text and `access.write(owner, text)`
     takes each change. A page may hold one for every rule of its sheets:
     the methods and the handler are shared, built with the first one, and
     the text is split into declarations only when one is asked for. */
  const makeTextStyleFactory = () => {
  const blockOwner = Symbol(), blockAccess = Symbol(), blockText = Symbol(),
    blockValues = Symbol(), blockImportant = Symbol(),
    declarationLimit = 512,
    splitDeclarations = (source) => {
      if (!/["'(\\]/.test(source)) return source.split(";");
      const parts = [];
      let start = 0, depth = 0, quote = "";
      for (let i = 0; i < source.length; i++) {
        const ch = source[i];
        if (quote) {
          if (ch === "\\" && i + 1 < source.length) { i++; continue; }
          if (ch === quote) quote = "";
          continue;
        }
        if (ch === '"' || ch === "'") quote = ch;
        else if (ch === "(") depth++;
        else if (ch === ")" && depth > 0) depth--;
        else if (ch === ";" && depth === 0) {
          parts.push(source.slice(start, i));
          start = i + 1;
        }
      }
      if (start < source.length) parts.push(source.slice(start));
      return parts;
    },
    /* The declarations by name; the important names apart, once there is
       one. */
    blockDeclarations = (block) => {
      if (block[blockValues] !== null) return block[blockValues];
      const values = Object.create(null);
      let important = null, count = 0;
      for (const part of splitDeclarations(block[blockText])) {
        const at = part.indexOf(":");
        if (at <= 0) continue;
        const name = cssName(part.slice(0, at).trim());
        if (!name) continue;
        const exists = name in values;
        if (!exists && count >= declarationLimit) continue;
        let value = part.slice(at + 1).trim(), priority = false;
        if (value.includes("!") && /!\s*important\s*$/i.test(value)) {
          priority = true;
          value = value.replace(/!\s*important\s*$/i, "").trim();
        }
        if (exists && important?.[name] && !priority) continue;
        values[name] = value;
        if (priority) (important ||= Object.create(null))[name] = true;
        if (!exists) count++;
      }
      block[blockImportant] = important;
      return (block[blockValues] = values);
    },
    setBlockText = (block, text) => {
      block[blockText] = String(text).slice(0, 16 * 1024);
      block[blockValues] = block[blockImportant] = null;
    },
    writeBlock = (block) => {
      const access = block[blockAccess], owner = block[blockOwner];
      try {
        access.write(owner, block[blockText]);
      } catch (error) {
        setBlockText(block, access.read(owner));
        throw error;
      }
    },
    publishBlock = (block) => {
      const values = blockDeclarations(block), important = block[blockImportant];
      block[blockText] = Object.keys(values).slice(0, declarationLimit)
        .map((name) => name + ": " + values[name] +
          (important?.[name] ? " !important" : "")).join("; ");
      writeBlock(block);
    },
    textStyleMethods = {
      get cssText() { return this[declarationTarget][blockText]; },
      set cssText(value) {
        const block = this[declarationTarget];
        setBlockText(block, value === null ? "" : value);
        publishBlock(block);
      },
      setProperty(name, value, priority = "") {
        const block = this[declarationTarget], values = blockDeclarations(block);
        name = cssName(name);
        value = value === null ? "" : String(value);
        priority = priority === null ? "" : String(priority).toLowerCase();
        const present = name in values;
        if (!name || (!present &&
            Object.keys(values).length >= declarationLimit)) return;
        if (value === "") {
          delete values[name];
          if (block[blockImportant]) delete block[blockImportant][name];
        } else if (priority !== "" && priority !== "important") {
          return;
        } else {
          const canonical = canonicalValue(name, value);
          if (canonical === null) return;
          values[name] = canonical;
          if (priority) (block[blockImportant] ||= Object.create(null))[name] = true;
          else if (block[blockImportant]) delete block[blockImportant][name];
        }
        publishBlock(block);
      },
      getPropertyValue(name) {
        return blockDeclarations(this[declarationTarget])[cssName(name)] || "";
      },
      getPropertyPriority(name) {
        const block = this[declarationTarget];
        blockDeclarations(block);
        return block[blockImportant]?.[cssName(name)] ? "important" : "";
      },
      removeProperty(name) {
        const block = this[declarationTarget], values = blockDeclarations(block);
        name = cssName(name);
        const old = values[name] || "";
        delete values[name];
        if (block[blockImportant]) delete block[blockImportant][name];
        publishBlock(block);
        return old;
      },
      item(index) {
        return Object.keys(blockDeclarations(this[declarationTarget]))[
          Number(index) >>> 0] ?? "";
      },
    };
  Object.defineProperty(textStyleMethods, declarationTarget, {
    get() { return this; },
  });
  const textStyleHandler = declarationHandler(
    (block) => Object.keys(block[blockValues] || blockDeclarations(block)),
    (target, name, value) => {
      if (name === "cssText") target.cssText = value;
      else target.setProperty(name, value);
      return true;
    });
  return (owner, access) => {
    const block = Object.create(textStyleMethods);
    block[blockOwner] = owner;
    block[blockAccess] = access;
    setBlockText(block, access.read(owner));
    return new Proxy(block, textStyleHandler);
  };
  };
  let textStyleFactory;
  const makeTextStyle = (owner, access) => {
    textStyleFactory ||= makeTextStyleFactory();
    return textStyleFactory(owner, access);
  };
  globalThis.__tilefinchMakeTextStyle = makeTextStyle;
  const detachedStyleAccess = {
    read: (node) => node.getAttribute("style") || "",
    write(node, text) {
      if (text) node.setAttribute("style", text);
      else node.removeAttribute("style");
    },
  };
  globalThis.__tilefinchMakeDetachedStyle = (node) =>
    makeTextStyle(node, detachedStyleAccess);
})();

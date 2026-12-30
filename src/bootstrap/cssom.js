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
    /* webkitFoo is -webkit-foo too. */
    let output = uppercase.index === 6 && text.startsWith("webkit")
        ? "-" : "",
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
    defineProperty = Object.defineProperty,
    getDescriptor = Object.getOwnPropertyDescriptor,
    setPrototypeOf = Object.setPrototypeOf,
    freezeObject = Object.freeze,
    makeSafe = (Ctor, names) => {
      class Safe extends Ctor {}
      const proto = Safe.prototype, src = Ctor.prototype;
      for (let i = 0; i < names.length; i++) {
        const desc = getDescriptor(src, names[i]);
        if (desc) defineProperty(proto, names[i], desc);
      }
      setPrototypeOf(proto, null);
      freezeObject(proto);
      freezeObject(Safe);
      return Safe;
    },
    SafeSet = makeSafe(Set, [
      "add", "delete", "has", "clear", "forEach", "size",
      "values", "keys", "entries", Symbol.iterator,
    ]),
    SafeMap = makeSafe(Map, [
      "get", "set", "delete", "has", "clear", "forEach", "size",
      "values", "keys", "entries", Symbol.iterator,
    ]),
    SafeWeakMap = makeSafe(WeakMap, ["get", "set", "delete", "has"]),
    NativeWeakMap = SafeWeakMap,
    SafeWeakRef = makeSafe(WeakRef, ["deref"]),
    SafeWeakSet = makeSafe(WeakSet, ["add", "delete", "has"]),
    arrayPush = Function.call.bind(Array.prototype.push),
    arraySplice = Function.call.bind(Array.prototype.splice),
    defineProperties = Object.defineProperties,
    ownDescriptors = Object.getOwnPropertyDescriptors,
    createObject = Object.create;
  defineProperty(globalThis, "__tilefinchSafeCollections", {
    __proto__: null,
    configurable: true,
    value: freezeObject({
      __proto__: null,
      SafeSet, SafeMap, SafeWeakMap, SafeWeakSet, SafeWeakRef,
    }),
  });
  let playerOrder = 0;
  const activeEffects = new SafeMap(),
    authoredTargets = new SafeMap(),
    /* Past this many at once the page's memory decides. */
    effectAllowance = 32,
    /* Milliseconds between two steps of an effect: each can cost a layout,
       so it is lively for a while, then slow, and rests while nobody can
       see it or has touched the page for long. Its time goes on. */
    livelyStep = 32,
    slowStep = 250,
    restingStep = 2000,
    livelyTime = 4000,
    attentionTime = 30000,
    nativeGeometry = globalThis.__tilefinchGeometry,
    nativeActivation = globalThis.__tilefinchUserActivationState,
    performanceSample = globalThis.__tilefinchPerformanceSample;
  let effectFramePending = false;
  /* A declaration block is a list of property names: length, style[i],
     item(i) and iteration ([...element.style]) all expose them in order.
     chatgpt.com's streaming renderer spreads a style declaration; without
     an iterator the proxy answered "" for Symbol.iterator and threw. */
  const
    /* One handler serves every declaration of a kind: `names(target)`
       lists its properties. A shared method reached through the proxy
       finds its declaration under `declarationTarget`. */
    declarationTarget = Symbol(),
    styleInterface = () => __tilefinchRealmGlobal.CSSStyleDeclaration,
    /* The names scripts have written, and the properties they are: each
       write and read of one asks for it. */
    settableNames = new SafeMap(),
    declarationHandler = (names) => ({
      getPrototypeOf: () => styleInterface()?.prototype ?? null,
      get(target, name) {
        if (typeof name === "symbol")
          return name === declarationTarget
            ? target
            : name === Symbol.iterator
              ? function* () { yield* names(target); }
              : name === Symbol.toStringTag
                ? "CSSStyleDeclaration"
                : undefined;
        const known = settableNames.get(name);
        if (known !== undefined) return target.getPropertyValue(known);
        if (name === "length") return names(target).length;
        const first = name.charCodeAt(0);
        if (first >= 48 && first <= 57 && /^(?:0|[1-9][0-9]*)$/.test(name))
          return names(target)[Number(name)];
        if (name === "constructor") return styleInterface();
        return name in target ? target[name]
          : supportedStyleProperty(name) ? target.getPropertyValue(cssName(name))
            : /^[a-z][A-Za-z-]*$/.test(name) ? target.getPropertyValue(cssName(name)) || undefined
              : undefined;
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
      /* A name that is no property is the page's own value on the object. */
      set(target, name, value) {
        if (typeof name === "string") {
          let known = settableNames.get(name);
          if (known === undefined) {
            if (/^(?:length|parentRule|\d+)$/.test(name)) return true;
            if (!(name in target) && keepsStyleProperty(cssName(name))) {
              known = cssName(name);
              if (settableNames.size < 256 && supportedStyleProperty(name))
                settableNames.set(name, known);
            }
          }
          if (known !== undefined) {
            target.setProperty(known, value);
            return true;
          }
        }
        target[name] = value;
        return true;
      },
    });
  /* Property names as CSSOM exposes them: camelCase (cssFloat, webkitFoo
     and WebkitFoo for -webkit-foo) and the dashed spelling. Custom
     properties are not attributes of the declaration. Answers come from
     the stylesheet engine and are memoized, bounded. */
  const quirksMode = globalThis.__tilefinchQuirksMode,
    cssSupportsNative = globalThis.__tilefinchCssSupports,
    supportedStyleNames = new SafeMap(),
    supportedStyleProperty = (name) => {
      let answer = supportedStyleNames.get(name);
      if (answer !== undefined) return answer;
      const dashed = /^(?:W(?=ebkit[A-Z]))?[a-z][A-Za-z0-9]*$/.test(name)
            ? cssName(name)
            : /^-?[a-z][a-z0-9-]*$/.test(name) && !name.startsWith("--")
              ? name
              : "";
      answer = dashed !== "" && name.length <= 64 &&
        !!cssSupportsNative?.(dashed, "revert-rule");
      if (supportedStyleNames.size < 512) supportedStyleNames.set(name, answer);
      return answer;
    };
  const styleAliases = { __proto__: null, "word-wrap": "overflow-wrap", "grid-gap": "gap",
    "grid-row-gap": "row-gap", "grid-column-gap": "column-gap",
    "page-break-inside": "break-inside", "page-break-before": "break-before",
    "page-break-after": "break-after", "-webkit-mask-composite": "mask-composite",
    "-webkit-margin-start": "margin-inline-start", "-webkit-margin-end": "margin-inline-end",
    "-webkit-padding-start": "padding-inline-start", "-webkit-padding-end": "padding-inline-end" },
    ownPrefix = /^-webkit-(?:box-(?:align|direction|flex|ordinal-group|orient|pack|reflect|decoration-break)|text-(?:stroke|fill|security|decorations)|line-|tap-|font-|user-(?:drag|modify)|mask-(?:position-[xy]|box)|border-(?:horizontal|vertical|image)|print|rtl|locale|app-|highlight|hyphenate|ruby|overflow|touch|text-size)/,
    /* The name a declaration block keeps for `name`. */
    resolveStyleName = (name) => styleAliases[name] ?? (name.startsWith("-webkit-") &&
      !ownPrefix.test(name) ? name.slice(8) : name);
  /* Whether a declaration of the dashed `name` stays in a block. */
  const keepsStyleProperty = (name) => name.startsWith("--") ? name !== "--"
    : supportedStyleProperty(name) ||
      (!/^-?(?:ms|moz|o|khtml)-/.test(name) && loadStyleValues().known(name));
  /* The name a method argument asks for. */
  const resolvedNames = new SafeMap();
  const propertyName = (name) => {
    name = String(name);
    let own = resolvedNames.get(name);
    if (own === undefined) {
      own = name.startsWith("--") ? name
        : resolveStyleName(cssUppercase(name) === null ? name : name.toLowerCase());
      if (resolvedNames.size < 256 && own !== "" && !own.startsWith("--"))
        resolvedNames.set(name, own);
    }
    return own;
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
    identity = (value) => value,
    clamp = (value, low, high) => Math.min(high, Math.max(low, value)),
    /* Colours mix with their alpha multiplied in: one that fades out keeps
       its hue. */
    mixColors = (from, to) => (progress) => {
      const alpha = clamp(from[3] + (to[3] - from[3]) * progress, 0, 1),
        channel = (at) => alpha === 0 ? 0 : Math.round(clamp(
          (from[at] * from[3] * (1 - progress) + to[at] * to[3] * progress)
            / alpha, 0, 255));
      return `rgba(${channel(0)}, ${channel(1)}, ${channel(2)}, ${Math.round(alpha * 1000) / 1000})`;
    },
    /* A calc(), a colour, a word, or a number with its unit. */
    valueTokens = /calc\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)|#[0-9a-f]{3,8}\b|(?:rgb|hsl|hwb|lab|lch|oklab|oklch|color)a?\((?:[^()]|\([^()]*\))*\)|-?[a-z_][a-z0-9_-]*|([-+]?(?:\d*\.)?\d+(?:e[-+]?\d+)?)(%|[a-z]+)?/gi,
    valueParts = (value) => {
      const tokens = [], gaps = [],
        gap = (from, to) => gaps.push(value.slice(from, to)
          .replace(/\s+/g, " ").replace(/ ?([,/]) ?/g, "$1 "));
      let end = 0;
      value.replace(valueTokens, (text, number, unit, at) => {
        gap(end, at);
        end = at + text.length;
        tokens.push({ text, number: number === undefined ? NaN : Number(number),
          unit: (unit || "").toLowerCase() });
      });
      gap(end);
      return { tokens, gaps };
    },
    isLength = (token) => /^calc\(/i.test(token.text) ||
      (token.number === token.number && token.unit !== "" &&
        !/^(?:deg|m?s|fr|x|dpi)$/.test(token.unit)),
    mixTokens = (from, to, shape) => {
      if (from.text.toLowerCase() === to.text.toLowerCase())
        return () => to.text;
      const numeric = from.number === from.number && to.number === to.number;
      /* A zero may leave its unit out: it takes the other end's. */
      if (numeric && (from.unit === to.unit ||
          (from.unit === "" && from.number === 0) ||
          (to.unit === "" && to.number === 0))) {
        const unit = to.unit || from.unit,
          positive = shape.positive && from.number >= 0 && to.number >= 0;
        return (progress) => {
          let value = from.number * (1 - progress) + to.number * progress;
          if (positive && value < 0) value = 0;
          return (shape.whole ? Math.round(value)
            : Math.round(value * 10000) / 10000) + unit;
        };
      }
      if (isLength(from) && isLength(to)) {
        const share = (token, part) => numeric
          ? Math.round(token.number * part * 10000) / 10000 + token.unit
          : (token.number === token.number ? token.text : token.text.slice(4))
            + " * " + Math.round(part * 10000) / 10000;
        return (progress) => "calc(" + share(from, 1 - progress) + " + " +
          share(to, progress) + ")";
      }
      const fromColor = colorValue(from.text),
        toColor = fromColor && colorValue(to.text);
      return toColor ? mixColors(fromColor, toColor) : null;
    },
    /* Values that differ only in their numbers and colours. */
    mixText = (from, to, shape) => {
      const fromColor = colorValue(from),
        toColor = fromColor && colorValue(to);
      if (toColor) return mixColors(fromColor, toColor);
      const first = valueParts(from), last = valueParts(to),
        count = first.tokens.length, mixes = [];
      if (count === 0 || count !== last.tokens.length) return null;
      for (let at = 0; at <= count; at++) {
        if (first.gaps[at] !== last.gaps[at]) return null;
        if (at === count) break;
        const mix = mixTokens(first.tokens[at], last.tokens[at], shape);
        if (!mix) return null;
        mixes.push(mix);
      }
      return (progress) => {
        let output = last.gaps[0];
        for (let at = 0; at < count; at++)
          output += mixes[at](progress) + last.gaps[at + 1];
        return output;
      };
    },
    functionPattern = /[a-z][a-z0-9-]*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)/gi,
    /* A transform or filter list with every function at its identity, which
       `none` interpolates with; empty when one has no such form here. */
    identityList = (list) => /matrix|url\(/i.test(list) ? "" : list.replace(
      /([a-z0-9-]+)\(([^()]*)\)/gi,
      (whole, name, values) => name + "(" + values.replace(valueNumbers,
        /^(?:scale|brightness|contrast|opacity|saturate)/i.test(name)
          ? "1" : "0") + ")"),
    /* translateX(), translateY() and scale() alike in their two-axis form. */
    planeForm = (list) => list.replace(
      /(translate|scale)(x|y|3d)?\(((?:[^()]|\([^()]*\))*)\)/gi,
      (whole, kind, axis, values) => {
        const parts = values.split(","), depth = (parts[2] ?? "").trim(),
          scale = kind.toLowerCase() === "scale", still = scale ? "1" : "0px";
        if (parts.length > 2 && depth !== still && (scale || depth !== "0"))
          return whole;
        const [x, y = scale && !axis ? x : still] =
          axis?.toLowerCase() === "y" ? [still, parts[0]] : parts;
        return kind + "(" + x.trim() + ", " + y.trim() + ")";
      }),
    padFunctions = (list, other) => {
      const missing = (other.match(functionPattern) || [])
        .slice((list.match(functionPattern) || []).length);
      return missing.length === 0 ? list
        : list + " " + identityList(missing.join(" "));
    },
    /* Each shadow as its lengths, a colour and `inset`; those the other
       list has more of start from nothing. */
    shadowForm = (value, other, lengths) => {
      const shadows = (text) => text === "none" ? []
          : text.match(/(?:[^,(]|\((?:[^()]|\([^()]*\))*\))+/g) || [],
        form = (shadow, empty) => {
          const parts = splitTopLevel(shadow),
            sizes = parts.filter((part) => /^(?:[-+.\d]|calc\()/i.test(part)),
            colour = parts.find((part) =>
              part !== "inset" && !sizes.includes(part));
          while (sizes.length < lengths) sizes.push("0px");
          /* Lengths first: a text that starts with a colour is mixed as one. */
          return (empty ? sizes.map(() => "0px") : sizes).join(" ") +
            " " + (empty ? "transparent" : colour ?? "currentcolor") +
            (parts.includes("inset") ? " inset" : "");
        }, own = shadows(value), against = shadows(other);
      return own.map((shadow) => form(shadow))
        .concat(against.slice(own.length).map((shadow) => form(shadow, true)))
        .join(", ");
    },
    /* What a keyword stands for among numbers. */
    neutralValues = {
      __proto__: null,
      "letter-spacing": { normal: "0px" },
      "word-spacing": { normal: "0px" },
      translate: { none: "0px" },
      scale: { none: "1" },
      rotate: { none: "0deg" },
      "font-weight": { normal: "400", bold: "700" },
    },
    degrees = { __proto__: null, turn: 360, rad: 180 / Math.PI, grad: 0.9 },
    numberForm = (property, value) =>
      (neutralValues[property]?.[value] ?? value).replace(/([-+]?[\d.]+)(turn|rad|grad)\b/gi,
        (whole, number, unit) =>
          Number(number) * degrees[unit.toLowerCase()] + "deg"),
    interpolatorFor = (property, from, to) => {
      from = numberForm(property, String(from).trim());
      to = numberForm(property, String(to).trim());
      const shape = {
        whole: property === "z-index" || property === "order" ||
          property === "column-count",
        positive: /(?:width|height|size|basis|grow|shrink|gap|radius|count)$|^(?:padding|flex|perspective)/
          .test(property),
      };
      if (property === "transform" || /filter$/.test(property)) {
        if (from === "none") from = identityList(to);
        else if (to === "none") to = identityList(from);
      } else if (property === "box-shadow" || property === "text-shadow") {
        const lengths = property === "box-shadow" ? 4 : 3;
        [from, to] = [shadowForm(from, to, lengths),
          shadowForm(to, from, lengths)];
      } else if (property === "translate" || property === "scale") {
        const pad = (value, other) => {
          const own = splitTopLevel(value);
          while (own.length < splitTopLevel(other).length)
            own.push(property === "scale" ? own[0] : "0px");
          return own.join(" ");
        };
        [from, to] = [pad(from, to), pad(to, from)];
      }
      const mix = mixText(from, to, shape);
      if (mix || property !== "transform") return mix;
      from = planeForm(from);
      to = planeForm(to);
      return mixText(padFunctions(from, to), padFunctions(to, from), shape);
    };
  /* A script animation has a value at every point: what cannot be
     interpolated flips half-way, and what is shown at either end of a
     visibility or display change stays shown between them. */
  const animationInterpolator = (property, from, to) => {
    if (from === to) return () => to;
    const mix = interpolatorFor(property, from, to);
    if (mix)
      return (progress) =>
        progress === 0 ? from : progress === 1 ? to : mix(progress);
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
   * Easings, from the text __tilefinchTimingFunction made of them: each maps
   * the progress of an interval, `before` telling a jump due just there that
   * its time has not come.
   */
  const namedCurves = {
      __proto__: null,
      ease: [0.25, 0.1, 0.25, 1],
      "ease-in": [0.42, 0, 1, 1],
      "ease-out": [0, 0, 0.58, 1],
      "ease-in-out": [0.42, 0, 0.58, 1],
    },
    cubicBezier = ([x1, y1, x2, y2]) => (progress) => {
      /* Past its ends a curve goes on along its tangent. */
      if (progress <= 0)
        return progress * (x1 > 0 ? y1 / x1 : y1 === 0 && x2 > 0 ? y2 / x2 : 0);
      if (progress >= 1)
        return 1 + (progress - 1) * (x2 < 1 ? (y2 - 1) / (x2 - 1)
          : y2 === 1 && x1 < 1 ? (y1 - 1) / (x1 - 1) : 0);
      const curve = (at, first, second) =>
        (((1 - 3 * second + 3 * first) * at + 3 * second - 6 * first) * at +
          3 * first) * at;
      let low = 0, high = 1, at = progress;
      for (let step = 0; step < 20; step++) {
        const off = curve(at, x1, x2) - progress;
        if (Math.abs(off) < 0.00001) break;
        if (off < 0) low = at;
        else high = at;
        const next = at - off / ((3 * (1 - 3 * x2 + 3 * x1) * at +
          2 * (3 * x2 - 6 * x1)) * at + 3 * x1);
        at = next > low && next < high ? next : (low + high) / 2;
      }
      return curve(at, y1, y2);
    },
    stepEasing = (count, position) => (progress, before) => {
      const both = position === "jump-both",
        early = both || position === "start" || position === "jump-start",
        jumps = count + (both ? 1 : position === "jump-none" ? -1 : 0);
      let step = Math.floor(progress * count) + (early ? 1 : 0);
      if (before && (progress * count) % 1 === 0) step--;
      if (progress >= 0 && step < 0) step = 0;
      if (progress <= 1 && step > jumps) step = jumps;
      return step / jumps;
    },
    linearEasing = (stops) => {
      const points = [];
      for (const stop of stops) {
        const parts = stop.split(" "),
          places = parts.filter((part) => part.endsWith("%")),
          value = Number(parts.find((part) => !part.endsWith("%")));
        for (const place of places) points.push([parseFloat(place) / 100, value]);
        if (places.length === 0) points.push([null, value]);
      }
      points[0][0] ??= 0;
      points[points.length - 1][0] ??= 1;
      for (let at = 1, from = 0; at < points.length; at++) {
        if (points[at][0] === null) continue;
        const start = points[from][0],
          end = points[at][0] = Math.max(start, points[at][0]);
        for (let between = from + 1; between < at; between++)
          points[between][0] =
            start + (end - start) * (between - from) / (at - from);
        from = at;
      }
      return (progress) => {
        let at = points.length - 2;
        while (at > 0 && points[at][0] > progress) at--;
        const [start, from] = points[at], [end, to] = points[at + 1];
        return end === start ? (progress < start ? from : to)
          : from + (to - from) * (progress - start) / (end - start);
      };
    },
    easingFunction = (text) => {
      const open = text.indexOf("("),
        name = open < 0 ? text : text.slice(0, open),
        list = open < 0 ? [] : text.slice(open + 1, -1).split(", ");
      return name === "linear" ? (open < 0 ? identity : linearEasing(list))
        : name.startsWith("step")
          ? (open < 0 ? stepEasing(1, name.slice(5))
            : stepEasing(Number(list[0]), list[1] ?? "end"))
          : cubicBezier(namedCurves[name] || list.map(Number));
    };
  /*
   * What script animations put in an inline declaration, kept apart from
   * what the page wrote there. A slot is one property of one element: its
   * layers are the animations in effect, in the order they started, and the
   * last one with a value is drawn. With none left, the page's own
   * declaration returns. A held (finished, forwards-filling) layer replaces
   * the held ones under it, so a slot keeps at most one beside the running
   * ones.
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
          slots: new SafeMap(),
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
  const runningTransitions = new SafeMap(),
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
    defineAnimationInterfaces();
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
        domShared.browserDispatch(node, domShared.trustedEvent(
          globalThis.__tilefinchCreateEvent(type, {
            bubbles: true,
            propertyName: property,
            elapsedTime: Math.max(0, elapsedMs) / 1000,
          }, "TransitionEvent")));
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
      /* Replaced or undone before its first frame: no event ever names it. */
      if (!record.announced) return;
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
          announced: false,
          started: false,
          startAt: createdAt + Math.max(0, delay),
          endAt: createdAt + Math.max(0, delay + duration),
        };
      runningTransitions.set(key, record);
      const current = () => runningTransitions.get(key) === record;
      queueMicrotask(() => {
        if (!current()) return;
        record.announced = true;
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
            globalThis.__tilefinchTransitionSettled?.(node, property);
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
  /* Whether one still shows the value it left: made in this task, or not
     past its delay. */
  globalThis.__tilefinchTransitionWaiting = (handle, property) => {
    const record = runningTransitions.get(effectKey(handle, property));
    return !!record && (!record.announced || transitionNow() < record.startAt);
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
        delays = transitionTimeList(style.getPropertyValue("transition-delay")),
        easings = String(style.getPropertyValue("transition-timing-function"))
          .match(/[a-z-]+(?:\([^()]*\))?/g) || ["ease"];
      let index = -1;
      for (let at = 0; at < properties.length; at++)
        if (properties[at] === property || properties[at] === "all")
          index = at;
      if (index < 0) return null;
      return {
        duration: durations[index % durations.length] || 0,
        delay: delays[index % delays.length] || 0,
        easing: easings[index % easings.length],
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
  /* The effect clock waits in a slot reserved for browser clocks, so a page
     that fills the author timer table cannot freeze every effect. A long
     wait is a plain timer, so that the page can sleep. */
  let effectTimer = 0;
  const requestEffectFrame = (wait = 0) => {
    if (effectFramePending ||
        (activeEffects.size === 0 && restingPlayers.length === 0)) return;
    if (effectTimer) domShared.cancelTimer(effectTimer);
    effectTimer = 0;
    /* Only a broken reservation refuses; the next request retries. */
    if (wait <= slowStep / 4)
      effectFramePending = !!domShared.scheduleReservedFrame(runEffectFrame);
    else if (wait !== Infinity)
      effectTimer = domShared.scheduleReservedTask(() => {
        effectTimer = 0;
        requestEffectFrame();
      }, wait - livelyStep / 2);
  };
  /* The frame visits the effects that were active when it began. Transition
     events run author handlers in the middle of it, and one may cancel or
     replace any effect: each is looked up again before it is touched, and a
     replacement waits for the next frame, so a handler that retargets on
     every start costs a frame per retarget rather than looping here. */
  const frameEffects = [],
    /* Endless animations of elements outside the document, and paused ones
       that pause() took from livePlayers. Held weakly: such an element is
       often one the page has dropped. */
    restingPlayers = [],
    /* The paused ones by element, which keeps them as long as it lives. */
    restingOf = new SafeWeakMap();
  function runEffectFrame(now) {
    effectFramePending = false;
    let wait = Infinity, kept = 0;
    /* In their order: the last of an element's animations covers others.
       One can come to rest again meanwhile, at the end. */
    const resting = restingPlayers.length;
    for (let at = 0; at < resting; at++) {
      const held = restingPlayers[at], player = held.deref(),
        paused = player?.state === "paused" && !livePlayers.has(player);
      if ((paused || player?.state === "running") &&
          !player.node.isConnected) restingPlayers[kept++] = held;
      else if (player?.state === "running") activatePlayer(player);
      else if (paused) drawRested(player);
    }
    arraySplice(restingPlayers, kept, resting - kept);
    activeEffects.forEach((effect, key) => arrayPush(frameEffects, key, effect));
    try {
      for (let at = 0; at < frameEffects.length; at += 2) {
        const key = frameEffects[at], effect = frameEffects[at + 1];
        if (activeEffects.get(key) === effect)
          wait = Math.min(wait, effect === key ? runPlayer(effect, now)
            : runEffect(key, effect, now));
      }
    } finally {
      frameEffects.length = 0;
    }
    requestEffectFrame(
      restingPlayers.length === 0 ? wait : Math.min(wait, restingStep));
  }
  const effectBox = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
  let attentionAt = 0, attentionScroll = 0;
  /* Milliseconds until the effect may draw again, 0 for now. */
  function effectWait(effect, handle, now) {
    effect.since ??= now;
    const lively = now - effect.since < livelyTime,
      step = !lively ? slowStep : effect.duration > 64 ? livelyStep : 0;
    if (effect.lastPresented !== undefined && now - effect.lastPresented < step)
      return effect.lastPresented + step - now;
    if (lively) return 0;
    const scroll = Number(globalThis.scrollY) || 0;
    if ((nativeActivation() & 1) !== 0 || scroll !== attentionScroll) {
      attentionAt = now;
      attentionScroll = scroll;
    }
    let resting = now - Math.max(effect.since, attentionAt) > attentionTime;
    if (!resting) {
      nativeGeometry(handle, effectBox, -1);
      const top = effectBox[1], height = Number(globalThis.innerHeight) || 0;
      resting = !effectBox[2] || top > height || top + effectBox[5] < 0;
    }
    if (!resting) return 0;
    effect.lastPresented = now + restingStep - slowStep;
    return restingStep;
  }
  /* One inline transition's frame; milliseconds until its next. */
  function runEffect(key, effect, now) {
    if (effect.cancelled) {
      activeEffects.delete(key);
      authoredTargets.delete(key);
      return Infinity;
    }
    /* A new effect goes on from its time at the first frame, whose clock is
       not performance.now(). It is negative during the delay. */
    effect.started ??= now - effect.currentTime;
    const elapsed = effect.currentTime = now - effect.started;
    if (elapsed < 0) return -elapsed;
    if (!effect.begun) {
      effect.begun = true;
      effect.transition?.started();
      if (effect.cancelled || activeEffects.get(key) !== effect)
        return Infinity;
    }
    if (elapsed >= effect.duration) {
      completeEffect(key, effect);
      effect.transition?.ended();
      return Infinity;
    }
    let wait = effectWait(effect, effect.handle, now);
    if (wait === 0) {
      effect.writeRaw(effect.property,
        effect.interpolate(effect.ease(elapsed / effect.duration)));
      effect.lastPresented = now;
    }
    return Math.min(wait, effect.duration - elapsed);
  }
  /* Draws a transition's end and retires it. */
  function completeEffect(key, effect) {
    activeEffects.delete(key);
    authoredTargets.delete(key);
    effect.writeRaw(effect.property, effect.interpolate(1));
  }
  /* A transition completed early (the running-transition bound) ends its
     visual effect too; the caller dispatches its events. */
  function finishEffectEarly(key, effect) {
    if (activeEffects.get(key) !== effect || effect.cancelled) return;
    effect.transition = null;
    completeEffect(key, effect);
  }
  const effectFits = () => activeEffects.size < effectAllowance ||
    domShared.mayGrow(activeEffects.size);
  const scheduleEffect = ({
    handle, property, from, to, duration, delay, easing, writeRaw,
  }) => {
    const interpolate = interpolatorFor(property, from, to);
    if (!interpolate || duration <= 0) return null;
    const key = effectKey(handle, property);
    cancelEffect(key);
    if (!effectFits()) return null;
    const effect = {
      cancelled: false,
      begun: false,
      since: undefined,
      lastPresented: undefined,
      handle,
      property,
      writeRaw,
      currentTime: -delay,
      duration,
      ease: easingFunction(easing),
      interpolate: (progress) => progress === 1 ? to : interpolate(progress),
      started: undefined,
      to,
    };
    activeEffects.set(key, effect);
    authoredTargets.set(key, String(to));
    requestEffectFrame();
    return effect;
  };
  /*
   * Web Animations. A player is one animation's state: its effect (target,
   * keyframes and timing, which script may change), its own time, and while
   * it is in play one track per property with the layer it draws. It is
   * active while its time moves.
   */
  const keyframeMembers = new SafeSet(
      ["offset", "computedOffset", "easing", "composite"]),
    enumerated = (value, allowed) => {
      value = String(value);
      if (!allowed.includes(value))
        throw new TypeError("Invalid animation option: " + value);
      return value;
    },
    /* A validated easing, linear when absent; throws on an invalid one. */
    timingOption = (value) => {
      const easing = __tilefinchTimingFunction(
        value === undefined ? "linear" : String(value));
      if (easing === null) throw new TypeError("Invalid easing");
      return easing;
    },
    composites = ["replace", "add", "accumulate", "auto"],
    /* Keyframes as a list with an offset each, from either form: a list,
       or an object of per-property value lists. */
    keyframeList = (keyframes) => {
      if (keyframes === null || keyframes === undefined) return [];
      if (typeof keyframes !== "object")
        throw new TypeError("Keyframes must be an object or a list");
      let frames;
      if (typeof keyframes[Symbol.iterator] === "function") {
        frames = [...keyframes].map((frame) => ({ ...frame }));
      } else {
        const byOffset = new SafeMap(),
          list = (value) => Array.isArray(value) ? value
            : value === undefined ? [] : [value],
          offsets = list(keyframes.offset),
          easings = list(keyframes.easing),
          layered = list(keyframes.composite);
        for (const name of Object.keys(keyframes)) {
          if (keyframeMembers.has(name)) continue;
          const values = list(keyframes[name]);
          for (let at = 0; at < values.length; at++) {
            const offset = typeof offsets[at] === "number" ? offsets[at]
              : values.length === 1 ? 1 : at / (values.length - 1);
            let frame = byOffset.get(offset);
            if (!frame)
              byOffset.set(offset, (frame = { offset, given: at in offsets }));
            frame[name] = String(values[at]);
          }
        }
        frames = [...byOffset.values()].sort((a, b) => a.offset - b.offset);
        frames.forEach((frame, at) => {
          if (easings.length) frame.easing = easings[at % easings.length];
          if (layered.length) frame.composite = layered[at % layered.length];
        });
      }
      let last = 0;
      for (const frame of frames) {
        if (frame.offset !== undefined && frame.offset !== null) {
          const offset = Number(frame.offset);
          if (!(offset >= last && offset <= 1))
            throw new TypeError("Keyframe offsets must rise from 0 to 1");
          frame.offset = last = offset;
        } else frame.offset = null;
        frame.computedOffset = frame.offset;
        frame.easing = timingOption(frame.easing);
        frame.composite = enumerated(frame.composite ?? "auto", composites);
        if (frame.given === false) frame.offset = null;
        delete frame.given;
      }
      /* The rest lie evenly between those with an offset. */
      const count = frames.length;
      if (count !== 0) frames[count - 1].computedOffset ??= 1;
      if (count > 1) frames[0].computedOffset ??= 0;
      for (let at = 1, from = 0; at < count; at++) {
        if (frames[at].computedOffset === null) continue;
        const start = frames[from].computedOffset,
          span = frames[at].computedOffset - start;
        for (let between = from + 1; between < at; between++)
          frames[between].computedOffset =
            start + span * (between - from) / (at - from);
        from = at;
      }
      return frames;
    },
    initialTiming = {
      __proto__: null,
      delay: 0,
      endDelay: 0,
      fill: "auto",
      iterationStart: 0,
      iterations: 1,
      duration: "auto",
      direction: "normal",
      easing: "linear",
    },
    /* `timing` with the members `options` gives. */
    timingWith = (timing, options) => {
      const next = { ...timing },
        given = typeof options === "number" ? { duration: options }
          : options ?? {},
        number = (name, least, most) => {
          if (given[name] === undefined) return;
          const value = Number(given[name]);
          if (!(value >= least && value <= most))
            throw new TypeError("Invalid animation " + name);
          next[name] = value;
        }, most = Number.MAX_VALUE;
      number("delay", -most, most);
      number("endDelay", -most, most);
      number("iterationStart", 0, most);
      number("iterations", 0, Infinity);
      if (given.duration === "auto") next.duration = "auto";
      else number("duration", 0, Infinity);
      if (given.fill !== undefined)
        next.fill = enumerated(given.fill,
          ["none", "forwards", "backwards", "both", "auto"]);
      if (given.direction !== undefined)
        next.direction = enumerated(given.direction,
          ["normal", "reverse", "alternate", "alternate-reverse"]);
      if (given.easing !== undefined) next.easing = timingOption(given.easing);
      return next;
    },
    spanOf = (timing) => timing.duration === "auto" ? 0 : timing.duration,
    activeSpan = (timing) => {
      const duration = spanOf(timing);
      return duration === 0 || timing.iterations === 0 ? 0
        : duration * timing.iterations;
    },
    endOf = (timing) =>
      Math.max(0, timing.delay + activeSpan(timing) + timing.endDelay),
    /* The timing model: the eased progress and the iteration at a local
       time, null where the effect shows nothing. */
    progressAt = (effect, time, backward) => {
      const { timing } = effect, { delay, iterations, direction } = timing,
        duration = spanOf(timing), active = activeSpan(timing),
        end = endOf(timing), nothing = { progress: null, iteration: null };
      if (time === null) return nothing;
      const first = clamp(delay, 0, end), last = clamp(delay + active, 0, end),
        before = time < first || (backward && time === first),
        after = !before && (time > last || (!backward && time === last)),
        fill = timing.fill;
      if ((before && fill !== "backwards" && fill !== "both") ||
          (after && fill !== "forwards" && fill !== "both")) return nothing;
      const spent = clamp(time - delay, 0, active),
        overall = timing.iterationStart + (duration === 0
          ? (before ? 0 : iterations) : spent / duration);
      let simple = overall === Infinity ? timing.iterationStart % 1
        : overall % 1;
      if (simple === 0 && !before && spent === active && iterations !== 0 &&
          (after || active !== 0)) simple = 1;
      const iteration = after && iterations === Infinity ? Infinity
          : Math.floor(overall) - (simple === 1 ? 1 : 0),
        reversed = direction === "reverse" ||
          (direction === "alternate" && iteration % 2 === 1) ||
          (direction === "alternate-reverse" && iteration % 2 !== 1);
      return {
        progress: effect.ease(reversed ? 1 - simple : simple,
          reversed ? after : before),
        iteration,
      };
    },
    buildTracks = (player) => {
      const { effect, node } = player, tracks = [], names = new SafeMap();
      if (!node?.style || effect.pseudo) return tracks;
      for (const frame of effect.frames)
        for (const name of Object.keys(frame))
          if (!keyframeMembers.has(name)) names.set(cssName(name), name);
      for (const [property, name] of names) {
        const keys = [], transitionKey = effectKey(node.__handle, property),
          transition = activeEffects.get(transitionKey);
        let underlying;
        const base = () => underlying ??=
          getComputedStyle(node).getPropertyValue(property);
        for (const frame of effect.frames) {
          if (frame[name] === undefined) continue;
          const added = (frame.composite === "auto"
              ? effect.composite : frame.composite) !== "replace" &&
            (property === "transform" || property === "filter") &&
            base() !== "none";
          keys.push({
            offset: frame.computedOffset,
            value: (added ? base() + " " : "") + String(frame[name]).trim(),
            ease: easingFunction(frame.easing),
            mix: null,
          });
        }
        if (keys.length === 0) continue;
        /* An end no keyframe gives is what the property has without it. */
        if (keys[0].offset !== 0)
          keys.unshift({ offset: 0, value: base(), ease: identity, mix: null });
        if (keys[keys.length - 1].offset !== 1)
          keys.push({ offset: 1, value: base(), ease: identity, mix: null });
        cancelEffect(transitionKey);
        const slot = openSlot(node, property,
            transition ? String(transition.to) : undefined),
          layer = { value: undefined, held: false, player };
        let insertAt = slot.layers.length;
        while (insertAt > 0 && slot.layers[insertAt - 1].player.order > player.order)
          insertAt--;
        arraySplice(slot.layers, insertAt, 0, layer);
        arrayPush(tracks, { property, keys, slot, layer });
      }
      return tracks;
    },
    trackValue = ({ property, keys }, progress) => {
      let at = keys.length - 2;
      while (at > 0 && keys[at].offset > progress) at--;
      const from = keys[at], to = keys[at + 1], span = to.offset - from.offset;
      if (span === 0) return progress < from.offset ? from.value : to.value;
      from.mix ??= animationInterpolator(property, from.value, to.value);
      return from.mix(from.ease((progress - from.offset) / span, false));
    },
    drawPlayer = (player) => {
      const { progress } =
        progressAt(player.effect, player.time, player.rate < 0);
      for (const track of player.tracks) {
        track.layer.value =
          progress === null ? undefined : trackValue(track, progress);
        drawSlot(player.node, track.property, track.slot);
      }
    },
    /* Takes the player's layers away. */
    leaveTracks = (player) => {
      if (player.node) {
        const rested = restingOf.get(player.node);
        if (rested) rested.delete(player);
      }
      for (let i = 0; i < player.tracks.length; i++) {
        const { property, slot, layer } = player.tracks[i];
        let at = -1;
        for (let j = 0; j < slot.layers.length; j++)
          if (slot.layers[j] === layer) { at = j; break; }
        if (at < 0) continue;
        arraySplice(slot.layers, at, 1);
        drawSlot(player.node, property, slot);
      }
      player.tracks = [];
    },
    enterTracks = (player) => {
      leaveTracks(player);
      player.node = player.effect?.target ?? null;
      if (player.effect) player.tracks = buildTracks(player);
    },
    /* Animations in play, for getAnimations(); held while their time moves
       or script paused them. */
    livePlayers = new SafeSet(),
    playerEnd = (player) => player.effect ? endOf(player.effect.timing) : 0,
    playerEnded = (player) => player.time !== null &&
      (player.rate > 0 ? player.time >= playerEnd(player)
        : player.rate < 0 && player.time <= 0),
    /* Its time goes on from where it is at the next frame. */
    resync = (player) => {
      player.started = player.since = player.lastPresented = undefined;
    },
    activatePlayer = (player) => {
      resync(player);
      livePlayers.add(player);
      if (activeEffects.has(player)) return;
      if (!effectFits()) {
        /* One that later ones cover ends first; else this one is not
           drawn on its way. */
        let evicted = false;
        activeEffects.forEach((other) => {
          if (evicted || !other.tracks?.length) return;
          let covered = true;
          for (let i = 0; i < other.tracks.length; i++) {
            const { slot, layer } = other.tracks[i];
            if (slot.layers[slot.layers.length - 1] === layer) {
              covered = false;
              break;
            }
          }
          if (covered) {
            evicted = true;
            endPlayer(other);
          }
        });
        if (!effectFits()) {
          endPlayer(player);
          return;
        }
      }
      player.duration = spanOf(player.effect?.timing ?? initialTiming);
      activeEffects.set(player, player);
      requestEffectFrame();
    },
    endPlayer = (player) => {
      const end = playerEnd(player);
      player.time = player.rate < 0 ? 0 : end;
      if (end === Infinity && player.rate > 0) {
        activeEffects.delete(player);
        livePlayers.delete(player);
        leaveTracks(player);
        return;
      }
      finishPlayer(player);
    },
    renewFinished = (player) => {
      player.finished = new Promise((resolve, reject) => {
        player.resolve = resolve;
        player.reject = reject;
      });
    },
    announce = (player, type) => {
      const init = { currentTime: player.time,
        timelineTime: performanceSample(8) };
      queueMicrotask(() => {
        try {
          domShared.browserDispatch(player.animation, domShared.trustedEvent(
            new animationInterfaces.AnimationPlaybackEvent(type, init)));
        } catch (error) {
          globalThis.__tilefinchReportUncaught?.(error, "animation event");
        }
      });
    },
    /* The end: held, dropping the held layers it covers, or gone. */
    finishPlayer = (player) => {
      player.state = "finished";
      activeEffects.delete(player);
      livePlayers.delete(player);
      if (progressAt(player.effect ?? emptyEffect, player.time,
          player.rate < 0).progress === null) leaveTracks(player);
      else {
        for (const { slot, layer } of player.tracks) {
          layer.held = true;
          const at = slot.layers.indexOf(layer);
          slot.layers = slot.layers.filter(
            (other, index) => index >= at || !other.held);
        }
        drawPlayer(player);
      }
      player.resolve(player.animation);
      announce(player, "finish");
    },
    /* One animation's frame; milliseconds until its next. */
    runPlayer = (player, now) => {
      const { rate, effect, node } = player;
      if (rate !== 0) {
        player.started ??= now - player.time / rate;
        player.time = (now - player.started) * rate;
      }
      const end = playerEnd(player);
      if (playerEnded(player)) {
        player.time = rate > 0 ? end : 0;
        finishPlayer(player);
        return Infinity;
      }
      if (rate === 0) {
        drawPlayer(player);
        activeEffects.delete(player);
        return Infinity;
      }
      const left = (rate > 0 ? end - player.time : player.time)
          / Math.abs(rate);
      if (player.tracks.length === 0) return left;
      if (left === Infinity && !node.isConnected) {
        activeEffects.delete(player);
        livePlayers.delete(player);
        arrayPush(restingPlayers, new SafeWeakRef(player));
        return Infinity;
      }
      const start = Math.min(effect.timing.delay, end);
      if (rate > 0 && player.time < start) return (start - player.time) / rate;
      const wait = effectWait(player, node.__handle, now);
      if (wait === 0) {
        drawPlayer(player);
        player.lastPresented = now;
      }
      return Math.min(wait, left);
    },
    playPlayer = (player) => {
      const { rate, time, state } = player, end = playerEnd(player);
      if (rate >= 0 ? time === null || time < 0 || time >= end
        : time === null || time <= 0 || time > end) {
        if (rate < 0 && end === Infinity)
          throw new DOMException("The animation has no end",
            "InvalidStateError");
        player.time = rate < 0 ? end : 0;
      } else if (state === "running") return;
      if (state === "finished") renewFinished(player);
      player.state = "running";
      if (state === "idle" || state === "finished" ||
          player.tracks.length === 0) enterTracks(player);
      drawPlayer(player);
      if (playerEnded(player)) finishPlayer(player);
      else activatePlayer(player);
    },
    /* A paused one the bound put to rest is in play again. */
    drawRested = (player) => {
      enterTracks(player);
      livePlayers.add(player);
      drawPlayer(player);
    },
    /* Its time, rate or effect changed: a finished animation may have more
       to show, and what is drawn follows at once. */
    updatePlayer = (player) => {
      if (player.state === "idle") return;
      if (player.state === "finished" && !playerEnded(player)) {
        renewFinished(player);
        player.state = "running";
        for (const { layer } of player.tracks) layer.held = false;
      }
      /* The bounds take the layers of one they put to rest. */
      if (player.state !== "finished" && player.tracks.length === 0) {
        enterTracks(player);
        livePlayers.add(player);
      }
      drawPlayer(player);
      if (player.state === "running") activatePlayer(player);
    },
    seekPlayer = (player, time) => {
      player.time = time;
      if (player.state === "idle") {
        player.state = "paused";
        livePlayers.add(player);
        enterTracks(player);
      }
      updatePlayer(player);
    };
  globalThis.__tilefinchElementAnimations = (node) => {
    const listed = [];
    livePlayers.forEach((player) => {
      if (node === null || player.node === node) arrayPush(listed, player.animation);
    });
    if (node !== null) {
      const rested = restingOf.get(node);
      if (rested) rested.forEach((player) => arrayPush(listed, player.animation));
    } else {
      for (let at = 0; at < restingPlayers.length; at++) {
        const player = restingPlayers[at].deref();
        if (player && player.state === "paused" && !livePlayers.has(player) &&
            player.node?.isConnected)
          arrayPush(listed, player.animation);
      }
    }
    return listed;
  };
  /* The interfaces, made when one is first wanted. */
  let animationInterfaces = null, emptyEffect = null;
  const animationNames = ["Animation", "AnimationEffect", "KeyframeEffect",
      "AnimationTimeline", "DocumentTimeline", "AnimationPlaybackEvent"],
    ensureAnimationInterfaces = () => {
      if (animationInterfaces) return animationInterfaces;
      const { EventTarget, Event } = globalThis.__tilefinchEventInterfaces,
        tagged = (Interface, name) => Object.defineProperty(
          Interface.prototype, Symbol.toStringTag,
          { configurable: true, value: name }),
        /* Kept in the objects themselves: what they hold reaches them. */
        construct = {};
      let effectOf, playerOf;
      class AnimationEffect {
        #state;
        static {
          effectOf = (effect) =>
            effect !== null && typeof effect === "object" && #state in effect
              ? effect.#state : null;
        }
        constructor(token, state) {
          if (token !== construct) throw new TypeError("Illegal constructor");
          this.#state = state;
        }
        getTiming() {
          return { ...this.#state.timing };
        }
        getComputedTiming() {
          const state = this.#state, { timing, player } = state,
            time = player?.time ?? null,
            { progress, iteration } = progressAt(state, time,
              player?.rate < 0);
          return {
            ...timing,
            fill: timing.fill === "auto" ? "none" : timing.fill,
            duration: spanOf(timing),
            activeDuration: activeSpan(timing),
            endTime: endOf(timing),
            localTime: time,
            progress,
            currentIteration: iteration,
          };
        }
        updateTiming(options = {}) {
          const state = this.#state;
          state.timing = timingWith(state.timing, options);
          state.ease = easingFunction(state.timing.easing);
          if (state.player) updatePlayer(state.player);
        }
      }
      class KeyframeEffect extends AnimationEffect {
        constructor(target, keyframes = null, options = undefined) {
          const pseudo = options?.pseudoElement,
            timing = timingWith(initialTiming, options);
          super(construct, {
            target: target ?? null,
            pseudo: pseudo === undefined || pseudo === null
              ? null : String(pseudo),
            composite: enumerated(options?.composite ?? "replace",
              composites.slice(0, 3)),
            frames: keyframeList(keyframes),
            timing,
            ease: easingFunction(timing.easing),
            player: null,
          });
        }
        get target() {
          return effectOf(this).target;
        }
        get pseudoElement() {
          return effectOf(this).pseudo;
        }
        get composite() {
          return effectOf(this).composite;
        }
        getKeyframes() {
          return effectOf(this).frames.map((frame) => ({ ...frame }));
        }
        setKeyframes(keyframes) {
          const state = effectOf(this), { player } = state;
          state.frames = keyframeList(keyframes);
          if (!player || player.state === "idle") return;
          enterTracks(player);
          updatePlayer(player);
        }
      }
      class AnimationTimeline {
        constructor(token) {
          if (token !== construct) throw new TypeError("Illegal constructor");
        }
        get currentTime() {
          return performanceSample(8);
        }
      }
      class DocumentTimeline extends AnimationTimeline {
        constructor() {
          super(construct);
        }
      }
      class AnimationPlaybackEvent extends Event {
        constructor(type, init = {}) {
          super(type, init);
          this.currentTime = init?.currentTime ?? null;
          this.timelineTime = init?.timelineTime ?? null;
        }
      }
      const timeline = new DocumentTimeline();
      class Animation extends EventTarget {
        #player;
        static {
          playerOf = (animation) => animation.#player;
        }
        constructor(effect = null, on = timeline) {
          super();
          const player = this.#player = {
            order: ++playerOrder,
            animation: this,
            effect: null,
            effectObject: effect,
            timeline: on,
            id: "",
            node: null,
            tracks: [],
            state: "idle",
            time: null,
            rate: 1,
            duration: 0,
            started: undefined,
            since: undefined,
            lastPresented: undefined,
            handlers: { __proto__: null, finish: null, cancel: null },
            finished: null,
            resolve: null,
            reject: null,
          };
          if (effect !== null) {
            player.effect = effectOf(effect);
            if (!player.effect) throw new TypeError("Not an animation effect");
            player.effect.player = player;
          }
          renewFinished(player);
        }
        get effect() {
          return this.#player.effectObject;
        }
        get timeline() {
          return this.#player.timeline;
        }
        get id() {
          return this.#player.id;
        }
        set id(value) {
          this.#player.id = String(value);
        }
        get currentTime() {
          return this.#player.time;
        }
        set currentTime(value) {
          const player = this.#player;
          if (value === null && player.time === null) return;
          const time = value === null ? NaN : Number(value);
          if (time !== time) throw new TypeError("Invalid animation time");
          seekPlayer(player, time);
        }
        get startTime() {
          const { state, time, rate } = this.#player;
          return state === "running" || state === "finished"
            ? performanceSample(8) - (rate === 0 ? 0 : time / rate) : null;
        }
        set startTime(value) {
          const player = this.#player;
          if (value === null) {
            this.pause();
            return;
          }
          if (player.state !== "running") {
            player.time ??= 0;
            this.play();
          }
          seekPlayer(player,
            (performanceSample(8) - (Number(value) || 0)) * player.rate);
        }
        get playState() {
          const player = this.#player;
          return player.state === "running" && playerEnded(player)
            ? "finished" : player.state;
        }
        get pending() {
          return false;
        }
        get replaceState() {
          return "active";
        }
        get playbackRate() {
          return this.#player.rate;
        }
        set playbackRate(value) {
          this.updatePlaybackRate(value);
        }
        /* Keeps the current time and changes how fast it moves from here. */
        updatePlaybackRate(value) {
          const player = this.#player, rate = Number(value);
          if (!Number.isFinite(rate))
            throw new TypeError("Invalid playback rate");
          player.rate = rate;
          updatePlayer(player);
        }
        get finished() {
          return this.#player.finished;
        }
        get ready() {
          return Promise.resolve(this);
        }
        play() {
          playPlayer(this.#player);
        }
        pause() {
          const player = this.#player, { state } = player;
          if (state === "paused") return;
          if (state === "finished") renewFinished(player);
          player.state = "paused";
          player.time ??= player.rate < 0 ? playerEnd(player) : 0;
          if (state !== "running" || player.tracks.length === 0)
            enterTracks(player);
          activeEffects.delete(player);
          if (livePlayers.size >= 128) {
            let rested = false;
            const candidates = [];
            livePlayers.forEach((other) => {
              if (other !== player && other.state === "paused" &&
                  !other.node?.isConnected)
                arrayPush(candidates, other);
            });
            for (let i = 0; i < candidates.length; i++) {
              const other = candidates[i];
              livePlayers.delete(other);
              leaveTracks(other);
              if (!other.node) continue;
              arrayPush(restingPlayers, new SafeWeakRef(other));
              let bucket = restingOf.get(other.node);
              if (!bucket) {
                bucket = new SafeSet();
                restingOf.set(other.node, bucket);
              }
              bucket.add(other);
              rested = true;
            }
            /* The frame knows what else waits, and sets the clock. */
            if (rested) requestEffectFrame();
          }
          livePlayers.add(player);
          drawPlayer(player);
        }
        /* Runs back from where it is, or from the far end when that way
           there is nothing left. */
        reverse() {
          const player = this.#player;
          player.rate = -player.rate;
          try {
            if (player.state === "running") player.state = "paused";
            playPlayer(player);
          } catch (error) {
            player.rate = -player.rate;
            throw error;
          }
        }
        cancel() {
          const player = this.#player;
          if (player.state === "idle") return;
          const unfinished = player.state !== "finished";
          player.state = "idle";
          player.time = null;
          activeEffects.delete(player);
          livePlayers.delete(player);
          leaveTracks(player);
          if (unfinished) {
            /* Marked handled: only a page that waits hears of it. */
            player.finished.catch(() => {});
            player.reject(
              new DOMException("The animation was canceled", "AbortError"));
          }
          renewFinished(player);
          announce(player, "cancel");
        }
        finish() {
          const player = this.#player, { state, rate } = player,
            end = playerEnd(player);
          if (rate === 0 || (rate > 0 && end === Infinity))
            throw new DOMException("The animation has no end",
              "InvalidStateError");
          player.time = rate > 0 ? end : 0;
          if (state === "finished") {
            drawPlayer(player);
            return;
          }
          if (player.tracks.length === 0) enterTracks(player);
          finishPlayer(player);
        }
        /* Makes what is drawn now the page's own inline declarations. */
        commitStyles() {
          const player = this.#player, { node } = player;
          if (player.state === "paused" && player.tracks.length === 0)
            drawRested(player);
          for (const { property, slot, layer } of player.tracks) {
            if (layer.value === undefined) continue;
            slot.authored = layer.value;
            drawSlot(node, property, slot);
          }
        }
        persist() {}
      }
      /* One listener per handler: it is listed while the handler is set. */
      const callHandler = function (event) {
        playerOf(this).handlers[event.type]?.call(this, event);
      };
      for (const type of ["finish", "cancel", "remove"])
        Object.defineProperty(Animation.prototype, "on" + type, {
          __proto__: null,
          configurable: true,
          enumerable: true,
          get() {
            return playerOf(this).handlers[type] ?? null;
          },
          set(value) {
            const { handlers } = playerOf(this),
              next = typeof value === "function" ? value : null;
            if (next === null) this.removeEventListener(type, callHandler);
            else if (!handlers[type])
              this.addEventListener(type, callHandler);
            handlers[type] = next;
          },
        });
      animationInterfaces = { Animation, AnimationEffect, KeyframeEffect,
        AnimationTimeline, DocumentTimeline, AnimationPlaybackEvent };
      for (const name of animationNames)
        tagged(animationInterfaces[name], name);
      emptyEffect = { timing: initialTiming, ease: identity };
      animationInterfaces.timeline = timeline;
      return animationInterfaces;
    },
    defineAnimationInterfaces = () => {
      for (const name of animationNames) {
        const define = (value) => Object.defineProperty(globalThis, name, {
          configurable: true, enumerable: false, writable: true, value });
        Object.defineProperty(globalThis, name, {
          configurable: true,
          enumerable: false,
          get: () => {
            const value = ensureAnimationInterfaces()[name];
            define(value);
            return value;
          },
          set: define,
        });
      }
      Object.defineProperty(document, "timeline", {
        configurable: true,
        enumerable: true,
        get: () => ensureAnimationInterfaces().timeline,
      });
    };
  globalThis.__tilefinchAnimateElement = (node, keyframes, options) => {
    const { Animation, KeyframeEffect } = ensureAnimationInterfaces(),
      animation = new Animation(new KeyframeEffect(node, keyframes, options));
    if (options?.id !== undefined) animation.id = options.id;
    animation.play();
    return animation;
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
  /* Text rules beyond plain numbers and keywords, and what a shorthand sets,
     are in cssom-values.js: loaded when a declaration first needs them. */
  const ensureStyleValues = globalThis.__tilefinchEnsureStyleValuesBootstrap;
  let styleValues;
  const loadStyleValues = () => {
    if (styleValues) return styleValues;
    ensureStyleValues(() => {
      const create = globalThis.__tilefinchCreateStyleValues;
      delete globalThis.__tilefinchCreateStyleValues;
      styleValues = create(cssSupportsNative, supportedStyleProperty,
        parseColorNative, declarationTarget, resolveStyleName, quirkyText);
    });
    return styleValues;
  };
  globalThis.__tilefinchStyleValues = loadStyleValues;
  const wideValue = /^(?:inherit|initial|unset|revert|revert-layer)$/i,
    plainKeyword = /^[a-z][a-z-]*$/,
    plainNumber = /^([-+]?(?:\d+(?:\.\d+)?|\.\d+))(px|%|r?em|v[wh]|deg|m?s)?$/,
    lengthProperty = /^(?:(?:(?:min|max)-)?(?:width|height|(?:block|inline)-size)|top|right|bottom|left|font-size|(?:margin|padding)-(?:top|right|bottom|left))$/,
    /* What scripts write every frame, in its canonical spelling already:
       a place or a size in few digits. */
    placed = /^(?:left|top|right|bottom|margin-(?:left|top|right|bottom)|(width|height))$/,
    settledLength = (name, text) => {
      if (text.length > 11 ||
          !/^(?:-(?!0))?(?:0|[1-9]\d{0,3})(?:\.\d?[1-9])?(?:px|%)$/.test(text)) return false;
      const at = placed.exec(name);
      return at !== null && (text[0] !== "-" || at[1] === undefined);
    },
    /* Quirks mode takes plain numbers for pixels here. */
    quirkyText = (name, text) => /^[-+\d.\s]+$/.test(text) &&
      /^(?:(?:(?:min|max)-)?(?:width|height)|top|right|bottom|left|font-size|(?:margin|padding|border-width).*|border-.*-width|(?:letter|word)-spacing|text-indent)$/.test(name) &&
      quirksMode() ? text.replace(/[^\s]+/g, "$&px") : text,
    /* A plain number as it serializes; "" for any other text. */
    numberText = (name, text) => {
      const match = plainNumber.exec(text);
      if (match === null) return "";
      let number = Number(match[1]);
      if (match[1].includes(".")) number = Number(number.toPrecision(6));
      return Math.abs(number) >= 1e21 ? ""
        : match[2] || number !== 0 ? String(number || 0) + (match[2] || "")
          : lengthProperty.test(name) || !cssSupportsNative(name, "1")
            ? "0px" : "0";
    },
    /* Properties one keyword of which reads back as more or as nothing. */
    expandedKeyword = /^(?:flex|animation|transition|font|outline|column-rule|text-(?:decoration|emphasis)|list-style|mask|background|border(?:-(?:top|right|bottom|left|image|(?:inline|block)(?:-(?:start|end))?))?|(?:background|mask|object)-position|(?:transform|perspective)-origin|align-.*|place-.*|color-scheme|.*timing-function)$/,
    /* Values of the standard the engine does not draw: a declaration keeps
       them all the same. */
    undrawnValue = /^(?:(?!.*(?:NaN|undefined|null)).*(?:url|attr|calc|min|max|clamp)\(|display:(?:ruby|math)|(?:fill|stroke):context-|mix-blend-mode:plus-|writing-mode:(?:sideways|lr|rl|tb)|text-indent:.*(?:hanging|each-line)$)/i,
    /* A declared value as a read answers it. */
    declaredText = (name, text) => {
      if (settledLength(name, text)) return text;
      if (name.startsWith("--") || text === "" || (plainKeyword.test(text) &&
          !expandedKeyword.test(name))) return text;
      text = quirkyText(name, text);
      if (name === "opacity" || lengthProperty.test(name)) {
        const number = numberText(name, text);
        if (number !== "" && (name !== "opacity" || !number.endsWith("%")))
          return name === "opacity" || /[a-z%]$/.test(number) ? number : "";
      }
      if (/^rgb\((?:(?:, )?(?:0|[1-9]\d?|1\d\d|2[0-4]\d|25[0-5])(?=[,)])){3}\)$/.test(text)) return text;
      return loadStyleValues().canonical(name, text) ?? "";
    };
  /* The text a script's declaration of `name` leaves, or null where the
     value is refused. What is not a plain number or keyword is kept as
     written: reads give it its canonical spelling. */
  const canonicalValue = (name, value) => {
    let text = String(value).trim();
    if (settledLength(name, text)) return text;
    text = quirkyText(name, text);
    if (text.includes(";") &&
        (text.length > 256 * 1024 || declarationEnd(text) < text.length)) return null;
    if (name.startsWith("--")) return String(value);
    /* A value with var() has no meaning before it is substituted: only its
       names and brackets are checked. */
    if (/var\(/i.test(text))
      return /var\((?!\s*--[-\w\u0080-\uFFFF]+\s*[,)])/i.test(text) ||
        declarationEnd(text + ";") !== text.length ? null : text;
    if ((name === "color" || name.endsWith("-color")) &&
        /^[a-z-]+$/i.test(text) && !wideValue.test(text) &&
        !/^(?:currentcolor|accentcolor(?:text)?|activetext|button(?:border|face|text)|canvas(?:text)?|field(?:text)?|graytext|highlight(?:text)?|linktext|mark(?:text)?|selecteditem(?:text)?|visitedtext|invert|auto)$/i.test(text) &&
        parseColorNative(text) === null) return null;
    const number = numberText(name, text);
    if (number !== "") {
      text = number;
      if (lengthProperty.test(name)) {
        if (!/[a-z%]$/.test(text)) return null;
        if (text[0] !== "-") return text;
      }
    }
    if (name === "opacity" && /^-?[\d.]+%?$/.test(number)) return number;
    if (name === "display" && !plainKeyword.test(text))
      return loadStyleValues().canonical(name, text);
    /* A value the engine cannot read changes nothing. A very long value is
       an image. Scripts write transforms every frame, so those are asked
       about only when a missing number shows in the text. */
    if (text.length < 4096 &&
        (name !== "transform" || !text.includes("(") ||
          /N|undefined|null/.test(text)) &&
        supportedStyleProperty(name) && !cssSupportsNative(name, text) &&
        !undrawnValue.test(name + ":" + text)) return null;
    return /^[a-z-]*[A-Z][A-Za-z-]*$/.test(text) &&
      !/^(?:font|animation|will-change|counter|list|grid|container|view|timeline|anchor|position-|page)/.test(name)
      ? text.toLowerCase() : text;
  };
  /* Most small documents never read an inline declaration. Keep the shared
     implementation lazy too, rather than increasing their startup heap. */
  const makeInlineStyleFactory = () => {
  const states = new NativeWeakMap();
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
          /* An important neighbour outlasts a later plain declaration, and
             a shorthand still gives what one longhand lost: then the answer
             is null, and the block is written anew. */
          let written = __tilefinchStyleSet(this.handle, name, value, true);
          if (written === null) {
            const text = this.authoredStyle(),
              next = loadStyleValues().write(text, name,
                value.replace(importantValue, ""), importantValue.test(value));
            written = next === null || next === text ||
              __tilefinchStyleSet(this.handle, "", next);
          }
          if (written) {
            this.cssomFallback?.delete(name);
            globalThis.__tilefinchQueueFocusFixup?.(this.handle);
            return true;
          }
        } catch (error) {
          if (error !== null) throw error;
        }
        if (value === "") this.cssomFallback?.delete(name);
        else (this.cssomFallback || (this.cssomFallback = new SafeMap())).set(name, value);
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
        const timing = /^(?:transition|animation)/.test(name);
        if (value === "" || timing) {
          const written = this.writeRaw(name, value);
          /* What is left can still move to its new value. */
          if (!timing) globalThis.__tilefinchTransitionsDirty?.(handle);
          return written;
        }
        /* Tilefinch currently retains transition timing from inline style.
           Avoid computing the property's old value on the overwhelmingly
           common path where this element has no transition declaration. */
        /* Inline transition declarations live in the style attribute; probe
           in C without allocating a JS copy of the whole style string. */
        const transitionHint =
          __tilefinchStyleGet(handle) ||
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
        const moves = computedTransitionTiming(node, name);
        if (
          moves &&
          Math.max(0, moves.duration) + moves.delay > 0 &&
          before &&
          String(before) !== String(value)
        ) {
          let effect = null;
          if (moves.duration > 0) {
            this.writeRaw(name, before);
            effect = scheduleEffect({
              handle,
              property: name,
              from: before,
              to: value,
              duration: Math.min(transitionEventLimit, moves.duration),
              /* A negative delay starts the effect part-way through. */
              delay: Math.min(transitionEventLimit, moves.delay),
              easing: moves.easing,
              writeRaw: (property, next) => this.writeRaw(property, next),
            });
            if (!effect) this.writeRaw(name, value);
          }
          startTransition(node, name, moves.duration, moves.delay, "inline",
            effect);
        }
        globalThis.__tilefinchTransitionsDirty?.(handle);
        return true;
    },
  };
  const blockOf = (state) => loadStyleValues().read(state.authoredStyle()),
    namesOf = (state) => state.authoredStyle() === "" ? [] : [...blockOf(state).keys()];
  const descriptors = ownDescriptors({
      item(index) {
        return namesOf(states.get(this))[Number(index) >>> 0] ?? "";
      },
      get cssText() {
        const state = states.get(this);
        return state.authoredStyle() === "" ? ""
          : loadStyleValues().serialize(blockOf(state));
      },
      set cssText(value) {
        const state = states.get(this), oldValue = state.observedStyle();
        try {
          /* [LegacyNullToEmptyString]: null clears, as "" does. */
          value = value === null ? "" : String(value);
          if (!__tilefinchStyleSet(state.handle, "", value))
            __tilefinchSetAttribute(state.handle, "style", value);
          state.cssomFallback = null;
          globalThis.__tilefinchTransitionsDirty?.(state.handle);
          globalThis.__tilefinchQueueFocusFixup?.(state.handle);
        } finally {
          state.notifyStyle(oldValue);
        }
      },
      setProperty(name, value, priority = "") {
        const state = states.get(this), oldValue = state.observedStyle();
        try {
          name = propertyName(name);
          if (!keepsStyleProperty(name)) return;
          /* [LegacyNullToEmptyString]: `style.x = null` removes x. */
          value = value === null ? "" : String(value);
          priority = priority === null ? "" : String(priority).toLowerCase();
          if (value === "") {
            this.removeProperty(name);
            return;
          }
          if (priority !== "" && priority !== "important") return;
          const canonical = canonicalValue(name, value);
          if (canonical !== null && (canonical !== "" || name.startsWith("--")))
            state.write(name, canonical + (priority ? " !important" : ""));
        } finally {
          state.notifyStyle(oldValue);
        }
      },
      getPropertyValue(name) {
        const state = states.get(this);
        name = propertyName(name);
        const slot = slotFor(state.handle, name),
          target = slot ? readSlot(state.handle, name, slot)
            : authoredTargets.get(effectKey(state.handle, name));
        const own = target ?? __tilefinchStyleGet(state.handle, name, true);
        if (own === null) return loadStyleValues().get(blockOf(state), name);
        const text = String(own || (state.cssomFallback?.get(name) ?? ""));
        return declaredText(name, text.includes("!")
          ? text.replace(importantValue, "").trimEnd() : text);
      },
      getPropertyPriority(name) {
        const state = states.get(this);
        return state.authoredStyle().includes("!") &&
          loadStyleValues().important(blockOf(state), propertyName(name))
          ? "important" : "";
      },
      removeProperty(name) {
        const state = states.get(this), oldStyle = state.observedStyle();
        try {
          name = propertyName(name);
          const old = this.getPropertyValue(name);
          state.write(name, "");
          return old;
        } finally {
          state.notifyStyle(oldStyle);
        }
      },
    });
  const handler = declarationHandler((target) => namesOf(states.get(target)));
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
     takes each change. */
  let textStyleFactory;
  const makeTextStyle = (owner, access) => {
    textStyleFactory ||= loadStyleValues().textStyles(declarationHandler);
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

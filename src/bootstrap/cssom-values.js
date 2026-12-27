/* The CSSOM text of values and declaration blocks: how a value serializes,
   which longhands a shorthand sets and when a set of longhands reads as one
   shorthand again. An on-demand module: cssom.js answers plain numbers and
   keywords itself and loads this the first time a declaration needs more.
   A block is a Map from longhand to { v, p, s }: its text, whether it is
   important, and the shorthand whose var() text it waits for. */
(() => {
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateStyleValues", {
  __proto__: null,
  configurable: true,
  value(supports, implemented, parseColor, declarationTarget, resolve,
        quirkyText) {
  const wide = /^(?:inherit|initial|unset|revert|revert-layer)$/i,
    hasVar = /(?:^|[^-\w])(?:var|env)\(/i,
    lengthUnit = /^(?:%|px|r?em|r?ex|r?ch|r?lh|r?ic|r?cap|[sld]?v(?:w|h|i|b|min|max)|cq(?:w|h|i|b|min|max)|cm|mm|q|in|pt|pc|fr)$/,
    /* Properties whose bare zero is a number, and those whose names are the
       author's and keep their case. */
    numeric = /^(?:opacity|z-index|order|orphans|widows|zoom|scale|flex|flex-grow|flex-shrink|line-height|font|font-weight|font-size-adjust|font-variation-settings|font-feature-settings|column-count|columns|tab-size|animation|animation-iteration-count|aspect-ratio|counter-.*|content|border-image|border-image-(?:slice|width|outset)|mask-border.*|(?:fill|stroke|stop|flood)-opacity|stroke-(?:width|dasharray|dashoffset|miterlimit)|grid-(?:row|column|area)(?:-start|-end)?|-webkit-line-clamp|line-clamp|shape-image-threshold|math-depth|initial-letter|hyphenate-limit-chars)$/,
    authorNames = /^(?:font|font-family|font-palette|animation|animation-name|will-change|counter-.*|content|list-style|list-style-type|grid|grid-.*|container|container-name|quotes|page|(?:anchor|view-transition|timeline|view-timeline|scroll-timeline)(?:-.*)?|position-(?:anchor|try.*)|animation-timeline)$/,
    lengthOnly = /^(?:margin|padding|inset|top|right|bottom|left|(?:(?:min|max)-)?(?:width|height|inline-size|block-size)|font-size|(?:row|column)-gap|outline-(?:width|offset)|border-.*width|border-.*-radius|letter-spacing|text-indent)(?:-(?:top|right|bottom|left|(?:inline|block)-(?:start|end)))?$/;

  const plainNumber = (text) => {
    let value = Number(text);
    if (!Number.isFinite(value)) return text;
    if (/[.e]/i.test(text)) value = Number(value.toPrecision(6));
    return String(value === 0 ? 0 : value);
  };
  const colorText = (text) => {
    if (/^[a-z]+$/i.test(text)) return text.toLowerCase();
    const packed = parseColor(text);
    if (packed === null) return null;
    const bits = Number(packed) >>> 0, byte = bits >>> 24;
    let alpha = Math.round(byte / 2.55) / 100;
    if (Math.round(alpha * 255) !== byte) alpha = Math.round(byte / 0.255) / 1000;
    return (byte === 255 ? "rgb(" : "rgba(") + (bits >>> 16 & 255) + ", " +
      (bits >>> 8 & 255) + ", " + (bits & 255) +
      (byte === 255 ? ")" : ", " + alpha + ")");
  };
  /* The first unescaped `mark` from `at`: an embedded picture makes one
     long token, so this does not walk it character by character. */
  const markAt = (text, at, mark) => {
    for (let to = at;; to++) {
      to = text.indexOf(mark, to);
      if (to < 0) return text.length;
      let from = to;
      while (from > at && text[from - 1] === "\\") from--;
      if ((to - from) % 2 === 0) return to;
    }
  };
  /* The end of the bracket that opens at `at`. */
  const closing = (text, at) => {
    if (/^url\(\s*[^\s"']/i.test(text.slice(at - 3, at + 16))) return markAt(text, at, ")");
    let depth = 0, quote = "";
    for (; at < text.length; at++) {
      const c = text[at];
      if (c === "\\") at++;
      else if (quote) { if (c === quote) quote = ""; }
      else if (c === '"' || c === "'") quote = c;
      else if (c === "(" || c === "[" || c === "{") depth++;
      else if ((c === ")" || c === "]" || c === "}") && --depth <= 0) return at;
    }
    return text.length;
  };
  /* `text` cut at each top-level `by` (" ", "," or "/"). */
  const split = (text, by = " ") => {
    const parts = [];
    let start = 0;
    for (let at = 0; at <= text.length; at++) {
      const c = text[at];
      if (at === text.length || c === by || (by === " " && c <= " ")) {
        const part = text.slice(start, at).trim();
        if (part || by !== " ") parts.push(part);
        start = at + 1;
      } else if (c === '"' || c === "'") {
        for (at++; at < text.length && text[at] !== c; at++)
          if (text[at] === "\\") at++;
      } else if (c === "\\") at++;
      else if (c === "(" || c === "[" || (c === "{" && by === ";")) at = closing(text, at);
    }
    return parts;
  };

  /* A sum of terms by unit, or null where the text is not one. */
  const sum = (text) => {
    const tokens = text.match(/(?:\d*\.)?\d+(?:e[-+]?\d+)?(?:%|[a-z]+)?|[a-z-]*\(|[-+*\/()]|\s+|[^]/gi) || [];
    let at = 0;
    const skip = () => { while (tokens[at] && !tokens[at].trim()) at++; },
      scale = (terms, by) => {
        for (const unit in terms) terms[unit] *= by;
        return terms;
      },
      isNumber = (terms) => Object.keys(terms).every((unit) => unit === ""),
      factor = () => {
        skip();
        let token = tokens[at++], sign = 1;
        while (token === "-" || token === "+") {
          if (token === "-") sign = -sign;
          token = tokens[at++];
        }
        if (token === "(" || /^calc\($/i.test(token)) {
          const inner = add();
          skip();
          if (tokens[at++] !== ")") throw null;
          return scale(inner, sign);
        }
        const match = /^([\d.]+(?:e[-+]?\d+)?)(%|[a-z]+)?$/i.exec(token || ""),
          unit = (match?.[2] || "").toLowerCase();
        if (!match || (unit && !lengthUnit.test(unit))) throw null;
        return { __proto__: null, [unit]: sign * Number(match[1]) };
      },
      product = () => {
        let left = factor();
        for (;;) {
          skip();
          const operator = tokens[at];
          if (operator !== "*" && operator !== "/") return left;
          at++;
          let right = factor();
          if (operator === "*" && !isNumber(right)) [left, right] = [right, left];
          if (!isNumber(right) || (operator === "/" && !right[""])) throw null;
          scale(left, operator === "*" ? right[""] ?? 0 : 1 / right[""]);
        }
      },
      add = () => {
        const left = product();
        for (;;) {
          skip();
          const operator = tokens[at];
          if (operator !== "+" && operator !== "-") return left;
          if (tokens[at - 1]?.trim() || tokens[++at]?.trim()) throw null;
          const right = product();
          for (const unit in right)
            left[unit] = (left[unit] || 0) + (operator === "-" ? -1 : 1) * right[unit];
        }
      };
    try {
      const terms = add();
      skip();
      return at < tokens.length ? null : terms;
    } catch (error) {
      if (error !== null) throw error;
      return null;
    }
  };
  const sumText = (terms) => {
    const rank = (unit) => unit === "" ? 0 : unit === "%" ? 1 : 2;
    let text = "";
    for (const unit of Object.keys(terms).sort((a, b) =>
      rank(a) - rank(b) || (a < b ? -1 : 1))) {
      const value = terms[unit];
      text += text === "" ? plainNumber(value.toPrecision(6)) + unit
        : (value < 0 ? " - " : " + ") + plainNumber(Math.abs(value).toPrecision(6)) + unit;
    }
    return text;
  };
  /* calc(), min(), max() and clamp(), simplified as far as units allow. */
  const math = (name, inner) => {
    if (name === "calc") {
      const terms = sum(inner);
      return terms ? "calc(" + sumText(terms) + ")" : null;
    }
    const parts = split(inner, ",").map((part) => sum(part));
    if (parts.includes(null)) return null;
    const units = Object.keys(parts[0]);
    if (units.length === 1 && units[0] !== "%" &&
        parts.every((part) => Object.keys(part).join() === units[0])) {
      const values = parts.map((part) => part[units[0]]);
      return "calc(" + sumText({ [units[0]]:
        name === "min" ? Math.min(...values) : name === "max" ? Math.max(...values)
          : Math.max(values[0], Math.min(values[1], values[2])) }) + ")";
    }
    return name + "(" + parts.map(sumText).join(", ") + ")";
  };

  /* Both parts of a position: one keyword or length implies the other. */
  const position = (text) => {
    const tokens = split(text), first = tokens[0],
      vertical = /^(?:top|bottom|y-start|y-end)$/, horizontal = /^(?:left|right)$/;
    if (tokens.length === 1)
      return vertical.test(first) ? ["center", first] : [first, "center"];
    if (tokens.length === 2)
      return vertical.test(first) || horizontal.test(tokens[1])
        ? [tokens[1], first] : tokens;
    const sides = [];
    for (const token of tokens)
      if (/^[a-z-]+$/.test(token)) sides.push(token);
      else sides.push(sides.pop() + " " + token);
    return sides.length !== 2 ? null
      : /^(?:top|bottom)/.test(sides[0]) || /^(?:left|right)/.test(sides[1])
        ? [sides[1], sides[0]] : sides;
  };

  const zeroLength = /^(?:translate(?:x|y|z|3d)?|perspective|inset|xywh|rect|polygon|circle|ellipse|blur|drop-shadow|minmax|fit-content|shape|path|ray|anchor|anchor-size|(?:-webkit-)?(?:repeating-)?(?:linear|radial)-gradient)$/,
    zeroAngle = /^(?:rotate(?:x|y|z)?|skew(?:x|y)?|hue-rotate|(?:repeating-)?conic-gradient)$/,
    colorFunction = /^(?:rgba?|hsla?|hwb)$/;
  const quoted = (text) => '"' + (text.includes('"') || text.includes("\\")
      ? text.replace(/["\\]/g, "\\$&") : text) + '"',
    unquoted = (text) => !text.includes("\\") ? text : text.replace(/\\\n/g, "")
      .replace(/\\(?:([\da-f]{1,6})\s?|([^]))/gi,
        (_, hex, plain) => hex ? String.fromCodePoint(parseInt(hex, 16) || 0xfffd) : plain);
  /* `text` with one spelling of its numbers, colours, strings, addresses
     and spaces. `zero` is the unit a bare 0 takes here. */
  const clean = (name, text, zero) => {
    const token = /\s+|\/\*[^]*?(?:\*\/|$)|(["'])|([uU][rR][lL])\(\s*(?!["'\s])|([-+]?(?:\d+(?:\.\d+)?|\.\d+)(?:[eE][-+]?\d+)?)(%|[a-zA-Z]+)?|(#[\da-fA-F]+)|((?:-?(?:[a-zA-Z_\u0080-\uffff]|\\[^])|--)[-\w\u0080-\uffff]*(?:\\[^][-\w\u0080-\uffff]*)*)(\()?|[^]/gy,
      keepCase = authorNames.test(name);
    let out = "", gap = false, match;
    const put = (piece) => {
      if (gap && out && !/[(\[]$|, $| \/ $/.test(out.slice(-3))) out += " ";
      gap = false;
      out += piece;
    };
    while ((match = token.exec(text)) !== null && match[0] !== "") {
      const [whole, quote, url, number, unit, hash, ident, open] = match;
      if (whole <= " " || whole.startsWith("/*")) gap = true;
      else if (quote || url) {
        const from = token.lastIndex, end = markAt(text, from, quote || ")"),
          inner = text.slice(from, end);
        token.lastIndex = end + 1;
        put(url ? "url(" + quoted(unquoted(inner.trimEnd())) + ")" : quoted(unquoted(inner)));
      } else if (number) {
        const value = plainNumber(number);
        put(value + (unit ? unit.toLowerCase() : value === "0" ? zero : ""));
      } else if (hash) put(colorText(hash) ?? whole);
      else if (open) {
        const lower = ident.toLowerCase(), end = closing(text, match.index + ident.length),
          inner = text.slice(match.index + ident.length + 1, end);
        token.lastIndex = end + 1;
        put((colorFunction.test(lower) ? colorText(lower + "(" + inner + ")")
          : /^(?:calc|min|max|clamp)$/.test(lower) ? math(lower, inner)
          : lower === "url" ? "url(" + clean(name, inner, "") + ")" : null) ??
          (/^(?:calc|min|max|clamp)$/.test(lower)
            ? lower + "(" + clean(name, inner, "").replace(/\s*([*\/])\s*/g, " $1 ") + ")"
            : call(name, lower, inner, zero)));
      } else if (ident) put(keepCase ? ident : ident.toLowerCase());
      else if (whole === ",") { gap = false; out += ", "; }
      else if (whole === "/") { gap = false; out += " / "; }
      else if (whole === ")" || whole === "]") { gap = false; out += whole; }
      else put(whole);
    }
    return out.trimEnd();
  };
  const call = (name, fn, inner, zero) => {
    const spelled = fn.replace(/^(translate|scale|rotate|skew)([xyz])$/,
      (_, action, axis) => action + axis.toUpperCase());
    let text = clean(name, inner, zeroLength.test(fn) ? "px" : zeroAngle.test(fn)
      ? "deg" : fn === "repeat" ? zero : "");
    if (fn === "drop-shadow") text = shadow(text);
    else if (fn === "steps") text = text.replace(/, (?:end|jump-end)$/, "").replace(/jump-start$/, "start");
    else if (/^(?:circle|ellipse|radial|conic|repeating)/.test(fn))
      text = text.replace(/\bat ([^,]+)/, (_, at) => "at " + (position(at) || [at]).join(" "));
    else if (fn === "color-mix")
      text = text.replace(/^(in [^,]+, )([^,%()]+), ([^,%()]+) ([\d.]+)%$/,
        (_, space, first, second, share) =>
          space + first + " " + plainNumber(String(100 - share)) + "%, " + second);
    return spelled + "(" + text + ")";
  };
  const isColor = (text) => !/^(?:none|auto|normal|inset)$/.test(text) &&
      (/^(?:currentcolor|color-mix\(.*|(?:color|light-dark|ok|l|h)[a-z-]*\(.*)$/i.test(text) ||
        parseColor(text) !== null || (/^[-a-z]+$/i.test(text) && systemColor.test(text))),
    systemColor = /^(?:accentcolor(?:text)?|activetext|button(?:border|face|text)|canvas(?:text)?|field(?:text)?|graytext|highlight(?:text)?|linktext|mark(?:text)?|selecteditem(?:text)?|visitedtext|-webkit-focus-ring-color)$/i,
    shadow = (text) => {
      const tokens = split(text), color = tokens.filter(isColor),
        inset = tokens.includes("inset");
      return color.concat(tokens.filter((token) =>
        token !== "inset" && !color.includes(token)), inset ? ["inset"] : []).join(" ");
    };
  const eachLayer = (text, map) => split(text, ",").map(map).join(", "),
    pairText = (values) => values[1] === undefined || values[0] === values[1]
      ? values[0] : values[0] + " " + values[1],
    boxText = ([top, right, bottom, left]) =>
      left !== right ? top + " " + right + " " + bottom + " " + left
        : bottom !== top ? top + " " + right + " " + bottom
          : right !== top ? top + " " + right : top,
    family = (text) => split(text, ",").map((part) => {
      let plain = part;
      if (part[0] === '"') plain = part.slice(1, -1);
      else plain = split(part).join(" ");
      return /^-?[a-zA-Z_\u0080-\uffff][-\w\u0080-\uffff]*$/.test(plain) &&
        (part[0] !== '"' || !/^(?:serif|sans-serif|cursive|fantasy|monospace|system-ui|math|ui-.*|inherit|initial|unset|default)$/i.test(plain))
        ? plain : part[0] === '"' ? part : quoted(plain);
    }).join(", "),
    counters = (initial) => (text) => text === "none" ? text
      : text.replace(/([^\s\d-][^\s]*)(?!\s+[-+]?\d)(?=\s|$)/g, "$1 " + initial),
    inOrder = (...words) => (text) => {
      const tokens = split(text);
      return tokens.every((token) => words.includes(token))
        ? words.filter((word) => tokens.includes(word)).join(" ") : text;
    },
    pairPosition = (text) => {
      const depth = split(text), at = position(depth.slice(0, 2).join(" "));
      return (at || depth).concat(depth.slice(2)).join(" ");
    },
    repeatText = (text) => eachLayer(text, (layer) =>
      layer === "repeat no-repeat" ? "repeat-x" : layer === "no-repeat repeat"
        ? "repeat-y" : pairText(split(layer))),
    numberOf = (text) => text.endsWith("%") && !text.includes("(")
      ? plainNumber(String(parseFloat(text) / 100)) : text,
    pair = (text) => pairText(split(text)),
    /* What a property does to its text beyond `clean`. */
    finish = {
      __proto__: null,
      "font-family": family,
      "box-shadow": (text) => eachLayer(text, shadow),
      "text-shadow": (text) => eachLayer(text, shadow),
      "background-size": (text) => eachLayer(text, (layer) => layer.replace(/ auto$/, "")),
      "mask-size": (text) => eachLayer(text, (layer) => layer.replace(/ auto$/, "")),
      "background-repeat": repeatText,
      "mask-repeat": repeatText,
      "opacity": numberOf, "fill-opacity": numberOf, "stroke-opacity": numberOf,
      "stop-opacity": numberOf, "flood-opacity": numberOf,
      "object-position": pairPosition,
      "perspective-origin": pairPosition,
      "transform-origin": pairPosition,
      "aspect-ratio": (text) => /^(?:auto )?[\d.]+$/.test(text) ? text + " / 1" : text,
      "counter-reset": counters(0), "counter-set": counters(0),
      "counter-increment": counters(1),
      "touch-action": inOrder("pan-x", "pan-left", "pan-right", "pan-y", "pan-up",
        "pan-down", "pinch-zoom"),
      "text-transform": inOrder("capitalize", "uppercase", "lowercase",
        "full-width", "full-size-kana", "none"),
      "text-decoration-line": inOrder("underline", "overline", "line-through",
        "blink", "none"),
      "translate": (text) => text.replace(/^(\S+ \S+) 0px$/, "$1").replace(/^(\S+) 0px$/, "$1"),
      "scale": (text) => text.replace(/^(\S+ \S+) 1$/, "$1").replace(/^(\S+) \1$/, "$1"),
      "scroll-snap-align": pair,
      "scroll-snap-type": (text) => text.replace(/ proximity$/, ""),
      "border-spacing": pair,
      "clip": (text) => text.replace(/^rect\(([^,]+)\)$/, (_, edges) =>
        "rect(" + split(edges).join(", ") + ")"),
      "stroke-dasharray": (text) => split(text, ",").map((part) => split(part).join(", ")).join(", "),
      "will-change": (text) => text,
      "animation-name": (text) => text.replace(/"([a-z_][-\w]*)"/gi, "$1"),
      "grid-template-areas": (text) => text.replace(/"([^"]*)"/g, (_, row) =>
        '"' + row.trim().split(/\s+/).map((cell) => /^\.+$/.test(cell) ? "." : cell).join(" ") + '"'),
      "display": (text) => {
        const tokens = text.split(" "), has = (word) => tokens.includes(word),
          inline = has("inline"), inner = tokens.find((word) =>
            /^(?:flow-root|table|flex|grid|ruby)$/.test(word)), list = has("list-item");
        if (tokens.length === 1) return text === "flow" ? "block" : text;
        if (list) return (inline ? "inline " : "") + (inner ? inner + " " : "") + "list-item";
        return !inner ? inline ? "inline" : has("run-in") ? "run-in" : "block"
          : !inline ? inner === "ruby" ? "block ruby" : inner
            : inner === "flow-root" ? "inline-block" : inner === "ruby" ? "ruby"
              : "inline-" + inner;
      },
    };
  for (const corner of ["top-left", "top-right", "bottom-right", "bottom-left",
    "start-start", "start-end", "end-start", "end-end"])
    finish["border-" + corner + "-radius"] = pair;
  for (const kind of ["align-content", "align-items", "align-self", "justify-items", "justify-self"])
    finish[kind] = (text) => text === "first baseline" ? "baseline" : text;
  finish["color-scheme"] = (text) => text.replace(/^only (.+)$/, "$1 only");

  /* A longhand's own text, or null where the engine refuses it. */
  /* Sheets repeat their declarations: the last answers of `make` by name
     and text. */
  const remembered = (make) => {
    const answers = new Map();
    return (name, text) => {
      if (text.length > 64) return make(name, text);
      const key = name + ":" + text;
      let answer = answers.get(key);
      if (answer === undefined) {
        if (answers.size >= 256) answers.clear();
        answers.set(key, answer = make(name, text));
      }
      return answer;
    };
  };
  const longhand = remembered((name, text) => {
    if (wide.test(text)) return text.toLowerCase();
    if (lengthOnly.test(name) && Number(text)) return null;
    if (name === "display") text = finish.display(clean(name, text, ""));
    if (implemented(name) && text.length < 4096 && !supports(name, text)) return null;
    if (/(?:^|-)color$|^(?:fill|stroke)$/.test(name) && /^[a-z]+$/i.test(text) &&
        !isColor(text) && !/^(?:auto|invert|none|normal|context-(?:fill|stroke))$/i.test(text))
      return null;
    text = clean(name, text, numeric.test(name) ? "" : "px");
    return finish[name]?.(text) ?? text;
  });

  /* Shorthands. Each kind has `set`: the longhand values a canonical text
     gives, or null; and `get`: the text for longhand values, "" when none
     says the same. */
  const width = /^(?:thin|medium|thick)$/, lineStyle = /^(?:none|hidden|dotted|dashed|solid|double|groove|ridge|inset|outset|auto)$/,
    size = /^(?:[-+]?[\d.]+(?:e[-+]?\d+)?(?:%|[a-z]+)|(?:calc|min|max|clamp|env|anchor-size)\(.*|0)$/,
    isWidth = (token) => width.test(token) || (size.test(token) && token[0] !== "-" && !token.endsWith("%")),
    isLine = (token) => lineStyle.test(token),
    isImage = (token) => token === "none" || /^(?:url|image-set|cross-fade|element|(?:-webkit-)?(?:repeating-)?[a-z]+-gradient|-webkit-(?:gradient|image-set))\(/.test(token),
    isTime = (token) => /^[-+]?[\d.]+m?s$|^calc\(.*s\)$/.test(token),
    isEasing = (token) => /^(?:ease|linear|ease-in|ease-out|ease-in-out|step-start|step-end|(?:cubic-bezier|steps|linear)\(.*)$/.test(token),
    word = (...words) => (token) => words.includes(token),
    INITIAL = "initial";
  /* Tokens in any order: each longhand takes the tokens its test accepts. */
  const anyOrder = (tests, defaults, order = tests.map((_, at) => at), always = -1) => ({
    set(tokens) {
      const values = [];
      for (const token of tokens) {
        const at = tests.findIndex((test, at) => values[at] === undefined && test(token));
        if (at < 0) return null;
        values[at] = token;
      }
      return defaults.map((value, at) => values[at] ?? value);
    },
    get(values) {
      const parts = order.filter((at) => values[at] !== defaults[at] &&
        values[at] !== INITIAL).map((at) => values[at]);
      return parts.length ? parts.join(" ") : always < 0 ? "" : values[always];
    },
  });
  const borderPart = anyOrder([isWidth, isLine, isColor], ["medium", "none", "currentcolor"]),
    box = {
      set: (tokens) => tokens.length > 4 || !tokens.length ? null
        : [tokens[0], tokens[1] ?? tokens[0], tokens[2] ?? tokens[0],
          tokens[3] ?? tokens[1] ?? tokens[0]],
      get: boxText,
    },
    two = {
      set: (tokens) => tokens.length > 2 || !tokens.length ? null
        : [tokens[0], tokens[1] ?? tokens[0]],
      get: pairText,
    },
    /* Alignment values can be two words. */
    place = {
      set(tokens, _text, names) {
        const whole = tokens.join(" ");
        if (supports(names[0], whole) && supports(names[1], whole)) return [whole, whole];
        for (let at = 1; at < tokens.length; at++) {
          const first = tokens.slice(0, at).join(" "), second = tokens.slice(at).join(" ");
          if (supports(names[0], first) && supports(names[1], second)) return [first, second];
        }
        return null;
      },
      get: pairText,
    },
    line = (token) => /^(?:auto|span\b.*|-?\d+\b.*|[^\d"'(].*)$/.test(token),
    lines = {
      set(_tokens, text, names) {
        const parts = split(text, "/");
        if (parts.length > names.length || !parts.every(line)) return null;
        const own = (part) => /^(?!auto$|span\b)[^\s\d-]\S*$/.test(part) ? part : "auto";
        parts[1] ??= own(parts[0]);
        if (names.length === 4) {
          parts[2] ??= own(parts[0]);
          parts[3] ??= own(parts[1]);
        }
        return parts;
      },
      get(values) {
        const parts = values.slice(),
          implied = (part) => /^(?!auto$|span\b)[^\s\d-]\S*$/.test(part) ? part : "auto";
        while (parts.length > 1 && parts[parts.length - 1] ===
          implied(parts[parts.length === 4 ? 1 : 0])) parts.pop();
        return parts.join(" / ");
      },
    },
    radius = {
      set(_tokens, text) {
        const [across, down = across, more] = split(text, "/").map((part) => box.set(split(part)));
        return !across || !down || more !== undefined ? null
          : across.map((value, at) => pairText([value, down[at]]));
      },
      get(values) {
        const across = values.map((value) => split(value)[0]),
          down = values.map((value) => split(value)[1] ?? split(value)[0]),
          first = boxText(across), second = boxText(down);
        return first === second ? first : first + " / " + second;
      },
    };
  /* Comma-separated layers: `one` reads a layer's tokens into values, `text`
     writes them; the colour of a background stands apart. */
  const layers = (one, text, last = 0) => ({
    set(_tokens, whole, names) {
      const parts = split(whole, ","), rows = [];
      for (let at = 0; at < parts.length; at++) {
        const row = one(split(parts[at]), at === parts.length - 1);
        if (!row) return null;
        rows.push(row);
      }
      return names.map((_, at) => at >= names.length - last ? rows[rows.length - 1][at]
        : rows.map((row) => row[at]).join(", "));
    },
    get(values) {
      const lists = values.map((value, at) => at >= values.length - last ? [value]
          : split(value, ",")), count = lists[0].length;
      if (lists.some((list, at) => at < lists.length - last && list.length !== count)) return "";
      const rows = [];
      for (let at = 0; at < count; at++) {
        const row = text(lists.map((list, column) => column >= lists.length - last
          ? at === count - 1 ? list[0] : INITIAL : list[at]));
        if (row === null) return "";
        rows.push(row);
      }
      return rows.join(", ");
    },
  });
  const isRepeat = word("repeat", "no-repeat", "space", "round", "repeat-x", "repeat-y"),
    isBox = (token) => /^(?:(?:border|padding|content|margin|fill|stroke|view)-box|text|border-area|no-clip)$/.test(token),
    isPlace = (token) => /^(?:left|right|top|bottom|center)$/.test(token) || size.test(token);
  const pictures = (initial, extras, colored) => layers((tokens, final) => {
    /* image, x, y, size, repeat, origin, clip, then the extras and the colour. */
    const row = initial.slice(), boxes = [], where = [], extent = [], repeat = [];
    let image = false, color = false, slash = false;
    const seen = extras.map(() => false);
    for (const token of tokens) {
      if (token === "/") {
        if (slash || !where.length) return null;
        slash = true;
      } else if (slash && extent.length < 2 && (size.test(token) || (/^(?:auto|cover|contain)$/.test(token) && !extent.length) || token === "auto"))
        extent.push(token);
      else if (isPlace(token) && !slash) where.push(token);
      else if (isRepeat(token)) repeat.push(token);
      else if (isBox(token)) boxes.push(token);
      else if (extras.some((extra, at) => !seen[at] && extra(token) &&
        (row[7 + at] = token, seen[at] = true)));
      else if (!image && isImage(token)) { row[0] = token; image = true; }
      else if (colored && final && !color && isColor(token)) {
        row[row.length - 1] = token;
        color = true;
      } else return null;
    }
    if (!tokens.length || boxes.length > 2 || repeat.length > 2 || where.length > 4 ||
        (slash && !extent.length)) return null;
    if (where.length) {
      const at = position(where.join(" "));
      if (!at) return null;
      [row[1], row[2]] = at;
    }
    if (extent.length) row[3] = finish["background-size"](extent.join(" "));
    if (repeat.length) row[4] = repeatText(repeat.join(" "));
    if (boxes.length) { row[5] = boxes[0]; row[6] = boxes[1] ?? boxes[0]; }
    return row;
  }, (row) => {
    const said = (at) => row[at] !== INITIAL && (row[at] !== initial[at] || (at === 0 && !colored));
    const parts = [];
    if (said(0)) parts.push(row[0]);
    if (said(1) || said(2) || said(3))
      parts.push((row[1] === INITIAL ? "0%" : row[1]) + " " + (row[2] === INITIAL ? "0%" : row[2]));
    if (said(3)) parts.push("/ " + row[3]);
    if (said(4)) parts.push(row[4]);
    if (colored && said(7)) parts.push(row[7]);
    if (said(5) || said(6)) parts.push(...(colored || row[5] !== row[6] ? [row[5], row[6]] : [row[5]]));
    for (let at = colored ? 8 : 7; at < row.length; at++) if (said(at)) parts.push(row[at]);
    return parts.length ? parts.join(" ") : colored ? "none" : row[0];
  }, colored ? 1 : 0);

  const animationWords = [
      word("normal", "reverse", "alternate", "alternate-reverse"),
      word("none", "forwards", "backwards", "both"),
      word("running", "paused")],
    timings = (row, count) => layers((tokens) => {
      const values = row.slice();
      let times = 0, eased = false, named = false;
      const seen = [];
      for (const token of tokens) {
        const kind = animationWords.findIndex((test, at) => count && !seen[at] && test(token));
        if ((isTime(token) || (count && token === "auto")) && times < 2) values[times++ ? 2 : 0] = token;
        else if (isEasing(token) && !eased) { values[1] = token; eased = true; }
        else if (count && !seen[3] && /^(?:infinite|[\d.]+)$/.test(token)) {
          values[3] = token; seen[3] = true;
        } else if (kind >= 0) { values[4 + kind] = token; seen[kind] = true; }
        else if (!count && (token === "allow-discrete" || token === "normal")) values[3] = token;
        else if (!named && /^(?:-?[a-zA-Z_\u0080-\uffff-]|")/.test(token)) {
          values[values.length - 1] = finish["animation-name"](token);
          named = true;
        } else return null;
      }
      return tokens.length ? values : null;
    }, (values) => {
      if (count) return values.join(" ");
      const [duration, easing, delay, behavior, name] = values, parts = [];
      if (name !== "all") parts.push(name);
      if (duration !== "0s" || delay !== "0s") parts.push(duration);
      if (easing !== "ease") parts.push(easing);
      if (delay !== "0s") parts.push(delay);
      if (behavior !== "normal") parts.push(behavior);
      return parts.length ? parts.join(" ") : "all";
    }),
    transitionSet = timings(["0s", "ease", "0s", "normal", "all"], false);

  const fontWords = [
      /^(?:italic|oblique)$/, /^small-caps$/, /^(?:bold|bolder|lighter|\d+)$/,
      /^(?:(?:ultra-|extra-|semi-)?(?:condensed|expanded))$/],
    systemFont = /^(?:caption|icon|menu|message-box|small-caption|status-bar|-webkit-(?:mini-|small-)?control)$/i,
    fontSize = /^(?:(?:xx?-)?small|medium|(?:x{1,3}-)?large|smaller|larger|math)$/,
    fontRest = ["normal", "normal", "normal", "normal", "normal", "none", "normal",
      "auto", "auto", "normal", "normal", "normal", "normal"],
    font = {
      set(tokens) {
        const picked = ["normal", "normal", "normal", "normal"];
        let at = 0;
        for (; at < tokens.length; at++) {
          if (tokens[at] === "normal") continue;
          const kind = fontWords.findIndex((test) => test.test(tokens[at]));
          if (kind < 0) break;
          if (picked[kind] !== "normal") return null;
          picked[kind] = tokens[at];
        }
        const height = tokens[at];
        if (height === undefined || !(fontSize.test(height) || size.test(height))) return null;
        at++;
        let leading = "normal";
        if (tokens[at] === "/") { leading = tokens[at + 1]; at += 2; }
        const faces = family(tokens.slice(at).join(" "));
        if (!faces || faces === '""') return null;
        const rest = fontRest.slice();
        rest[0] = picked[1];
        return [picked[0], ...rest, picked[2], picked[3], height, leading, faces];
      },
      get(values) {
        const [style, caps, ...rest] = values, [weight, stretch, height, leading, faces] = values.slice(-5);
        if (rest.slice(0, 12).some((value, at) => value !== fontRest[at + 1])) return "";
        return [style, caps, weight, stretch].filter((value) => value !== "normal")
          .concat(leading === "normal" ? height : height + " / " + leading, faces).join(" ");
      },
    },
    flex = {
      set(tokens) {
        if (tokens.length === 1 && /^(?:none|auto)$/.test(tokens[0]))
          return tokens[0] === "none" ? ["0", "0", "auto"] : ["1", "1", "auto"];
        let grow, shrink, basis;
        for (const token of tokens)
          if (/^[\d.]+$/.test(token) && (grow === undefined ||
              (shrink === undefined && basis === undefined))) {
            if (grow === undefined) grow = token;
            else shrink = token;
          } else if (basis === undefined) basis = token === "0" ? "0px" : token;
          else return null;
        return !tokens.length ? null : [grow ?? "1", shrink ?? "1", basis ?? "0%"];
      },
      get: (values) => values.join(" "),
    };
  const trackNone = (text) => /^(?:none|\S.*)$/.test(text),
    template = (text) => {
      if (text === "none") return ["none", "none", "none"];
      const parts = split(text, "/");
      if (parts.length > 2) return null;
      if (!parts[0].includes('"'))
        return parts.length === 2 && parts.every(trackNone) ? [parts[0], parts[1], "none"] : null;
      const rows = [], areas = [];
      let open = false;
      for (const token of split(parts[0])) {
        if (token[0] === '"') {
          if (open) rows.push("auto");
          areas.push(token);
          open = true;
        } else {
          rows.push(token);
          if (token[0] !== "[") open = false;
        }
      }
      if (open) rows.push("auto");
      return [rows.join(" "), parts[1] ?? "none", areas.join(" ")];
    },
    templateText = ([rows, columns, areas]) => {
      if (areas === "none") return rows === "none" && columns === "none" ? "none" : rows + " / " + columns;
      const names = split(areas), sizes = split(rows);
      let at = 0, text = "";
      const add = (piece) => { text += (text ? " " : "") + piece; };
      for (const name of names) {
        while (sizes[at]?.[0] === "[") add(sizes[at++]);
        add(name);
        if (sizes[at] !== "auto") add(sizes[at]);
        at++;
      }
      while (at < sizes.length) add(sizes[at++]);
      return columns === "none" ? text : text + " / " + columns;
    },
    gridSet = (_tokens, text) => {
      const parts = split(text, "/"), flowing = parts.findIndex((part) => /\bauto-flow\b/.test(part));
      if (flowing < 0) {
        const own = template(text);
        return own && own.concat("row", "auto", "auto");
      }
      if (parts.length !== 2) return null;
      const dense = /\bdense\b/.test(parts[flowing]),
        track = parts[flowing].replace(/\b(?:auto-flow|dense)\b/g, "").trim() || "auto";
      return flowing === 0
        ? ["none", parts[1], "none", dense ? "dense" : "row", "auto", track]
        : [parts[0], "none", "none", dense ? "column dense" : "column", track, "auto"];
    },
    gridText = ([rows, columns, areas, flow, autoColumns, autoRows]) => {
      if (flow === "row" && autoColumns === "auto" && autoRows === "auto")
        return templateText([rows, columns, areas]);
      const dense = / ?dense$/.test(flow) ? " dense" : "";
      return areas !== "none" ? ""
        : flow.startsWith("column")
          ? columns !== "none" || autoRows !== "auto" ? ""
            : rows + " / auto-flow" + dense + (autoColumns === "auto" ? "" : " " + autoColumns)
          : rows !== "none" || autoColumns !== "auto" ? ""
            : "auto-flow" + dense + (autoRows === "auto" ? "" : " " + autoRows) + " / " + columns;
    };
  const borderImage = {
      set(_tokens, text) {
        const values = ["none", "100%", "1", "0", "stretch"], parts = split(text, "/"), repeat = [];
        parts.forEach((part, at) => {
          const own = [];
          for (const token of split(part))
            if (/^(?:stretch|repeat|round|space)$/.test(token)) repeat.push(token);
            else if (at !== 1 && isImage(token)) values[0] = token;
            else own.push(token);
          if (own.length) values[at + 1] = own.join(" ");
        });
        if (repeat.length) values[4] = pairText(repeat);
        return parts.length > 3 ? null : values;
      },
      get: ([source, slice, width, outset, repeat]) =>
        source + " " + slice + " / " + width + " / " + outset + " " + repeat,
    },
    variants = [/^(?:none|(?:no-)?(?:common-ligatures|discretionary-ligatures|historical-ligatures|contextual))$/,
      /^(?:small-caps|all-small-caps|petite-caps|all-petite-caps|unicase|titling-caps)$/,
      /^(?:lining-nums|oldstyle-nums|proportional-nums|tabular-nums|diagonal-fractions|stacked-fractions|ordinal|slashed-zero)$/,
      /^(?:jis\d\d|simplified|traditional|full-width|proportional-width|ruby)$/, /^historical-forms$|\(/, /^(?:sub|super)$/,
      /^(?:text|emoji|unicode)$/],
    fontVariant = {
      set(tokens) {
        const values = variants.map(() => "normal");
        if (tokens.length === 1 && tokens[0] === "normal") return values;
        for (const token of tokens) {
          const at = variants.findIndex((test) => test.test(token));
          if (at < 0) return null;
          values[at] = values[at] === "normal" ? token : values[at] + " " + token;
        }
        return values;
      },
      get: (values) => values.filter((value) => value !== "normal").join(" ") || "normal",
    },
    decoration = {
      set(tokens) {
        const lineWords = tokens.filter((token) => /^(?:none|underline|overline|line-through|blink)$/.test(token)),
          rest = part.set(tokens.filter((token) => !lineWords.includes(token)));
        return rest && [lineWords.length ? finish["text-decoration-line"](lineWords.join(" ")) : INITIAL, ...rest];
      },
      get([lineText, thickness, style, color]) {
        return [lineText === INITIAL ? "none" : lineText, thickness === "auto" ? INITIAL : thickness,
          style === "solid" ? INITIAL : style, color === "currentcolor" ? INITIAL : color]
          .filter((value) => value !== INITIAL).join(" ");
      },
    },
    part = anyOrder([(token) => /^(?:auto|from-font)$/.test(token) || size.test(token),
      word("solid", "double", "dotted", "dashed", "wavy"), isColor], [INITIAL, INITIAL, INITIAL]),
    whiteSpace = { __proto__: null, normal: ["collapse", "wrap"], nowrap: ["collapse", "nowrap"],
      pre: ["preserve", "nowrap"], "pre-wrap": ["preserve", "wrap"],
      "pre-line": ["preserve-breaks", "wrap"], "break-spaces": ["break-spaces", "wrap"] },
    listStyle = anyOrder([word("inside", "outside"), (token) => token !== "none" && isImage(token),
      (token) => /^(?:-?[a-z_]|")/i.test(token), (token) => token === "none"],
      [INITIAL, INITIAL, INITIAL], [0, 1, 2]),
    sides = ["top", "right", "bottom", "left"],
    names = (prefix, suffix = "", list = sides) => list.map((side) => prefix + side + suffix),
    ends = ["start", "end"];

  /* name -> [longhands, kind]. The order is the one in which a block tries
     them when it serializes. */
  const table = new Map();
  const define = (name, longhands, kind) => table.set(name, {
    names: typeof longhands === "string" ? longhands.split(" ") : longhands, kind });
  {
    const edges = [names("border-", "-width"), names("border-", "-style"), names("border-", "-color")],
      image = "border-image-source border-image-slice border-image-width border-image-outset border-image-repeat".split(" ");
    define("border", [...edges.flat(), ...image], {
      set(tokens) {
        const own = borderPart.set(tokens);
        return own && own.flatMap((value) => [value, value, value, value]).concat(image.map(() => INITIAL));
      },
      get(values) {
        const own = [0, 4, 8].map((at) => values.slice(at, at + 4).every((value) =>
          value === values[at]) ? values[at] : null);
        return own.includes(null) || values.slice(12).some((value) =>
          value !== INITIAL) ? "" : borderPart.get(own);
      },
    });
    ["width", "style", "color"].forEach((kind, at) => define("border-" + kind, edges[at], box));
    for (const side of sides)
      define("border-" + side, ["width", "style", "color"].map((kind) => "border-" + side + "-" + kind), borderPart);
    define("border-image", image, borderImage);
    for (const axis of ["block", "inline"]) {
      const logical = (kind) => names("border-" + axis + "-", "-" + kind, ends);
      define("border-" + axis, [...logical("width"), ...logical("style"), ...logical("color")], {
        set(tokens) { return borderPart.set(tokens)?.flatMap((value) => [value, value]) ?? null; },
        get: (values) => [0, 2, 4].every((at) => values[at] === values[at + 1])
          ? borderPart.get([values[0], values[2], values[4]]) : "",
      });
      for (const kind of ["width", "style", "color"]) define("border-" + axis + "-" + kind, logical(kind), two);
      for (const end of ends)
        define("border-" + axis + "-" + end, ["width", "style", "color"].map((kind) =>
          "border-" + axis + "-" + end + "-" + kind), borderPart);
      for (const prefix of ["margin-", "padding-", "scroll-margin-", "scroll-padding-", "inset-"])
        define(prefix + axis, names(prefix + axis + "-", "", ends), two);
    }
  }
  for (const prefix of ["margin", "padding", "scroll-margin", "scroll-padding"])
    define(prefix, names(prefix + "-"), box);
  define("inset", sides, box);
  define("border-radius", names("border-", "-radius",
    ["top-left", "top-right", "bottom-right", "bottom-left"]), radius);
  define("background", "background-image background-position-x background-position-y background-size background-repeat background-origin background-clip background-attachment background-color",
    pictures(Array(9).fill(INITIAL), [word("scroll", "fixed", "local")], true));
  define("background-position", "background-position-x background-position-y", null);
  define("mask", "mask-image -webkit-mask-position-x -webkit-mask-position-y mask-size mask-repeat mask-origin mask-clip mask-composite mask-mode",
    pictures(["none", "0%", "0%", "auto", "repeat", "border-box", "border-box", "add", "match-source"],
      [word("add", "subtract", "intersect", "exclude"), word("alpha", "luminance", "match-source")], false));
  define("mask-position", "-webkit-mask-position-x -webkit-mask-position-y", null);
  for (const name of ["background-position", "mask-position"])
    table.get(name).kind = {
      set(_tokens, text) {
        const parts = split(text, ",").map(position);
        return parts.some((at) => !at || at[1] === undefined) ? null
          : [parts.map((at) => at[0]).join(", "), parts.map((at) => at[1]).join(", ")];
      },
      get([x, y]) {
        const across = split(x, ","), down = split(y, ",");
        return across.length !== down.length ? "" : across.map((value, at) =>
          value + " " + down[at]).join(", ");
      },
    };
  define("transition", "transition-behavior transition-duration transition-timing-function transition-delay transition-property", {
    set(tokens, text, longhands) {
      const values = split(text, ",").length > 1 && split(text, ",").includes("none")
        ? null : transitionSet.set(tokens, text, longhands);
      return values && [values[3], values[0], values[1], values[2], values[4]];
    },
    get: (values) => transitionSet.get([values[1], values[2], values[3], values[0], values[4]]),
  });
  {
    const own = timings(["auto", "ease", "0s", "1", "normal", "none", "running", "none"], true),
      rest = ["auto", "normal", "normal"];
    define("animation", "animation-duration animation-timing-function animation-delay animation-iteration-count animation-direction animation-fill-mode animation-play-state animation-name animation-timeline animation-range-start animation-range-end", {
      set: (tokens, text, longhands) => own.set(tokens, text, longhands.slice(0, 8))?.concat(rest) ?? null,
      get: (values) => rest.some((value, at) => values[8 + at] !== value) ? ""
        : own.get(values.slice(0, 8)),
    });
  }
  define("font", "font-style font-variant-caps font-variant-ligatures font-variant-numeric font-variant-east-asian font-variant-alternates font-size-adjust font-language-override font-kerning font-optical-sizing font-feature-settings font-variation-settings font-variant-position font-variant-emoji font-weight font-stretch font-size line-height font-family", font);
  define("font-variant", "font-variant-ligatures font-variant-caps font-variant-numeric font-variant-east-asian font-variant-alternates font-variant-position font-variant-emoji", fontVariant);
  define("font-synthesis", "font-synthesis-weight font-synthesis-style font-synthesis-small-caps", {
    set: (tokens) => tokens[0] === "none" ? ["none", "none", "none"]
      : ["weight", "style", "small-caps"].map((kind) => tokens.includes(kind) ? "auto" : "none"),
    get: (values) => ["weight", "style", "small-caps"].filter((_, at) =>
      values[at] === "auto").join(" ") || "none",
  });
  define("flex", "flex-grow flex-shrink flex-basis", flex);
  define("flex-flow", "flex-direction flex-wrap", {
    set: anyOrder([word("row", "row-reverse", "column", "column-reverse"),
      word("nowrap", "wrap", "wrap-reverse")], ["row", "nowrap"]).set,
    get: ([direction, wrap]) => wrap === "nowrap" ? direction
      : direction === "row" ? wrap : direction + " " + wrap,
  });
  define("outline", "outline-color outline-style outline-width",
    anyOrder([isColor, isLine, isWidth], [INITIAL, INITIAL, INITIAL]));
  define("list-style", "list-style-position list-style-image list-style-type", {
    set(tokens) {
      const nones = tokens.filter((token) => token === "none").length,
        values = listStyle.set(tokens.filter((token) => token !== "none"));
      if (!values || nones > 2) return null;
      let left = nones;
      if (left && values[2] === INITIAL) { values[2] = "none"; left--; }
      if (left && values[1] === INITIAL) { values[1] = "none"; left--; }
      return left ? null : values;
    },
    get: listStyle.get,
  });
  define("columns", "column-width column-count", {
    set(tokens) {
      const values = ["auto", "auto"];
      for (const token of tokens)
        if (/^\d+$/.test(token)) values[1] = token;
        else if (token !== "auto") values[0] = token;
      return tokens.length > 2 || !tokens.length ? null : values;
    },
    get: (values) => values.filter((value) => value !== "auto").join(" ") || "auto",
  });
  define("column-rule", "column-rule-width column-rule-style column-rule-color", borderPart);
  define("text-decoration", "text-decoration-line text-decoration-thickness text-decoration-style text-decoration-color", decoration);
  define("text-emphasis", "text-emphasis-style text-emphasis-color", {
    set(tokens) {
      const color = tokens.filter(isColor), style = tokens.filter((token) => !isColor(token));
      return color.length > 1 ? null : [style.join(" ") || INITIAL, color[0] ?? INITIAL];
    },
    get: (values) => values.filter((value) => value !== INITIAL).join(" "),
  });
  define("-webkit-text-stroke", "-webkit-text-stroke-width -webkit-text-stroke-color",
    anyOrder([isWidth, isColor], [INITIAL, INITIAL]));
  define("text-wrap", "text-wrap-mode text-wrap-style",
    anyOrder([word("wrap", "nowrap"), word("auto", "balance", "pretty", "stable")], [INITIAL, INITIAL]));
  define("white-space", "white-space-collapse text-wrap-mode", {
    set: (tokens) => tokens.length === 1 ? whiteSpace[tokens[0]] ?? null : null,
    get: ([keep, wrap]) => Object.keys(whiteSpace).find((name) =>
      whiteSpace[name][0] === keep && whiteSpace[name][1] === wrap) ?? "",
  });
  for (const name of ["overflow", "overscroll-behavior"])
    define(name, names(name + "-", "", ["x", "y"]), two);
  define("gap", "row-gap column-gap", two);
  define("contain-intrinsic-size", "contain-intrinsic-width contain-intrinsic-height", {
    set: (_tokens, text) => two.set(text.match(/(?:auto )?[^\s()]+(?:\([^)]*\))?/g) || []),
    get: pairText,
  });
  for (const kind of ["items", "content", "self"])
    define("place-" + kind, ["align-" + kind, "justify-" + kind], place);
  define("grid-area", "grid-row-start grid-column-start grid-row-end grid-column-end", lines);
  define("grid-row", "grid-row-start grid-row-end", lines);
  define("grid-column", "grid-column-start grid-column-end", lines);
  define("grid", "grid-template-rows grid-template-columns grid-template-areas grid-auto-flow grid-auto-columns grid-auto-rows",
    { set: gridSet, get: gridText });
  define("grid-template", "grid-template-rows grid-template-columns grid-template-areas",
    { set: (_tokens, text) => template(text), get: templateText });
  define("container", "container-name container-type", {
    set(_tokens, text) {
      const parts = split(text, "/");
      return parts.length > 2 ? null : [parts[0], parts[1] ?? "normal"];
    },
    get: ([name, type]) => type === "normal" ? name : name + " / " + type,
  });
  define("position-try", "position-try-order position-try-fallbacks", {
    set: (tokens) => tokens.length > 1 && /^(?:normal|most-)/.test(tokens[0])
      ? [tokens[0], tokens.slice(1).join(" ")] : ["normal", tokens.join(" ")],
    get: ([order, tries]) => order === "normal" ? tries : order + " " + tries,
  });
  define("scroll-timeline", "scroll-timeline-name scroll-timeline-axis", {
    set: (tokens) => [tokens[0], tokens[1] ?? "block"],
    get: ([name, axis]) => axis === "block" ? name : name + " " + axis,
  });
  const covering = new Map();
  for (const [name, { names: longhands }] of table)
    for (const longhand of longhands) {
      const list = covering.get(longhand);
      if (list) list.push(name);
      else covering.set(longhand, [name]);
    }

  /* The longhands `text` gives the shorthand `name`, or null. */
  const expand = remembered((name, text) => {
    const entry = table.get(name);
    if (wide.test(text)) return entry.names.map(() => text.toLowerCase());
    if (name === "font" && systemFont.test(text)) return entry.names.map(() => null);
    const zero = numeric.test(name) ? "" : "px",
      canonical = clean(name, text, zero);
    if (canonical === "" || (name !== "font" && split(canonical).some((token) => wide.test(token))))
      return null;
    const tokens = split(canonical.replace(/\s*\/\s*/g, " / ")),
      values = entry.kind.set(tokens, canonical, entry.names);
    if (!values) return null;
    const single = entry.kind === box || entry.kind === two || entry.kind === borderPart ||
      /^(?:flex|flex-flow|columns)$/.test(name);
    for (let at = 0; at < values.length; at++) {
      const own = values[at], longhand = entry.names[at];
      if (single && own !== INITIAL && ((lengthOnly.test(longhand) && Number(own)) ||
          (implemented(longhand) && !supports(longhand, own)))) return null;
      if (finish[longhand] && own !== INITIAL) values[at] = finish[longhand](own);
    }
    return values;
  });
  /* `values` (one text for each longhand) as the shorthand's text. */
  const collapse = (name, values) => {
    if (values.some((value) => value === undefined || value === "" || value === null)) return "";
    const first = values[0];
    if (values.every((value) => value === first) && wide.test(first)) return first;
    if (values.some((value) => value !== INITIAL && wide.test(value))) return "";
    return table.get(name).kind.get(values);
  };

  /* A whole declaration's value as it serializes, or null if refused. */
  const canonical = (name, text) => {
    text = String(text).trim();
    if (name.startsWith("--")) return text;
    if (hasVar.test(text)) return text;
    name = resolve(name);
    if (!table.has(name)) return longhand(name, text);
    const values = expand(name, text);
    return !values ? null : values[0] === null ? text.toLowerCase() : collapse(name, values);
  };

  /* Properties of the standards that the engine does nothing with: a block
     keeps what is declared for them. */
  const undrawn = new Set(("accent-color animation-range animation-timeline " +
    "background-blend-mode box-decoration-break break-after " +
    "break-before caret-color color-interpolation color-rendering " +
    "column-fill column-span contain-intrinsic-block-size " +
    "contain-intrinsic-inline-size contain-intrinsic-height " +
    "contain-intrinsic-width cx cy d alignment-baseline " +
    "baseline-shift dominant-baseline empty-cells flood-color " +
    "flood-opacity lighting-color stop-color stop-opacity " +
    "font-palette forced-color-adjust hyphenate-character " +
    "hyphenate-limit-chars image-orientation image-rendering " +
    "initial-letter interpolate-size line-break marker marker-start " +
    "marker-mid marker-end mask-mode mask-type object-view-box offset " +
    "offset-anchor offset-distance offset-path offset-position " +
    "offset-rotate orphans overflow-block overflow-inline page " +
    "paint-order perspective-origin print-color-adjust r rx ry " +
    "ruby-align ruby-position shape-image-threshold shape-margin " +
    "shape-outside shape-rendering speak text-align-last text-anchor " +
    "text-autospace text-box text-combine-upright " +
    "text-decoration-skip-ink text-justify text-orientation " +
    "text-spacing-trim text-underline-position timeline-scope " +
    "transform-box vector-effect view-timeline view-timeline-axis " +
    "view-timeline-inset view-timeline-name view-transition-class " +
    "view-transition-name widows x y zoom color-interpolation-filters " +
    "overflow-clip-margin math-style math-depth math-shift " +
    "-webkit-font-smoothing -webkit-tap-highlight-color " +
    "-webkit-user-drag -webkit-user-modify -webkit-box-reflect " +
    "-webkit-text-security -webkit-text-orientation " +
    "-webkit-print-color-adjust -webkit-rtl-ordering -webkit-locale").split(" "));
  const known = (name) => name.startsWith("--") || implemented(name) ||
    table.has(name) || covering.has(name) || undrawn.has(name);
  /* What serialize() writes for a longhand that a shorthand with var() lost:
     it goes back to the layers below. The engine gives a picture back only
     with its colour, and the parts of these only together: they get their
     initial value, in a spelling that no page uses. */
  const lost = (name) => name === "background-image" ? "initial"
      : /^border-.*-radius$/.test(name) ? "+0PX"
        : /(?:^background|mask)-position-[xy]$/.test(name) ? "+0%"
          : { __proto__: null, "outline-width": "MEDIUM", "outline-style": "NONE",
              "outline-color": "CURRENTCOLOR", "text-decoration-line": "NONE",
              "text-decoration-style": "SOLID", "text-decoration-color": "CURRENTCOLOR",
              "column-count": "AUTO", "column-width": "AUTO",
              "border-image-source": "NONE", "border-image-slice": "100.0%",
              "border-image-width": "1.0", "border-image-outset": "0.0",
              "border-image-repeat": "STRETCH", "mask-image": "NONE", "mask-repeat": "REPEAT",
              "mask-size": "AUTO" }[name] ?? "revert-layer";
  const importantEnd = /\s*!\s*important\s*$/i,
    put = (block, name, value, important, shorthand, keep) => {
      const old = block.get(name);
      if (old && keep && old.p && !important) return;
      /* A later declaration of a pair of logical and physical sides decides;
         one that already stands keeps its place otherwise. */
      if (old && keep) block.delete(name);
      block.set(name, { v: value, p: important, s: shorthand });
    },
    /* Adds one declaration; false when it is refused. */
    declare = (block, name, text, important, keep, descriptors) => {
      if (name.startsWith("--")) {
        if (!keep && (text === "" || split(text + ";", ";").length !== 2)) return false;
        put(block, name, text, important, null, keep);
        return true;
      }
      if (descriptors) {
        put(block, name, name === "unicode-range" ? text.toUpperCase() : clean(name, text, ""),
          false, null, keep);
        return true;
      }
      name = resolve(name);
      if (!known(name) || split(text, ";").length > 1) return false;
      const entry = table.get(name);
      if (keep) {
        if (!entry && text === lost(name) && block.get(name)?.s) {
          block.delete(name);
          return true;
        }
        text = quirkyText(name, text);
      }
      if (hasVar.test(text)) {
        if (/(?:^|[^-\w])[vV][aA][rR]\((?!\s*--[-\w\u0080-\uFFFF\\]+\s*[,)])/.test(text)) return false;
        const whole = entry ? { name, text } : null;
        for (const own of entry ? entry.names : [name])
          put(block, own, entry ? "" : text, important, whole, keep);
        return true;
      }
      if (!entry) {
        const own = longhand(name, text);
        if (own === null) return false;
        put(block, name, own, important, null, keep);
        return true;
      }
      const values = expand(name, text);
      if (!values) return false;
      const whole = values[0] === null ? { name, text: text.toLowerCase() } : null;
      entry.names.forEach((own, at) =>
        put(block, own, values[at] ?? "", important, whole, keep));
      return true;
    };
  /* Cuts a block's text into declarations; `each` gets name, value and
     whether the declaration is important. */
  const declarations = (text, each) => {
    text = text.includes("/*") ? text.replace(/("[^"\\]*(?:\\[^][^"\\]*)*"|'[^'\\]*(?:\\[^][^'\\]*)*')|\/\*[^]*?(?:\*\/|$)/g,
      (_, string) => string ?? " ") : text;
    for (const part of split(text, ";")) {
      const colon = part.indexOf(":");
      if (colon <= 0) continue;
      const name = part.slice(0, colon).trim();
      let value = part.slice(colon + 1).trim();
      const important = value.includes("!") && importantEnd.test(value);
      if (important) value = value.replace(importantEnd, "");
      if (/^-{0,2}[a-zA-Z_\u0080-\uffff\\][-\w\u0080-\uffff\\]*$/.test(name))
        each(name.startsWith("--") ? name : name.toLowerCase(), value, important);
    }
  };
  const cache = new Map();
  /* The block of a text; the caller does not change it. */
  /* An embedded picture is far longer than all else and each look at a
     text costs its length: `text` with its long addresses as numbers, and
     what puts them back into a block. */
  const shorten = (text) => {
    const kept = [];
    let out = "", from = 0;
    if (text.length > 1024)
      for (let at = 0; (at = text.indexOf("url(", at)) >= 0;) {
        let start = at + 4;
        while (text[start] <= " ") start++;
        const quote = text[start] === '"' || text[start] === "'" ? text[start] : "",
          end = markAt(text, quote ? ++start : start, quote || ")"),
          stop = quote ? text.indexOf(")", end) : end;
        if (end - start > 256 && stop >= 0 && !(quote && text.slice(end + 1, stop).trim())) {
          out += text.slice(from, at) + 'url("\x01' +
            kept.push([text.slice(at, stop + 1), text.slice(start, end)]) + '")';
          from = stop + 1;
        }
        at = end;
      }
    const restore = (value, custom) => value.replace(/url\("\x01(\d+)"\)/g, (_, at) =>
      custom ? kept[at - 1][0] : "url(" + quoted(unquoted(kept[at - 1][1].trimEnd())) + ")");
    return [out + text.slice(from), (block) => {
      if (kept.length)
        for (const [name, own] of block) {
          if (own.v.includes("\x01")) own.v = restore(own.v, name.startsWith("--"));
          if (own.s?.text.includes("\x01")) own.s.text = restore(own.s.text);
        }
    }];
  };
  const remember = (key, block) => {
    if (cache.size >= 16) cache.delete(cache.keys().next().value);
    cache.set(key, block);
  };
  const read = (text, descriptors = false) => {
    const key = descriptors ? "@" + text : text;
    let block = cache.get(key);
    if (block) return block;
    block = new Map();
    const [short, restore] = shorten(text);
    declarations(short, (name, value, important) =>
      declare(block, name, value, important, true, descriptors));
    restore(block);
    /* Important declarations stand after the others, as in Chromium. */
    for (const [name, entry] of [...block])
      if (entry.p) {
        block.delete(name);
        block.set(name, entry);
      }
    if (text.length < 8192) remember(key, block);
    return block;
  };
  const shorthandText = (block, name) => {
      const entry = table.get(name), held = entry.names.map((own) => block.get(own)),
        first = held[0];
      if (held.some((own) => !own || own.p !== first.p)) return "";
      if (first.s) return first.s.name === name && held.every((own) =>
        own.s === first.s) ? first.s.text : "";
      return held.some((own) => own.s) ? "" : collapse(name, held.map((own) => own.v));
    },
    get = (block, name) => {
      name = name.startsWith("--") ? name : resolve(name);
      return table.has(name) ? shorthandText(block, name) : block.get(name)?.v ?? "";
    },
    important = (block, name) => {
      name = name.startsWith("--") ? name : resolve(name);
      return (table.get(name)?.names ?? [name]).every((own) => block.get(own)?.p);
    },
    /* `stored` also keeps what a shorthand with var() still gives once some
       of its longhands have values of their own, which cssText leaves out:
       it stands first, and a longhand it lost is given back. Beside one
       that is important, what overrides it has to be as well. */
    serialize = (block, stored) => {
      const done = new Set(), parts = [], loud = new Set();
      if (stored)
        for (const whole of new Set([...block.values()].map((own) => own.s))) {
          if (!whole || shorthandText(block, whole.name)) continue;
          const { names } = table.get(whole.name),
            end = names.some((own) => block.get(own)?.s === whole && block.get(own).p)
              ? " !important;" : ";";
          parts.push(whole.name + ": " + whole.text + end);
          for (const own of names) {
            if (end !== ";") loud.add(own);
            if (!block.has(own)) parts.push(own + ": " + lost(own) + end);
          }
        }
      for (const [name, own] of block) {
        if (done.has(name)) continue;
        const suffix = own.p || loud.has(name) ? " !important;" : ";";
        let written = false;
        for (const shorthand of covering.get(name) || []) {
          const entry = table.get(shorthand);
          if (entry.names.some((other) => done.has(other))) continue;
          const text = shorthandText(block, shorthand);
          if (!text) continue;
          for (const other of entry.names) done.add(other);
          parts.push(shorthand + ": " + text + suffix);
          written = true;
          break;
        }
        if (!written && (own.v !== "" || name.startsWith("--")))
          parts.push(name + ": " + own.v + suffix);
      }
      return parts.join(" ");
    },
    /* What a declaration's end is not found past by itself. */
    grouping = /[;"'(\[{\\]/,
    /* Whether `text` ends outside every string and bracket: with its closed
       strings and all plain text out, only properly nested brackets may
       remain. An escape is not looked into: the answer is then no. */
    outside = (text) => {
      const left = text.replace(/"[^"\\\n]*"|'[^'\\\n]*'|[^"'\\()[\]{}]+/g, "");
      if (left === "") return true;
      if (/["'\\]/.test(left)) return false;
      const open = [];
      for (let i = 0; i < left.length; i++) {
        const ch = left[i];
        if (ch === "(") open.push(")");
        else if (ch === "[") open.push("]");
        else if (ch === "{") open.push("}");
        else if (open.pop() !== ch) return false;
      }
      return open.length === 0;
    },
    /* `text` with one declaration written or, for "", taken out: the new
       text, or null when the value is refused. */
    write = (text, name, value, priority, descriptors) => {
      /* A custom property shares no value: its declaration alone changes,
         as themes write dozens of them to one rule. */
      if (name.startsWith("--") && !descriptors && !text.includes("/*") &&
          !(grouping.test(value) && split(value + ";", ";").length !== 2)) {
        const own = value === "" ? "" : name + ": " + value.trim() +
            (priority ? " !important;" : ";"),
          found = text.indexOf(name);
        if (found < 0) return own ? text + (/;\s*$|^\s*$/.test(text) ? "" : ";") +
          (text ? " " : "") + own : text;
        if (/(?:^|;)\s*$/.test(text.slice(0, found)) && outside(text.slice(0, found)) &&
            /^\s*:/.test(text.slice(found + name.length)) &&
            text.indexOf(name, found + 1) < 0) {
          const end = text.indexOf(";", found);
          let old = text.slice(found, end < 0 ? text.length : end);
          if (grouping.test(old)) old = split(text.slice(found), ";")[0];
          return text.slice(0, found) + own +
            text.slice(found + old.length).replace(/^\s*;/, "");
        }
      }
      const block = new Map(read(text, descriptors));
      if (value === "")
        for (const own of table.get(resolve(name))?.names ?? [name.startsWith("--") ? name : resolve(name)])
          block.delete(own);
      else {
        const [short, restore] = shorten(value.trim());
        if (!declare(block, name, short, priority, false, descriptors)) return null;
        restore(block);
      }
      const next = serialize(block, true);
      /* The next write starts from this text, whose block is at hand unless
         reading it back would give another. */
      if (!descriptors && next.length < 8192) {
        let plain = true;
        for (const own of block.values()) plain &&= !own.s && !own.p;
        if (plain) {
          cache.delete(text);
          remember(next, block);
        }
      }
      return next;
    };
  /* A block kept as text by `access` (cssom.js). A page may hold one for
     every rule of its sheets: the methods and the handler are shared. */
  const textStyles = (declarationHandler) => {
    const state = Symbol(),
      textOf = (style) => {
        const { owner, access } = style[declarationTarget][state];
        return access.read(owner);
      },
      blockOf = (style) => read(textOf(style),
        style[declarationTarget][state].access.descriptors),
      replace = (style, text) => {
        const { owner, access } = style[declarationTarget][state];
        if (text !== access.read(owner)) access.write(owner, text);
      },
      lower = (name) => {
        name = String(name);
        return name.startsWith("--") ? name : name.toLowerCase();
      },
      methods = {
        get cssText() { return serialize(blockOf(this)); },
        set cssText(value) {
          replace(this, serialize(read(value === null ? "" : String(value),
            this[declarationTarget][state].access.descriptors), true));
        },
        setProperty(name, value, priority = "") {
          value = value === null ? "" : String(value);
          priority = priority === null ? "" : String(priority).toLowerCase();
          if (priority !== "" && priority !== "important") return;
          const next = write(textOf(this), lower(name), value, priority !== "",
            this[declarationTarget][state].access.descriptors);
          if (next !== null) replace(this, next);
        },
        getPropertyValue(name) { return get(blockOf(this), lower(name)); },
        getPropertyPriority(name) {
          return important(blockOf(this), lower(name)) ? "important" : "";
        },
        removeProperty(name) {
          const old = this.getPropertyValue(name);
          replace(this, write(textOf(this), lower(name), "", false,
            this[declarationTarget][state].access.descriptors));
          return old;
        },
        item(index) {
          return [...blockOf(this).keys()][Number(index) >>> 0] ?? "";
        },
      },
      handler = declarationHandler((style) => [...blockOf(style).keys()]);
    Object.defineProperty(methods, declarationTarget,
      { __proto__: null, get() { return this; } });
    return (owner, access) => {
      const style = Object.create(methods);
      Object.defineProperty(style, state,
        { __proto__: null, value: { owner, access } });
      return new Proxy(style, handler);
    };
  };
  /* Computed values. The native side answers for the properties it lays
     out and paints with; the rest is derived from those answers here: other
     names of a side, shorthands, the spelling of declared text, and the
     initial value of a property nothing draws. */
  const initials = new Map();
  for (const [value, own] of Object.entries({
    "auto": "accent-color break-after break-before break-inside clip " +
      "column-count column-width dominant-baseline font-optical-sizing " +
      "font-synthesis-weight font-synthesis-style " +
      "font-synthesis-small-caps forced-color-adjust grid-auto-columns " +
      "grid-auto-rows hyphenate-character image-rendering line-break " +
      "mask-size overflow-anchor page quotes rx ry text-align-last " +
      "text-decoration-skip-ink text-justify text-underline-position " +
      "-webkit-font-smoothing -webkit-user-drag",
    "normal": "animation-range-start animation-range-end " +
      "background-blend-mode container-type font-feature-settings " +
      "font-palette font-variant-caps font-variant-ligatures " +
      "font-variant-numeric font-variant-east-asian " +
      "font-variant-alternates font-variant-position font-variant-emoji " +
      "font-language-override font-variation-settings initial-letter " +
      "paint-order text-box text-spacing-trim transition-behavior " +
      "math-style",
    "slice": "box-decoration-break",
    "nonzero": "clip-rule fill-rule",
    "srgb": "color-interpolation",
    "balance": "column-fill",
    "none": "column-rule-style column-span contain-intrinsic-height " +
      "contain-intrinsic-width container-name d font-size-adjust " +
      "list-style-image marker-end marker-start marker-mid offset-path " +
      "scroll-timeline-name shape-outside stroke stroke-dasharray " +
      "text-combine-upright text-emphasis-style vector-effect " +
      "view-timeline view-transition-name -webkit-box-reflect",
    "3px": "column-rule-width",
    "0px": "cx cy overflow-clip-margin r shape-margin stroke-dashoffset x " +
      "y",
    "show": "empty-cells",
    "1": "fill-opacity stroke-opacity zoom",
    "100%": "font-stretch",
    "from-image": "image-orientation",
    "numeric-only": "interpolate-size",
    "border-box": "mask-clip mask-origin",
    "add": "mask-composite",
    "match-source": "mask-mode",
    "repeat": "mask-repeat",
    "luminance": "mask-type",
    "0%": "-webkit-mask-position-x -webkit-mask-position-y",
    "2": "orphans widows",
    "over": "ruby-position",
    "block": "scroll-timeline-axis",
    "butt": "stroke-linecap",
    "miter": "stroke-linejoin",
    "4": "stroke-miterlimit",
    "1px": "stroke-width",
    "start": "text-anchor -webkit-box-pack",
    "mixed": "text-orientation",
    "wrap": "text-wrap-mode",
    "view-box": "transform-box",
    "replace": "animation-composition",
    "collapse": "white-space-collapse",
    "horizontal": "-webkit-box-orient",
    "stretch": "-webkit-box-align",
    "0": "-webkit-box-flex",
    "rgb(0, 0, 0)": "fill flood-color stop-color",
    "rgb(255, 255, 255)": "lighting-color",
    "rgba(51, 181, 229, 0.4)": "-webkit-tap-highlight-color",
  })) for (const name of own.split(" ")) initials.set(name, value);
  const textColored = /^(?:caret-color|column-rule-color|text-emphasis-color)$/,
    /* The physical name of a flow-relative one in this writing mode. */
    physical = (name, read) => {
      if (!/inline|block|-(?:start|end)-(?:start|end)-/.test(name)) return name;
      const mode = read("writing-mode"), vertical = mode !== "horizontal-tb" && mode !== "",
        far = mode === "vertical-rl", rtl = read("direction") === "rtl",
        block = vertical ? far ? ["right", "left"] : ["left", "right"] : ["top", "bottom"],
        inline = vertical ? ["top", "bottom"] : ["left", "right"],
        side = (axis, end) => axis === "block" ? block[+end] : inline[+(end !== rtl)];
      return name
        .replace(/^((?:min-|max-|contain-intrinsic-)?)(block|inline)(?:-size)$/, (_, prefix, axis) =>
          prefix + ((axis === "block") !== vertical ? "height" : "width"))
        .replace(/^overflow-(block|inline)$/, (_, axis) =>
          "overflow-" + ((axis === "block") !== vertical ? "y" : "x"))
        .replace(/^inset-(block|inline)-(start|end)$/, (_, axis, end) => side(axis, end === "end"))
        .replace(/^(margin|padding|border|scroll-margin|scroll-padding)-(block|inline)-(start|end)/,
          (_, prefix, axis, end) => prefix + "-" + side(axis, end === "end"))
        .replace(/^border-(start|end)-(start|end)-radius$/, (_, first, second) => {
          const sides = [side("block", first === "end"), side("inline", second === "end")];
          if (vertical) sides.reverse();
          return "border-" + sides.join("-") + "-radius";
        });
    },
    rgb = (text) => {
      const packed = /^(?:[a-z]+|#[\da-f]+)$/i.test(text) ? parseColor(text) : null;
      return packed === null ? text
        : colorText("#" + [16, 8, 0, 24].map((shift) =>
          (Number(packed) >>> shift & 255).toString(16).padStart(2, "0")).join(""));
    },
    /* Declared text as a computed value: lengths in pixels, colours as
       numbers. */
    spelled = (name, text, read) => {
      /* Units inside a family name are literal, even in a font shorthand. */
      if (name === "font-family") return family(clean(name, text, ""));
      if (/^[-\w.]*$/.test(text) && !/[A-Z]|\dr?em$/.test(text)) return rgbName.test(name) ? rgb(text) : text;
      if (/\dr?em\b/i.test(text)) {
        const size = parseFloat(read("font-size")) || 16;
        text = text.replace(/([-+]?(?:\d*\.)?\d+)(r?)em\b/gi, (_, number, root) =>
          plainNumber((number * (root ? 16 : size)).toPrecision(6)) + "px");
      }
      text = longhand(name, text) ?? clean(name, text, numeric.test(name) ? "" : "px");
      text = text.replace(/^calc\(([-+]?[\d.]+(?:%|[a-z]+)?)\)$/, "$1");
      if (/^(?:scroll-)?padding/.test(name) && text[0] === "-") return "0px";
      if (name === "scale") text = split(text).map(numberOf).join(" ");
      return rgbName.test(name) ? split(text).map(rgb).join(" ") : name === "text-rendering"
        ? text.toLowerCase() : text;
    },
    rgbName = /color$|^(?:fill|stroke)$/,
    computedLonghand = (name, read, style) => {
      let text = read(name);
      /* The native side answers these, but not what border-image set. */
      const kept = name.startsWith("border-image-") &&
        /^(?:none|100%|[01]|stretch)$/.test(text) ? text : "";
      if (kept) text = "";
      if (text !== "") return spelled(name, text, read);
      const own = physical(name, read);
      if (own !== name) return computedLonghand(own, read, style);
      const initial = (kept || initials.get(name)) ??
        (textColored.test(name) ? read("color")
          : name === "perspective-origin" ? read("transform-origin") : "");
      /* A shorthand the native side keeps whole. */
      for (const shorthand of covering.get(name) || []) {
        text = read(shorthand);
        if (text === "" || wide.test(text)) continue;
        const values = expand(shorthand, text),
          at = table.get(shorthand).names.indexOf(name);
        if (values && values[at] && values[at] !== INITIAL) {
          text = spelled(name, values[at], read);
          if (text !== initial) return text;
        }
      }
      text = known(name) ? ownText(style, name) : "";
      return text === "" || wide.test(text) || hasVar.test(text) ? initial
        : spelled(name, text, read);
    },
    joined = (values) => values.join(" "),
    trio = ([width, line, color]) => width + " " + line + " " + color,
    /* Shorthands that spell out every part as computed values. */
    whole = {
      __proto__: null,
      "border-top": trio, "border-right": trio, "border-bottom": trio, "border-left": trio,
      "border-block-start": trio, "border-block-end": trio,
      "border-inline-start": trio, "border-inline-end": trio,
      outline: joined, "flex-flow": joined, "text-emphasis": joined,
      "-webkit-text-stroke": joined,
      "list-style": joined,
      "column-rule": (values) => values.filter((value) => value !== "none").join(" "),
      grid: (values) => values.join(" / "),
      background(values) {
        const color = values[8], columns = values.slice(0, 8).map((value) => split(value, ","));
        return columns[0].map((image, at) => {
          const [, x, y, extent, repeat, origin, clip, attached] = columns.map((column) =>
            column[at % column.length]);
          return (at === columns[0].length - 1 ? color + " " : "") + image + " " + repeat + " " +
            attached + " " + x + " " + y + " / " + extent + " " + origin + " " + clip;
        }).join(", ");
      },
      font(values) {
        values = values.map((value, at) => (at === 14 && value === "400") ||
          (at === 15 && value === "100%") ? "normal" : value);
        return font.get(values);
      },
    };
  for (const name of ["border", "border-block", "border-inline"])
    whole[name] = (values) => {
      const count = name === "border" ? 4 : 2, sets = [0, 1, 2].map((at) =>
        values.slice(at * count, at * count + count));
      return sets.every((set) => set.every((value) => value === set[0]))
        ? trio(sets.map((set) => set[0])) : "";
    };
  /* What only the element's own style knows, its addresses resolved. */
  const ownText = (style, name) => {
    const text = style?.getPropertyValue(name) ?? "";
    return !text.includes('url("') ? text
      : text.replace(/url\("(?!#|[a-z][-+.a-z\d]*:)([^"\\]+)"\)/gi, (whole, url) => {
        try {
          return 'url("' + new URL(url, document.baseURI).href + '")';
        } catch (_) {
          return whole;
        }
      });
  };
  const computed = (name, read, style) => {
    const own = resolve(name);
    if (own !== name) {
      const text = read(own);
      if (text !== "") return spelled(own, text, read);
      name = own;
    }
    const entry = table.get(name);
    if (!entry) return !known(name) ? undefined
      : computedLonghand(name, read, style) || ownText(style, name) ||
        (uncascaded.get(name) ?? "");
    const values = entry.names.map((own) => computedLonghand(own, read, style));
    return whole[name]?.(values) ?? entry.kind.get(values);
  };
  /* What an element without a cascade answers. */
  const uncascaded = new Map([["display", "block"], ["visibility", "visible"],
    ["opacity", "1"], ["position", "static"], ["transform", "none"],
    ["perspective", "none"], ["filter", "none"], ["contain", "none"]]);
  return { canonical, computed, longhand, read, get, important, serialize, write, collapse,
    known, implements: (name) => implemented(name) || table.has(name) || covering.has(name),
    textStyles };
  },
});
})();

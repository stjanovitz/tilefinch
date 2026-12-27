/* CSSOM rule objects: CSSRule and its subclasses. An on-demand module,
   evaluated the first time a page reads a sheet's cssRules or names one of
   the rule interfaces; custom-elements.js owns the accessors and the sheet.
   A rule keeps its text; style rules, keyframes and @font-face expose their
   block as a declaration, and grouping rules list their children. A write
   through a rule rebuilds that rule's text and its ancestors' and replaces
   the top-level rule in the sheet, keeping every rule object; a refused
   write leaves every rule object as it was. */
(() => {
const nativeCssRuleOpen = globalThis.__tilefinchCssRuleOpen;
delete globalThis.__tilefinchCssRuleOpen;
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateRuleModel", {
  __proto__: null,
  configurable: true,
  value(ruleToken, makeTextStyle, splitRules, textLimit, ruleList,
        validRuleText, assertSelector, styleValues) {
    /* Loaded after the page may have replaced these globals: build
       errors, promises and platform objects with the constructors
       hardening.js captured. */
    const { defineProperty, TypeError, DOMException } =
      globalThis.__tilefinchEventInterfaces;
    const quotaError = () =>
        new DOMException("Stylesheet exceeds bounded size", "QuotaExceededError"),
      strings = /("[^"\\]*(?:\\[^][^"\\]*)*"|'[^'\\]*(?:\\[^][^'\\]*)*'|\\(?:[\da-f]{1,6}\s?|[^]))|\/\*[^]*?\*\//gi,
      /* `text` as `shape` leaves it, its comments gone and its strings and
         escapes left alone. */
      outside = (text, shape) => {
        const kept = [];
        return shape(text.replace(strings, (_, string) =>
          string ? (string[0] === "\\" ? "\x03" : "\x01") +
            kept.push(string) + "\x02" : " ")
          .replace(/\s+/g, " ").trim())
          .replace(/[\x01\x03](\d+)\x02/g, (_, at) => kept[at - 1]);
      },
      /* What a list of plain names, classes and ids as written may hold. */
      shaped = /[^\w.#, -]|  |^ | $| ,|,(?! )|(?:^| )[\w-]*[A-Z]/,
      selector = (text) => !shaped.test(text) ? text : outside(text, (plain) => plain
        .replace(/\[ ?([^\]]*?) ?\]/g, (_, inner) => "[" + inner
          .replace(/ ?([~|^$*]?=) ?([^\x01 ][^ ]*)/, '$1"$2"')
          .replace(/ ?([~|^$*]?=) ?/, "$1") + "]")
        .replace(/(:nth-[-a-z]+\()([^)]*?)( of [^)]*)?\)/gi, (_, name, step, of = "") =>
          name.toLowerCase() + step.replace(/ /g, "") + of + ")")
        .replace(/ ?,(?! ) ?| ?, /g, ", ")
        .replace(/ ?([>+~])(?![^(]*\)) ?/g, " $1 ").trimStart()
        .replace(/\( /g, "(").replace(/ \)/g, ")")
        .replace(/::?(before|after|first-line|first-letter)\b/gi, (_, name) =>
          "::" + name.toLowerCase())
        .replace(/(^|[ (>+~,])([a-z][\w-]*)(?!\x03)/gi, (all, before, tag) =>
          before + tag.toLowerCase())),
      condition = (text) => outside(text, (plain) => plain
        .replace(/ ?, ?/g, ", ").replace(/ ?: ?/g, ": ")
        .replace(/ ?([<>]=?|=) ?/g, " $1 ").replace(/ ?\/ ?/g, " / ")
        .replace(/\( /g, "(").replace(/ \)/g, ")")),
      medium = (text) => condition(String(text)).toLowerCase();
    /* The queries of `access.read()`; `access.write(text)` takes a change. */
    const mediaState = Symbol(),
      /* `items` as the numbered members of `list`. */
      number = (list, items) => {
        for (let at = 0; at < items.length || at in list; at++)
          if (at < items.length)
            defineProperty(list, at, { __proto__: null, configurable: true,
              enumerable: true, value: items[at] });
          else delete list[at];
      };
    class MediaList {
      constructor(token, access) {
        if (token !== ruleToken) throw new TypeError("Illegal constructor");
        defineProperty(this, mediaState, { __proto__: null, value: access });
        this.__index();
      }
      __index() { number(this, this.__items()); }
      __items() {
        const text = this[mediaState].read();
        return text ? medium(text).split(", ") : [];
      }
      get length() { return this.__items().length; }
      get mediaText() { return this.__items().join(", "); }
      set mediaText(value) {
        this[mediaState].write(value === null ? "" : medium(value));
        this.__index();
      }
      item(index) { return this.__items()[Number(index) >>> 0] ?? null; }
      appendMedium(value) {
        const items = this.__items();
        value = medium(value);
        if (value && !items.includes(value))
          this.mediaText = items.concat(value).join(", ");
      }
      deleteMedium(value) {
        const items = this.__items(), left = items.filter((item) => item !== medium(value));
        if (left.length === items.length)
          throw new DOMException("No such medium", "NotFoundError");
        this.mediaText = left.join(", ");
      }
      toString() { return this.mediaText; }
      [Symbol.iterator]() { return this.__items()[Symbol.iterator](); }
    }
    const mediaList = (read, write) => new MediaList(ruleToken, { read, write }),
      ruleMedia = (rule, pattern) => mediaList(
        () => rule.__prelude.replace(pattern, ""), (text) => {
          const old = rule.__prelude;
          rule.__prelude = (pattern.exec(old)?.[0] || "") + text;
          rule.__changed(() => { rule.__prelude = old; });
        });
    class CSSRuleList {}
    Object.setPrototypeOf(CSSRuleList.prototype, Array.prototype);
    /* What a rule's declaration reads and writes. */
    const blockAccess = {
      read: (rule) => rule.__block,
      write(rule, text) {
        const old = rule.__block;
        rule.__block = text;
        rule.__changed(() => { rule.__block = old; });
      },
    };
    const descriptorAccess = { ...blockAccess, descriptors: true };
    class CSSRule {
      constructor(token) {
        if (token !== ruleToken) throw new TypeError("Illegal constructor");
      }
      /* Rules keep their text as written; it is spelled for a reader. */
      get cssText() { return this.__show(); }
      set cssText(_) {}
      get parentRule() { return this.__parent; }
      get parentStyleSheet() { return this.__sheet; }
      get type() { return this.__type; }
      /* Rebuilds this rule's text and its ancestors' and pushes the
         top-level rule to the sheet. Growth past the sheet's text bound is
         refused as the sheet's own insertRule refuses it, whether or not the
         sheet is adopted. On any refusal every text is restored and `undo`
         puts back the caller's own change, so the rule objects keep
         matching the applied sheet. */
      __changed(undo) {
        const saved = [];
        let rule = this;
        try {
          for (;; rule = rule.__parent) {
            saved.push(rule, rule.__text);
            rule.__text = rule.__serialize();
            if (!rule.__parent) break;
          }
          const sheet = rule.__sheet,
            growth = rule.__text.length - saved[saved.length - 1].length,
            length = (sheet?.__textLength || 0) + growth;
          if (growth > 0 && sheet?.__cssRules.includes(rule) &&
              length > textLimit(length, sheet.__textLength))
            throw quotaError();
          sheet?.__replaceRule(rule);
        } catch (error) {
          for (let at = 0; at < saved.length; at += 2)
            saved[at].__text = saved[at + 1];
          undo();
          throw error;
        }
      }
      /* The block's declaration, made on first read of `style`. */
      __declaration(descriptors) {
        return this.__style ||= makeTextStyle(this,
          descriptors ? descriptorAccess : blockAccess);
      }
      __show() { return "@" + this.__name + " " + this.__prelude + ";"; }
      __shownBlock(descriptors) {
        const { read, serialize } = styleValues(),
          text = serialize(read(this.__block, descriptors));
        return text ? "{ " + text + " }" : "{ }";
      }
      __blockText() {
        const block = String(this.__block).trim();
        return block ? " " + block + (block.endsWith(";") ? "" : ";") + " "
          : " ";
      }
    }
    const types = [
      "STYLE_RULE", 1, "CHARSET_RULE", 2, "IMPORT_RULE", 3, "MEDIA_RULE", 4,
      "FONT_FACE_RULE", 5, "PAGE_RULE", 6, "KEYFRAMES_RULE", 7,
      "KEYFRAME_RULE", 8, "NAMESPACE_RULE", 10, "COUNTER_STYLE_RULE", 11,
      "SUPPORTS_RULE", 12, "FONT_FEATURE_VALUES_RULE", 14,
    ];
    for (let at = 0; at < types.length; at += 2)
      for (const target of [CSSRule, CSSRule.prototype])
        defineProperty(target, types[at], {
          enumerable: true,
          value: types[at + 1],
        });
    class CSSGroupingRule extends CSSRule {
      get cssRules() { return this.__rules; }
      insertRule(rule, index = 0) {
        index = Number(index);
        if (!Number.isInteger(index) || index < 0 || index > this.__rules.length)
          throw new DOMException("Invalid rule index", "IndexSizeError");
        rule = String(rule);
        const split = splitRules(rule, textLimit(rule.length)),
          parsed = split.rules;
        if (split.truncated) throw quotaError();
        if (parsed.length !== 1 || !validRuleText(parsed[0]))
          throw new DOMException("Invalid CSS rule", "SyntaxError");
        this.__rules.splice(index, 0,
          parseRule(parsed[0], this.__sheet, this));
        this.__changed(() => this.__rules.splice(index, 1));
        return index;
      }
      deleteRule(index) {
        index = Number(index);
        if (!Number.isInteger(index) || index < 0 || index >= this.__rules.length)
          throw new DOMException("Invalid rule index", "IndexSizeError");
        const removed = this.__rules.splice(index, 1)[0];
        this.__changed(() => this.__rules.splice(index, 0, removed));
      }
      __head() {
        return "@" + this.__name + (this.__prelude ? " " + this.__prelude : "");
      }
      __shownHead() {
        const prelude = this.__shownPrelude();
        return "@" + this.__name + (prelude ? " " + prelude : "");
      }
      __shownPrelude() { return this.__prelude; }
      __serialize() {
        return this.__head() + " {\n" +
          this.__rules.map((rule) => "  " + rule.__text).join("\n") + "\n}";
      }
      __show() {
        return this.__shownHead() + " {\n" +
          this.__rules.map((rule) => (rule instanceof CSSNestedDeclarations ? "" : "  ") +
            rule.__show()).join("\n") + "\n}";
      }
    }
    /* Declarations with rules among them: a style rule's own and those of
       a rule nested in one. */
    class CSSStyleRule extends CSSGroupingRule {
      get selectorText() {
        const shown = selector(this.__prelude);
        return this.__nested && !shown.includes("&")
          ? shown.split(", ").map((part) => "& " + part).join(", ") : shown;
      }
      set selectorText(value) {
        value = String(value).trim();
        try {
          assertSelector(value);
        } catch (_) {
          return;
        }
        const old = this.__prelude;
        this.__prelude = value;
        this.__changed(() => { this.__prelude = old; });
      }
      get style() { return this.__declaration(); }
      set style(value) { this.style.cssText = value; }
      get cssRules() { return this.__rules ||= ruleList([]); }
      insertRule(rule, index) {
        this.cssRules;
        return super.insertRule(rule, index);
      }
      deleteRule(index) {
        this.cssRules;
        super.deleteRule(index);
      }
      __serialize() {
        return this.__prelude + " {" + this.__blockText() +
          (this.__rules || []).map((rule) => rule.__text + "\n").join("") + "}";
      }
      __show() {
        if (!this.__rules?.length)
          return this.selectorText + " " + this.__shownBlock();
        const { read, serialize } = styleValues(),
          own = serialize(read(this.__block));
        return this.selectorText + " {\n" + (own ? "  " + own + "\n" : "") +
          this.__rules.map((rule) => "  " + rule.__show()).join("\n") + "\n}";
      }
    }
    class CSSNestedDeclarations extends CSSRule {
      get style() { return this.__declaration(); }
      __serialize() { return this.__blockText().trim(); }
      __show() {
        const { read, serialize } = styleValues();
        return serialize(read(this.__block)).replace(/^/, "  ");
      }
    }
    class CSSConditionRule extends CSSGroupingRule {
      get conditionText() { return this.__shownPrelude(); }
    }
    class CSSMediaRule extends CSSConditionRule {
      get media() { return this.__media ||= ruleMedia(this, /^(?!)/); }
      set media(value) { this.media.mediaText = value; }
      __shownPrelude() { return medium(this.__prelude); }
    }
    class CSSSupportsRule extends CSSConditionRule {}
    class CSSContainerRule extends CSSConditionRule {
      get containerName() {
        return /^(?!not\b)[-\w]+/i.exec(this.__prelude)?.[0] ?? "";
      }
      get containerQuery() {
        return this.__shownPrelude().slice(this.containerName.length).trim();
      }
      __shownPrelude() { return condition(this.__prelude); }
    }
    class CSSLayerBlockRule extends CSSGroupingRule {
      get name() { return this.__prelude; }
    }
    class CSSLayerStatementRule extends CSSRule {
      get nameList() { return this.__prelude.split(/\s*,\s*/); }
      __show() { return "@layer " + this.nameList.join(", ") + ";"; }
    }
    class CSSScopeRule extends CSSGroupingRule {
      get start() { return this.__edge(/^\(([^]*?)\)(?=\s*(?:to\b|$))/); }
      get end() { return this.__edge(/\bto\s*\(([^]*)\)$/); }
      __edge(pattern) {
        const match = pattern.exec(this.__prelude);
        return match ? selector(match[1]) : null;
      }
      __shownPrelude() {
        return (this.start === null ? "" : "(" + this.start + ")") +
          (this.end === null ? "" : (this.start === null ? "" : " ") + "to (" + this.end + ")");
      }
    }
    class CSSStartingStyleRule extends CSSGroupingRule {}
    const importMedia = /^(?:url\([^)]*\)|"[^"]*"|'[^']*'|\S+)\s*/;
    class CSSImportRule extends CSSRule {
      get href() {
        const match = /^(?:url\(\s*)?(["']?)([^"')\s]*)\1/.exec(this.__prelude);
        return match ? match[2] : "";
      }
      get media() { return this.__media ||= ruleMedia(this, importMedia); }
      get styleSheet() { return null; }
      __serialize() { return "@import " + this.__prelude + ";"; }
      __show() {
        return ('@import url("' + this.href + '") ' + this.media.mediaText).trim() + ";";
      }
    }
    class CSSNamespaceRule extends CSSRule {
      get prefix() {
        return /^(?!url\()([-\w]+)\s/i.exec(this.__prelude)?.[1] ?? "";
      }
      get namespaceURI() {
        return this.__prelude.slice(this.prefix.length).trim()
          .replace(/^url\(\s*|\s*\)$/gi, "").replace(/^["']|["']$/g, "");
      }
      __show() {
        return "@namespace " + (this.prefix ? this.prefix + " " : "") +
          'url("' + this.namespaceURI + '");';
      }
    }
    class CSSFontFaceRule extends CSSRule {
      get style() { return this.__declaration(true); }
      __serialize() { return "@font-face {" + this.__blockText() + "}"; }
      __show() { return "@font-face " + this.__shownBlock(true); }
    }
    class CSSPageRule extends CSSRule {
      get selectorText() { return this.__prelude; }
      get style() { return this.__declaration(); }
      __serialize() { return "@page " + this.__prelude + " {" + this.__blockText() + "}"; }
      __show() {
        return "@page " + (this.__prelude ? this.__prelude + " " : "") + this.__shownBlock();
      }
    }
    /* An at-rule of descriptors with one accessor for each. */
    const described = (names) => {
      class Rule extends CSSRule {
        get name() { return this.__prelude; }
        __show() { return "@" + this.__name + " " + this.__prelude + " " + this.__shownBlock(true); }
      }
      for (const [member, name] of names)
        defineProperty(Rule.prototype, member, {
          __proto__: null,
          configurable: true, enumerable: true,
          get() {
            const text = styleValues().read(this.__block, true).get(name)?.v ?? "";
            return name === "syntax" ? text.slice(1, -1)
              : name === "inherits" ? text === "true"
                : name === "initial-value" ? text || null : text;
          },
        });
      return Rule;
    };
    class CSSPropertyRule extends described([["syntax", "syntax"],
      ["inherits", "inherits"], ["initialValue", "initial-value"]]) {}
    class CSSCounterStyleRule extends described([["system", "system"], ["symbols", "symbols"],
      ["additiveSymbols", "additive-symbols"], ["negative", "negative"], ["prefix", "prefix"],
      ["suffix", "suffix"], ["range", "range"], ["pad", "pad"], ["speakAs", "speak-as"],
      ["fallback", "fallback"]]) {}
    const keyText = (text) => String(text).split(",").map((key) => {
      key = key.trim().toLowerCase();
      return key === "from" ? "0%" : key === "to" ? "100%"
        : /^[\d.]+%$/.test(key) ? parseFloat(key) + "%" : key;
    }).join(", ");
    class CSSKeyframesRule extends CSSRule {
      get name() { return this.__prelude; }
      set name(value) {
        const old = this.__prelude;
        this.__prelude = String(value);
        this.__changed(() => { this.__prelude = old; });
      }
      get cssRules() { return this.__rules; }
      get length() { return this.__rules.length; }
      __at(key) {
        key = keyText(key);
        return this.__rules.findLastIndex((rule) => rule.keyText === key);
      }
      findRule(key) { return this.__rules[this.__at(key)] ?? null; }
      appendRule(rule) {
        const parsed = splitRules(String(rule), 65536).rules;
        if (parsed.length !== 1 || !/^\s*(?:from|to|[\d.]+%)[^{]*\{/i.test(parsed[0])) return;
        this.__rules.push(parseRule(parsed[0], this.__sheet, this));
        this.__changed(() => this.__rules.pop());
        number(this, this.__rules);
      }
      deleteRule(key) {
        const at = this.__at(key);
        if (at < 0) return;
        const removed = this.__rules.splice(at, 1)[0];
        this.__changed(() => this.__rules.splice(at, 0, removed));
        number(this, this.__rules);
      }
      __show() {
        return "@keyframes " + this.__prelude + " { \n" +
          this.__rules.map((rule) => "  " + rule.__show()).join("\n") + "\n}";
      }
    }
    CSSKeyframesRule.prototype.__head = CSSGroupingRule.prototype.__head;
    CSSKeyframesRule.prototype.__serialize =
      CSSGroupingRule.prototype.__serialize;
    class CSSKeyframeRule extends CSSRule {
      get keyText() { return keyText(this.__selector); }
      set keyText(value) {
        if (!/^\s*(?:from|to|[\d.]+%)\s*(?:,\s*(?:from|to|[\d.]+%)\s*)*$/i.test(value))
          throw new DOMException("Invalid keyframe selector", "SyntaxError");
        const old = this.__selector;
        this.__selector = String(value);
        this.__changed(() => { this.__selector = old; });
      }
      get style() { return this.__declaration(); }
      __serialize() {
        return this.__selector + " {" + this.__blockText() + "}";
      }
      __show() { return this.keyText + " " + this.__shownBlock(); }
    }
    const model = {
      __proto__: null,
      CSSRule, CSSStyleRule, CSSGroupingRule, CSSConditionRule, CSSMediaRule,
      CSSSupportsRule, CSSImportRule, CSSFontFaceRule, CSSKeyframesRule,
      CSSKeyframeRule, CSSContainerRule, CSSLayerBlockRule,
      CSSLayerStatementRule, CSSScopeRule, CSSStartingStyleRule,
      CSSNamespaceRule, CSSPageRule, CSSPropertyRule, CSSCounterStyleRule,
      CSSNestedDeclarations, CSSRuleList, MediaList,
    };
    for (const name in model)
      defineProperty(model[name].prototype, Symbol.toStringTag,
        { __proto__: null, configurable: true, value: name });
    /* The class and the `type` of an at-rule; the last two are for one
       without a block. */
    const atRules = {
      __proto__: null,
      media: [CSSMediaRule, 4], supports: [CSSSupportsRule, 12],
      import: [CSSImportRule, 3], "font-face": [CSSFontFaceRule, 5],
      keyframes: [CSSKeyframesRule, 7], "-webkit-keyframes": [CSSKeyframesRule, 7],
      container: [CSSContainerRule, 0], scope: [CSSScopeRule, 0],
      "starting-style": [CSSStartingStyleRule, 0], page: [CSSPageRule, 6],
      property: [CSSPropertyRule, 0], "counter-style": [CSSCounterStyleRule, 11],
      namespace: [CSSNamespaceRule, 10],
    };
    const findRuleBlockOpen = (source) => {
      if (typeof nativeCssRuleOpen === "function")
        return nativeCssRuleOpen(source);
      let quote = "", bracket = 0, paren = 0;
      for (let i = 0; i < source.length; i++) {
        const ch = source[i];
        if (quote) {
          if (ch === "\\" && i + 1 < source.length) { i++; continue; }
          if (ch === quote) quote = "";
          continue;
        }
        if (ch === "/" && source[i + 1] === "*") {
          const end = source.indexOf("*/", i + 2);
          if (end < 0) return -1;
          i = end + 1;
          continue;
        }
        if (ch === "\\" && i + 1 < source.length) { i++; continue; }
        if (ch === '"' || ch === "'") quote = ch;
        else if (ch === "[") bracket++;
        else if (ch === "]" && bracket > 0) bracket--;
        else if (ch === "(") paren++;
        else if (ch === ")" && paren > 0) paren--;
        else if (ch === "{" && bracket === 0 && paren === 0) return i;
      }
      return -1;
    };
    /* Where `mark` stands outside strings and inner blocks from `at`: the
       brace that closes the block opened there, or a declaration's end. */
    const blockEnd = (text, at, mark) => {
      let depth = 0, quote = "";
      for (; at < text.length; at++) {
        const ch = text[at];
        if (ch === "\\") at++;
        else if (quote) { if (ch === quote) quote = ""; }
        else if (ch === '"' || ch === "'") quote = ch;
        else if (ch === "{" || ch === "(" || ch === "[") depth++;
        else if ((ch === "}" || ch === ")" || ch === "]") && depth) depth--;
        if (ch === mark && !depth && !quote) return at;
      }
      return text.length;
    };
    /* The runs of declarations and the rules of a nested block, in order. */
    const nestedParts = (block) => {
      const parts = [];
      let plain = "", rest = block.replace(/\/\*[^]*?\*\//g, "");
      while (rest.trim()) {
        /* A custom property's value can be a block. */
        const custom = /^\s*--[-\w\u0080-\uffff\\]*\s*:/.test(rest),
          open = custom ? -1 : findRuleBlockOpen(rest),
          end = blockEnd(open < 0 ? rest : rest.slice(0, open), 0, ";");
        if (open < 0 || end < open) {
          plain += rest.slice(0, end + 1);
          rest = rest.slice(end + 1);
          continue;
        }
        const at = blockEnd(rest, open, "}");
        if (plain.trim()) parts.push({ text: plain.trim() });
        plain = "";
        parts.push({ text: rest.slice(0, at + 1).trim(), rule: true });
        rest = rest.slice(at + 1).replace(/^\s*;/, "");
      }
      if (plain.trim()) parts.push({ text: plain.trim() });
      return parts;
    };
    /* plain: declarations among nested rules, whose values can hold blocks. */
    const parseRule = (text, sheet, parent, plain) => {
      const source = text.trim(),
        open = plain ? -1 : findRuleBlockOpen(source),
        block = open < 0 ? "" : source.slice(open + 1, source.lastIndexOf("}")),
        at = source[0] === "@",
        name = at ? (/^@([-\w]+)/.exec(source)?.[1] || "").toLowerCase() : "",
        head = (open < 0 ? source.replace(/;\s*$/, "") : source.slice(0, open))
          .slice(at ? name.length + 1 : 0).trim(),
        keyframe = parent instanceof CSSKeyframesRule,
        [Rule, type] = keyframe ? [CSSKeyframeRule, 8]
          : !at ? open < 0 ? [CSSNestedDeclarations, 0] : [CSSStyleRule, 1]
            : name === "layer" ? [open < 0 ? CSSLayerStatementRule : CSSLayerBlockRule, 0]
              : atRules[name] ?? [open < 0 ? CSSRule : CSSGroupingRule, 0],
        rule = new Rule(ruleToken);
      rule.__text = text;
      rule.__sheet = sheet;
      rule.__parent = parent || null;
      rule.__type = type;
      if (at) rule.__name = name;
      rule.__prelude = head;
      rule.__block = open < 0 && !at ? source : block;
      if (keyframe) rule.__selector = head;
      /* Inside a style rule, bare declarations stand among the rules. */
      const nested = parent && (parent.__nested || parent instanceof CSSStyleRule);
      if (nested) rule.__nested = true;
      if (Rule === CSSStyleRule || (nested && rule instanceof CSSGroupingRule)) {
        if (!block.includes("{")) {
          if (Rule !== CSSStyleRule)
            rule.__rules = ruleList(block.trim() ? [parseRule(block, sheet, rule)] : []);
        } else {
          const parts = nestedParts(block);
          if (Rule === CSSStyleRule)
            rule.__block = parts.length && !parts[0].rule ? parts.shift().text : "";
          rule.__rules = ruleList(parts.map((part) =>
            parseRule(part.text, sheet, rule, !part.rule)));
        }
      } else if (rule instanceof CSSGroupingRule || type === 7)
        rule.__rules = ruleList(splitRules(block,
          textLimit(block.length)).rules.map((child) =>
            parseRule(child, sheet, rule)));
      if (type === 7) number(rule, rule.__rules);
      return rule;
    };
    return { model, parseRule, mediaList };
  },
});
})();

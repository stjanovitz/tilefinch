/* Script-side detached documents: the XML documents
   DOMImplementation.createDocument() makes, new Document(), the template
   contents owner, an element whose name native nodes cannot represent, and
   their clones. Their nodes are script objects over platform.js's detached
   node prototypes. Built the first time a realm makes one, so a realm that
   never does pays nothing for them. platform.js passes the realm values
   and detached-node helpers it captured before page script ran; everything
   else here is read when a document is made or used, exactly as it was
   when this lived in platform.js. */
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateDetachedDocument", {
  __proto__: null,
  configurable: true,
  value({
    Object,
    String,
    Map,
    TypeError,
    DOMException,
    Node,
    Document,
    DocumentType,
    Element,
    HTMLDocument,
    XMLDocument,
    HTMLElement,
    HTMLBodyElement,
    HTMLFrameSetElement,
    SVGElement,
    SVGSVGElement,
    CDATASection,
    Comment,
    ProcessingInstruction,
    ShadowRoot,
    domShared,
    secondaryDocumentPrototype,
    elementPrototype,
    textPrototype,
    htmlNamespace,
    checkElementName,
    checkQualifiedName,
    checkDoctypeName,
    asciiLower,
    listCopy,
    listOfType,
    planDocumentInsert,
    insert,
    detach,
    adoptOwner,
  }) {
    const dataDescriptors = Object.getOwnPropertyDescriptors(textPrototype),
      elementDescriptors = new Map(),
      byTag = (node, name) => name === "*" || (node.namespaceURI === htmlNamespace &&
        node.ownerDocument.contentType === "text/html"
          ? node.localName === asciiLower(name)
          : node.tagName === name),
      below = (root, match, first = false) => {
        const frames = [{ children: root.__detachedChildren, index: 0 }],
          results = [];
        let visited = 0;
        while (frames.length) {
          const top = frames[frames.length - 1];
          if (top.index >= top.children.length) {
            frames.length--;
            continue;
          }
          if (++visited > 32768)
            throw new DOMException("Detached query exceeds node limit", "QuotaExceededError");
          const child = top.children[top.index++];
          if (child.nodeType !== Node.ELEMENT_NODE) continue;
          if (match(child)) {
            if (first) return child;
            results[results.length] = child;
          }
          const children = child.__detachedChildren;
          if (children?.length) frames[frames.length] = { children, index: 0 };
        }
        return first ? null : results;
      },
      /* Selectors, for nodes the native engine does not hold. A selector
         is a list of complex ones; each is its compounds from left to
         right, a compound being the combinator before it and its tests.
         A test takes the node and the :scope and :has() anchor in force. */
      caseless = (node) => node.namespaceURI === htmlNamespace &&
        node.ownerDocument?.contentType === "text/html",
      idle = " hover active focus focus-within focus-visible target visited link enabled " +
        "disabled checked indeterminate default required optional valid invalid read-only " +
        "read-write placeholder-shown in-range out-of-range autofill open modal defined " +
        "fullscreen before after first-line first-letter ",
      parseSelector = (text) => {
        let at = 0;
        const bad = () => {
            throw new DOMException("'" + text + "' is not a valid selector", "SyntaxError");
          },
          take = (pattern) => {
            pattern.lastIndex = at;
            const found = pattern.exec(text);
            if (found) at = pattern.lastIndex;
            return found;
          },
          space = () => take(/[ \t\r\n\f]+/y),
          name = (digits = false) => {
            const found = take(
              /(?:[A-Za-z0-9_\u0080-\uffff-]|\\[0-9a-fA-F]{1,6}[ \t\r\n\f]?|\\[^0-9a-fA-F\r\n\f])+/y);
            if (!found || (!digits && /^(?:-?[0-9]|-$)/.test(found[0]))) bad();
            return unescape(found[0]);
          },
          unescape = (value) => value.replace(
            /\\(?:([0-9a-fA-F]{1,6})[ \t\r\n\f]?|([^]))/g, (all, hex, char) =>
              char ?? String.fromCodePoint(Number.parseInt(hex, 16) || 0xfffd)),
          expect = (char) => { if (text[at++] !== char) bad(); },
          inner = (relative) => {
            const parsed = list(relative, ")");
            expect(")");
            return parsed;
          },
          attribute = () => {
            space();
            const anyNamespace = !!take(/\*\|/y);
            if (!anyNamespace) take(/\|/y);
            const key = name(), lower = asciiLower(key);
            space();
            const operator = take(/[~|^$*]?=/y)?.[0];
            let wanted = "", flag;
            if (operator) {
              space();
              const quoted = take(/"((?:[^"\\]|\\[^])*)"|'((?:[^'\\]|\\[^])*)'/y);
              wanted = quoted ? unescape(quoted[1] ?? quoted[2]) : name();
              space();
              flag = take(/[iIsS]/y)?.[0].toLowerCase();
              space();
            }
            expect("]");
            if (flag === "i") wanted = asciiLower(wanted);
            return (node) => {
              const looked = caseless(node) ? lower : key,
                found = listOfAttributes(node, (item) => item.localName === looked &&
                  (anyNamespace || item.namespaceURI === null));
              if (!found || !operator) return !!found;
              const value = flag === "i" ? asciiLower(found.value) : found.value;
              switch (operator[0]) {
                case "=": return value === wanted;
                case "~": return wanted !== "" && !/[ \t\r\n\f]/.test(wanted) &&
                  value.split(/[ \t\r\n\f]+/).includes(wanted);
                case "|": return value === wanted || value.startsWith(wanted + "-");
                case "^": return wanted !== "" && value.startsWith(wanted);
                case "$": return wanted !== "" && value.endsWith(wanted);
                default: return wanted !== "" && value.includes(wanted);
              }
            };
          },
          /* A step to a sibling, over all or over those of one name. */
          numbered = (step, ofType, a, b) => (node) => {
            if (!node.parentNode) return false;
            let index = 1;
            for (let other = node[step]; other; other = other[step])
              if (!ofType || (other.localName === node.localName &&
                  other.namespaceURI === node.namespaceURI)) index++;
            return a === 0 ? index === b : (index - b) % a === 0 && (index - b) / a >= 0;
          },
          BEFORE = "previousElementSibling", AFTER = "nextElementSibling",
          pseudo = () => {
            const element = !!take(/:/y), called = asciiLower(name());
            if (!take(/\(/y)) {
              const place = /^(first|last|only)-(child|of-type)$/.exec(called);
              if (place && !element) {
                const ofType = place[2] === "of-type",
                  first = numbered(BEFORE, ofType, 0, 1), last = numbered(AFTER, ofType, 0, 1);
                return place[1] === "first" ? first : place[1] === "last" ? last
                  : (node) => first(node) && last(node);
              }
              if (called === "root")
                return (node) => node.parentNode?.nodeType === Node.DOCUMENT_NODE;
              if (called === "scope") return (node, scope) => node === scope;
              if (called === "empty")
                return (node) => !node.__detachedChildren.some((child) =>
                  child.nodeType === Node.ELEMENT_NODE ||
                  (child.data && child.nodeType !== Node.COMMENT_NODE &&
                   child.nodeType !== Node.PROCESSING_INSTRUCTION_NODE));
              if (called === "any-link")
                return (node) => node.namespaceURI === htmlNamespace &&
                  /^(?:a|area)$/.test(node.localName) && node.hasAttribute("href");
              if (!element && !idle.includes(" " + called + " ")) bad();
              return () => false;
            }
            if (called === "not" || called === "is" || called === "where") {
              const among = inner(false);
              return (node, scope, anchor) =>
                anyMatch(node, among, scope, anchor) !== (called === "not");
            }
            if (called === "has") {
              const among = inner(true);
              return (node, scope) => among.some((complex) => below(
                /[+~]/.test(complex[1].combinator) ? node.parentNode ?? node : node,
                (inside) => complexMatch(inside, complex, complex.length - 1, scope, node),
                true));
            }
            const nth = /^nth-(last-)?(child|of-type)$/.exec(called),
              formula = nth && take(
                /[ \t]*(?:(even|odd)|([-+]?[0-9]*)n(?:[ \t]*([-+])[ \t]*([0-9]+))?|([-+]?[0-9]+))[ \t]*\)/iy);
            if (!formula) bad();
            const [, word, step, sign, shift, only] = formula,
              a = word ? 2 : only !== undefined ? 0
                : /[0-9]/.test(step) ? Number(step) : step === "-" ? -1 : 1,
              b = word ? Number(asciiLower(word) === "odd") : only !== undefined ? Number(only)
                : Number((sign ?? "") + (shift ?? 0));
            return numbered(nth[1] ? AFTER : BEFORE, nth[2] === "of-type", a, b);
          },
          compound = () => {
            const tests = [], prefix = take(/\*?\|(?!=)/y)?.[0];
            if (prefix === "|") tests[0] = (node) => node.namespaceURI === null;
            if (!take(/\*/y) && (prefix || /[^#.[:)\],>+~ \t\r\n\f]/.test(text[at] ?? ")"))) {
              const tag = name(), lower = asciiLower(tag);
              if (text[at] === "|") bad();
              tests[tests.length] = (node) =>
                node.localName === (caseless(node) ? lower : tag);
            } else if (text[at - 1] === "*" || prefix) tests[tests.length] = () => true;
            for (;;) {
              const mark = text[at];
              let test;
              if (mark === "#") {
                at++;
                const id = name(true);
                test = (node) => node.getAttribute("id") === id;
              } else if (mark === ".") {
                at++;
                const item = name();
                test = (node) => (node.getAttribute("class") ?? "")
                  .split(/[ \t\r\n\f]+/).includes(item);
              } else if (mark === "[") {
                at++;
                test = attribute();
              } else if (mark === ":") {
                at++;
                test = pseudo();
              } else break;
              tests[tests.length] = test;
            }
            if (!tests.length) bad();
            return tests;
          },
          list = (relative, end) => {
            const complexes = [];
            do {
              const complex = relative
                ? [{ combinator: "", tests: [(node, scope, anchor) => node === anchor] }] : [];
              space();
              let combinator = relative ? take(/[>+~]/y)?.[0] ?? " " : "";
              do {
                space();
                complex[complex.length] = { combinator, tests: compound() };
                const gap = space();
                combinator = take(/[>+~]/y)?.[0] ??
                  (gap && at < text.length && text[at] !== "," && text[at] !== end ? " " : "");
              } while (combinator);
              complexes[complexes.length] = complex;
            } while (take(/,/y));
            return complexes;
          },
          parsed = list(false, "");
        if (at < text.length) bad();
        return parsed;
      },
      listOfAttributes = (node, match) => {
        const items = node.attributes;
        for (let index = 0; index < items.length; index++)
          if (match(items[index])) return items[index];
        return null;
      },
      /* Whether `complex` up to its compound `last` ends at `node`. */
      complexMatch = (node, complex, last, scope, anchor) => {
        const { combinator, tests } = complex[last];
        for (let index = 0; index < tests.length; index++)
          if (!tests[index](node, scope, anchor)) return false;
        if (!combinator) return true;
        const up = combinator === " " || combinator === ">",
          again = combinator === " " || combinator === "~";
        for (let other = node; ;) {
          other = up ? other.parentElement : other.previousElementSibling;
          if (!other) return false;
          if (complexMatch(other, complex, last - 1, scope, anchor)) return true;
          if (!again) return false;
        }
      },
      anyMatch = (node, complexes, scope, anchor) => complexes.some((complex) =>
        complexMatch(node, complex, complex.length - 1, scope, anchor)),
      select = (root, input, first) => {
        const complexes = parseSelector(String(input)),
          scope = root.nodeType === Node.DOCUMENT_NODE ? root.documentElement : root;
        return below(root, (node) => anyMatch(node, complexes, scope), first);
      },
      byTagCollection = (root, input) => {
        const name = String(input);
        return __tilefinchLiveHTMLCollection(() => below(root, (node) => byTag(node, name)));
      },
      queryDescriptor = (value) => ({ value, configurable: true, writable: true });
    delete dataDescriptors.nodeType;
    delete dataDescriptors.nodeName;
    /* What a script-side node holds as its own and the native prototype it
       takes on insertion provides: __tilefinchMaterializeDetachedNode drops
       these so they cannot shadow the native members
       (domShared.dropDetachedOwn in compat.js). What compat.js's
       installContainer defines on a container needs no entry: the native
       form has each of those as its own and replaces them. */
    const textKeys = ["data"],
      dataKeys = [...Object.keys(dataDescriptors), "data", "cloneNode"];
    const detachedDocument = (
      title,
      xml = false,
      suppliedDoctype = null,
      namespace = null,
      qualifiedName = "",
      initialize = true,
      contentType = undefined,
    ) => {
      const doc = Object.create(
          secondaryDocumentPrototype(
            xml ? XMLDocument.prototype : HTMLDocument.prototype,
          ),
        ),
        /* `tag` is the qualified name as given: createElement lower-cases
           it in an HTML document, createElementNS never. */
        makeElement = (tag, namespace = htmlNamespace, prefix = null) => {
          tag = String(tag);
          const normalizedNamespace =
              namespace === null || namespace === ""
                ? null
                : String(namespace),
            base =
              normalizedNamespace === htmlNamespace
                ? tag === "body"
                  ? HTMLBodyElement.prototype
                  : tag === "frameset"
                    ? HTMLFrameSetElement.prototype
                    : HTMLElement.prototype
                : normalizedNamespace === "http://www.w3.org/2000/svg"
                  ? (tag === "svg" || tag.endsWith(":svg")
                      ? SVGSVGElement.prototype : SVGElement.prototype)
                  : Element.prototype,
            /*
             * Detached documents have no browsing context and therefore do
             * not own a second set of interface prototypes. Keep the
             * platform operations as own descriptors while exposing the
             * standard interface prototype directly, as the DOM requires.
             */
            node = Object.create(base);
          let detachedDescriptors = elementDescriptors.get(base);
          if (!detachedDescriptors) {
            detachedDescriptors = Object.getOwnPropertyDescriptors(elementPrototype(base));
            for (const descriptor of Object.values(detachedDescriptors))
              descriptor.configurable = true;
            detachedDescriptors.querySelector = queryDescriptor(function querySelector(selector) {
              return select(this, selector, true);
            });
            detachedDescriptors.querySelectorAll = queryDescriptor(function querySelectorAll(selector) {
              return select(this, selector, false);
            });
            detachedDescriptors.matches = queryDescriptor(function matches(selector) {
              return anyMatch(this, parseSelector(String(selector)), this);
            });
            detachedDescriptors.closest = queryDescriptor(function closest(selector) {
              const complexes = parseSelector(String(selector));
              for (let at = this; at; at = at.parentElement)
                if (anyMatch(at, complexes, this)) return at;
              return null;
            });
            detachedDescriptors.getElementsByTagName = queryDescriptor(function getElementsByTagName(tag) {
              return byTagCollection(this, tag);
            });
            detachedDescriptors.__detachedKeys = {
              value: Object.keys(detachedDescriptors),
            };
            elementDescriptors.set(base, detachedDescriptors);
          }
          Object.defineProperties(node, detachedDescriptors);
          Object.defineProperties(node, {
            __detachedOwner: { value: doc, writable: true },
            __detachedTag: { value: tag },
            __detachedPrefix: { value: prefix },
            __detachedNamespace: {
              value: normalizedNamespace,
              writable: true,
            },
            __detachedChildren: { value: [], writable: true },
            __detachedParent: { value: null, writable: true },
            __detachedAttributeNodes: { value: [], writable: true },
          });
          return node;
        },
        makeData = (value, type, name) => {
          const base = type === Node.COMMENT_NODE ? Comment
            : type === Node.CDATA_SECTION_NODE ? CDATASection : ProcessingInstruction;
          const node = Object.create(base.prototype);
          Object.defineProperties(node, dataDescriptors);
          Object.defineProperties(node, {
            __detachedOwner: { value: doc, writable: true },
            __detachedParent: { value: null, writable: true },
            __detachedKeys: { value: dataKeys },
            data: { value: String(value), writable: true, configurable: true },
            nodeType: { value: type },
            nodeName: { value: name },
          });
          if (type === Node.PROCESSING_INSTRUCTION_NODE)
            Object.defineProperty(node, "target", { value: name });
          node.cloneNode = () => makeData(node.data, type, name);
          return node;
        };
      Object.defineProperty(doc, "__detachedChildren", {
        value: [],
        writable: true,
      });
      const rootElement = () =>
          listOfType(doc.__detachedChildren, Node.ELEMENT_NODE, true),
        directElement = (root, names) => {
          if (
            !root ||
            root.namespaceURI !== htmlNamespace ||
            root.localName !== "html"
          )
            return null;
          return (
            root.children.find(
              (child) =>
                child.namespaceURI === htmlNamespace &&
                names.includes(child.localName),
            ) || null
          );
        };
      Object.defineProperties(doc, {
        nodeType: { value: Node.DOCUMENT_NODE },
        nodeName: { value: "#document" },
        ownerDocument: { value: null },
        contentType: {
          value: contentType ?? (!xml ? "text/html"
            : namespace === htmlNamespace ? "application/xhtml+xml"
            : namespace === "http://www.w3.org/2000/svg" ? "image/svg+xml"
            : "application/xml"),
        },
        compatMode: { value: "CSS1Compat" },
        defaultView: { value: null, configurable: true },
        documentElement: { get: rootElement },
        doctype: {
          configurable: true,
          get() {
            return listOfType(this.__detachedChildren, Node.DOCUMENT_TYPE_NODE, true);
          },
        },
        head: {
          get() {
            return directElement(rootElement(), ["head"]);
          },
        },
        body: {
          get() {
            return directElement(rootElement(), ["body", "frameset"]);
          },
          set(value) {
            if (!(value instanceof Element))
              throw new TypeError("Body must be an element");
            if (
              !(value instanceof HTMLBodyElement) &&
              !(value instanceof HTMLFrameSetElement)
            )
              throw new DOMException(
                "Body must be body or frameset",
                "HierarchyRequestError",
              );
            if (value.namespaceURI !== htmlNamespace)
              throw new DOMException(
                "Body must be in the HTML namespace",
                "HierarchyRequestError",
              );
            const root = rootElement();
            if (!root)
              throw new DOMException(
                "Document has no root element",
                "HierarchyRequestError",
              );
            const current = this.body;
            if (current) root.replaceChild(value, current);
            else root.insertBefore(value, root.firstChild);
          },
        },
        scrollingElement: {
          get() {
            const root = this.documentElement;
            if (!root) return null;
            if (this.compatMode !== "BackCompat") return root;
            if (
              root.namespaceURI !== htmlNamespace ||
              root.localName !== "html"
            )
              return null;
            const body = this.body;
            if (!body) return null;
            const rootOverflow = String(
                root.style?.overflow || "visible",
              ).toLowerCase(),
              bodyOverflow = String(
                body.style?.overflow || "visible",
              ).toLowerCase();
            return rootOverflow === "visible" ||
              bodyOverflow === "visible" ||
              bodyOverflow === "clip"
              ? body
              : null;
          },
        },
        title: {
          get() {
            const item = this.querySelector("title");
            return item
              ? String(item.textContent).replace(/\s+/g, " ").trim()
              : "";
          },
          set(value) {
            let item = this.querySelector("title");
            if (!item) {
              const head = this.head;
              if (!head) return;
              item = this.createElement("title");
              head.appendChild(item);
            }
            item.textContent = String(value);
          },
        },
        childNodes: {
          get() {
            return domShared.detachedChildNodes(this);
          },
        },
        children: {
          get() {
            if (!this.__detachedChildrenCollection)
              Object.defineProperty(this, "__detachedChildrenCollection", {
                value: __tilefinchLiveHTMLCollection(() =>
                  listOfType(this.__detachedChildren, Node.ELEMENT_NODE),
                ),
              });
            return this.__detachedChildrenCollection;
          },
        },
        firstChild: {
          get() {
            return this.__detachedChildren[0] || null;
          },
        },
        lastChild: {
          get() {
            return (
              this.__detachedChildren[this.__detachedChildren.length - 1] ||
              null
            );
          },
        },
      });
      /* An XML document's elements have no namespace unless it is an
         XHTML document, and keep their case. */
      doc.createElement = (tag) => xml
        ? makeElement(checkElementName(String(tag)),
          doc.contentType === "application/xhtml+xml" ? htmlNamespace : null)
        : makeElement(asciiLower(checkElementName(String(tag))));
      doc.createElementNS = (namespace, tag) => {
        const qualified = checkQualifiedName(namespace, tag, true);
        return makeElement(qualified.name, qualified.namespace, qualified.prefix);
      };
      doc.createAttribute = (name) =>
        __tilefinchCreateAttribute(
          doc,
          xml ? String(name) : asciiLower(name),
        );
      doc.createAttributeNS = (namespace, name) =>
        __tilefinchCreateAttribute(doc, name, namespace, true);
      doc.createTextNode = (value) => {
        const node = Object.create(textPrototype);
        Object.defineProperties(node, {
          __detachedOwner: { value: doc, writable: true },
          __detachedParent: { value: null, writable: true },
          __detachedKeys: { value: textKeys },
          data: { value: String(value), writable: true, configurable: true },
        });
        return node;
      };
      doc.createComment = (value) =>
        makeData(value, Node.COMMENT_NODE, "#comment");
      doc.createCDATASection = (value) =>
        makeData(value, Node.CDATA_SECTION_NODE, "#cdata-section");
      doc.createProcessingInstruction = (target, value) =>
        makeData(value, Node.PROCESSING_INSTRUCTION_NODE, String(target));
      doc.createDocumentType = (name, publicId = "", systemId = "") => {
        const node = Object.create(DocumentType.prototype);
        Object.defineProperties(node, {
          __detachedOwner: { value: doc, writable: true },
          __detachedParent: { value: null, writable: true },
          nodeType: { value: Node.DOCUMENT_TYPE_NODE },
          nodeName: { get() { return this.name; } },
          name: { value: checkDoctypeName(name) },
          publicId: { value: String(publicId) },
          systemId: { value: String(systemId) },
          ownerDocument: { get() { return this.__detachedOwner; } },
          parentNode: { get() { return this.__detachedParent; } },
          childNodes: { get() { return domShared.detachedChildNodes(this); } },
        });
        node.cloneNode = function () {
          return this.__detachedOwner.createDocumentType(
            this.name,
            this.publicId,
            this.systemId,
          );
        };
        return node;
      };
      doc.createDocumentFragment = () => {
        const node = makeElement("fragment", "");
        /* Insertion takes a fragment apart by its interface. */
        Object.setPrototypeOf(node, DocumentFragment.prototype);
        Object.defineProperties(node, {
          nodeType: { value: Node.DOCUMENT_FRAGMENT_NODE },
          nodeName: { value: "#document-fragment" },
          getElementById: {
            value(id) {
              const text = String(id);
              return text
                ? below(this, (node) => node.getAttribute("id") === text, true)
                : null;
            },
          },
          cloneNode: {
            configurable: true,
            writable: true,
            value: function cloneNode(deep = false) {
              const clone = this.__detachedOwner.createDocumentFragment();
              if (deep)
                for (const child of this.__detachedChildren)
                  clone.appendChild(child.cloneNode(true));
              return clone;
            },
          },
        });
        return node;
      };
      doc.appendChild = (node) => doc.insertBefore(node, null);
      doc.removeChild = (node) => {
        if (node?.__detachedParent !== doc)
          throw new DOMException("Node is not a child", "NotFoundError");
        return detach(node);
      };
      doc.insertBefore = (node, child) => {
        const plan = planDocumentInsert(
          doc.__detachedChildren, node, false, child ?? null);
        for (const item of plan.items) insert(doc, item, plan.before);
        return node;
      };
      /* Checked whole before the old child leaves; the insertions go
         through insertBefore, which compat.js gives mutation records. */
      doc.replaceChild = (node, child) => {
        if (!(child instanceof Node)) throw new TypeError("Node required");
        const plan = planDocumentInsert(
          doc.__detachedChildren, node, false, null, child);
        doc.removeChild(child);
        for (const item of plan.items) doc.insertBefore(item, plan.before);
        return child;
      };
      doc.replaceChildren = (...values) => {
        const { items } = planDocumentInsert(
          doc.__detachedChildren, values, true, null);
        for (const child of [...doc.__detachedChildren]) doc.removeChild(child);
        for (const item of items) doc.insertBefore(item, null);
      };
      /* One document's lookup called on another looks in that one:
         sanitizers hold a template document's and call it on what they
         parsed. */
      const lookups = {
        querySelector: (selector) => select(doc, selector, true),
        querySelectorAll: (selector) => select(doc, selector, false),
        getElementById: (id) => {
          const text = String(id);
          return text
            ? below(doc, (node) => node.getAttribute("id") === text, true)
            : null;
        },
        getElementsByTagName: (tag) => byTagCollection(doc, tag),
      };
      for (const name in lookups)
        doc[name] = function (value) {
          return this !== doc && this instanceof Document
            ? this[name](value) : lookups[name](value);
        };
      doc.adoptNode = (node) => {
        if (node instanceof Document)
          throw new DOMException("Documents cannot be adopted", "NotSupportedError");
        if (node instanceof ShadowRoot)
          throw new DOMException("Shadow roots cannot be adopted", "HierarchyRequestError");
        if (node?.parentNode?.removeChild) node.parentNode.removeChild(node);
        else detach(node);
        adoptOwner(node, doc);
        return node;
      };
      doc.cloneNode = (deep = false) => {
        const clone = detachedDocument(
          undefined,
          xml,
          null,
          null,
          "",
          false,
          doc.contentType,
        );
        Object.setPrototypeOf(clone, Object.getPrototypeOf(doc));
        if (deep)
          for (const child of doc.__detachedChildren)
            clone.appendChild(child.cloneNode(true));
        return clone;
      };
      if (suppliedDoctype) doc.appendChild(suppliedDoctype);
      if (xml) {
        if (qualifiedName)
          doc.appendChild(doc.createElementNS(namespace, qualifiedName));
      } else if (initialize) {
        const html = doc.appendChild(doc.createElement("html")),
          head = html.appendChild(doc.createElement("head"));
        if (title !== undefined) {
          const item = head.appendChild(doc.createElement("title"));
          item.textContent = String(title);
        }
        html.appendChild(doc.createElement("body"));
      }
      return doc;
    };
    return detachedDocument;
  },
});

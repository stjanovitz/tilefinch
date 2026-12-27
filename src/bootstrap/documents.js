/* Secondary documents: createHTMLDocument and DOMParser results. Built on
   first use, so a realm that never makes one pays for none of these
   functions. compat.js captures every realm value this module reads before
   page script runs and passes them in; nothing here reads a global. */
globalThis.__tilefinchEventInterfaces.defineProperty(globalThis,
    "__tilefinchCreateSecondaryDocuments", {
  __proto__: null,
  configurable: true,
  value(inputs) {
    const {
      factories,
      createPrivateSlot,
      setNativeNodeOwner,
      adoptIntoDocument,
      liveCollection,
      liveChildNodes,
      ancestorLimit,
      escapeSelector,
      makeDoctype,
      asciiLower,
      createAttribute,
      createXMLDocument,
      xmlBuiltins,
      secondaryDocumentPrototype,
      htmlDocumentPrototype,
      xmlDocumentPrototype,
      realm,
      Node,
      Document,
      ShadowRoot,
      HTMLBodyElement,
      HTMLFrameSetElement,
      DOMException,
      MapType,
      objectCreate,
      defineProperty,
      defineProperties,
      arrayFrom,
      planDocumentInsert,
      listIndex,
      listCopy,
    } = inputs;
    /* Loaded after the page may have replaced these globals: build
       errors, promises and platform objects with the constructors
       hardening.js captured. */
    const { TypeError, apply } = globalThis.__tilefinchEventInterfaces;
    let xmlParser;
    const nativeDocumentState = createPrivateSlot(),
      nativeDocumentPrototypes = new MapType(),
      xhtmlNamespace = "http://www.w3.org/1999/xhtml",
      nativeDocumentOf = (receiver) => {
        const state = nativeDocumentState.get(receiver);
        if (!state) throw new TypeError("Illegal invocation");
        return state;
      },
      ownedBy = (doc, node) => {
        /* Created for `doc`: an inert node with no definition lookup, then
           tagged with its owner. */
        if (!node) return node;
        if (node.__handle !== undefined) setNativeNodeOwner(node, doc);
        else adoptIntoDocument(node, doc);
        return node;
      },
      inertCreate = (doc, create) => {
        realm.__tilefinchCustomElementCreationSuppressed =
          (realm.__tilefinchCustomElementCreationSuppressed || 0) + 1;
        try {
          return ownedBy(doc, create());
        } finally {
          realm.__tilefinchCustomElementCreationSuppressed--;
        }
      },
      /* The document's children (doctype, comments, the root element) are
         script-side; a child the page moved elsewhere leaves the list. */
      documentChildren = (doc) => {
        /* By index here and below: no page patch of the Array methods or
           the array iterator runs while a document's children change. */
        const state = nativeDocumentOf(doc), children = [];
        for (let at = 0; at < state.children.length; at++) {
          const node = state.children[at];
          if (node.__handle === undefined
              ? node.__detachedParent === doc
              : node.parentNode === null && node.ownerDocument === doc)
            children[children.length] = node;
        }
        return (state.children = children);
      },
      documentRoot = (doc) => {
        const children = documentChildren(doc);
        for (let at = 0; at < children.length; at++)
          if (children[at].nodeType === Node.ELEMENT_NODE) return children[at];
        return null;
      },
      rootChild = (doc, names) => {
        const root = documentRoot(doc);
        if (
          !root ||
          root.namespaceURI !== xhtmlNamespace ||
          root.localName !== "html"
        )
          return null;
        for (let child = root.firstElementChild; child;
             child = child.nextElementSibling)
          if (
            child.namespaceURI === xhtmlNamespace &&
            names.includes(child.localName)
          )
            return child;
        return null;
      },
      documentQueryAll = (doc, selector) => {
        selector = String(selector);
        const root = documentRoot(doc);
        if (!root) return [];
        const below = root.querySelectorAll(selector);
        if (!root.matches(selector)) return below;
        const values = [root, ...below];
        defineProperty(values, "item", {
          value: (index) => values[Number(index)] ?? null,
        });
        return values;
      },
      documentCollection = (doc, read) =>
        liveCollection(() => {
          const root = documentRoot(doc);
          return root ? read(root) : [];
        }, true),
      /* The root joins getElementsByTagName's list by the same qualified
         name test the native list uses. */
      withRoot = (root, name, list) =>
        (name = String(name)) === "*" ||
        (root.prefix ? root.prefix + ":" : "") + root.localName ===
          (root.namespaceURI === xhtmlNamespace
            ? name.replace(/[A-Z]/g, (c) => c.toLowerCase()) : name)
          ? [root, ...list]
          : [...list],
      /* Moves nodes the shared check (platform.js planDocumentInsert)
         accepted in before `before`. */
      placeDocumentNodes = (doc, { items, before }) => {
        const state = nativeDocumentOf(doc);
        for (let at = 0; at < items.length; at++) {
          const item = items[at];
          if (item.__handle !== undefined) item.parentNode?.removeChild(item);
          else factories.detach(item);
          if (item.nodeType === Node.DOCUMENT_TYPE_NODE)
            item.__detachedParent = doc;
          adoptIntoDocument(item, doc);
          const list = listCopy(state.children, item),
            found = before === null ? -1 : listIndex(list, before),
            index = found < 0 ? list.length : found,
            next = [];
          for (let n = 0; n < list.length; n++) {
            if (n === index) next[next.length] = item;
            next[next.length] = list[n];
          }
          if (index === list.length) next[next.length] = item;
          state.children = next;
        }
      },
      insertDocumentChild = (doc, node, before = null) => {
        placeDocumentNodes(doc,
          planDocumentInsert(documentChildren(doc), node, false, before));
        return node;
      },
      removeDocumentChild = (doc, node) => {
        const state = nativeDocumentOf(doc);
        if (listIndex(documentChildren(doc), node) < 0)
          throw new DOMException("Node is not a child", "NotFoundError");
        state.children = listCopy(state.children, node);
        if (node.__handle === undefined) node.__detachedParent = null;
        return node;
      },
      nativeDocumentPrototype = (xml) => {
        let proto = nativeDocumentPrototypes.get(xml);
        if (proto) return proto;
        proto = objectCreate(
          secondaryDocumentPrototype(
            xml ? xmlDocumentPrototype : htmlDocumentPrototype,
          ),
        );
        const value = (name, read) => ({
            configurable: true,
            enumerable: true,
            get: { [name]() { return read(nativeDocumentOf(this), this); } }[name],
          }),
          method = (name, call) => ({
            configurable: true,
            enumerable: true,
            writable: true,
            value: { [name](...args) {
              nativeDocumentOf(this);
              const list = [this];
              for (let at = 0; at < args.length; at++) list[at + 1] = args[at];
              return apply(call, undefined, list);
            } }[name],
          });
        defineProperties(proto, {
          /* The script-side child list, as shim documents expose it: a
             doctype leaf finds its siblings through it. */
          __detachedChildren: {
            configurable: true,
            get() {
              return documentChildren(this);
            },
          },
          nodeType: value("nodeType", () => Node.DOCUMENT_NODE),
          nodeName: value("nodeName", () => "#document"),
          ownerDocument: value("ownerDocument", () => null),
          parentNode: value("parentNode", () => null),
          parentElement: value("parentElement", () => null),
          nodeValue: value("nodeValue", () => null),
          textContent: value("textContent", () => null),
          isConnected: value("isConnected", () => true),
          contentType: value("contentType", (state) => state.contentType),
          compatMode: value("compatMode", (state) => state.compatMode),
          /* A frame's document (bindFrameDocument) has its frame's URL,
             Location and WindowProxy; other secondary documents none. */
          URL: value("URL", (state) => state.url ?? "about:blank"),
          documentURI: value("documentURI", (state) => state.url ?? "about:blank"),
          characterSet: value("characterSet", () => "UTF-8"),
          charset: value("charset", () => "UTF-8"),
          inputEncoding: value("inputEncoding", () => "UTF-8"),
          readyState: value("readyState", () => "complete"),
          defaultView: value("defaultView", (state) => state.view ?? null),
          location: {
            configurable: true,
            enumerable: true,
            get: value("location", (state) => state.location ?? null).get,
            set: { location(url) {
              nativeDocumentOf(this);
              const at = nativeDocumentState.get(this).location;
              if (at) at.href = url;
            } }.location,
          },
          activeElement: value("activeElement", (state, doc) =>
            doc.body || doc.documentElement),
          doctype: value("doctype", (state, doc) =>
            documentChildren(doc).find(
              (node) => node.nodeType === Node.DOCUMENT_TYPE_NODE,
            ) || null),
          documentElement: value("documentElement", (state, doc) =>
            documentRoot(doc)),
          head: value("head", (state, doc) => rootChild(doc, ["head"])),
          body: {
            configurable: true,
            enumerable: true,
            get: { body() { nativeDocumentOf(this); return rootChild(this, ["body", "frameset"]); } }.body,
            set: { body(element) {
              nativeDocumentOf(this);
              if (
                !(element instanceof HTMLBodyElement) &&
                !(element instanceof HTMLFrameSetElement)
              )
                throw new DOMException(
                  "Body must be body or frameset",
                  "HierarchyRequestError",
                );
              const root = documentRoot(this);
              if (!root)
                throw new DOMException(
                  "Document has no root element",
                  "HierarchyRequestError",
                );
              const current = this.body;
              if (current === element) return;
              if (current) root.replaceChild(element, current);
              else root.appendChild(element);
            } }.body,
          },
          title: {
            configurable: true,
            enumerable: true,
            get: { title() {
              nativeDocumentOf(this);
              const item = this.querySelector("title");
              return item
                ? String(item.textContent)
                    .replace(/[\t\n\f\r ]+/g, " ")
                    .replace(/^ | $/g, "")
                : "";
            } }.title,
            set: { title(text) {
              nativeDocumentOf(this);
              let item = this.querySelector("title");
              if (!item) {
                const head = this.head;
                if (!head) return;
                item = head.appendChild(this.createElement("title"));
              }
              item.textContent = String(text);
            } }.title,
          },
          childNodes: value("childNodes", (state, doc) =>
            state.childNodes ||= liveChildNodes(
              doc, () => documentChildren(doc))),
          children: value("children", (state, doc) =>
            state.childCollection ||= liveCollection(
              () => documentChildren(doc).filter(
                (node) => node.nodeType === Node.ELEMENT_NODE,
              ),
            )),
          firstChild: value("firstChild", (state, doc) =>
            documentChildren(doc)[0] || null),
          lastChild: value("lastChild", (state, doc) =>
            documentChildren(doc).at(-1) || null),
          firstElementChild: value("firstElementChild", (state, doc) =>
            documentRoot(doc)),
          lastElementChild: value("lastElementChild", (state, doc) =>
            documentRoot(doc)),
          childElementCount: value("childElementCount", (state, doc) =>
            documentRoot(doc) ? 1 : 0),
          forms: value("forms", (state, doc) =>
            state.forms ||= documentCollection(doc, (root) =>
              withRoot(root, "form", root.getElementsByTagName("form")))),
          images: value("images", (state, doc) =>
            state.images ||= documentCollection(doc, (root) =>
              withRoot(root, "img", root.getElementsByTagName("img")))),
          scripts: value("scripts", (state, doc) =>
            state.scripts ||= documentCollection(doc, (root) =>
              withRoot(root, "script", root.getElementsByTagName("script")))),
          embeds: value("embeds", (state, doc) =>
            state.embeds ||= documentCollection(doc, (root) =>
              withRoot(root, "embed", root.getElementsByTagName("embed")))),
          plugins: value("plugins", (state, doc) => doc.embeds),
          links: value("links", (state, doc) =>
            state.links ||= documentCollection(doc, (root) =>
              arrayFrom(documentQueryAll(doc, "a[href],area[href]")))),
          anchors: value("anchors", (state, doc) =>
            state.anchors ||= documentCollection(doc, (root) =>
              arrayFrom(documentQueryAll(doc, "a[name]")))),
          hasChildNodes: method("hasChildNodes", (doc) =>
            documentChildren(doc).length !== 0),
          getRootNode: method("getRootNode", (doc) => doc),
          contains: method("contains", (doc, node) => {
            if (node === doc) return true;
            if (!(node instanceof Node)) return false;
            let at = node;
            for (let steps = 0; at && steps < ancestorLimit; steps++) {
              const parent = at.parentNode;
              if (!parent)
                return documentChildren(doc).includes(at);
              at = parent;
            }
            return false;
          }),
          createElement: method("createElement", (doc, tag) =>
            inertCreate(doc, () =>
              nativeDocumentOf(doc).xml
                ? factories.createElementNS(null, String(tag))
                : factories.createElement(String(tag)))),
          createElementNS: method("createElementNS", (doc, namespace, tag) =>
            inertCreate(doc, () =>
              factories.createElementNS(namespace, tag))),
          createTextNode: method("createTextNode", (doc, text) =>
            ownedBy(doc, factories.createTextNode(String(text)))),
          createComment: method("createComment", (doc, text) =>
            ownedBy(doc, factories.createComment(String(text)))),
          createDocumentFragment: method("createDocumentFragment", (doc) =>
            ownedBy(doc, factories.createDocumentFragment())),
          createAttribute: method("createAttribute", (doc, name) =>
            createAttribute(
              doc,
              nativeDocumentOf(doc).xml ? String(name) : asciiLower(name),
            )),
          createAttributeNS: method("createAttributeNS", (doc, namespace, name) =>
            createAttribute(doc, name, namespace, true)),
          createCDATASection: method("createCDATASection", (doc) => {
            throw new DOMException(
              "CDATA sections are not supported in HTML documents",
              "NotSupportedError",
            );
          }),
          createRange: method("createRange", () => new inputs.Range()),
          querySelector: method("querySelector", (doc, selector) => {
            selector = String(selector);
            const root = documentRoot(doc);
            if (!root) return null;
            return root.matches(selector) ? root : root.querySelector(selector);
          }),
          querySelectorAll: method("querySelectorAll", documentQueryAll),
          getElementById: method("getElementById", (doc, id) => {
            id = String(id);
            const root = documentRoot(doc);
            if (!root || id === "") return null;
            return root.getAttribute("id") === id
              ? root
              : root.querySelector("#" + escapeSelector(id));
          }),
          getElementsByTagName: method("getElementsByTagName", (doc, name) =>
            documentCollection(doc, (root) =>
              withRoot(root, name, root.getElementsByTagName(String(name))))),
          getElementsByClassName: method("getElementsByClassName", (doc, names) =>
            documentCollection(doc, (root) => {
              const list = arrayFrom(root.getElementsByClassName(String(names))),
                wanted = String(names).split(/[\t\n\f\r ]+/).filter(Boolean);
              return wanted.length &&
                wanted.every((name) => root.classList.contains(name))
                ? [root, ...list]
                : list;
            })),
          getElementsByName: method("getElementsByName", (doc, name) =>
            documentCollection(doc, () =>
              arrayFrom(documentQueryAll(
                doc, "[name=\"" + escapeSelector(String(name)) + "\"]")))),
          appendChild: method("appendChild", (doc, node) =>
            insertDocumentChild(doc, node)),
          insertBefore: method("insertBefore", (doc, node, before) =>
            insertDocumentChild(doc, node, before ?? null)),
          removeChild: method("removeChild", removeDocumentChild),
          replaceChild: method("replaceChild", (doc, node, old) => {
            if (!(old instanceof Node)) throw new TypeError("Node required");
            const plan = planDocumentInsert(
              documentChildren(doc), node, false, null, old);
            removeDocumentChild(doc, old);
            placeDocumentNodes(doc, plan);
            return old;
          }),
          append: method("append", (doc, ...nodes) => {
            placeDocumentNodes(doc, planDocumentInsert(documentChildren(doc),
              nodes, true, null));
          }),
          prepend: method("prepend", (doc, ...nodes) => {
            placeDocumentNodes(doc, planDocumentInsert(documentChildren(doc),
              nodes, true, undefined));
          }),
          replaceChildren: method("replaceChildren", (doc, ...nodes) => {
            const plan = planDocumentInsert(documentChildren(doc), nodes, true,
              null);
            const children = listCopy(documentChildren(doc));
            for (let at = 0; at < children.length; at++)
              removeDocumentChild(doc, children[at]);
            placeDocumentNodes(doc, plan);
          }),
          adoptNode: method("adoptNode", (doc, node) => {
            if (node instanceof Document)
              throw new DOMException("Documents cannot be adopted", "NotSupportedError");
            if (node instanceof ShadowRoot)
              throw new DOMException("Shadow roots cannot be adopted", "HierarchyRequestError");
            if (!(node instanceof Node)) throw new TypeError("Node required");
            if (node.parentNode?.removeChild) node.parentNode.removeChild(node);
            else factories.detach(node);
            adoptIntoDocument(node, doc);
            return node;
          }),
          cloneNode: method("cloneNode", (doc, deep = false) => {
            const state = nativeDocumentOf(doc),
              clone = nativeDocument({
                xml: state.xml,
                contentType: state.contentType,
                compatMode: state.compatMode,
              });
            if (deep)
              for (const child of documentChildren(doc))
                insertDocumentChild(clone, child.cloneNode(true));
            return clone;
          }),
        });
        nativeDocumentPrototypes.set(xml, proto);
        return proto;
      },
      nativeDocument = ({
        xml = false,
        contentType = xml ? "application/xml" : "text/html",
        compatMode = "CSS1Compat",
      } = {}) => {
        const doc = objectCreate(nativeDocumentPrototype(xml));
        nativeDocumentState.set(doc, {
          xml,
          contentType,
          compatMode,
          children: [],
          childCollection: null,
          url: null,
          location: null,
          view: null,
        });
        return doc;
      },
      htmlDoctype = (doc) => {
        const doctype = makeDoctype("html");
        doctype.__detachedOwner = doc;
        insertDocumentChild(doc, doctype);
      },
      /* createHTMLDocument(title): doctype, html, head (with the title when
         one is given) and body. */
      createNativeHTMLDocument = (title) => {
        const doc = nativeDocument();
        htmlDoctype(doc);
        const html = doc.appendChild(doc.createElement("html")),
          head = html.appendChild(doc.createElement("head"));
        if (title !== undefined)
          head.appendChild(doc.createElement("title")).textContent = String(title);
        html.appendChild(doc.createElement("body"));
        return doc;
      },
      /* A frame's initial about:blank document (and the empty document of a
         frame whose content lives in its own runtime): html, head and body,
         no doctype. The initial about:blank document is in quirks mode. */
      createNativeFrameDocument = (standards = false) => {
        const doc = nativeDocument({
            compatMode: standards ? "CSS1Compat" : "BackCompat",
          }),
          html = doc.appendChild(doc.createElement("html"));
        html.appendChild(doc.createElement("head"));
        html.appendChild(doc.createElement("body"));
        return doc;
      },
      /* Gives a secondary document its frame: location is the frame's
         Location (its href the document URL), view its WindowProxy. false
         for a document this module did not make. */
      bindFrameDocument = (doc, location, view) => {
        const state = nativeDocumentState.get(doc);
        if (!state) return false;
        state.location = location ?? null;
        state.url = location?.href == null ? null : String(location.href);
        state.view = view ?? null;
        return true;
      },
      htmlStartTag =
        /^(?:\s|<!--[\s\S]*?-->|<!doctype[^>]*>)*<html((?:\s+[^\s"'>\/=]+(?:\s*=\s*(?:"[^"]*"|'[^']*'|[^\s"'=<>`]+))?)*)\s*\/?>/i,
      /* DOMParser text/html: a whole-document parse. The fragment parser in
         an html context builds head and body (with the body's attributes);
         the root's own attributes, which only the document parser keeps, are
         read from its start tag by the same native attribute parser. */
      parseNativeHTMLDocument = (source) => {
        const doctype = /^(?:\s|<!--[\s\S]*?-->)*<!doctype\s+html\b/i.test(source),
          doc = nativeDocument({ compatMode: doctype ? "CSS1Compat" : "BackCompat" });
        if (doctype) htmlDoctype(doc);
        const html = doc.appendChild(doc.createElement("html"));
        html.innerHTML = source;
        const tag = htmlStartTag.exec(source);
        if (tag && tag[1]) {
          const probe = doc.createElement("div");
          probe.innerHTML = "<div" + tag[1] + "></div>";
          for (const attribute of arrayFrom(probe.firstChild?.attributes || []))
            if (!html.hasAttribute(attribute.name))
              html.setAttribute(attribute.name, attribute.value);
        }
        if (!doc.head) html.insertBefore(doc.createElement("head"), html.firstChild);
        if (!doc.body) html.appendChild(doc.createElement("body"));
        return doc;
      },
      /* Keep the existing native SVG route so CSS selectors, typed SVG
         interfaces and mutation continue to use the rendering DOM. */
      parseNativeSVGDocument = (source, contentType) => {
        const doc = nativeDocument({ xml: true, contentType }),
          holder = doc.createElement("div");
        holder.innerHTML = source
          .replace(/^\s*<\?xml[^>]*\?>/i, "")
          .replace(/^(\s|<!--[\s\S]*?-->)*<!doctype[^>[]*(\[[\s\S]*?\])?\s*>/i, "$1");
        const elements = arrayFrom(holder.children),
          root = elements[0];
        if (
          elements.length !== 1 ||
          root.namespaceURI !== "http://www.w3.org/2000/svg" ||
          root.localName !== "svg"
        )
          return parseErrorDocument(contentType);
        doc.appendChild(root);
        return doc;
      },
      parseErrorDocument = (contentType) => {
        const doc = createXMLDocument(contentType),
          root = doc.appendChild(doc.createElementNS(
            "http://www.mozilla.org/newlayout/xml/parsererror.xml", "parsererror"));
        root.textContent = "Malformed XML or unsupported XML construct.";
        return doc;
      };
    const buildXMLParser = () => {
      const regexpExec = xmlBuiltins[0],
        join = (parts) => apply(xmlBuiltins[1], parts, [""]),
        stringIndexOf = (input, needle, at = 0) => apply(xmlBuiltins[2], input, [needle, at]),
        stringSlice = (input, start, end) => apply(xmlBuiltins[3], input, [start, end]),
        stringStartsWith = (input, needle, at) => apply(xmlBuiltins[4], input, [needle, at]),
        stringFromCodePoint = xmlBuiltins[5], NumberType = xmlBuiltins[6],
        xmlNamespace = "http://www.w3.org/XML/1998/namespace",
        xmlnsNamespace = "http://www.w3.org/2000/xmlns/",
        invalidXML = objectCreate(null),
        xmlError = () => { throw invalidXML; },
        runRegexp = (pattern, input) => apply(regexpExec, pattern, [input]),
        replaceXML = (pattern, input, replacement) => {
          pattern.lastIndex = 0;
          let match = runRegexp(pattern, input);
          if (!match) return input;
          /* RegExp@@replace retains all matches before invoking a callback.
             Consume one result at a time and join in small batches instead. */
          const pieces = [], batch = [];
          let cursor = 0;
          do {
            const end = pattern.lastIndex, start = match.index;
            if (start < cursor || end <= start || end > input.length) xmlError();
            batch[batch.length] = stringSlice(input, cursor, start) + replacement(match[0]);
            cursor = end;
            if (batch.length === 128) {
              pieces[pieces.length] = join(batch);
              batch.length = 0;
            }
          } while ((match = runRegexp(pattern, input)));
          batch[batch.length] = stringSlice(input, cursor);
          pieces[pieces.length] = join(batch);
          /* Flat string: the scanner repeatedly searches at a new offset. */
          return stringSlice(join(pieces), 0);
        },
        xmlCharacter = /[^\t\n\r\u0020-\ud7ff\ue000-\ufffd\u{10000}-\u{10ffff}]/u,
        xmlLineEnd = /\r\n?/g,
        xmlAttributeSpace = /[\t\n]/g,
        xmlReference = /&(?:amp|lt|gt|apos|quot|#[0-9]+|#x[0-9a-fA-F]+);|&/g,
        xmlReferences = {
          __proto__: null, "&apos;": "'", "&quot;": '"', "&lt;": "<", "&gt;": ">", "&amp;": "&",
        },
        decodeXML = (value) => replaceXML(xmlReference, value, (ref) => {
          const predefined = xmlReferences[ref];
          if (predefined) return predefined;
          if (ref[1] !== "#") xmlError();
          const digits = stringSlice(ref, 2, -1),
            code = NumberType(ref[2] === "x" ? "0" + digits : digits);
          if (code > 0x10ffff) xmlError();
          const decoded = stringFromCodePoint(code);
          if (runRegexp(xmlCharacter, decoded)) xmlError();
          return decoded;
        }),
        /* XML 1.0 NameStartChar/NameChar, minus the namespace separator.
           A QName is one segment, or exactly two with a colon between them. */
        xmlNameSegment = /[A-Z_a-z\u00c0-\u00d6\u00d8-\u00f6\u00f8-\u02ff\u0370-\u037d\u037f-\u1fff\u200c-\u200d\u2070-\u218f\u2c00-\u2fef\u3001-\ud7ff\uf900-\ufdcf\ufdf0-\ufffd\u{10000}-\u{effff}][A-Z_a-z.0-9\u00b7\u00c0-\u00d6\u00d8-\u00f6\u00f8-\u037d\u037f-\u1fff\u200c-\u200d\u203f-\u2040\u2070-\u218f\u2c00-\u2fef\u3001-\ud7ff\uf900-\ufdcf\ufdf0-\ufffd\u{10000}-\u{effff}-]*/uy,
        scanXML = (source, doc) => {
          const stack = [], namespaces = objectCreate(null);
          let nextNamespace = 0;
          /* Intern a namespace at its declaration. A long URI contributes
             its bytes once, not once per expanded attribute name. */
          const internNamespace = (uri) => namespaces[uri] ||=
            { uri, id: ++nextNamespace };
          const base = { __proto__: null, xml: internNamespace(xmlNamespace) },
            declarationNamespace = internNamespace(xmlnsNamespace);
          let at = source[0] === "\ufeff" ? 1 : 0, root = false, doctype = false,
            nodes = 0, attributes = 0, documentChildren = 0;
          const limit = source.length,
            space = () => {
              const before = at;
              while (source[at] === " " || source[at] === "\n" || source[at] === "\t") at++;
              return before !== at;
            },
            take = (token) => {
              if (!stringStartsWith(source, token, at)) return false;
              at += token.length;
              return true;
            },
            required = (token) => { if (!take(token)) xmlError(); },
            until = (end) => {
              const stop = stringIndexOf(source, end, at);
              if (stop < 0) xmlError();
              const value = stringSlice(source, at, stop);
              at = stop + end.length;
              return value;
            },
            segment = () => {
              xmlNameSegment.lastIndex = at;
              const match = runRegexp(xmlNameSegment, source),
                end = xmlNameSegment.lastIndex;
              if (!match || end <= at || end > limit) xmlError();
              at = end;
              return match[0];
            },
            name = () => {
              const first = segment();
              return take(":") ? first + ":" + segment() : first;
            },
            quoted = () => {
              const quote = source[at++];
              if (quote !== "'" && quote !== '"') xmlError();
              return until(quote);
            },
            addNode = (make) => {
              if (++nodes > 4096 || (!stack.length && ++documentChildren > 128)) xmlError();
              if (!doc) return null;
              const node = make(), parent = stack[stack.length - 1]?.node || doc,
                list = parent.__detachedChildren;
              /* Already owned by this inert document, never seen by script:
                 do not dispatch connection callbacks while building it. */
              node.__detachedParent = node.__tilefinchDetachedParent = parent;
              list[list.length] = node;
              return node;
            };
          const declarationAt = at;
          if (take("<?xml") && space()) {
            const declaration = until("?>");
            if (!runRegexp(/^version[ \t\n]*=[ \t\n]*(?:"1\.0"|'1\.0')(?:[ \t\n]+encoding[ \t\n]*=[ \t\n]*(?:"[A-Za-z][A-Za-z0-9._-]*"|'[A-Za-z][A-Za-z0-9._-]*'))?(?:[ \t\n]+standalone[ \t\n]*=[ \t\n]*(?:"(?:yes|no)"|'(?:yes|no)'))?[ \t\n]*$/, declaration))
              xmlError();
          } else at = declarationAt;
          while (at < limit) {
            const parent = stack[stack.length - 1];
            if (source[at] !== "<") {
              if (!parent) { if (!space()) xmlError(); continue; }
              const stop = stringIndexOf(source, "<", at);
              if (stop < 0) xmlError();
              const text = stringSlice(source, at, stop);
              if (stringIndexOf(text, "]]>") >= 0) xmlError();
              const data = decodeXML(text);
              at = stop;
              addNode(() => doc.createTextNode(data));
            } else if (take("<!--")) {
              const data = until("-->");
              if (stringIndexOf(data, "--") >= 0 || data[data.length - 1] === "-") xmlError();
              addNode(() => doc.createComment(data));
            } else if (take("<![CDATA[")) {
              if (!parent) xmlError();
              const data = until("]]>");
              addNode(() => doc.createCDATASection(data));
            } else if (take("<?")) {
              const target = name();
              if (runRegexp(/^[xX][mM][lL]$/, target)) xmlError();
              const spaced = space(), data = until("?>");
              if (!spaced && data) xmlError();
              addNode(() => doc.createProcessingInstruction(target, data));
            } else if (take("<!DOCTYPE")) {
              if (root || doctype || !space()) xmlError();
              doctype = true;
              const typeName = name(), spaced = space();
              let publicId = "", systemId = "";
              /* External IDs are metadata only. No resolver or DTD expansion
                 (including internal subsets) runs in a scripting realm. */
              if (spaced && take("SYSTEM")) {
                if (!space()) xmlError();
                systemId = quoted();
              } else if (spaced && take("PUBLIC")) {
                if (!space()) xmlError();
                publicId = quoted();
                if (!space() || !runRegexp(/^[\r\n a-zA-Z0-9-'()+,./:=?;!*#@$_%]*$/, publicId))
                  xmlError();
                systemId = quoted();
              }
              space();
              required(">");
              addNode(() => doc.createDocumentType(typeName, publicId, systemId));
            } else if (take("</")) {
              if (!parent || name() !== parent.name) xmlError();
              space();
              required(">");
              stack.length--;
            } else {
              required("<");
              if (!parent && root || stack.length >= 256) xmlError();
              root = true;
              const tag = name(), attrs = [], seen = objectCreate(null);
              let inherited = parent?.bindings || base, bindings = inherited,
                closed = false;
              for (;;) {
                const spaced = space();
                if (take("/>")) { closed = true; break; }
                if (take(">")) break;
                if (!spaced || attrs.length >= 128 || ++attributes > 8192) xmlError();
                const key = name();
                if (seen[key]) xmlError();
                seen[key] = true;
                space();
                required("=");
                space();
                const raw = quoted();
                if (stringIndexOf(raw, "<") >= 0) xmlError();
                const value = decodeXML(replaceXML(xmlAttributeSpace, raw, () => " ")),
                  colon = stringIndexOf(key, ":"),
                  prefix = colon < 0 ? "" : stringSlice(key, 0, colon),
                  local = stringSlice(key, colon + 1),
                  declaration = key === "xmlns" || prefix === "xmlns";
                if (declaration) {
                  const declared = prefix ? local : "";
                  if (declared === "xmlns" || value === xmlnsNamespace
                      || (declared === "xml") !== (value === xmlNamespace)
                      || (declared && !value)) xmlError();
                  if (bindings === inherited) bindings = objectCreate(inherited);
                  bindings[declared] = value ? internNamespace(value) : null;
                }
                attrs[attrs.length] = { key, value, prefix, local, declaration };
              }
              const colon = stringIndexOf(tag, ":"),
                prefix = colon < 0 ? "" : stringSlice(tag, 0, colon),
                namespace = bindings[prefix];
              if (tag === "xmlns" || prefix === "xmlns" || (prefix && !namespace)) xmlError();
              const expanded = objectCreate(null);
              for (let i = 0; i < attrs.length; i++) {
                const attr = attrs[i];
                attr.namespace = attr.declaration ? declarationNamespace
                  : attr.prefix ? bindings[attr.prefix] : null;
                if (attr.prefix && !attr.namespace) xmlError();
                const key = (attr.namespace?.id || 0) + "\0" + attr.local;
                if (expanded[key]) xmlError();
                expanded[key] = true;
              }
              const node = addNode(() => {
                const element = doc.createElementNS(namespace?.uri ?? null, tag);
                for (let i = 0; i < attrs.length; i++) {
                  const attr = attrs[i];
                  element.setAttributeNS(attr.namespace?.uri ?? null, attr.key, attr.value);
                }
                return element;
              });
              if (!closed) stack[stack.length] = { node, name: tag, bindings };
            }
          }
          if (!root || stack.length) xmlError();
        };
      return (source, contentType) => {
        /* The XML tree has its own detached document, including all attributes.
           The live HTML DOM would fold names and lose attributes kept through
           weak wrappers. Validate before allocating any nodes; a refused
           input cannot leave behind a partly constructed tree. */
        try {
          if (runRegexp(xmlCharacter, source)) xmlError();
          source = replaceXML(xmlLineEnd, source, () => "\n");
          scanXML(source, null);
        } catch (error) {
          if (error !== invalidXML) throw error;
          return parseErrorDocument(contentType);
        }
        const doc = createXMLDocument(contentType);
        scanXML(source, doc);
        return doc;
      };
    };
    const parseNativeXMLDocument = (source, contentType) =>
      (xmlParser ||= buildXMLParser())(source, contentType);
    /* A refused append, prepend or replaceChildren on any document takes
       its arguments out of where they were (platform.js
       planDocumentInsert), including a child of one of these documents,
       which has no parentNode. */
    planDocumentInsert.releaseChild = (node) => {
      const doc = node.ownerDocument;
      if (nativeDocumentState.get(doc) && documentChildren(doc).includes(node))
        removeDocumentChild(doc, node);
    };
    return {
      tryInsertDocumentChild: (doc, node, before) => nativeDocumentState.get(doc)
        ? insertDocumentChild(doc, node, before ?? null) : undefined,
      createNativeHTMLDocument,
      createNativeFrameDocument,
      bindFrameDocument,
      parseNativeHTMLDocument,
      parseNativeSVGDocument,
      parseNativeXMLDocument,
    };
  },
});

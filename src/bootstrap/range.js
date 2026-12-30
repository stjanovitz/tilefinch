/* DOM Range, built the first time a page reads globalThis.Range or calls
   document.createRange() / Selection range operations (a ROM-backed lazy
   module; see Module boundaries in README.md). The host lends the dom.js
   share for this evaluation only so live range mutation hooks install on
   first Range construction. */
((caps) => {
  const { defineProperty, push, Node, Element, DOMRect, DOMException,
    TypeError, Set, Array, arrayIndexOf: indexOf,
    nodeCompareDocumentPosition: domPosition, nodeContains: contains,
    setHas: has, setAdd: add } = globalThis.__tilefinchEventInterfaces;
  const { domShared } = caps;
  const { document } = globalThis,
    ancestorLimit = globalThis.__tilefinchAncestorLimit,
    TrustedWeakRef = domShared.trustedWeakRef,
    trustedWeakRefDeref = domShared.trustedWeakRefDeref,
    rangeTag = Symbol.toStringTag;
  // A new Range at (document, 0) cannot move on mutation. Only enlist
  // it when setting a boundary, never evict another live selection.
  const liveRanges = [], liveRangeLimit = 4096;
  const visitRanges = (visit) => {
    let kept = 0;
    for (let i = 0; i < liveRanges.length; i++) {
      const points = trustedWeakRefDeref(liveRanges[i]);
      if (!points) continue;
      liveRanges[kept++] = liveRanges[i];
      if (visit) {
        visit(points.start);
        visit(points.end);
      }
    }
    liveRanges.length = kept;
    if (!kept)
      domShared.rangeMutation = domShared.rangeSplit =
        domShared.rangeMerge = domShared.rangeReplace = null;
  };
  /* textContent and innerHTML are about to replace every child of
     `parent`: a boundary inside one moves to (parent, 0), without the
     child lists MutationObservers need. */
  const replaceRanges = (parent) => {
    let last, inside;
    visitRanges((point) => {
      if (point.node !== parent) {
        /* Boundaries share nodes: ask the DOM once per node. */
        if (point.node !== last)
          inside = contains(parent, last = point.node);
        if (!inside) return;
        point.node = parent;
      }
      point.offset = 0;
    });
  };
  const adjustRanges = (target, type, added, removed, previous, next,
                        oldValue, offset, count, length) => {
    if (type === "characterData") {
      count ??= oldValue?.length ?? 0;
      length ??= target.data.length;
      visitRanges((point) => {
        if (point.node !== target || point.offset <= offset) return;
        point.offset = point.offset <= offset + count
          ? offset : point.offset + length - count;
      });
    } else if (type === "childList" && (added.length || removed.length)) {
      let index, removedSet;
      const mutationIndex = () => {
        if (index !== undefined) return index;
        const children = target.childNodes;
        index = added.length ? indexOf(children, added[0]) : -1;
        if (index < 0) {
          index = next ? indexOf(children, next) : -1;
          if (index < 0 && previous) index = indexOf(children, previous) + 1;
          /* A move can already have reinserted the removed node in the
             final list. Recover its removal position without that node. */
          if (!added.length && removed.length === 1 && index > 0) {
            const moved = indexOf(children, removed[0]);
            if (moved >= 0 && moved < index) index--;
          }
        }
        if (index < 0) index = 0;
        return index;
      };
      let last, lastRemoved;
      const wasRemoved = (node) => node === last ? lastRemoved
        : (lastRemoved = removedFrom(last = node));
      const removedFrom = (node) => {
        if (removed.length === 1) return contains(removed[0], node);
        if (!removedSet) {
          removedSet = new Set();
          for (let i = 0; i < removed.length; i++)
            add(removedSet, removed[i]);
        }
        for (let at = node, depth = 0; at && depth < ancestorLimit;
             at = at.parentNode, depth++)
          if (has(removedSet, at)) return true;
        return false;
      };
      visitRanges((point) => {
        if (point.node !== target) {
          if (removed.length && wasRemoved(point.node)) {
            point.node = target;
            point.offset = mutationIndex();
          }
        } else if (point.offset > 0) {
          const at = mutationIndex();
          if (point.offset > at) {
            point.offset = Math.max(at, point.offset - removed.length);
            if (point.offset > at) point.offset += added.length;
          }
        }
      });
    }
  };
  const splitRanges = (node, offset, tail, parent) => {
    const index = indexOf(parent.childNodes, tail);
    visitRanges((point) => {
      if (point.node === node && point.offset > offset) {
        point.node = tail;
        point.offset -= offset;
      } else if (point.node === parent && point.offset === index) {
        point.offset++;
      }
    });
  };
  const mergeRanges = (node, previous, offset, parent) => {
    let index;
    visitRanges((point) => {
      if (point.node === node) {
        point.node = previous;
        point.offset += offset;
      } else if (point.node === parent &&
          point.offset === (index ??= indexOf(parent.childNodes, node))) {
        point.node = previous;
        point.offset = offset;
      }
    });
  };
  const nodeExtent = (node) => isCharacterDataNode(node)
    ? node.data.length : node?.childNodes?.length || 0;
  const boundedOffset = (node, value) => {
    if (!(node instanceof Node)) throw new TypeError("Node required");
    value = value >>> 0;
    if (node.nodeType === Node.DOCUMENT_TYPE_NODE)
      throw new DOMException("Invalid range container", "InvalidNodeTypeError");
    if (value > nodeExtent(node))
      throw new DOMException("Invalid range offset", "IndexSizeError");
    return value;
  };
  const ancestor = (left, right) => {
    const seen = new Set();
    for (
      let at = left, steps = 0;
      at && steps < ancestorLimit;
      at = at.parentNode, steps++
    )
      seen.add(at);
    for (
      let at = right, steps = 0;
      at && steps < ancestorLimit;
      at = at.parentNode, steps++
    )
      if (seen.has(at)) return at;
    return document;
  };
  /* Whether boundary point (node, offset) is after (other, otherOffset), or
     in another tree (a range across trees collapses as if it were). */
  const boundaryAfter = (node, offset, other, otherOffset) =>
    node !== other &&
      node.compareDocumentPosition(other) & Node.DOCUMENT_POSITION_DISCONNECTED
      ? true
      : compareBoundaryPoints(node, offset, other, otherOffset) > 0;
  const isTextNode = (node) =>
    node?.nodeType === Node.TEXT_NODE ||
    node?.nodeType === Node.CDATA_SECTION_NODE;
  /* The next node in tree order after `node` and its descendants. */
  const followingNode = (node) => {
    for (let at = node, steps = 0; at && steps < ancestorLimit; steps++) {
      if (at.nextSibling) return at.nextSibling;
      at = at.parentNode;
    }
    return null;
  };
  /* DOM's boundary-point comparison: -1 before, 0 equal, 1 after. */
  const compareBoundaryPoints = (node, offset, otherNode, otherOffset) => {
    if (node === otherNode)
      return offset === otherOffset ? 0 : offset < otherOffset ? -1 : 1;
    const position = node.compareDocumentPosition(otherNode);
    if (position & Node.DOCUMENT_POSITION_PRECEDING)
      return -compareBoundaryPoints(otherNode, otherOffset, node, offset);
    if (position & Node.DOCUMENT_POSITION_CONTAINED_BY) {
      let child = otherNode;
      for (let steps = 0; child && child.parentNode !== node &&
           steps < ancestorLimit; steps++)
        child = child.parentNode;
      const index = indexOf(node.childNodes, child);
      return index < offset ? 1 : -1;
    }
    return -1;
  };
  /* The DOM standard's "extract" and "clone the contents" of a range.
     Partially contained ancestors are cloned shallowly and filled from a
     subrange; contained children are moved (or deep-cloned). chatgpt.com's
     streaming renderer extracts ranges that start and end in different
     elements to commit an answer's final text. */
  const isCharacterDataNode = (node) =>
      node?.nodeType === Node.TEXT_NODE ||
      node?.nodeType === Node.CDATA_SECTION_NODE ||
      node?.nodeType === Node.COMMENT_NODE ||
      node?.nodeType === Node.PROCESSING_INSTRUCTION_NODE,
    rangeNodeLength = (node) =>
      isCharacterDataNode(node) ? node.data.length : node.childNodes.length,
    inclusiveAncestor = (ancestorNode, node) =>
      ancestorNode === node || !!ancestorNode?.contains?.(node),
    rangeContents = (range, extract, depth) => {
      if (depth > ancestorLimit)
        throw new DOMException("Range is too deeply nested",
                               "NotSupportedError");
      const start = range.startContainer, startOffset = range.startOffset,
        end = range.endContainer, endOffset = range.endOffset,
        owner = start.ownerDocument || document,
        fragment = owner.createDocumentFragment();
      if (range.collapsed) return fragment;
      if (start === end && isCharacterDataNode(start)) {
        const clone = start.cloneNode(false);
        clone.data = start.data.substring(startOffset, endOffset);
        fragment.appendChild(clone);
        if (extract) start.deleteData(startOffset, endOffset - startOffset);
        return fragment;
      }
      let common = start;
      for (let steps = 0; !inclusiveAncestor(common, end); steps++) {
        if (!common.parentNode || steps > ancestorLimit)
          throw new DOMException("Range has no common ancestor",
                                 "NotSupportedError");
        common = common.parentNode;
      }
      const children = [...common.childNodes];
      const firstPartial = inclusiveAncestor(start, end) ? null
        : children.find((child) => inclusiveAncestor(child, start)) || null;
      const lastPartial = inclusiveAncestor(end, start) ? null
        : children.find((child) => inclusiveAncestor(child, end)) || null;
      const contained = children.filter((child, index) =>
        compareBoundaryPoints(common, index, start, startOffset) >= 0 &&
        compareBoundaryPoints(common, index + 1, end, endOffset) <= 0 &&
        child !== firstPartial && child !== lastPartial);
      if (contained.some((child) => child.nodeType === Node.DOCUMENT_TYPE_NODE))
        throw new DOMException("Range contains a doctype",
                               "HierarchyRequestError");
      let newNode = start, newOffset = startOffset;
      if (extract && !inclusiveAncestor(start, end)) {
        let reference = start;
        for (let steps = 0; reference.parentNode &&
             !inclusiveAncestor(reference.parentNode, end) &&
             steps < ancestorLimit; steps++)
          reference = reference.parentNode;
        newNode = reference.parentNode;
        newOffset = indexOf(newNode.childNodes, reference) + 1;
      }
      if (extract) {
        range.setStart(newNode, newOffset);
        range.setEnd(newNode, newOffset);
      }
      const partial = (child, fromStart) => {
        if (isCharacterDataNode(child)) {
          const clone = child.cloneNode(false);
          if (fromStart) {
            clone.data = start.data.substring(startOffset);
            if (extract)
              start.deleteData(startOffset, start.data.length - startOffset);
          } else {
            clone.data = end.data.substring(0, endOffset);
            if (extract) end.deleteData(0, endOffset);
          }
          fragment.appendChild(clone);
          return;
        }
        const clone = child.cloneNode(false), sub = new Range();
        fragment.appendChild(clone);
        if (fromStart) {
          sub.setStart(start, startOffset);
          sub.setEnd(child, rangeNodeLength(child));
        } else {
          sub.setStart(child, 0);
          sub.setEnd(end, endOffset);
        }
        clone.appendChild(rangeContents(sub, extract, depth + 1));
      };
      if (firstPartial) partial(firstPartial, true);
      for (const child of contained)
        fragment.appendChild(extract ? child : child.cloneNode(true));
      if (lastPartial) partial(lastPartial, false);
      return fragment;
    },
    /* Direct DOM "delete the contents" of a range without allocating a
       throwaway DocumentFragment, cloning partial ancestors, or wrapping
       siblings outside [startOffset, endOffset) for same-container ranges.
       Takes the boundary points; `range` (the caller's, collapsed here) is
       null for a partially contained level, which needs no live range of
       its own: its points are read once, before anything is removed. */
    deleteRangeContents = (start, startOffset, end, endOffset, range, depth) => {
      if (depth > ancestorLimit)
        throw new DOMException("Range is too deeply nested",
                               "NotSupportedError");
      if (start === end && startOffset === endOffset) return;
      if (start === end && isCharacterDataNode(start)) {
        start.deleteData(startOffset, endOffset - startOffset);
        return;
      }
      if (start === end) {
        const list = start.childNodes,
          count = Math.min(endOffset, list.length) - startOffset;
        if (count <= 0) return;
        const targets = [];
        for (let i = 0; i < count; i++) {
          const item = list[startOffset + i];
          if (item.nodeType === Node.DOCUMENT_TYPE_NODE)
            throw new DOMException("Range contains a doctype",
                                   "HierarchyRequestError");
          targets.push(item);
        }
        if (range) {
          range.setStart(start, startOffset);
          range.setEnd(start, startOffset);
        }
        for (let i = 0; i < targets.length; i++)
          if (targets[i].parentNode === start) start.removeChild(targets[i]);
        return;
      }
      let common = start;
      for (let steps = 0; !inclusiveAncestor(common, end); steps++) {
        if (!common.parentNode || steps > ancestorLimit)
          throw new DOMException("Range has no common ancestor",
                                 "NotSupportedError");
        common = common.parentNode;
      }
      const children = [...common.childNodes];
      const firstPartial = inclusiveAncestor(start, end) ? null
        : children.find((child) => inclusiveAncestor(child, start)) || null;
      const lastPartial = inclusiveAncestor(end, start) ? null
        : children.find((child) => inclusiveAncestor(child, end)) || null;
      const contained = children.filter((child, index) =>
        compareBoundaryPoints(common, index, start, startOffset) >= 0 &&
        compareBoundaryPoints(common, index + 1, end, endOffset) <= 0 &&
        child !== firstPartial && child !== lastPartial);
      if (contained.some((child) => child.nodeType === Node.DOCUMENT_TYPE_NODE))
        throw new DOMException("Range contains a doctype",
                               "HierarchyRequestError");
      let newNode = start, newOffset = startOffset;
      if (!inclusiveAncestor(start, end)) {
        let reference = start;
        for (let steps = 0; reference.parentNode &&
             !inclusiveAncestor(reference.parentNode, end) &&
             steps < ancestorLimit; steps++)
          reference = reference.parentNode;
        newNode = reference.parentNode;
        newOffset = indexOf(newNode.childNodes, reference) + 1;
      }
      if (range) {
        range.setStart(newNode, newOffset);
        range.setEnd(newNode, newOffset);
      }
      const trimPartial = (child, fromStart) => {
        if (isCharacterDataNode(child)) {
          if (fromStart)
            start.deleteData(startOffset, start.data.length - startOffset);
          else
            end.deleteData(0, endOffset);
          return;
        }
        if (fromStart)
          deleteRangeContents(start, startOffset, child,
                              rangeNodeLength(child), null, depth + 1);
        else
          deleteRangeContents(child, 0, end, endOffset, null, depth + 1);
      };
      if (firstPartial) trimPartial(firstPartial, true);
      for (let i = 0; i < contained.length; i++)
        if (contained[i].parentNode)
          contained[i].parentNode.removeChild(contained[i]);
      if (lastPartial) trimPartial(lastPartial, false);
    };
  class Range {
    #points;
    #live = false;
    constructor() {
      this.#points = {
        start: { node: document, offset: 0 },
        end: { node: document, offset: 0 },
      };
    }
    #track() {
      if (this.#live) return;
      if (liveRanges.length >= liveRangeLimit) visitRanges(null);
      if (liveRanges.length >= liveRangeLimit)
        throw new DOMException("Live range limit reached", "QuotaExceededError");
      push(liveRanges, new TrustedWeakRef(this.#points));
      this.#live = true;
      domShared.rangeMutation = adjustRanges;
      domShared.rangeSplit = splitRanges;
      domShared.rangeMerge = mergeRanges;
      domShared.rangeReplace = replaceRanges;
    }
    get startContainer() { return this.#points.start.node; }
    get startOffset() { return this.#points.start.offset; }
    get endContainer() { return this.#points.end.node; }
    get endOffset() { return this.#points.end.offset; }
    #setStart(node, offset) {
      this.#track();
      this.#points.start.node = node;
      this.#points.start.offset = offset;
    }
    #setEnd(node, offset) {
      this.#track();
      this.#points.end.node = node;
      this.#points.end.offset = offset;
    }
    get collapsed() {
      return (
        this.startContainer === this.endContainer &&
        this.startOffset === this.endOffset
      );
    }
    get commonAncestorContainer() {
      return ancestor(this.startContainer, this.endContainer);
    }
    /* A start after the end (or in another tree) collapses the range to
       it, and an end before the start likewise. */
    setStart(node, offset) {
      offset = boundedOffset(node, offset);
      this.#setStart(node, offset);
      if (boundaryAfter(node, offset, this.endContainer, this.endOffset)) {
        this.#setEnd(node, offset);
      }
    }
    setEnd(node, offset) {
      offset = boundedOffset(node, offset);
      this.#setEnd(node, offset);
      if (boundaryAfter(this.startContainer, this.startOffset, node, offset)) {
        this.#setStart(node, offset);
      }
    }
    setStartBefore(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const parent = node.parentNode;
      if (!parent)
        throw new DOMException("Node has no parent", "InvalidNodeTypeError");
      this.setStart(parent, indexOf(parent.childNodes, node));
    }
    setStartAfter(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const parent = node.parentNode;
      if (!parent)
        throw new DOMException("Node has no parent", "InvalidNodeTypeError");
      this.setStart(parent, indexOf(parent.childNodes, node) + 1);
    }
    setEndBefore(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const parent = node.parentNode;
      if (!parent)
        throw new DOMException("Node has no parent", "InvalidNodeTypeError");
      this.setEnd(parent, indexOf(parent.childNodes, node));
    }
    setEndAfter(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const parent = node.parentNode;
      if (!parent)
        throw new DOMException("Node has no parent", "InvalidNodeTypeError");
      this.setEnd(parent, indexOf(parent.childNodes, node) + 1);
    }
    collapse(toStart = false) {
      if (toStart) {
        this.#setEnd(this.startContainer, this.startOffset);
      } else {
        this.#setStart(this.endContainer, this.endOffset);
      }
    }
    selectNodeContents(node) {
      boundedOffset(node, 0);
      this.#setStart(node, 0);
      this.#setEnd(node, nodeExtent(node));
    }
    cloneRange() {
      const copy = new Range();
      copy.#setStart(this.startContainer, this.startOffset);
      copy.#setEnd(this.endContainer, this.endOffset);
      return copy;
    }
    extractContents() {
      return rangeContents(this, true, 0);
    }
    deleteContents() {
      deleteRangeContents(this.startContainer, this.startOffset,
                          this.endContainer, this.endOffset, this, 0);
    }
    cloneContents() {
      return rangeContents(this, false, 0);
    }
    /* DOM Parsing: parse with the start node (or its parent element) as
       the fragment parser's context, <body> for none or <html>. Unlike
       innerHTML, the scripts stay unstarted and script-inserted, so they
       run, under CSP, once the fragment is connected. Reddit's bundles
       build markup this way. */
    createContextualFragment(markup) {
      markup = String(markup);
      const node = this.startContainer,
        type = node?.nodeType,
        owner =
          type === Node.DOCUMENT_NODE ? node : node?.ownerDocument || document;
      let element =
        type === Node.ELEMENT_NODE
          ? node
          : type === Node.TEXT_NODE ||
              type === Node.CDATA_SECTION_NODE ||
              type === Node.COMMENT_NODE
            ? node.parentElement
            : null,
        name = String(element?.localName || "").toLowerCase();
      if (
        !element ||
        (name === "html" &&
          element.namespaceURI === "http://www.w3.org/1999/xhtml")
      )
        name = "body";
      if (owner !== document) {
        /* A script-side DOMParser/createHTMLDocument document: its own
           bounded innerHTML copy. XML fragment parsing is not provided. */
        if (owner.contentType !== "text/html")
          throw new DOMException(
            "XML fragment parsing is not supported",
            "NotSupportedError",
          );
        const holder = owner.createElement(name),
          result = owner.createDocumentFragment();
        holder.innerHTML = markup;
        for (const child of [...holder.childNodes]) result.appendChild(child);
        return result;
      }
      const result = document.createDocumentFragment();
      if (!__tilefinchSetInnerHTML(result.__handle, markup, name))
        throw new DOMException(
          "Contextual fragment exceeds bounded parsing",
          "NotSupportedError",
        );
      return result;
    }
    selectNode(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const parent = node?.parentNode;
      if (!parent)
        throw new DOMException("Node has no parent", "InvalidNodeTypeError");
      const index = indexOf(parent.childNodes, node);
      this.#setStart(parent, index);
      this.#setEnd(parent, index + 1);
    }
    compareBoundaryPoints(how, source) {
      how = Number(how);
      if (!(source instanceof Range)) throw new TypeError("Range required");
      if (!(how >= 0 && how <= 3 && Number.isInteger(how)))
        throw new DOMException("Invalid comparison", "NotSupportedError");
      if (this.startContainer.getRootNode?.() !==
          source.startContainer.getRootNode?.())
        throw new DOMException("Ranges are in different trees", "WrongDocumentError");
      const ownEnd = how === 1 || how === 2,
        sourceEnd = how === 2 || how === 3;
      return compareBoundaryPoints(
        ownEnd ? this.endContainer : this.startContainer,
        ownEnd ? this.endOffset : this.startOffset,
        sourceEnd ? source.endContainer : source.startContainer,
        sourceEnd ? source.endOffset : source.startOffset,
      );
    }
    comparePoint(node, offset) {
      if (node?.getRootNode?.() !== this.startContainer.getRootNode?.())
        throw new DOMException("Node is in another tree", "WrongDocumentError");
      offset = boundedOffset(node, offset);
      if (compareBoundaryPoints(node, offset, this.startContainer,
                                this.startOffset) < 0) return -1;
      return compareBoundaryPoints(node, offset, this.endContainer,
                                   this.endOffset) > 0 ? 1 : 0;
    }
    isPointInRange(node, offset) {
      if (node?.getRootNode?.() !== this.startContainer.getRootNode?.())
        return false;
      return this.comparePoint(node, offset) === 0;
    }
    intersectsNode(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      if (domPosition(node, this.startContainer) &
          Node.DOCUMENT_POSITION_DISCONNECTED) return false;
      const parent = node.parentNode;
      if (!parent) return true;
      const offset = indexOf(parent.childNodes, node);
      return (
        compareBoundaryPoints(parent, offset, this.endContainer,
                              this.endOffset) < 0 &&
        compareBoundaryPoints(parent, offset + 1, this.startContainer,
                              this.startOffset) > 0
      );
    }
    insertNode(node) {
      if (!(node instanceof Node)) throw new TypeError("Node required");
      const container = this.startContainer,
        offset = this.startOffset,
        split = isTextNode(container),
        parent = split ? container.parentNode : container;
      if (!parent || node === container ||
          (!split && isCharacterDataNode(container)))
        throw new DOMException("Invalid range insertion", "HierarchyRequestError");
      let reference = split ? container : container.childNodes[offset] || null;
      __tilefinchValidatePreInsert(parent, node, reference);
      if (split) reference = container.splitText(offset);
      if (node === reference) reference = node.nextSibling;
      const count = node.nodeType === Node.DOCUMENT_FRAGMENT_NODE
        ? node.childNodes.length : 1;
      let end = reference
        ? indexOf(parent.childNodes, reference)
        : parent.childNodes.length;
      if (node.parentNode === parent &&
          indexOf(parent.childNodes, node) < end)
        end--;
      parent.insertBefore(node, reference);
      if (this.collapsed)
        this.#setEnd(parent, Math.min(end + count, parent.childNodes.length));
    }
    surroundContents(newParent) {
      if (!(newParent instanceof Node)) throw new TypeError("Node required");
      const common = this.commonAncestorContainer;
      for (const endpoint of [this.startContainer, this.endContainer]) {
        for (let at = endpoint, depth = 0; at && at !== common &&
             depth < ancestorLimit; at = at.parentNode, depth++) {
          if (!isTextNode(at))
            throw new DOMException("Range partly contains a non-Text node",
                                   "InvalidStateError");
        }
      }
      if (newParent.nodeType === Node.DOCUMENT_NODE ||
          newParent.nodeType === Node.DOCUMENT_TYPE_NODE ||
          newParent.nodeType === Node.DOCUMENT_FRAGMENT_NODE)
        throw new DOMException("Invalid range container", "InvalidNodeTypeError");
      const fragment = this.extractContents();
      if (newParent.firstChild) newParent.replaceChildren();
      this.insertNode(newParent);
      newParent.appendChild(fragment);
      this.selectNode(newParent);
    }
    /* The text of the Text nodes between the boundary points, with the
       start and end Text nodes cut at their offsets. */
    toString() {
      const start = this.startContainer, end = this.endContainer,
        startOffset = this.startOffset, endOffset = this.endOffset;
      if (start === end && isCharacterDataNode(start))
        return isTextNode(start)
          ? start.data.substring(startOffset, endOffset) : "";
      let text = isTextNode(start) ? start.data.substring(startOffset) : "",
        at = isCharacterDataNode(start)
          ? followingNode(start)
          : start.childNodes[startOffset] ?? followingNode(start);
      const stop = isCharacterDataNode(end)
        ? end
        : end.childNodes[endOffset] ?? followingNode(end);
      for (; at && at !== stop; at = at.firstChild || followingNode(at))
        if (isTextNode(at)) text += at.data;
      if (isTextNode(end) && end !== start)
        text += end.data.substring(0, endOffset);
      return text;
    }
    getBoundingClientRect() {
      let first;
      let left = Infinity, top = Infinity, right = -Infinity, bottom = -Infinity;
      this.#visitRects(box => {
        first ??= box;
        if (!box.width && !box.height) return;
        left = Math.min(left, box.left);
        top = Math.min(top, box.top);
        right = Math.max(right, box.right);
        bottom = Math.max(bottom, box.bottom);
      });
      return left === Infinity ? first ?? new DOMRect()
        : new DOMRect(left, top, right - left, bottom - top);
    }
    getClientRects() {
      const boxes = [];
      this.#visitRects(box => {
        if (boxes.length >= 4096 || (boxes.length >= 256 && !(boxes.length % 128)
            && !domShared.mayGrow(boxes.length)))
          throw new DOMException("Range rectangle limit reached", "QuotaExceededError");
        push(boxes, box);
      });
      return domShared.rectList(null, null, boxes);
    }
    #visitRects(emit) {
      const start = this.startContainer, end = this.endContainer;
      if (!start.isConnected || !end.isConnected) return;
      let at = isCharacterDataNode(start) ? start :
        start.childNodes[this.startOffset] ?? followingNode(start);
      const stop = isCharacterDataNode(end) ? followingNode(end) :
        end.childNodes[this.endOffset] ?? followingNode(end);
      for (let visits = 0; at && at !== stop; visits++) {
        if (visits >= 65536)
          throw new DOMException("Range traversal limit reached", "QuotaExceededError");
        if (isTextNode(at)) {
          let previous, resume = 0;
          for (;;) {
            const fields = domShared.rangeText(at, at === start ? this.startOffset : 0,
              at === end ? this.endOffset : 0xffffffff, resume);
            if (!fields) break;
            const endIndex = fields.length - fields.length % 4;
            for (let i = 0; i < endIndex; i += 4) {
              const x = fields[i], y = fields[i + 1], w = fields[i + 2], h = fields[i + 3];
              if (previous && previous.y === y && previous.height === h &&
                  x >= previous.right && x - previous.right <= h)
                previous.width = x + w - previous.x;
              else {
                if (previous) emit(previous);
                previous = new DOMRect(x, y, w, h);
              }
            }
            if (endIndex === fields.length || fields[endIndex] <= resume) break;
            resume = fields[endIndex];
          }
          if (previous) emit(previous);
        } else if (at instanceof Element && !contains(at, end) && at.parentNode &&
                   (contains(at.parentNode, start) || contains(at.parentNode, end))) {
          for (const rect of at.getClientRects()) emit(rect);
        }
        at = at.firstChild || followingNode(at);
      }
    }
    detach() {}
  }
  defineProperty(Range.prototype, rangeTag, {
    __proto__: null, configurable: true, value: "Range",
  });
  const names = ["START_TO_START", "START_TO_END", "END_TO_END", "END_TO_START"];
  for (let value = 0; value < names.length; value++) {
    const constant = { __proto__: null, value, enumerable: true };
    defineProperty(Range, names[value], constant);
    defineProperty(Range.prototype, names[value], constant);
  }
  domShared._rangeInterface = Range;
  globalThis.Range = Range;
});

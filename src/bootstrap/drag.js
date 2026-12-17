/* Optional, in-document only. No access to the OS clipboard or file system. */
(() => {
  const shared = __tilefinchRealmGlobal.__tilefinchDomShared;
  const trustedShare = __tilefinchRealmGlobal.__tilefinchTrustedEventShare,
    dispatch = trustedShare.dispatchBrowser,
    trustedEvent = trustedShare.trustedEvent;
  const { Map, String, MouseEvent, DOMException } = globalThis;
  const stores = new WeakMap();
  const format = name => {
    const type = String(name).toLowerCase();
    return type === 'text' ? 'text/plain' : type === 'url' ? 'text/uri-list' : type;
  };
  class DataTransfer {
    constructor() {
      stores.set(this, { data: new Map(), mode: 'write', size: 0 });
      this.dropEffect = 'none';
      this.effectAllowed = 'uninitialized';
    }
    get types() { return Object.freeze([...stores.get(this).data.keys()]); }
    get files() { return new FileList(); }
    setDragImage() {} // The embedding host draws its own pointer.
    getData(type) {
      const s = stores.get(this);
      return s.mode === 'protected' ? '' : s.data.get(format(type)) || '';
    }
    setData(type, value) {
      const s = stores.get(this), key = format(type), text = String(value);
      if (s.mode !== 'write') return;
      const used = s.size - (s.data.get(key) || '').length;
      if (key.length > 256 || text.length > 65536 - used ||
          (!s.data.has(key) && s.data.size >= 32))
        throw new DOMException('Drag data limit', 'QuotaExceededError');
      s.data.set(key, text);
      s.size = used + text.length;
    }
    clearData(type) {
      const s = stores.get(this);
      if (s.mode !== 'write') return;
      if (type === undefined) { s.data.clear(); s.size = 0; return; }
      const key = format(type);
      s.size -= (s.data.get(key) || '').length;
      s.data.delete(key);
    }
  }
  class DragEvent extends MouseEvent {
    constructor(type, options = {}) {
      super(type, options);
      this.dataTransfer = options?.dataTransfer ?? null;
    }
  }
  globalThis.DragEvent = DragEvent;
  globalThis.DataTransfer = DataTransfer;
  let pending, active, suppressClick = false;
  const send = (d, node, name, point, cancelable = true) =>
    dispatch(node, trustedEvent(new DragEvent(name, { ...point, dataTransfer:d.transfer,
      bubbles:true, composed:true, cancelable })));
  const over = (d, target, pt) => {
    if (target !== d.target) {
      if (target) send(d,target,'dragenter',pt);
      if (d.target) send(d,d.target,'dragleave',pt,false);
      d.target = target;
    }
    d.transfer.dropEffect = 'move';
    d.accept = target && !send(d,target,'dragover',pt) && d.transfer.dropEffect !== 'none';
  };
  shared.dragPointer = (phase, target, pt) => {
    if (phase === 2) {
      pending = active = null;
      suppressClick = false;
      for (let i=0; i<256 && target; i++, target=target.parentElement) {
        if (target.draggable) { pending = { source:target, start:pt }; break; }
      }
      return false;
    }
    if (phase === 5) {
      const skip = suppressClick;
      suppressClick = false;
      return skip;
    }
    if (phase === 1 && pending && pt.buttons) {
      const { source, start } = pending;
      if (Math.abs(pt.clientX-start.clientX) < 5 && Math.abs(pt.clientY-start.clientY) < 5)
        return false;
      pending = null;
      if (!source.isConnected) return false;
      const d = { source, target:null, transfer:new DataTransfer() };
      if (source.localName === 'a') d.transfer.setData('text/uri-list', source.href);
      if (!send(d, source, 'dragstart', start)) {
        const store = stores.get(d.transfer);
        store.data.clear();
        store.mode = 'protected';
        return false;
      }
      stores.get(d.transfer).mode = 'protected';
      active = d;
    }
    if (phase === 3 || phase === 4 || !pt.buttons) pending = null;
    const d = active;
    if (!d) return false;
    if (phase === 1 && pt.buttons && d.source.isConnected && send(d,d.source,'drag',pt)) {
      over(d, target, pt);
      return true;
    }
    active = null;
    suppressClick = true;
    const store = stores.get(d.transfer);
    try {
      /* The host can coalesce moves, and dragover itself can reorder the list. */
      if (phase === 3 && target !== d.target && d.source.isConnected) over(d, target, pt);
      if (phase === 3 && target && d.source.isConnected && target.isConnected && d.accept) {
        store.mode = 'read';
        if (send(d,target,'drop',pt)) d.transfer.dropEffect = 'none';
      } else {
        d.transfer.dropEffect = 'none';
        if (d.target) send(d,d.target,'dragleave',pt,false);
      }
      store.mode = 'protected';
      send(d,d.source,'dragend',pt,false);
    } finally { store.data.clear(); store.mode = 'protected'; }
    return true;
  };
})();

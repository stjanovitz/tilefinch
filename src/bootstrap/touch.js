/* Loaded only for views that can actually deliver contacts. The native host
   maps its opaque IDs to slots; pointer 1 remains the mouse. */
(() => {
  const shared = __tilefinchRealmGlobal.__tilefinchDomShared;
  const {dispatchBrowser, trustedEvent} = __tilefinchRealmGlobal.__tilefinchTrustedEventShare;
  const dispatch = (target, event) => dispatchBrowser(target, trustedEvent(event));
  const {PointerEvent, UIEvent, Element, DOMException, getComputedStyle} = globalThis;
  const contacts = new Map();
  shared.maxTouchPoints = 5;
  class Touch {
    constructor(init) {
      this.target = init.target;
      this.identifier = Number(init.identifier);
      for (const key of ["clientX","clientY","pageX","pageY","screenX","screenY",
                         "radiusX","radiusY","rotationAngle","force"])
        this[key] = Number(init[key]) || 0;
      Object.freeze(this);
    }
  }
  class TouchList {
    constructor(items = []) {
      let n = 0;
      for (const item of items) this[n++] = item;
      this.length = n;
      Object.freeze(this);
    }
    item(i) { return this[i >>> 0] ?? null; }
    *[Symbol.iterator]() { for (let i=0; i<this.length; i++) yield this[i]; }
  }
  class TouchEvent extends UIEvent {
    constructor(name, init = {}) {
      super(name, init);
      for (const key of ["touches","targetTouches","changedTouches"])
        this[key] = new TouchList(init[key]);
      for (const key of ["ctrlKey","shiftKey","altKey","metaKey"])
        this[key] = !!init[key];
    }
  }
  Object.assign(globalThis, {Touch, TouchList, TouchEvent});
  shared.installEventHandlers(["touchstart","touchmove","touchend","touchcancel"]);

  const send = (c, target, name) => dispatch(target, new PointerEvent(name, {
    ...c.point, pointerType:"touch", pointerId:c.id, isPrimary:c.id === 2,
    bubbles:true, composed:true, cancelable:name !== "pointercancel" && name.startsWith("pointer"),
  }));
  function capture(c, target) {
    const old = c.capture;
    if (old === target) return;
    c.capture = target;
    if (old) send(c, old, "lostpointercapture");
    if (target && c.capture === target) send(c, target, "gotpointercapture");
  }
  for (const method of ["setPointerCapture","releasePointerCapture","hasPointerCapture"]) {
    const mouse = Element.prototype[method];
    Element.prototype[method] = function(id) {
      id = Number(id);
      if (id === 1) return mouse.call(this,id);
      const c = contacts.get(id);
      if (method === "hasPointerCapture") return c?.capture === this;
      if (!c) throw new DOMException("Unknown pointer","NotFoundError");
      if (method === "setPointerCapture") capture(c,this);
      else if (c.capture === this) capture(c,null);
    };
  }
  function handlesPan(node) {
    for (let depth=0; node && depth<64; depth++,node=node.parentElement) {
      const action = getComputedStyle(node).touchAction;
      if (action === "none" || action === "pan-x") return true;
    }
    return false;
  }
  shared.touchPointer = (hit, phase, id, clientX, clientY, offsetX, offsetY) => {
    const down = phase === 11, move = phase === 10, end = phase >= 12;
    const cancel = phase === 13;
    if (down && id === 2) contacts.clear();
    const c = down ? { target:hit, id, capture:hit, pan:handlesPan(hit) } : contacts.get(id);
    if (!c) return false;
    const target = c.target;
    const point = c.point = {
      clientX,clientY,offsetX,offsetY,screenX:clientX,screenY:clientY,
      pageX:clientX+scrollX,pageY:clientY+scrollY,
      buttons:end ? 0 : 1,button:move ? -1 : 0,pressure:end ? 0 : 0.5,
    };
    c.touch = new Touch({...point,target,identifier:id,force:point.pressure,radiusX:1,radiusY:1});
    if (down) contacts.set(id,c);
    const to = c.capture || hit;
    if (down) send(c,to,"pointerover");
    const accepted = send(c,to,down ? "pointerdown" : move ? "pointermove" :
        cancel ? "pointercancel" : "pointerup");
    if (end) {
      contacts.delete(id);
      capture(c,null);
      send(c,to,"pointerout");
    }
    const touches = Array.from(contacts.values(), entry => entry.touch);
    const event = new TouchEvent(down ? "touchstart" : move ? "touchmove" :
        cancel ? "touchcancel" : "touchend", {
      bubbles:true, composed:true, cancelable:!cancel,
      touches, targetTouches:touches.filter(t => t.target === target), changedTouches:[c.touch],
    });
    return dispatch(target,event) && accepted && !(move && c.pan) && (!end ||
      hit === target || shared.clickOwner(hit) === shared.clickOwner(target));
  };
})();

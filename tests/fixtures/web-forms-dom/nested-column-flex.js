(() => {
  const rect = (name) => document.getElementById(name).getBoundingClientRect();
  const outer = rect("outer"), grow = rect("grow"), inner = rect("inner"), tail = rect("tail");
  const extra = rect("extra"), extraGrow = rect("extraGrow"),
    extraInner = rect("extraInner"), extraTail = rect("extraTail");
  const ok = outer.height === 200 && grow.height === 155 && inner.height === 155 &&
    tail.height === 40 && tail.top - outer.top === 160 &&
    extra.height === 200 && extraGrow.height === 113 && extraInner.height === 113 &&
    extraTail.top - extra.top === 118 && extraTail.height === 40;
  globalThis.pocSummary = ok ? "OK" : "FAIL " +
    [outer.height,grow.height,inner.height,tail.top-outer.top,tail.height,
     extra.height,extraGrow.height,extraInner.height,extraTail.top-extra.top,extraTail.height].join("/");
})();

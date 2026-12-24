// The page's markup defines y-a, parses two of them, defines another name,
// then parses a third.
globalThis.pocSummary = afterDefine === "a1,a2" ? "OK"
  : "FAIL after define: " + afterDefine;

(() => {
  const errors = [];
  const check = (name, ok) => { if (!ok) errors.push(name); };
  check("classic script sees its own src",
    globalThis.scriptSource ===
      "data:text/javascript,globalThis.scriptSource%3Ddocument.currentScript.src");
  for (const tag of ["script", "img", "iframe", "audio", "video", "source",
                     "track", "input", "embed", "frame"]) {
    const item = document.createElement(tag);
    check(tag + " absent", item.src === "");
    item.src = "relative.png";
    check(tag + " resolved", item.src === "https://forms.test/assets/relative.png");
    check(tag + " content attribute", item.getAttribute("src") === "relative.png");
    item.src = "";
    check(tag + " empty", item.src === "https://forms.test/assets/");
  }
  const script = document.createElement("script");
  script.src = "https://[invalid";
  check("invalid", script.src === "https://[invalid");
  document.querySelector("base").href = "/new-base/";
  script.src = "../script.js";
  check("new base", script.src === "https://forms.test/script.js");
  const URL = globalThis.URL;
  globalThis.URL = function () { throw new Error("not the browser resolver"); };
  try {
    check("captured resolver", script.src === "https://forms.test/script.js");
  } finally {
    globalThis.URL = URL;
  }
  globalThis.pocSummary = errors.length ? "FAIL " + errors.join(", ") : "OK";
})();

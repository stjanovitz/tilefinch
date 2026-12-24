// define() asks the document only for elements the new definition could
// upgrade. What it upgrades, and in which order, stays as if every
// candidate had been listed.
const failures = [], expect = (name, ok, got) => {
  if (!ok) failures.push(name + (got === undefined ? "" : ": " + got));
};
const host = document.getElementById("host"), log = [];
const define = (name, base = HTMLElement, options) =>
  customElements.define(name, class extends base {
    constructor() { super(); log.push("new " + this.id); }
    connectedCallback() { log.push("in " + this.id); }
  }, options);
host.innerHTML = "<y-a id=1></y-a><y-b id=2><y-a id=3></y-a></y-b>"
  + "<button is=Y-Button id=4></button><y-b id=5></y-b><y-a id=6></y-a>"
  + "<y-button id=7></y-button><p is=y-button id=8></p><y-ab id=9></y-ab>";
const shadow = host.attachShadow ? document.createElement("div") : null;
host.appendChild(shadow).attachShadow({ mode: "open" }).innerHTML =
  "<y-a id=10></y-a>";
define("y-a");
expect("tree order", log.join()
  === "new 1,in 1,new 3,in 3,new 6,in 6,new 10,in 10", log.join());
log.length = 0;
define("y-b");
expect("second definition", log.join() === "new 2,in 2,new 5,in 5",
  log.join());
log.length = 0;
define("y-button", HTMLButtonElement, { extends: "button" });
expect("customized built-in, any case", log.join() === "new 4,in 4",
  log.join());
log.length = 0;
// More unrelated candidates than one listing holds, before the match.
const many = document.createElement("div");
many.innerHTML = "<y-other></y-other>".repeat(4200) + "<y-late id=11></y-late>";
document.body.appendChild(many);
define("y-late");
expect("past the listing limit", log.join() === "new 11,in 11", log.join());
globalThis.pocSummary = failures.length ? "FAIL " + failures.join(" | ") : "OK";

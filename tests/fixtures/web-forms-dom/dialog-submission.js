(() => {
  const errors = [];
  const check = (name, ok) => { if (!ok) errors.push(name); };
  const host = document.getElementById("host");
  host.innerHTML = '<dialog><dialog><form method="DiAlOg" action="/must-not-load">' +
    '<input required><button value="yes">Yes</button><button>Unset</button>' +
    '<input type="image"></form></dialog></dialog><form method="dialog"><button></button></form>';
  const [outer, dialog] = host.querySelectorAll("dialog");
  const [form, outside] = host.querySelectorAll("form");
  const [accept, unset] = form.querySelectorAll("button");
  const [input, image] = form.querySelectorAll("input");
  const order = [];
  form.addEventListener("submit", (event) => order.push("submit:" + event.isTrusted));
  form.addEventListener("formdata", () => order.push("formdata"));
  // The close event is queued: it runs after this script, never inside it.
  dialog.addEventListener("close", () => order.push("close"));
  outer.showModal();
  dialog.showModal();
  form.requestSubmit(accept);
  check("invalid form stays open", dialog.open && order.length === 0);
  input.value = "valid";
  const cancel = (event) => event.preventDefault();
  form.addEventListener("submit", cancel, {once:true});
  form.requestSubmit(accept);
  check("cancelled submit stays open", dialog.open && order.join() === "submit:true");
  accept.click();
  check("normal click closes only closest", outer.open && !dialog.open);
  check("button value", dialog.returnValue === "yes");
  check("submit/formdata", order.join() === "submit:true,submit:true,formdata");
  if (dialog.open) {
    globalThis.pocSummary = "FAIL " + errors.join(", ");
    return;
  }
  dialog.showModal();
  form.submit();
  check("submit bypasses event and keeps result", !dialog.open &&
    dialog.returnValue === "yes" && order.at(-1) === "formdata" && !order.includes("close"));
  dialog.show();
  form.requestSubmit(unset);
  check("missing value keeps result", !dialog.open && dialog.returnValue === "yes");
  dialog.show();
  unset.value = "";
  form.requestSubmit(unset);
  check("explicit empty result", !dialog.open && dialog.returnValue === "");
  dialog.show();
  form.setAttribute("method", "get");
  accept.setAttribute("formmethod", "dialog");
  form.requestSubmit(accept);
  check("submitter override", !dialog.open && dialog.returnValue === "yes");
  dialog.show();
  form.addEventListener("formdata", () => {
    form.setAttribute("method", "dialog");
  }, {once:true});
  form.requestSubmit(image);
  check("formdata changes method; image coordinates use form convention",
    !dialog.open && dialog.returnValue === "0,0");
  const count = order.length;
  outside.requestSubmit(outside.querySelector("button"));
  check("no ancestor does not navigate", !globalThis.__tilefinchSubmitted);
  check("nothing more submitted", order.length === count);
  globalThis.pocSummary = errors.length ? "FAIL " + errors.join(", ") : "OK";
})();

// What a control's state answers to script: live :checked, reflected
// disabled, barred validity, stepping by every type that has steps,
// normalized date values, radio groups, long values and queued events.
const failures = [], expect = (name, ok) => { if (!ok) failures.push(name); };
const check = (name, read) => {
  try { expect(name, read()); } catch (error) { failures.push(name + ": " + error); }
};
const $ = (id) => document.getElementById(id);
$("host").innerHTML = '<form id=f><fieldset id=set disabled><input id=in></fieldset>'
  + '<input id=c type=checkbox><input id=r1 type=radio name=r checked>'
  + '<input id=r2 type=radio name=r checked><input id=t required>'
  + '<textarea id=long></textarea><input id=max maxlength=2></form>'
  + '<div id=pop popover>p</div><p>one<br>two</p><i hidden>no</i><p id=last>three</p>';

check(":checked follows the live state", () => {
  $("c").checked = true;
  return $("c").matches(":checked") && !$("c").hasAttribute("checked")
    && document.querySelectorAll("#f :checked").length === 2;
});
check("a markup radio group keeps the last", () => !$("r1").checked && $("r2").checked);
check("disabled reflects its own attribute", () =>
  !$("in").disabled && $("in").matches(":disabled"));
check("barred controls are never invalid", () => {
  const t = $("t");
  const open = t.willValidate && t.matches(":invalid");
  t.readOnly = true;
  const barred = !t.willValidate && t.checkValidity() && !t.matches(":invalid");
  t.readOnly = false;
  return open && barred;
});
check("a script's value is not too long", () => {
  $("max").value = "abcdef";
  return $("max").value === "abcdef" && !$("max").validity.tooLong;
});
check("a long value is kept", () => {
  const text = "ab".repeat(60000);
  $("long").value = text;
  return $("long").value === text;
});
check("form.elements is live and not an array", () => {
  const all = $("f").elements, before = all.length;
  $("f").append(document.createElement("input"));
  return !Array.isArray(all) && all.length === before + 1
    && all.namedItem("r") instanceof RadioNodeList;
});
const typed = (type, value = "", step = null) => {
  const input = document.createElement("input");
  input.type = type;
  if (step) input.setAttribute("step", step);
  input.value = value;
  return input;
};
for (const [type, value, step, count, after] of [
  ["date", "", null, 1, "1970-01-02"], ["date", "2024-02-28", null, 2, "2024-03-01"],
  ["month", "2023-12", null, 1, "2024-01"], ["week", "", null, 1, "1970-W02"],
  ["time", "10:59", null, 1, "11:00"], ["time", "23:59", null, 5, "23:59"],
  ["datetime-local", "2024-01-01T00:00", "3600", 1, "2024-01-01T01:00"],
  ["number", "1.1", "0.1", 2, "1.3"],
]) check(`stepUp ${type} ${value}`, () => {
  const input = typed(type, value, step);
  input.stepUp(count);
  return input.value === after;
});
check("datetime-local is normalized", () =>
  typed("datetime-local", "2020-02-28 10:30:00.500").value === "2020-02-28T10:30:00.5"
  && typed("datetime-local", "2020-02-28T10:30:00").value === "2020-02-28T10:30");
check("a month past the calendar is empty", () => {
  const input = typed("month");
  input.valueAsNumber = 86400000 * 3;
  return input.value === "";
});
check("activeElement leaves a disabled control at once", () => {
  $("t").focus();
  const had = document.activeElement === $("t");
  $("t").disabled = true;
  const gone = document.activeElement === document.body;
  $("t").disabled = false;
  return had && gone;
});
check("click returns nothing", () => $("c").click() === undefined);

const log = [];
for (const type of ["select", "toggle"])
  document.addEventListener(type, (event) => log.push(type), true);
$("max").setSelectionRange(1, 3);
$("max").setSelectionRange(1, 3);
$("pop").showPopover();
$("pop").hidePopover();
check("a control's selection is the selected text", () => String(getSelection()) === "bc");
expect("select and toggle are queued", log.length === 0);
setTimeout(() => {
  expect("queued once: " + log, log.join() === "select,toggle");
  globalThis.pocSummary = failures.length ? "FAIL " + failures.join(" | ") : "OK";
}, 40);

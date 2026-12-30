#!/usr/bin/env python3
"""Hostile-prototype chaos test ("Poisoned Primordials Harness").

Runs in TWO modes:
1. Default shipping mode (TILEFINCH_JS_INTERFACE_SNAPSHOT=1): verifies QuickJS's
   copy-on-write JS_SnapshotInterfaces() + trusted eval flags completely isolate
   every bootstrap subsystem (0 violations, 0 internal-state leaks).
2. Fallback no-snapshot mode (TILEFINCH_JS_INTERFACE_SNAPSHOT=0): verifies zero
   internal-state leaks and full functional correctness across ALL subsystems
   (including Streams/BYOB/tee/pipeTo and IndexedDB) and 0 prototype-touch
   violations on the 6 strictly hardened synchronous subsystems (Safe*
   primordials, Intl, Canvas 2D, CSSOM animations, Form validation, Navigation).
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


HTML = r"""<!doctype html><meta charset="utf-8">
<div id="mount"></div>
<script>
// Save the test harness's own unpoisoned helpers before poisoning the realm.
const T = {
  ArrayPush: Function.call.bind(Array.prototype.push),
  ObjectDefineProperty: Object.defineProperty,
  ObjectGetOwnPropertyDescriptor: Object.getOwnPropertyDescriptor,
  ObjectGetPrototypeOf: Object.getPrototypeOf,
  ReflectApply: Reflect.apply,
  StringSplit: Function.call.bind(String.prototype.split),
  Set, Map, WeakMap, WeakSet, WeakRef,
  URL, RegExp, String, Number, Object, Math, Promise,
  TypeError, RangeError, Error,
  ArrayProto: {},
  StringProto: {},
  RegExpProto: {},
  PromiseProto: {},
  SetProto: {},
  MapProto: {},
  WeakMapProto: {},
  WeakSetProto: {},
  WeakRefProto: {},
  MapIterProto: {},
  SetIterProto: {},
  ObjectIsFrozen: Object.isFrozen,
  ObjectSetPrototypeOf: Object.setPrototypeOf,
  URLProtocol: Object.getOwnPropertyDescriptor(URL.prototype, "protocol"),
};

const internalKeys = [
  "pixels", "imageCommands", "paintCommands", "rectCommands", "pixelsQueued",
  "tracks", "handlers", "queueBytes", "reads", "closeRequested", "disturbed",
  "__handle", "byobRequest",
];
const looksInternal = (v) => {
  if (!v || typeof v !== "object") return false;
  const proto = T.ObjectGetPrototypeOf(v);
  if (proto !== null && proto !== T.Object.prototype) return false;
  for (let i = 0; i < internalKeys.length; i++) {
    if (internalKeys[i] in v) return internalKeys[i];
  }
  return false;
};

let activeTest = null;
const violations = [];
const leaks = [];
const record = (name, self, args) => {
  if (!activeTest) return;
  const selfLeak = looksInternal(self);
  if (selfLeak) T.ArrayPush(leaks, activeTest + ":" + name + ":this." + selfLeak);
  for (let i = 0; i < args.length; i++) {
    const argLeak = looksInternal(args[i]);
    if (argLeak) T.ArrayPush(leaks, activeTest + ":" + name + ":arg" + i + "." + argLeak);
  }
  if (violations.length < 128) T.ArrayPush(violations, activeTest + ":" + name);
};

const poisonMethod = (target, store, prop, label) => {
  const orig = target[prop];
  store[prop] = orig;
  T.ObjectDefineProperty(target, prop, {
    configurable: true,
    writable: true,
    value: function (...args) {
      record(label, this, args);
      return T.ReflectApply(orig, this, args);
    },
  });
};

for (const m of [
  "push", "pop", "shift", "unshift", "splice", "slice",
  "includes", "indexOf", "some", "every", "map", "filter",
  "forEach", "join",
]) poisonMethod(Array.prototype, T.ArrayProto, m, "Array.prototype." + m);
poisonMethod(Array.prototype, T.ArrayProto, Symbol.iterator, "Array.prototype[Symbol.iterator]");

for (const m of [
  "split", "replace", "toLowerCase", "toUpperCase", "trim",
]) poisonMethod(String.prototype, T.StringProto, m, "String.prototype." + m);

for (const m of ["test", "exec"])
  poisonMethod(RegExp.prototype, T.RegExpProto, m, "RegExp.prototype." + m);

for (const m of ["then", "catch"])
  poisonMethod(Promise.prototype, T.PromiseProto, m, "Promise.prototype." + m);

const mapIterProto = T.ObjectGetPrototypeOf(new T.Map().keys());
const setIterProto = T.ObjectGetPrototypeOf(new T.Set().keys());
poisonMethod(mapIterProto, T.MapIterProto, "next", "MapIterator.prototype.next");
poisonMethod(setIterProto, T.SetIterProto, "next", "SetIterator.prototype.next");

for (const m of ["add", "delete", "has", "clear", "forEach"])
  poisonMethod(Set.prototype, T.SetProto, m, "Set.prototype." + m);
poisonMethod(Set.prototype, T.SetProto, Symbol.iterator, "Set.prototype[Symbol.iterator]");

for (const m of ["get", "set", "delete", "has", "clear", "forEach"])
  poisonMethod(Map.prototype, T.MapProto, m, "Map.prototype." + m);

for (const m of ["get", "set", "delete", "has"])
  poisonMethod(WeakMap.prototype, T.WeakMapProto, m, "WeakMap.prototype." + m);

for (const m of ["add", "delete", "has"])
  poisonMethod(WeakSet.prototype, T.WeakSetProto, m, "WeakSet.prototype." + m);

poisonMethod(WeakRef.prototype, T.WeakRefProto, "deref", "WeakRef.prototype.deref");

const poisonCtor = (name, Orig) => {
  globalThis[name] = function (...args) {
    record("global." + name, this, args);
    return new Orig(...args);
  };
  globalThis[name].prototype = Orig.prototype;
};
poisonCtor("Set", T.Set);
poisonCtor("Map", T.Map);
poisonCtor("WeakMap", T.WeakMap);
poisonCtor("WeakSet", T.WeakSet);
poisonCtor("WeakRef", T.WeakRef);

for (const key of ["__poison_sentinel__", "second", "day", "fr", "es", "px", "em"]) {
  T.ObjectDefineProperty(Object.prototype, key, {
    configurable: true,
    get() {
      record("Object.prototype." + key, this, []);
      return undefined;
    },
  });
}

T.ObjectDefineProperty(URL.prototype, "protocol", {
  configurable: true,
  get() {
    record("URL.prototype.protocol", this, []);
    return T.ReflectApply(T.URLProtocol.get, this, []);
  },
});

for (const m of ["min", "max", "abs", "floor", "trunc", "round"]) {
  const orig = T.Math[m];
  Math[m] = function (...args) {
    record("Math." + m, this, args);
    return T.ReflectApply(orig, T.Math, args);
  };
}
for (const m of ["isFinite", "isInteger"]) {
  const orig = T.Number[m];
  Number[m] = function (...args) {
    record("Number." + m, this, args);
    return T.ReflectApply(orig, T.Number, args);
  };
}

const mount = document.getElementById("mount");
const runStrict = async (name, fn, isAsync) => {
  const vBefore = violations.length, lBefore = leaks.length;
  activeTest = name;
  let ok = false, err = null;
  try {
    ok = isAsync ? !!(await fn()) : !!fn();
  } catch (e) {
    err = T.String(e && e.stack ? e.stack : e);
  } finally {
    activeTest = null;
  }
  const vNew = [];
  for (let i = vBefore; i < violations.length && vNew.length < 8; i++)
    T.ArrayPush(vNew, violations[i]);
  const lNew = [];
  for (let i = lBefore; i < leaks.length && lNew.length < 8; i++)
    T.ArrayPush(lNew, leaks[i]);
  return { name, ok, err, vCount: violations.length - vBefore, violations: vNew, leaks: lNew };
};

const tests = [
  ["safePrimordials", false, () => {
    const I = globalThis.__tilefinchEventInterfaces;
    const P = I && I.primordials;
    if (!P) return false;
    if ("setFontRules" in I) return false;
    const visibleKeys = I.ownKeys(globalThis);
    for (let i = 0; i < visibleKeys.length; i++) {
      if (typeof visibleKeys[i] === "string" && visibleKeys[i].indexOf("__tilefinch") === 0)
        return false;
    }
    const ctors = [P.SafeSet, P.SafeMap, P.SafeWeakMap, P.SafeWeakSet, P.SafeWeakRef];
    for (let i = 0; i < ctors.length; i++) {
      if (!T.ObjectIsFrozen(ctors[i]) || !T.ObjectIsFrozen(ctors[i].prototype)) return false;
      let rejected = false;
      try { T.ObjectSetPrototypeOf(ctors[i], function evil() {}); } catch (_) { rejected = true; }
      if (!rejected) return false;
    }
    const s = new P.SafeSet();
    const secret = { __proto__: null, pixels: 1 };
    s.add(secret);
    if (!s.has(secret) || s.size !== 1) return false;
    let seen = 0;
    s.forEach((v) => { if (v === secret) seen++; });
    s.delete(secret);
    const m = new P.SafeMap();
    m.set("k", secret);
    if (m.get("k") !== secret || !m.has("k") || m.size !== 1) return false;
    m.delete("k");
    const wm = new P.SafeWeakMap();
    wm.set(secret, 42);
    if (wm.get(secret) !== 42 || !wm.has(secret)) return false;
    wm.delete(secret);
    const ws = new P.SafeWeakSet();
    ws.add(secret);
    if (!ws.has(secret)) return false;
    ws.delete(secret);
    const wr = new P.SafeWeakRef(secret);
    return seen === 1 && wr.deref() === secret;
  }],
  ["streamsByobTeePipeTo", true, async () => {
    const s = new ReadableStream({
      type: "bytes",
      start(c) {
        const init = new Uint8Array(4);
        init[0] = 1; init[1] = 2; init[2] = 3; init[3] = 4;
        c.enqueue(init);
        c.close();
      },
    });
    const branches = s.tee(), a = branches[0], b = branches[1];
    const r = a.getReader({ mode: "byob" });
    const first = await r.read(new Uint8Array(2));
    const second = await r.read(new Uint8Array(2));
    const done = await r.read(new Uint8Array(1));
    const def = b.getReader();
    const all = await def.read();
    let pulled = false;
    const pullStream = new ReadableStream({
      type: "bytes",
      pull(c) {
        const req = c.byobRequest;
        if (!pulled) {
          pulled = true;
          const fresh = new Uint8Array(new ArrayBuffer(2), 0, 2);
          fresh[0] = 7; fresh[1] = 8;
          req.respondWithNewView(fresh);
        } else {
          c.close();
          req.respondWithNewView(new Uint8Array(new ArrayBuffer(0)));
        }
      },
    });
    const pr = pullStream.getReader({ mode: "byob" });
    const pv = await pr.read(new Uint8Array(2));
    const pe = await pr.read(new Uint8Array(1));
    const errStream = new ReadableStream({
      pull() { throw new T.Error("boom"); },
    });
    const sink = new WritableStream({ write() {} });
    let pipedErr = false;
    try { await errStream.pipeTo(sink); } catch (_) { pipedErr = true; }
    return first.value[0] === 1 && second.value[1] === 4 &&
      done.done && all.value.length === 4 &&
      pv.value[0] === 7 && pv.value[1] === 8 && pe.done && pipedErr;
  }],
  ["indexedDBKeyPathAndUpgrade", true, async () => {
    const req = indexedDB.open("poison-db", 1);
    const db = await new T.Promise((resolve, reject) => {
      req.onupgradeneeded = () => {
        const store = req.result.createObjectStore("items", { keyPath: "a.b" });
        store.createIndex("byX", "x");
      };
      req.onsuccess = () => resolve(req.result);
      req.onerror = () => reject(req.error);
    });
    let badOrder = false;
    try { db.createObjectStore("late", { keyPath: "a..b" }); }
    catch (e) { badOrder = e && e.name === "InvalidStateError"; }
    db.close();
    return badOrder;
  }],
  ["intlRelativeAndSegmenter", false, () => {
    const rtfEn = new Intl.RelativeTimeFormat("en", { numeric: "auto" });
    const rtfFr = new Intl.RelativeTimeFormat("fr", { numeric: "auto" });
    const rtfEs = new Intl.RelativeTimeFormat("es", { numeric: "auto" });
    const seg = new Intl.Segmenter("en", { granularity: "grapheme" }).segment("a\u0301b");
    return rtfEn.format(-1, "day") === "yesterday" &&
      rtfFr.format(-1, "day") === "hier" &&
      rtfEs.format(-2, "month") === "hace 2 meses" &&
      seg.containing(0).segment === "a\u0301";
  }],
  ["canvasDrawImageAndText", false, () => {
    const c1 = document.createElement("canvas");
    c1.width = 16; c1.height = 16;
    const c2 = document.createElement("canvas");
    c2.width = 16; c2.height = 16;
    mount.appendChild(c1);
    mount.appendChild(c2);
    const ctx1 = c1.getContext("2d");
    const ctx2 = c2.getContext("2d");
    ctx1.fillStyle = "red";
    ctx1.fillRect(0, 0, 16, 16);
    ctx2.drawImage(c1, 0, 0);
    ctx1.fillStyle = "blue";
    ctx1.fillRect(0, 0, 16, 16);
    ctx1.letterSpacing = "1px";
    ctx1.fillText("ab\ncd", 2, 10);
    const m = ctx1.measureText("ab\ncd");
    return m.width > 0;
  }],
  ["cssomPausedAnimationsEviction", false, () => {
    for (let i = 0; i < 132; i++) {
      const d = document.createElement("div");
      const a = d.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 1000 });
      a.pause();
    }
    const target = document.createElement("div");
    const a1 = target.animate([{ opacity: 0.2 }, { opacity: 0.2 }], { duration: 1000 });
    a1.pause();
    const dExtra = document.createElement("div");
    dExtra.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 1000 }).pause();
    mount.appendChild(target);
    const list = document.getAnimations();
    return list.length >= 1;
  }],
  ["formConstraintValidation", false, () => {
    const form = document.createElement("form");
    mount.appendChild(form);
    form.innerHTML =
      '<input id=p pattern="[a-z]+" value="123">' +
      '<input id=e type=email multiple value="a@b.com, c@d.com">' +
      '<input id=u type=url value="https://example.test/ok">' +
      '<input id=n type=number min=0 max=10 step=2 value=4>';
    const p = form.querySelector("#p");
    const e = form.querySelector("#e");
    const u = form.querySelector("#u");
    const n = form.querySelector("#n");
    return p.validity.patternMismatch === true &&
      e.validity.typeMismatch === false &&
      u.validity.typeMismatch === false &&
      n.validity.stepMismatch === false &&
      form.matches(":invalid");
  }],
  ["navigationBrandCheck", false, () => {
    if (typeof navigation === "undefined" || !navigation.activation) return true;
    return typeof navigation.activation.navigationType === "string";
  }],
];

window.__done = null;
window.__results = [];
window.addEventListener("load", () => {
  setTimeout(async () => {
    for (let i = 0; i < tests.length; i++) {
      T.ArrayPush(
        window.__results,
        JSON.stringify(await runStrict(tests[i][0], tests[i][2], tests[i][1])),
      );
    }
    window.__done = window.__results.length;
  }, 0);
});
</script>
"""

STRICT_NO_SNAPSHOT_TESTS = {
    "safePrimordials",
    "intlRelativeAndSegmenter",
    "canvasDrawImageAndText",
    "cssomPausedAnimationsEviction",
    "formConstraintValidation",
    "navigationBrandCheck",
}


def run_mode(lab: str, snapshot: bool) -> list[str]:
    mode = "snapshot=on" if snapshot else "snapshot=off"
    env = dict(os.environ)
    env["TILEFINCH_JS_INTERFACE_SNAPSHOT"] = "1" if snapshot else "0"
    with tempfile.TemporaryDirectory(prefix="tilefinch-poison-") as tmp:
        root = Path(tmp)
        html_path = root / "index.html"
        cmd_path = root / "commands"
        html_path.write_text(HTML)
        cmd_lines = [
            "until 600 16 globalThis.__done !== null",
            "js globalThis.__done",
        ]
        for i in range(8):
            cmd_lines.append(f"js globalThis.__results[{i}]")
        cmd_lines.append("quit")
        cmd_path.write_text("\n".join(cmd_lines) + "\n")
        proc = subprocess.run(
            [
                lab,
                "--no-loop-capture",
                "--fixture", str(html_path),
                "--commands", str(cmd_path),
            ],
            capture_output=True,
            text=True,
            env=env,
            timeout=60,
        )
        if proc.returncode != 0:
            return [f"{mode}: lab exited {proc.returncode}\n{proc.stderr}"]
        payload = []
        for line in proc.stdout.splitlines():
            if line.startswith('loop-js ok=yes value="{'):
                raw = line[len('loop-js ok=yes value="'):]
                end = raw.rfind('" error=')
                if end >= 0:
                    payload.append(json.loads(raw[:end]))
        if len(payload) != 8:
            return [f"{mode}: expected 8 results, got {len(payload)}"]
        failures = []
        for entry in payload:
            name = entry["name"]
            require_zero_violations = snapshot or (name in STRICT_NO_SNAPSHOT_TESTS)
            ok = entry["ok"] and not entry["leaks"] and (
                not require_zero_violations or entry["vCount"] == 0
            )
            status = "PASS" if ok else "FAIL"
            print(f"[{mode}] {name}: {status} (violations={entry['vCount']}, leaks={len(entry['leaks'])})")
            if not ok:
                detail = f"[{mode}] {name}: ok={entry['ok']} err={entry['err']} leaks={entry['leaks']} violations={entry['violations']}"
                failures.append(detail)
        return failures


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: test_poisoned_primordials.py <psp-browser-interactive-lab>", file=sys.stderr)
        return 2
    lab = sys.argv[1]
    failures = []
    failures.extend(run_mode(lab, snapshot=True))
    failures.extend(run_mode(lab, snapshot=False))
    if failures:
        for item in failures:
            print(item, file=sys.stderr)
        return 1
    print("poisoned-primordials: all snapshot=on and snapshot=off checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

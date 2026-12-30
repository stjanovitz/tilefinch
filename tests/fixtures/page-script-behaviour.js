/* Checks run by tests/test_page_script_behaviour.py in a page served over
   HTTP. Each entry is a name, what it computes, and what Chromium gives. */
const stage = document.getElementById("stage");
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const frame = () =>
  new Promise((done) => requestAnimationFrame(() => setTimeout(done, 20)));
const box = (style = "width:20px;height:20px") => {
  stage.innerHTML = `<div style="${style}">x</div>`;
  return stage.firstElementChild;
};
const opacity = (element) => getComputedStyle(element).opacity;
/* What each animation shows at the times given, out of 100. */
const sampled = (runs) => runs.map(([frames, options, times]) => {
  const element = box(), animation = element.animate(
    frames, { duration: 100, fill: "both", ...options });
  animation.pause();
  const seen = times.map((time) => {
    animation.currentTime = time;
    return Math.round(opacity(element) * 100) / 100;
  });
  animation.cancel();
  return seen.join();
}).join("|");
const colour = () => getComputedStyle(stage).color;
const RED = "#stage{color:rgb(255,0,0)}", BLUE = "#stage{color:rgb(0,0,255)}";
const red = "rgb(255, 0, 0)", blue = "rgb(0, 0, 255)", none = "rgb(0, 0, 0)";
const sheet = (css, attributes = {}) => {
  const style = document.createElement("style");
  for (const name in attributes) style.setAttribute(name, attributes[name]);
  style.textContent = css;
  document.head.append(style);
  return style;
};
const read = async (url, options) => {
  const response = await fetch(url, options);
  return [response.status, response.type, response.headers.get("content-type"),
    await response.text()].join("|");
};
const loaded = (source, type = "") =>
  new Promise((done) => {
    const script = document.createElement("script");
    script.type = type;
    script.src = source;
    script.onload = () => done("load");
    script.onerror = () => done("error");
    document.body.append(script);
  });
const flat = [{ opacity: 0.2 }, { opacity: 0.2 }];

const list = () => {
  const holder = document.createElement("div");
  let html = "<ul>";
  for (let at = 0; at < 150; at++)
    html += '<li class="row r' + at + '" data-at="' + at + '"><a href="/x/' +
      at + '">Item ' + at + "</a><span>text for item " + at + "</span></li>";
  holder.innerHTML = html + "</ul>";
  return holder;
};
const dropped = (make) => {
  const from = list(), html = from.innerHTML;
  let made = 0;
  for (let at = 0; at < 300; at++) made += make(from, html);
  return made;
};
globalThis.CHECKS = [
  /* <style media>, type and the disabled flags. */
  ["style media", async () => {
    const seen = [], style = sheet(RED, { media: "print" });
    await frame(); seen.push(colour());
    style.media = "screen"; await frame(); seen.push(colour());
    style.media = "print"; await frame(); seen.push(colour());
    style.remove(); await frame();
    return seen.join();
  }, [none, red, none].join()],
  ["style type", async () => {
    const seen = [], style = sheet(RED, { type: "text/plain" });
    await frame(); seen.push(colour());
    style.type = "text/css"; await frame(); seen.push(colour());
    style.remove(); await frame();
    return seen.join();
  }, [none, red].join()],
  ["style.disabled", async () => {
    const seen = [], style = sheet(RED);
    await frame(); seen.push(colour());
    style.disabled = true; await frame();
    seen.push(colour(), style.disabled, style.hasAttribute("disabled"));
    style.disabled = false; await frame(); seen.push(colour());
    style.remove(); await frame();
    return seen.join();
  }, [red, none, true, false, red].join()],
  ["sheet.disabled keeps its rules", async () => {
    const seen = [], style = sheet(RED), rules = style.sheet;
    rules.disabled = true; await frame();
    rules.insertRule(BLUE, 1); await frame();
    seen.push(colour(), rules.cssRules.length, rules.disabled);
    rules.disabled = false; await frame(); seen.push(colour());
    style.remove(); await frame();
    return seen.join();
  }, [none, 2, true, blue].join()],
  ["a reinserted style is enabled", async () => {
    const style = sheet(RED);
    style.disabled = true; await frame();
    style.remove(); document.head.append(style); await frame();
    const seen = [style.disabled, colour()];
    style.remove(); await frame();
    return seen.join();
  }, [false, red].join()],
  ["a constructed sheet is disabled", async () => {
    const seen = [], made = new CSSStyleSheet({ disabled: true });
    made.replaceSync(RED);
    document.adoptedStyleSheets = [made]; await frame();
    seen.push(made.disabled, colour());
    made.disabled = false; await frame(); seen.push(colour());
    document.adoptedStyleSheets = []; await frame();
    return seen.join();
  }, [true, none, red].join()],

  /* data: addresses. */
  ["fetch data text", () => read("data:text/plain,a%20b#c"),
    "200|basic|text/plain|a b"],
  ["fetch data default type", () => read("data:,hi"),
    "200|basic|text/plain;charset=US-ASCII|hi"],
  ["fetch data base64", () => read("data:text/plain; BASE64 ,aGVs%62G 8"),
    "200|basic|text/plain|hello"],
  ["fetch data bytes", async () => new Uint8Array(await (await fetch(
    "data:application/octet-stream;base64,AP/+gA==")).arrayBuffer()).join(),
    "0,255,254,128"],
  ["fetch data without a comma", () => read("data:text/plain").catch(
    (error) => error.name), "TypeError"],
  ["fetch data bad base64", () => read("data:;base64,a$b").catch(
    (error) => error.name), "TypeError"],
  ["XMLHttpRequest data", () => new Promise((done) => {
    const request = new XMLHttpRequest();
    request.open("GET", "data:application/json,[1,2]");
    request.responseType = "json";
    request.onload = () =>
      done([request.status, request.statusText, ...request.response].join());
    request.onerror = () => done("error");
    request.send();
  }), "200,OK,1,2"],
  ["script data", async () => {
    globalThis.fromData = 0;
    return [await loaded("data:text/javascript,fromData=5"), fromData].join();
  }, "load,5"],
  ["long script data", async () => {
    globalThis.fromData = 0;
    return [await loaded("data:text/javascript;base64," +
      btoa("/*" + "x".repeat(9000) + "*/fromData=6")), fromData].join();
  }, "load,6"],
  ["script data without a comma", () => loaded("data:text/javascript"),
    "error"],
  ["import data", async () => {
    const nested = await import("data:text/javascript," +
      'import x from "data:text/javascript,export default 3";export default x+1');
    return nested.default;
  }, "4"],
  ["import data needs a script type", () => import(
    "data:text/plain,export default 1").then(() => "ok", (e) => e.name),
    "TypeError"],

  /* Element.animate. */
  ["animation without a fill reverts", async () => {
    const element = box(), animation = element.animate(flat, 60);
    await animation.finished; await sleep(40);
    return [opacity(element), element.style.opacity, animation.playState]
      .join();
  }, "1,,finished"],
  ["animation returns to the page's value", async () => {
    const element = box();
    element.style.opacity = "0.7";
    const animation = element.animate(flat, 120);
    await sleep(40);
    const during = element.style.opacity;
    element.style.opacity = "0.6";
    await animation.finished; await sleep(40);
    return [during, opacity(element), element.style.opacity].join();
  }, "0.7,0.6,0.6"],
  ["forwards holds until cancel", async () => {
    const element = box();
    const animation = element.animate(flat, { duration: 40, fill: "forwards" });
    await animation.finished; await sleep(40);
    const held = opacity(element);
    animation.cancel(); await sleep(40);
    return [held, opacity(element), animation.playState,
      animation.currentTime].join();
  }, "0.2,1,idle,"],
  ["cancel while running", async () => {
    const element = box(), animation = element.animate(flat, 3000);
    await sleep(60);
    const during = opacity(element), waiting = animation.finished;
    animation.cancel(); await sleep(40);
    return [during, opacity(element), animation.playState,
      await waiting.then(() => "ok", (error) => error.name)].join();
  }, "0.2,1,idle,AbortError"],
  ["finish and cancel events", async () => {
    const seen = [], element = box(), first = element.animate(flat, 40);
    first.onfinish = () => seen.push("onfinish");
    first.addEventListener("finish", (event) => seen.push(event.type));
    await sleep(200);
    const second = element.animate(flat, 3000);
    second.finished.catch(() => {});
    second.oncancel = () => seen.push("oncancel");
    second.cancel(); await sleep(40);
    return seen.join();
  }, "onfinish,finish,oncancel"],
  ["object keyframes", async () => {
    const element = box();
    const animation = element.animate(
      { opacity: [0, 1], transform: ["none", "translateX(40px)"] },
      { duration: 400 });
    animation.pause(); animation.currentTime = 200; await sleep(60);
    const box1 = element.getBoundingClientRect().x -
      stage.getBoundingClientRect().x;
    const seen = [opacity(element), box1];
    animation.finished.catch(() => {});
    animation.cancel();
    return seen.join();
  }, "0.5,20"],
  ["a held animation outlives the one under it", async () => {
    const element = box();
    const under = element.animate(flat, 500);
    const over = element.animate([{ opacity: 0.4 }, { opacity: 0.4 }], 120);
    await sleep(50);
    const seen = [opacity(element)];
    await over.finished; await sleep(40);
    seen.push(opacity(element));
    await under.finished; await sleep(40);
    seen.push(opacity(element));
    return seen.join();
  }, "0.4,0.2,1"],
  ["an important value outranks an animation", async () => {
    const element = box();
    element.style.setProperty("opacity", "0.6", "important");
    const animation = element.animate(flat, 80);
    await sleep(40);
    const during = opacity(element);
    await animation.finished; await sleep(40);
    return [during, opacity(element),
      element.style.getPropertyPriority("opacity")].join();
  }, "0.6,0.6,important"],
  ["commitStyles", async () => {
    const element = box();
    const animation = element.animate(flat, { duration: 40, fill: "forwards" });
    await animation.finished;
    animation.commitStyles(); animation.cancel(); await sleep(40);
    return [opacity(element), element.style.opacity].join();
  }, "0.2,0.2"],
  ["every keyframe, offset and easing", () => sampled([
    [[{ opacity: 0 }, { opacity: 1 }, { opacity: 0 }], {}, [25, 50, 75]],
    [[{ opacity: 0 }, { opacity: 1, offset: 0.2 }, { opacity: 0.5 }], {},
      [10, 20, 60]],
    [{ opacity: [0, 1] }, { easing: "steps(4)" }, [10, 30, 80]],
    [{ opacity: [0, 1] }, { easing: "ease-in" }, [50]],
    [{ opacity: [0, 1] }, { easing: "linear(0, 0.25, 1)" }, [50]],
    [[{ opacity: 0, easing: "step-end" }, { opacity: 1 }], {}, [90, 100]],
  ]), "0.5,1,0.5|0.5,1,0.75|0,0.25,0.75|0.31|0.25|0,1"],
  ["animation timing", () => sampled([
    [{ opacity: [0, 1] }, { iterations: 0.5 }, [25, 90]],
    [{ opacity: [0, 1] }, { iterations: 20 }, [950, 1550]],
    [{ opacity: [0, 1] }, { iterations: Infinity }, [100050]],
    [{ opacity: [0, 1] }, { iterationStart: 0.5 }, [0, 25]],
    [{ opacity: [0, 1] }, { delay: -50 }, [0, 25]],
    [{ opacity: [0, 1] }, { iterations: 2, direction: "alternate" },
      [25, 125, 200]],
    [{ opacity: [0.2, 1] }, { delay: 50, fill: "forwards" }, [0, 50, 150]],
  ]), "0.25,0.5|0.5,0.5|0.5|0.5,0.75|0.5,0.75|0.25,0.75,0|1,0.2,1"],
  ["animation rates and refused input", () => {
    const element = box(), up = { opacity: [0, 1] }, seen = [],
      animation = element.animate(up, 1000);
    animation.playbackRate = 0;
    seen.push(animation.playbackRate, animation.playState);
    animation.playbackRate = -1;
    seen.push(animation.playbackRate);
    animation.cancel();
    for (const [frames, options] of [[up, { duration: -1 }],
      [up, { iterations: -1 }], [up, { fill: "x" }],
      [[{ opacity: 0, offset: 2 }], 1],
      [[{ opacity: 0, offset: 0.5 }, { opacity: 1, offset: 0.2 }], 1]])
      try {
        element.animate(frames, options); seen.push("taken");
      } catch (error) { seen.push(error.name); }
    return seen.join();
  }, "0,running,-1,TypeError,TypeError,TypeError,TypeError,TypeError"],
  ["mixed values", () => {
    const element = box(), mixed = (property, from, to) => {
      const animation = element.animate([{ [property]: from },
        { [property]: to }], 100);
      animation.pause(); animation.currentTime = 50;
      const value = getComputedStyle(element)[property];
      animation.cancel();
      return value;
    };
    stage.style.width = "200px";
    const seen = [mixed("color", "red", "rgba(0,0,255,0)"),
      mixed("zIndex", "1", "10"), mixed("width", "20px", "50%"),
      mixed("fontWeight", "normal", "bold"),
      mixed("letterSpacing", "normal", "4px"),
      mixed("transform", "translateX(-100%)", "translateX(20px)"),
      mixed("transform", "rotate(0deg)", "rotate(1turn)"),
      mixed("transform", "translate(0, 0)", "translateY(20px) scale(3)")];
    stage.style.width = "";
    return seen.join("|");
  }, "rgba(255, 0, 0, 0.5)|6|60px|550|2px|matrix(1, 0, 0, 1, 0, 0)" +
    "|matrix(-1, 0, 0, -1, 0, 0)|matrix(2, 0, 0, 2, 0, 10)"],
  ["animation interfaces", async () => {
    const element = box(), effect = new KeyframeEffect(element,
        { opacity: [0, 1] }, { duration: 100, fill: "both" }),
      animation = new Animation(effect), seen = [animation.playState];
    animation.pause(); animation.currentTime = 50;
    seen.push(opacity(element));
    effect.setKeyframes({ opacity: [0, 0.4] }); seen.push(opacity(element));
    effect.updateTiming({ duration: 200 }); seen.push(opacity(element));
    animation.cancel();
    const host = element.animate({ opacity: [0, 0.5] },
      { duration: 100, pseudoElement: "::before" });
    seen.push(host instanceof Animation, opacity(element),
      typeof document.timeline.currentTime);
    await host.finished;
    return seen.join();
  }, "idle,0.5,0.2,0.1,true,1,number"],
  ["an animation past the first seconds", async () => {
    const element = box(),
      animation = element.animate({ opacity: [0, 1] }, 10000);
    animation.currentTime = 5000; await sleep(80);
    const late = [animation.playState, Math.round(opacity(element) * 10)];
    animation.cancel();
    return late.join();
  }, "running,5"],
  ["prefixed style names", () => {
    const { style } = box();
    style.webkitLineClamp = "2"; style.webkitTransform = "scale(2)";
    style.setProperty("display", "-webkit-box");
    return [style.getPropertyValue("-webkit-line-clamp"), style.display,
      getComputedStyle(stage.firstElementChild).transform].join();
  }, "2,-webkit-box,matrix(2, 0, 0, 2, 0, 0)"],
  /* Transitions. */
  ["an element never shown has no style to change from", async () => {
    const seen = [], css = sheet(".tr{transition:opacity .04s}.tr.o{opacity:0}");
    for (const read of [false, true]) {
      const element = document.createElement("div"), log = [];
      element.className = "tr"; element.textContent = "x";
      stage.append(element);
      if (read) opacity(element);
      element.classList.add("o");
      for (const type of ["transitionrun", "transitionend"])
        element.addEventListener(type, () => log.push(type.slice(10)));
      await sleep(250);
      seen.push(log.join("+"));
    }
    css.remove();
    return seen.join();
  }, ",run+end"],
  ["a class set before insertion is no change", async () => {
    const css = sheet(".tl{transition:left .04s;position:relative;left:0}.tl.o{left:9px}"),
      element = document.createElement("div"), log = [];
    element.className = "tl"; element.textContent = "x";
    stage.append(element);
    element.offsetWidth;
    element.addEventListener("transitionrun", () => log.push("run"));
    await sleep(120);
    log.push("change"); element.classList.add("o");
    await sleep(120);
    css.remove();
    return log.join();
  }, "change,run"],
  ["more listeners than elements watched from above", async () => {
    const css = sheet(".tr{transition:opacity .04s}.tr.o{opacity:0}");
    stage.innerHTML = '<p class="tr">x</p>'.repeat(90);
    const all = [...stage.children], ended = new Set();
    for (const element of all)
      element.addEventListener("transitionend", () => ended.add(element));
    await sleep(80);
    for (const element of all) element.classList.add("o");
    await sleep(900);
    css.remove();
    return ended.size;
  }, "90"],
  ["a transition shorthand names its longhands", async () => {
    const css = sheet("#t{position:relative;inset:0;transition:inset .04s}#t.o{inset:4px}"), log = [];
    stage.innerHTML = '<div id="t">x</div>';
    const element = stage.firstChild;
    element.addEventListener("transitionend", (event) => log.push(event.propertyName));
    await sleep(80);
    element.classList.add("o");
    await sleep(300);
    css.remove();
    return log.sort().join();
  }, "bottom,left,right,top"],
  ["prefixed motion events", async () => {
    const css = sheet("@keyframes k{to{opacity:.5}}.tr{transition:opacity .04s}.tr.o{opacity:0}.an{animation:k .04s}"),
      log = [], both = box(), note = (event) => log.push(event.type);
    both.className = "tr";
    const old = both.cloneNode(true);
    stage.append(old);
    for (const type of ["webkitTransitionEnd", "transitionend"])
      both.addEventListener(type, note);
    old.addEventListener("webkitTransitionEnd", note);
    old.addEventListener("webkitAnimationEnd", note);
    await sleep(80);
    both.classList.add("o"); await sleep(250);
    old.classList.add("o"); await sleep(250);
    old.classList.add("an"); await sleep(250);
    /* A page's own event keeps to its name. */
    old.dispatchEvent(new Event("animationend"));
    css.remove();
    return log.join();
  }, "transitionend,webkitTransitionEnd,webkitAnimationEnd"],
  /* Trees a script drops: each loop makes far more than the page's memory in
     one task, so it finishes only if dropped trees are freed inside it. */
  ["dropped clones are freed", async () => dropped((from) =>
    from.cloneNode(true).childNodes.length), "300"],
  ["dropped innerHTML trees are freed", async () => dropped((from, html) => {
    const holder = document.createElement("div");
    holder.innerHTML = html;
    return holder.children.length;
  }), "300"],
  ["dropped range copies are freed", async () => dropped((from) => {
    const range = document.createRange();
    range.selectNodeContents(from);
    return range.cloneContents().childNodes.length;
  }), "300"],
  ["dropped parsed documents are freed", async () => dropped((from, html) =>
    new DOMParser().parseFromString(html, "text/html").body.children.length),
  "300"],
  ["dropped documents are freed", async () => dropped((from, html) => {
    const made = document.implementation.createHTMLDocument("");
    made.body.innerHTML = html;
    return made.body.children.length;
  }), "300"],
  /* What the script does keep, it keeps whole. */
  ["a kept node keeps its document", async () => {
    const kept = [];
    for (let at = 0; at < 40; at++) {
      const made = new DOMParser().parseFromString(
        "<title>t" + at + "</title><p id=p>x<b>y</b>", "text/html");
      made.mark = at;
      kept.push(at % 2 ? made.querySelector("p") : made.querySelector("b"));
    }
    dropped((from) => from.cloneNode(true).childNodes.length);
    await sleep(20);
    dropped((from) => from.cloneNode(true).childNodes.length);
    return kept.filter((node, at) => {
      const made = node.ownerDocument;
      return made !== document && made.mark === at && made.title === "t" + at
        && made.getElementById("p").contains(node)
        && node.firstChild.ownerDocument === made;
    }).length;
  }, "40"],
  ["a kept clone keeps its tree", async () => {
    const from = list(), kept = [];
    for (let at = 0; at < 6; at++) {
      const clone = from.cloneNode(true);
      clone.firstChild.lastChild.tag = at;
      clone.firstChild.lastChild.addEventListener("ping", (event) => {
        event.target.pinged = at;
      });
      kept.push(clone);
    }
    dropped((source) => source.cloneNode(true).childNodes.length);
    return kept.map((clone) => {
      const last = clone.firstChild.lastChild;
      last.dispatchEvent(new Event("ping"));
      return [last.tag, last.pinged, clone.outerHTML === from.outerHTML];
    }).join(" ");
  }, "0,0,true 1,1,true 2,2,true 3,3,true 4,4,true 5,5,true"],
  ["outerHTML", async () => {
    const element = box(), svg = "http://www.w3.org/2000/svg";
    element.innerHTML = '<p title="a&amp;&quot;b">1 &lt; 2<br><img alt></p>' +
      "<template><i>t</i></template><!--c--><style>a>b{}</style>";
    const shape = element.appendChild(document.createElementNS(svg, "g"));
    const made = new DOMParser().parseFromString("<p>x", "text/html");
    element.removeAttribute("style");
    return [element.outerHTML, shape.outerHTML,
      element.querySelector("br").outerHTML,
      element.querySelector("style").outerHTML,
      document.createElement("input").outerHTML,
      made.documentElement.outerHTML].join("|");
  }, '<div><p title="a&amp;&quot;b">1 &lt; 2<br><img alt=""></p>' +
    "<template><i>t</i></template><!--c--><style>a>b{}</style><g></g></div>" +
    "|<g></g>|<br>|<style>a>b{}</style>|<input>" +
    "|<html><head></head><body><p>x</p></body></html>"],
  ["attribute objects keep identity, order and their document", async () => {
    const e = document.createElement('p');
    e.innerHTML = '<i id=a class=b title=c></i>';
    const i = e.firstChild, map = i.attributes, held = [...map], title = map.title;
    i.setAttribute('title', 'd'); i.setAttribute('lang', 'x');
    const live = title.value + map.length + (map.title === title) + (i.attributes === map);
    i.removeAttribute('class');
    const cls = held[1], gone = [cls.ownerElement, cls.ownerDocument === document, cls.value, cls.nodeType, Object.keys(cls).length].join();
    i.setAttribute('class', 'q');
    const made = document.createAttribute('Title'); made.value = 'z';
    const old = i.setAttributeNode(made);
    return [live, gone, held.length, map.class !== cls, i.getAttributeNames().join(), [...map].map((a) => a.name).join(),
      old === title, old.ownerElement, made.ownerElement === i, made.ownerDocument === document, i.title,
      title.localName, title.prefix, title.namespaceURI].join('|');
  }, 'd4truetrue|,true,b,2,0|3|true|id,title,lang,class|id,title,lang,class|true||true|true|z|title||'],
  ["removing attributes while walking them", async () => {
    const e = document.createElement('div');
    e.innerHTML = '<i a=1 b=2 c=3 d=4></i>';
    const i = e.firstChild; let seen = '';
    for (const at of [...i.attributes]) { seen += at.name; i.removeAttribute(at.name); }
    return seen + i.attributes.length + i.hasAttributes();
  }, 'abcd0false'],
  ["namespaced attributes keep their names beside plain ones", async () => {
    const e = document.createElementNS('http://www.w3.org/2000/svg', 'svg'), x = 'http://www.w3.org/1999/xlink';
    e.setAttribute('viewBox', '0 0 1 1'); e.setAttributeNS(x, 'xlink:href', '#a'); e.setAttribute('id', 'q');
    const h = e.getAttributeNodeNS(x, 'href');
    e.setAttributeNS(x, 'l:href', '#b');
    const text = [h.value, h.localName, h.prefix, e.getAttributeNames().join()].join();
    e.removeAttributeNS(x, 'href');
    return [text, h.ownerElement, h.ownerDocument === document, e.getAttributeNames().join()].join('|');
  }, '#b,href,xlink,viewBox,xlink:href,id||true|viewBox,id'],
  ["attributes of an adopted element answer with its document", async () => {
    const d = document.implementation.createHTMLDocument(''), e = document.createElement('b');
    e.setAttribute('id', 'k'); const a = e.attributes[0];
    d.adoptNode(e);
    const owned = a.ownerDocument === d;
    e.removeAttribute('id');
    return [owned, a.ownerDocument === d].join();
  }, 'true,true'],
  /* Shorthands stay whole here, where Chromium lists their longhands. */
  ["rule declarations read and write their block", async () => {
    const s = document.createElement('style');
    s.textContent = '.zz{color:red;margin:0 !important;background:url("a;b:c");color:blue} .zy{top:1px}';
    document.head.append(s);
    const [a, b] = s.sheet.cssRules, t = a.style;
    const read = [t.length, t[0], t.item(1), t.item(9), t.color, t.getPropertyValue('margin'), t.getPropertyPriority('margin'),
      t.getPropertyPriority('color'), t.background, [...t].join(), 'color' in t, 'setProperty' in t, t === a.style, t.setProperty === b.style.setProperty].join('|');
    t.setProperty('top', '2px', 'important'); t.removeProperty('background'); t.color = 'green';
    const text = a.cssText;
    t.cssText = 'left: 3px';
    const out = [read, text, a.cssText, b.style.cssText, b.style.top, Object.prototype.toString.call(t)].join('~');
    s.remove();
    return out;
  }, '14|background-image|background-position-x|color|blue|0px|important||url("a;b:c")|background-image,background-position-x,background-position-y,background-size,background-repeat,background-origin,background-clip,background-attachment,background-color,color,margin-top,margin-right,margin-bottom,margin-left|true|true|true|true~.zz { color: green; margin: 0px !important; top: 2px !important; }~.zz { left: 3px; }~top: 1px;~1px~[object CSSStyleDeclaration]'],
  ["attributes of an element whose document was not the page's", async () => {
    const e = new Document().createElementNS('http://www.w3.org/1999/xhtml', 'div');
    e.setAttribute('id', 'a');
    e.setAttributeNS('http://www.w3.org/1999/xlink', 'xlink:href', '#b');
    document.adoptNode(e); stage.append(e);
    e.setAttribute('title', 't'); e.removeAttribute('id');
    const seen = [...e.attributes].map((a) => a.name + '=' + a.value).join();
    e.remove();
    return seen + e.attributes.length + e.getAttributeNames();
  }, 'xlink:href=#b,title=t2xlink:href,title'],
  ["array methods over attributes are given the map", async () => {
    const e = document.createElement('i'), seen = [];
    e.setAttribute('a', 1); e.setAttribute('b', 2);
    Array.prototype.forEach.call(e.attributes, (a, i, map) => seen.push(map === e.attributes));
    return seen.join();
  }, 'true,true'],
  ["a listening element has no properties to copy", async () => {
    const e = document.createElement('b');
    e.addEventListener('click', () => {});
    return JSON.stringify(Object.assign({}, e)) + Object.keys(e).length + JSON.stringify({ ...e });
  }, '{}0{}'],
  ["data: addresses are parsed as URLs", async () => {
    const seen = [];
    for (const url of [' DATA:,x', 'da\tta:,y\n', 'data:,a#b', 'Data:text/plain,q%20'])
      seen.push(await fetch(url).then((r) => r.text(), (e) => e.name));
    return seen.join('|');
  }, 'x|y|a|q '],
  ["XMLHttpRequest for data: addresses", async () => {
    const seen = [];
    for (const url of ['DATA:text/plain,hi', ' data:,a#b', 'da\tta:,y\n'])
      seen.push(await new Promise((done) => {
        const request = new XMLHttpRequest();
        request.open('GET', url);
        request.onload = () => done(request.status + request.responseText);
        request.onerror = () => done('error');
        request.send();
      }));
    return seen.join();
  }, '200hi,200a,200y'],
  ["moveBefore keeps a frame whose sandbox changed", async () => {
    const from = document.createElement('div'), to = document.createElement('div'), f = document.createElement('iframe');
    f.srcdoc = '<p>1'; stage.innerHTML = ''; stage.append(from, to);
    let loads = 0; f.onload = () => loads++;
    from.append(f); await sleep(200);
    const inside = f.contentWindow;
    f.sandbox = 'allow-scripts'; to.moveBefore(f, null); await sleep(200);
    return loads + ',' + (inside === f.contentWindow);
  }, '1,true'],
  ["a data: module's fragment is not its source", async () => {
    const plain = await import('data:text/javascript,export default import.meta.url#zz');
    const encoded = await import('data:text/javascript;base64,ZXhwb3J0IGRlZmF1bHQgNw==#zz');
    return plain.default + '|' + encoded.default;
  }, 'data:text/javascript,export default import.meta.url#zz|7'],
  ["a refused data: module leaves the next ones alone", async () => {
    const long = '/*' + 'x'.repeat(6000) + '*/', seen = [];
    for (const source of ['syntax error', 'export default 1', 'syntax error', 'export default 2'])
      seen.push(await import('data:text/javascript,' + long + source).then((m) => m.default, (e) => e.name));
    return seen.join();
  }, 'SyntaxError,1,SyntaxError,2'],
  ["integrity of data: scripts", async () => {
    const run = (integrity, source) => new Promise((done) => {
      const script = document.createElement('script');
      script.integrity = integrity;
      script.src = 'data:text/javascript,' + encodeURIComponent(source);
      script.onload = () => done('load'); script.onerror = () => done('error');
      document.body.append(script);
    });
    return [await run('sha256-AAAA', '0'),
      await run('sha256-FSkkVFoJiDF7R9fbPdbLE4jE9T85j7FKDVfvsQKYGIk=', "globalThis.inl='yes';"),
      await run('', '0'), globalThis.inl].join();
  }, 'error,load,load,yes'],
  ["an animation handler set again runs last", async () => {
    const a = box().animate(flat, 1000); let seen = '';
    a.onfinish = () => seen += 'a';
    a.addEventListener('finish', () => seen += 'b');
    a.onfinish = null;
    a.onfinish = () => seen += 'c'; a.dispatchEvent(new Event('finish'));
    a.cancel();
    return seen;
  }, 'bc'],
  ["reversing a paused animation runs it back", async () => {
    const e = box(), a = e.animate([{ opacity: 0 }, { opacity: 1 }], 300);
    a.currentTime = 100; a.pause(); await sleep(250);
    a.reverse();
    await Promise.race([a.finished, sleep(1500)]);
    return a.playState + a.currentTime;
  }, 'finished0'],
  ["seeking a paused animation through its delay", async () => {
    const e = box(), a = e.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 1000, delay: 500 }), seen = [];
    a.pause(); seen.push(a.currentTime);
    for (const time of [200, 1000, -100]) { a.currentTime = time; seen.push(a.currentTime, opacity(e)); }
    a.cancel(); seen.push(a.currentTime);
    return seen.join();
  }, '0,200,1,1000,0.5,-100,1,'],
  ["committing an animation's styles", async () => {
    const e = box(), a = e.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 1000, fill: 'forwards' });
    a.pause(); a.currentTime = 250; a.commitStyles();
    const part = e.style.opacity;
    a.finish(); a.commitStyles(); a.cancel();
    const whole = e.style.opacity;
    e.style.setProperty('opacity', '0.9', 'important');
    const b = e.animate(flat, { duration: 1000 });
    b.pause(); b.commitStyles();
    const seen = [part, whole, opacity(e), e.style.getPropertyPriority('opacity')];
    b.cancel();
    return seen.join();
  }, '0.25,1,0.2,'],
  ["collator locale lists", async () => {
    const seen = [];
    for (const list of [undefined, [], {}, { length: 1, 0: 'de' }, 'de', ['fr', 'de'], new Intl.Locale('sv'), null, [null], [5], 'x'])
      try { seen.push(new Intl.Collator(list).resolvedOptions().locale.slice(0, 2)); } catch (e) { seen.push(e.name); }
    return seen.join();
  }, 'en,en,en,de,de,fr,sv,TypeError,TypeError,TypeError,RangeError'],
  ["collation of case and the ogham space", async () => {
    const sorted = (locale, list) => list.sort(new Intl.Collator(locale).compare).join('');
    return ['en-u-kf-upper', 'en-u-kf-lower', 'en-u-kf-false', 'en-u-kf-lower-kf-upper', 'en-u-kf-upper-kn'].map((l) => sorted(l, ['a', 'A', 'b', 'B'])).join() +
      escape(sorted('en', ['a\u1680b,', 'ab,', 'a b,', 'a-b,']));
  }, 'AaBb,aAbB,aAbB,aAbB,AaBba%20b%2Ca%u1680b%2Ca-b%2Cab%2C'],
  ["the root element is a block", async () => {
    const root = document.documentElement, seen = [], style = sheet('html{display:inherit}');
    seen.push(getComputedStyle(root).display);
    style.textContent = 'html{display:inline}body{display:inherit}';
    seen.push(getComputedStyle(root).display, getComputedStyle(document.body).display);
    style.remove();
    return seen.join();
  }, 'block,block,block'],
  ["safe alignment keeps its keyword", async () => {
    const e = box();
    return ['safe flex-start', 'safe start', 'start', 'safe center'].map((v) => {
      e.style.cssText = 'display:flex;justify-content:' + v + ';align-content:' + v;
      return getComputedStyle(e).justifyContent + '/' + getComputedStyle(e).alignContent;
    }).join();
  }, 'safe flex-start/safe flex-start,safe start/safe start,start/start,safe center/safe center'],
  ["the observed size of inline graphics", async () => {
    const e = box();
    e.innerHTML = '<svg width=10 height=5></svg><canvas width=8 height=4></canvas><span>text</span>';
    return new Promise((done) => {
      const observer = new ResizeObserver((list) => {
        observer.disconnect();
        done(list.map((i) => i.contentRect.width + 'x' + i.contentRect.height).join());
      });
      for (const child of e.children) observer.observe(child);
    });
  }, '10x5,8x4,0x0'],
  ["shorthands of a style block", async () => {
    const s = box().style, seen = [];
    for (const [name, value] of [['margin', '1px 2px'], ['border', '1px solid red'], ['flex', '1'], ['background', 'red url(a.png) no-repeat'],
      ['font', 'italic 12px/1.5 Arial'], ['grid-area', '1 / 2'], ['inset', '0 auto'], ['transition', 'opacity .5s'], ['overflow', 'hidden scroll']]) {
      s.cssText = '';
      s.setProperty(name, value);
      seen.push(s.getPropertyValue(name) + '=' + s.length);
    }
    s.cssText = 'margin:1px;margin-left:5px !important';
    seen.push(s.margin, s.marginTop, s.cssText);
    s.removeProperty('margin-top');
    seen.push(s.cssText);
    return seen.join('|');
  }, '1px 2px=4|1px solid red=17|1 1 0%=3|url("a.png") no-repeat red=9|italic 12px / 1.5 Arial=19|1 / 2=4|0px auto=4|opacity 0.5s=5|hidden scroll=2||1px|margin-top: 1px; margin-right: 1px; margin-bottom: 1px; margin-left: 5px !important;|margin-right: 1px; margin-bottom: 1px; margin-left: 5px !important;'],
  ["spelling of set values", async () => {
    const s = box().style, seen = [];
    for (const [name, value] of [['color', '#0f08'], ['width', 'CALC(1px + 2PX)'], ['transform', 'translatex(10PX) ROTATE(0)'], ['width', '5'], ['line-height', '05.50'],
      ['background-image', 'url( a.png )'], ['font-family', "'A B', serif"], ['box-shadow', '0 1px #000'], ['animation-timing-function', 'step-end'], ['opacity', '50%']]) {
      s.cssText = '';
      s.setProperty(name, value);
      seen.push(s.getPropertyValue(name));
    }
    return seen.join('|');
  }, 'rgba(0, 255, 0, 0.533)|calc(3px)|translateX(10px) rotate(0deg)||5.5|url("a.png")|"A B", serif|rgb(0, 0, 0) 0px 1px|step-end|0.5'],
  ["computed shorthands, sides and names", async () => {
    const e = box(), c = getComputedStyle(e), seen = [];
    e.style.cssText = 'margin:1px 2px;margin-inline-start:7px;width:200px;border:1px solid red;border-radius:3px;position:relative;left:5px;direction:rtl;font:12px/18px serif;fill:red';
    for (const name of ['margin', 'marginRight', 'margin-inline-start', 'padding-block-end', 'border', 'border-inline-end-color', 'borderRadius', 'left', 'right', 'inline-size', 'block-size', 'font', 'fill',
      'flex-flow', 'list-style', 'zoom', 'orphans'])
      seen.push(c[name] ?? c.getPropertyValue(name));
    seen.push(c.nothing, c.getPropertyValue('nothing'), 'nothing' in c, 'margin-block' in c, c instanceof CSSStyleDeclaration);
    return seen.join('|');
  }, '1px 7px 1px 2px|7px|7px|0px|1px solid rgb(255, 0, 0)|rgb(255, 0, 0)|3px|5px|-5px|200px|18px|12px / 18px serif|rgb(255, 0, 0)|row nowrap|outside none disc|1|2|||false|true|true'],
  ["used offsets and margins", async () => {
    stage.innerHTML = '<div style="position:relative;width:200px;height:100px"><p style="position:absolute;top:10%;left:10px;width:50px;height:20px;margin:0"></p><p style="width:100px;margin:0 auto;height:10px"></p></div>';
    const [a, b] = stage.firstChild.children, c = getComputedStyle(a), d = getComputedStyle(b);
    return [c.top, c.right, c.bottom, c.left, d.marginLeft, d.margin, d.top].join('|');
  }, '10px|140px|70px|10px|50px|0px 50px|auto'],
  ["rules of a style sheet", async () => {
    const style = document.createElement("style"), seen = [];
    style.textContent = '@charset "utf-8";@namespace svg url(http://www.w3.org/2000/svg);' +
      "#t,.a>.b::before{color:red;margin:0 auto}@media (min-width:100px) and (max-width:9999px){.m{top:1px}}" +
      "@layer base,comp;@layer base{.l{color:red}}@container side (min-width:1px){.c{color:red}}" +
      '@property --pp{syntax:"<length>";inherits:false;initial-value:1px}@scope (.x) to (.y){p{color:red}}' +
      "@page :first{margin:1in}.nest{color:red;&:hover{color:blue}.in{top:0}}@starting-style{.q{opacity:0}}" +
      "@keyframes kk{from{top:0}50.5%{top:5px}to{top:10px}}@foo{a{b:c}}@counter-style cs{system:cyclic;symbols:x}";
    document.head.append(style);
    const sheet = style.sheet, rules = [...sheet.cssRules], of = (name) =>
      rules.find((rule) => rule.constructor.name === name);
    for (const rule of rules) seen.push(rule.constructor.name, rule.type, rule.cssText);
    const media = of("CSSMediaRule"), frames = of("CSSKeyframesRule"), registered = of("CSSPropertyRule"),
      scope = of("CSSScopeRule"), held = of("CSSContainerRule");
    media.media.appendMedium("print");
    frames.appendRule("75%{top:8px}");
    frames.deleteRule("to");
    seen.push(media.conditionText, media.media.length, media.media[1], media.media instanceof MediaList,
      frames.length, frames[1].keyText, frames.findRule("0%").cssText, registered.syntax, registered.inherits,
      registered.initialValue, scope.start, scope.end, held.containerName, held.containerQuery,
      sheet.cssRules instanceof CSSRuleList, sheet instanceof StyleSheet, document.styleSheets instanceof StyleSheetList);
    for (const text of ["@import url(x.css);", "@foo x;", "a{", "}"])
      try { seen.push(sheet.insertRule(text, 2)); sheet.deleteRule(2); } catch (error) { seen.push(error.name); }
    style.remove();
    return seen;
  }, 'CSSNamespaceRule,10,@namespace svg url("http://www.w3.org/2000/svg");,CSSStyleRule,1,#t, .a > .b::before { color: red; margin: 0px auto; },CSSMediaRule,4,@media (min-width: 100px) and (max-width: 9999px) {\n  .m { top: 1px; }\n},CSSLayerStatementRule,0,@layer base, comp;,CSSLayerBlockRule,0,@layer base {\n  .l { color: red; }\n},CSSContainerRule,0,@container side (min-width: 1px) {\n  .c { color: red; }\n},CSSPropertyRule,0,@property --pp { syntax: "<length>"; inherits: false; initial-value: 1px; },CSSScopeRule,0,@scope (.x) to (.y) {\n  p { color: red; }\n},CSSPageRule,6,@page :first { margin: 1in; },CSSStyleRule,1,.nest {\n  color: red;\n  &:hover { color: blue; }\n  & .in { top: 0px; }\n},CSSStartingStyleRule,0,@starting-style {\n  .q { opacity: 0; }\n},CSSKeyframesRule,7,@keyframes kk { \n  0% { top: 0px; }\n  50.5% { top: 5px; }\n  100% { top: 10px; }\n},CSSCounterStyleRule,11,@counter-style cs { system: cyclic; symbols: x; },(min-width: 100px) and (max-width: 9999px), print,2,print,true,3,50.5%,0% { top: 0px; },<length>,false,1px,.x,.y,side,(min-width: 1px),true,true,true,HierarchyRequestError,SyntaxError,2,SyntaxError'],
  ["computed places, corners and addresses of pictures", async () => {
    const e = box(), c = getComputedStyle(e), seen = [], short = (text) => text.replaceAll(new URL(".", document.baseURI).href, "~/");
    for (const [name, value] of [["background-image", "URL(a.png)"], ["background-position", "right 5px bottom"], ["background-position", "bottom 3px left"],
      ["background-position", "right 5px center"], ["border-radius", "50%"], ["perspective", "100PX"], ["list-style-image", "url(b.png)"], ["background-repeat", "Repeat-X"]]) {
      e.style.cssText = "";
      e.style.setProperty(name, value);
      seen.push(short(c.getPropertyValue(name)));
    }
    for (const [name, value] of [["width", "-5px"], ["max-height", "auto"], ["margin-top", "5"], ["margin-top", "-5px"], ["font-size", "5"], ["outline-offset", "-5px"]])
      seen.push(CSS.supports(name, value));
    return seen.join("|");
  }, 'url("~/a.png")|calc(100% - 5px) 100%|0% calc(100% - 3px)|calc(100% - 5px) 50%|50%|100px|url("~/b.png")|repeat-x|false|false|false|true|false|true'],
  ["controls cover members of their form", () => {
    const e = box();
    e.innerHTML = `<form name=bhq id=bhr action=/s><input name=action><input name=id><select name=pick><option>a<option selected>b</select></form><img name=bhi>`;
    const f = e.firstChild;
    const seen = [f.action === f.elements[0], f.id === f.elements[1], f.getAttribute("id"), f.pick[1].text, f.pick[2] === undefined,
      document.bhq === f, document.bhr === undefined, document.bhi === e.lastChild, document.forms.bhq === f];
    f.elements[0].remove();
    seen.push(f.getAttribute("action"), typeof f.action);
    e.textContent = "";
    seen.push(document.bhq === undefined, document.bhi === undefined);
    return seen.join("|");
  }, 'true|true|bhr|b|true|true|true|true|true|/s|string|true|true'],
  ["rows, cells and parts of a table", () => {
    const e = box();
    e.innerHTML = "<table><tr><td>a</table>";
    const t = e.firstChild, seen = [];
    t.insertRow().insertCell().textContent = "z";
    t.insertRow(0);
    t.createCaption(); t.createTFoot().insertRow(); t.createTHead(); t.createTBody();
    seen.push(t.innerHTML, t.rows[3].rowIndex, t.rows[3].sectionRowIndex, t.rows[2].cells[0].cellIndex);
    t.deleteRow(-1); t.deleteTHead(); t.deleteCaption(); t.rows[1].deleteCell(0);
    seen.push(t.innerHTML, t.caption, t.tHead, t.tFoot.rows.length);
    for (const act of [() => t.insertRow(9), () => t.deleteRow(9), () => { t.caption = document.createElement("p"); }])
      try { act(); seen.push("ok"); } catch (error) { seen.push(error.name); }
    return seen.join("|");
  }, '<caption></caption><thead></thead><tbody><tr></tr><tr><td>a</td></tr><tr><td>z</td></tr></tbody><tbody></tbody><tfoot><tr></tr></tfoot>|3|0|0|<tbody><tr></tr><tr></tr><tr><td>z</td></tr></tbody><tbody></tbody><tfoot></tfoot>|||0|IndexSizeError|IndexSizeError|TypeError'],
  ["members of rarer elements", () => {
    const e = box();
    e.innerHTML = `<video width=30 height=x></video><ul><li value=3></ul><font color=red></font><map><area><area></map><input autocomplete="NAME"><input autocomplete=nope><textarea rows=0></textarea>`;
    const v = e.firstChild, seen = [v.width, v.height, v.buffered.length, v.seekable.length, v.videoWidth, v.error, v.srcObject, v.preload];
    try { v.played.end(0); } catch (error) { seen.push(error.name); }
    v.width = 50;
    const td = document.createElement("td"), link = document.createElement("link");
    td.bgColor = "red"; td.rowSpan = 2; link.sizes = "1x1 2x2"; link.as = "nope";
    seen.push(v.getAttribute("width"), e.querySelector("li").value, e.querySelector("font").color, e.querySelector("map").areas.length,
      ...[...e.querySelectorAll("input")].map((input) => input.autocomplete), e.querySelector("textarea").rows,
      td.outerHTML, link.sizes.length, link.as, document.embeds.length);
    return seen.join("|");
  }, '30|0|0|0|0|||metadata|IndexSizeError|50|3|red|2|name||2|<td bgcolor="red" rowspan="2"></td>|2||0'],
  ["a field that changes its type", () => {
    const e = box();
    e.innerHTML = "<form><input value=x></form>";
    const i = e.querySelector("input"), seen = [];
    for (const type of ["hidden", "checkbox", "number", "file"]) {
      i.value = "v";
      i.type = type;
      seen.push(i.value, i.getAttribute("value"));
      i.type = "text";
      i.setAttribute("value", "w-" + type);
      seen.push(i.value);
      e.firstChild.reset();
    }
    return seen.join("|");
  }, 'v|v|w-hidden|v|v|w-checkbox||w-checkbox|||w-number|w-file'],
  ["constructors a page asks for by name", () => {
    const wheel = new WheelEvent("wheel", { deltaY: 3, clientX: 4 }), clip = new ClipboardEvent("copy"),
      count = new CountQueuingStrategy({ highWaterMark: 3 }), bytes = new ByteLengthQueuingStrategy({ highWaterMark: 7 }), o = {};
    const inner = () => Error.captureStackTrace(o, inner), outer = () => { inner(); };
    outer();
    return [wheel, wheel.deltaY, wheel.deltaMode, wheel.clientX, wheel instanceof MouseEvent, WheelEvent.DOM_DELTA_PAGE, clip, clip.clipboardData,
      count.size("abc"), count.highWaterMark, bytes.size(new Uint8Array(5)), typeof o.stack, o.stack.includes("outer"), o.stack.includes("inner"),
      document.createElement("video").buffered].join("|");
  }, '[object WheelEvent]|3|0|4|true|2|[object ClipboardEvent]||1|3|5|string|true|false|[object TimeRanges]'],
  ["history, request and response keep their members on the interface", () => {
    const calls = [], { pushState } = History.prototype;
    History.prototype.pushState = function (...args) { calls.push(args[2]); return pushState.apply(this, args); };
    history.pushState({ a: 1 }, "", "#om");
    History.prototype.pushState = pushState;
    const request = new Request("x", { method: "POST", body: "b", keepalive: true }), response = new Response("q", { status: 201 });
    try { response.status = 5; } catch (error) { calls.push(error.name); }
    const seen = [calls, history.state.a, Object.keys(history).length, "keepalive" in Request.prototype, request.keepalive, request.method,
      "url" in Response.prototype, response.status, response.ok, Object.keys(response).length + Object.keys(request).length];
    history.replaceState(null, "", location.pathname + location.search);
    return seen.join("|");
  }, '#om|1|0|true|true|POST|true|201|true|0'],
  ["selectors of an XML document", () => {
    const d = new DOMParser().parseFromString('<r xmlns:p="u:p"><A id="x" k="1"><b/><b class="q"/></A><p:c/></r>', "text/xml"),
      n = (s) => { try { return d.querySelectorAll(s).length; } catch (e) { return e.name; } };
    return [n("A > b"), n("a"), n("#x"), n("b + b"), n("[k='1'] b:first-child"), n("b:not(.q)"), n("c"), n("b,,"),
      d.querySelector("b").matches("A b"), d.querySelector(".q").closest("r").localName].join();
  }, '2,0,1,1,1,1,1,SyntaxError,true,r'],
  ["constructed text and comments", () => {
    const t = new Text("a<b"), c = new Comment("k"), p = document.createElement("p");
    p.append(t, c, new Text());
    return [p.innerHTML, p.childNodes.length, t instanceof Text, c.nodeName, t.ownerDocument === document].join();
  }, 'a&lt;b<!--k-->,3,true,#comment,true'],
  ["a clone and a lookup deeper than sixty levels", () => {
    const top = document.createElement("div");
    let at = top;
    for (let i = 0; i < 700; i++) at = at.appendChild(document.createElement("i"));
    at.id = "deep-end";
    const copy = top.cloneNode(true);
    let depth = 0;
    for (let n = copy; n.firstChild; n = n.firstChild) depth++;
    return [depth, copy.querySelector("#deep-end") !== null, copy.contains(copy.querySelector("#deep-end")),
      at.getRootNode() === top, at.closest("div") === top].join();
  }, '700,true,true,true,true'],
  ["an element with many attributes", () => {
    const e = document.createElement("p");
    for (let i = 0; i < 300; i++) e.setAttribute("data-a" + i, i);
    const c = e.cloneNode();
    return [e.attributes.length, c.attributes.length, c.getAttribute("data-a299"), e.getAttributeNames().length].join();
  }, '300,300,299,300'],
  ["identifiers longer than two hundred characters", () => {
    const n = "n".repeat(400), e = document.createElement("p"), s = document.createElement("style");
    e.id = n;
    e.className = n + "c";
    s.textContent = "." + n + "c{margin-left:7px}#" + n + "{margin-right:8px}[id='" + n + "']{margin-top:9px}";
    document.body.append(s, e);
    const v = [document.getElementById(n) === e, document.querySelector("#" + n) === e,
      document.getElementsByClassName(n + "c").length, getComputedStyle(e).marginLeft,
      getComputedStyle(e).marginRight, getComputedStyle(e).marginTop].join();
    s.remove();
    e.remove();
    return v;
  }, 'true,true,1,7px,8px,9px'],
  ["parts of a shadow tree are styled from outside", () => {
    const s = document.createElement("style"), h = document.createElement("div");
    h.className = "pt-h";
    s.textContent = ".pt-h.on::part(a){color:rgb(1,1,1)}.pt-h::part(a){color:rgb(2,2,2);margin-left:3px}" +
      ".pt-h::part(a b){padding-left:9px}.pt-h::part(a)::before{content:'!';color:rgb(5,5,5)}" +
      ".pt-h::part(out){color:rgb(6,6,6)}.pt-h::part(in){color:red}";
    document.body.append(s, h);
    h.attachShadow({ mode: "open" }).innerHTML =
      "<style>#k{color:rgb(9,9,9);margin-left:1px}</style><p id=k part='a b'></p><span exportparts='in: out'></span>";
    const k = h.shadowRoot.getElementById("k"), u = h.shadowRoot.querySelector("span"),
      c = (e, p, q) => getComputedStyle(e, q)[p];
    u.attachShadow({ mode: "open" }).innerHTML = "<p part=in></p>";
    const o = [c(k, "color"), c(k, "marginLeft"), c(k, "paddingLeft"), c(k, "color", "::before"),
      c(u.shadowRoot.firstChild, "color")];
    h.className = "pt-h on";
    o.push(c(k, "color"));
    k.part.remove("a");
    o.push(c(k, "color"), c(k, "paddingLeft"), document.querySelectorAll(".pt-h::part(a)").length);
    s.remove();
    h.remove();
    return o.join(" ");
  }, 'rgb(2, 2, 2) 3px 9px rgb(5, 5, 5) rgb(6, 6, 6) rgb(1, 1, 1) rgb(9, 9, 9) 0px 0'],
  [":state() and :host-context()", () => {
    let inner;
    customElements.define("x-states", class extends HTMLElement {
      constructor() { super(); inner = this.attachInternals(); }
    });
    const s = document.createElement("style"), h = document.createElement("div"), e = document.createElement("x-states");
    s.textContent = "x-states:state(on){color:rgb(6,5,4)}";
    h.className = "hc-dark";
    document.body.append(s, e, h);
    h.attachShadow({ mode: "open" }).innerHTML = "<style>:host-context(.hc-dark) p{color:rgb(5,3,1)}</style><p></p>";
    const p = h.shadowRoot.lastChild, o = [getComputedStyle(p).color, getComputedStyle(e).color];
    inner.states.add("on");
    h.className = "";
    o.push(getComputedStyle(p).color, getComputedStyle(e).color, e.matches(":state(on)"), e.outerHTML,
      e.cloneNode().matches(":state(on)"));
    inner.states.delete("on");
    o.push(getComputedStyle(e).color);
    s.remove();
    h.remove();
    e.remove();
    return o.join(" ");
  }, 'rgb(5, 3, 1) rgb(0, 0, 0) rgb(0, 0, 0) rgb(6, 5, 4) true <x-states></x-states> false rgb(6, 5, 4)'],
  ["an attribute set to the value it has calls back", () => {
    const log = [];
    customElements.define("x-same-value", class extends HTMLElement {
      static observedAttributes = ["a"];
      attributeChangedCallback(n, o, v) { log.push(o + v); }
    });
    const e = document.createElement("x-same-value");
    e.setAttribute("a", "1");
    e.setAttribute("a", "1");
    return log.join();
  }, 'null1,11'],
  ["a slot takes more than two hundred nodes", () => {
    const a = document.createElement("div"), b = document.createElement("div");
    a.attachShadow({ mode: "open" }).innerHTML = "<slot></slot>";
    b.attachShadow({ mode: "open", slotAssignment: "manual" }).innerHTML = "<slot></slot>";
    for (let i = 0; i < 400; i++) { a.append(document.createElement("b")); b.append(document.createElement("b")); }
    const s = a.shadowRoot.firstChild, m = b.shadowRoot.firstChild;
    m.assign(...b.children);
    return [s.assignedNodes().length, s.assignedElements({ flatten: true }).length, m.assignedNodes().length].join();
  }, '400,400,400'],
  ["markup that declares shadow roots", () => {
    const e = document.createElement("div"),
      html = "<div><template shadowrootmode=open shadowrootclonable>x<p><template shadowrootmode=closed>k</template></p></template>y</div>";
    e.innerHTML = html;
    const o = [e.firstChild.shadowRoot, e.querySelectorAll("template").length];
    e.setHTMLUnsafe(html);
    const r = e.firstChild.shadowRoot;
    o.push(r.innerHTML, e.innerHTML, r.lastChild.shadowRoot, r.clonable, e.firstChild.cloneNode().shadowRoot.innerHTML);
    const d = Document.parseHTMLUnsafe(html);
    o.push(d.body.firstChild.shadowRoot.mode, d.body.innerHTML);
    return o.join("|");
  }, '|1|x<p></p>|<div>y</div>||true|x<p></p>|open|<div>y</div>'],
  ["layers and registrations leave with their style element", () => {
    const e = document.createElement("p"), o = [];
    e.className = "ly";
    document.body.append(e);
    for (const css of ["@layer a,b;@layer b{.ly{margin-left:1px}}@layer a{.ly{margin-left:2px}}",
      "@layer b,a;@layer b{.ly{margin-left:1px}}@layer a{.ly{margin-left:2px}}",
      "@property --ly{syntax:'<length>';inherits:false;initial-value:3px}.ly{margin-left:var(--ly)}",
      ".ly{margin-left:var(--ly,4px)}"]) {
      const s = document.createElement("style");
      s.textContent = css;
      document.head.append(s);
      o.push(getComputedStyle(e).marginLeft);
      s.remove();
    }
    o.push(getComputedStyle(e).marginLeft);
    e.remove();
    return o.join();
  }, '1px,2px,3px,4px,0px'],
  ["a position from the far edge computes to its near-edge text", () => {
    const e = document.createElement("p");
    document.body.append(e);
    const o = ["right calc(10% + 5px) top", "right 10% bottom 20%", "right calc(10% - 5px) bottom calc(2px + 3px)"].map((v) => {
      e.style.backgroundPosition = v;
      return getComputedStyle(e).backgroundPosition;
    }).join("|");
    e.remove();
    return o;
  }, 'calc(90% - 5px) 0%|90% 80%|calc(90% + 5px) calc(100% - 5px)'],
  ["a value only the page's script knows is taken, not refused", () => {
    const e = box(), o = [];
    for (const [name, value] of [["strokeDasharray", "40 40"], ["strokeDashoffset", "-50"],
      ["display", "inline-table"], ["backgroundImage", "none"], ["strokeDasharray", "1 x"]]) {
      e.style.cssText = "";
      e.style[name] = value;
      o.push(e.style[name]);
    }
    return o.join("|");
  }, '40, 40|-50|inline-table|none|'],
  ["a turned box computes to the size it was given", () => {
    const e = box();
    e.innerHTML = "<div>child</div>";
    e.style.cssText = "width:100px;height:20px;transform:rotate(45deg)";
    const a = getComputedStyle(e), b = getComputedStyle(e.firstChild);
    return [a.width, a.height, a.transformOrigin, b.width].join("|");
  }, '100px|20px|50px 10px|100px'],
  ["a shadow with a written-out colour animates", () => {
    const e = box(), a = e.animate({ boxShadow: ["0 0 0 0 rgba(255,0,0,1)", "0 0 0 20px rgba(255,0,0,.5)"] },
      { duration: 100, fill: "both" });
    a.pause();
    a.currentTime = 50;
    const v = getComputedStyle(e).boxShadow.replace(/0\.7\d*/, "0.7");
    a.cancel();
    return v;
  }, 'rgba(255, 0, 0, 0.7) 0px 0px 0px 10px'],
  ["a popover closed by another one's beforetoggle does not stop a third", () => {
    stage.innerHTML = "<div id=p1 popover>1</div><div id=p2 popover>2<div id=p3 popover>3</div></div>";
    const [a, b, c] = stage.querySelectorAll("[popover]");
    b.showPopover();
    c.showPopover();
    c.addEventListener("beforetoggle", () => { if (b.matches(":popover-open")) b.hidePopover(); }, { once: true });
    a.showPopover();
    const o = [a, b, c].map((e) => e.matches(":popover-open")).join();
    stage.innerHTML = "";
    return o;
  }, 'true,false,false'],
  ["what follows an attribute change costs the next one nothing", () => {
    const e = box(), seen = [];
    const o = new MutationObserver((r) => seen.push(...r));
    o.observe(stage, { attributes: true, subtree: true, attributeOldValue: true });
    for (let i = 0; i < 400; i++) e.setAttribute("n", i);
    const r = o.takeRecords();
    o.disconnect();
    return [r.length, r[0].oldValue, r[399].oldValue, e.getAttribute("n")].join();
  }, '400,,398,399'],
  ["no page script reaches the frames' own navigation", () =>
    typeof __tilefinchNavigateFrame, 'undefined'],
  ["a size attribute without a number says nothing", () => {
    stage.innerHTML = ["auto", "undefined", "", "50", "50%", "12.5px", "0"].map((v) =>
      `<svg viewBox="0 0 10 10" style="display:block" width="${v}" height="20"></svg>`).join("");
    const o = [...stage.querySelectorAll("svg")].map((e) => Math.round(e.getBoundingClientRect().width / stage.clientWidth * 100));
    const i = [...stage.children].map((e) => e.getBoundingClientRect().width);
    stage.innerHTML = "";
    return [o[0] === o[1], i[0] > 0, i[3], o[4], i[6]].join();
  }, 'true,true,50,50,0'],
  ["a scroller keeps its place while it is not displayed", async () => {
    stage.innerHTML = "<div style='height:40px;overflow:auto'><p style='margin:0;height:300px'></p></div>";
    const e = stage.firstChild, o = [];
    e.scrollTop = 100;
    await frame();
    o.push(e.scrollTop);
    e.style.display = "none";
    await frame();
    o.push(e.scrollTop);
    e.style.display = "";
    await frame();
    o.push(e.scrollTop);
    e.style.height = "auto";
    await frame();
    e.style.height = "40px";
    await frame();
    o.push(e.scrollTop);
    stage.innerHTML = "";
    return o.join();
  }, '100,0,100,0'],
  ["a frame without a size has the usual one, whatever it shows", async () => {
    stage.innerHTML = "<iframe srcdoc='<body style=margin:0><p style=height:700px>x' style='display:block;padding:3px;border:0'></iframe>";
    const e = stage.firstChild;
    await new Promise((done) => { e.onload = done; });
    await frame();
    await frame();
    const r = e.getBoundingClientRect();
    const o = [r.width, r.height, e.contentWindow.innerWidth, e.contentWindow.innerHeight].join();
    stage.innerHTML = "";
    return o;
  }, '306,156,300,150'],
  ["a fragment set from outside does not load the frame again", async () => {
    const e = document.createElement("iframe");
    e.src = document.scripts[0].src;
    const load = new Promise((done) => { e.onload = done; });
    stage.append(e);
    await load;
    const w = e.contentWindow;
    w.kept = 1;
    w.location.hash = "p";
    await sleep(60);
    const o = [e.contentWindow.kept, e.contentWindow.location.hash].join();
    stage.innerHTML = "";
    return o;
  }, '1,#p'],
  ["a frame taken out and put back loads again", async () => {
    const e = document.createElement("iframe");
    e.src = document.scripts[0].src;
    const load = () => new Promise((done) => {
      e.onload = () => done("loaded");
      setTimeout(done, 2000, "nothing");
    });
    let next = load();
    stage.append(e);
    const o = [await next];
    e.remove();
    await sleep(60);
    next = load();
    stage.append(e);
    o.push(await next, !!e.contentDocument.body);
    e.remove();
    return o.join();
  }, 'loaded,loaded,true'],
  ["spanning headings balance the columns between them", () => {
    stage.innerHTML = "<div style='columns:2;column-gap:0;width:200px;line-height:10px'>" +
      "<h3 style='column-span:all;margin:0;font:10px/10px Arial'>a</h3><p style='margin:0;height:20px'></p><p style='margin:0;height:20px'></p>".repeat(3) + "</div>";
    const e = stage.firstChild, top = e.getBoundingClientRect().top;
    const o = [...e.children].map((c) => { const r = c.getBoundingClientRect(); return r.left + ":" + (r.top - top); }).join(" ");
    stage.innerHTML = "";
    return o;
  }, '0:0 0:10 100:10 0:30 0:40 100:40 0:60 0:70 100:70'],
  ["a removed longhand leaves the rest of a var() shorthand", () => {
    const e = box("--m: 7px; margin: var(--m)"), c = getComputedStyle(e);
    const o = [c.marginTop, c.marginLeft];
    e.style.marginTop = "5px";
    o.push(c.marginTop, c.marginLeft);
    e.style.marginTop = "";
    o.push(c.marginTop, c.marginLeft);
    e.remove();
    return o.join();
  }, '7px,7px,5px,7px,0px,7px'],
  ["one property under two names is one declaration", () => {
    const e = box("");
    e.style.webkitTransform = "translateX(1px)";
    e.style.transform = "translateX(2px)";
    e.style.webkitTransform = "translateX(3px)";
    const o = [e.style.transform, e.style.length];
    e.style.transform = "";
    o.push(e.style.webkitTransform, e.style.length);
    e.remove();
    return o.join();
  }, 'translateX(3px),1,,0'],
  ["a comment in a style attribute is no part of a value", () => {
    const e = box("");
    e.setAttribute("style", "/* left: 1px; */ left: 2px; /* x */ top: 3px");
    e.style.left = "4px";
    const o = [e.style.left, e.style.top, e.style.length].join();
    e.remove();
    return o;
  }, '4px,3px,2'],
  ["rules keep escaped names and nested blocks", () => {
    const e = document.createElement("style");
    e.textContent = ".a\\:b\\>c, .d { --x: { a: b; c }; color: red }";
    document.head.append(e);
    const r = e.sheet.cssRules[0];
    const o = [e.sheet.cssRules.length, r.selectorText, r.style.color,
      r.style.getPropertyValue("--x").replace(/\s/g, "")].join("|");
    e.remove();
    return o;
  }, '1|.a\\:b\\>c, .d|red|{a:b;c}'],
  ["a declared variable hides an element of its name", () => {
    stage.innerHTML = "<form name=behaviourForm></form><p id=behaviourWord></p>";
    const o = [typeof behaviourForm, typeof behaviourWord,
      "behaviourForm" in window, Object.hasOwn(window, "behaviourForm")];
    const e = document.createElement("script");
    e.textContent = "var behaviourForm, behaviourWord; window.behaviourSaw = typeof behaviourForm + typeof behaviourWord";
    document.head.append(e);
    o.push(behaviourSaw);
    stage.innerHTML = "";
    return o.join();
  }, 'object,object,true,false,undefinedundefined'],
  ["a border width needs its unit, a border image's does not", () => {
    const e = box("border: 5px solid; border-width: 3"), o = [getComputedStyle(e).borderTopWidth];
    e.style.borderWidth = 2;
    e.style.borderWidth = "0 1";
    o.push(e.style.borderTopWidth, CSS.supports("border-width", "3"), CSS.supports("border-width", "0"),
      CSS.supports("border-image-width", "2"), CSS.supports("border-image-width", "-1"));
    e.remove();
    return o.join();
  }, '5px,5px,false,true,true,false'],
  ["border-image reads back whole", () => {
    const e = box("border-image: linear-gradient(red, blue) 30 / 2 round"), c = getComputedStyle(e);
    const o = [c.borderImageSource.slice(0, 15), c.borderImageSlice, c.borderImageWidth,
      c.borderImageRepeat, c.borderImage.endsWith(" 30 / 2 / 0 round")].join();
    e.remove();
    return o;
  }, 'linear-gradient,30,2,round,true'],
  ["parts handed out many times over are found at once", () => {
    let at = stage;
    for (let i = 0; i < 7; i++) {
      const host = document.createElement("div");
      host.setAttribute("exportparts", "a:a,".repeat(30));
      at.append(host);
      at = host.attachShadow({ mode: "open" });
    }
    at.innerHTML = "<p part=q>x</p>";
    const sheet = document.createElement("style");
    sheet.textContent = "div::part(a) { width: 50px }";
    stage.append(sheet);
    const began = performance.now();
    const wide = at.firstChild.offsetWidth !== 50;
    const o = [wide, performance.now() - began < 2000].join();
    stage.innerHTML = "";
    return o;
  }, 'true,true'],
  ["a zero-width space beside an element edge is a place to break", () => {
    const high = (html) => {
      stage.innerHTML = `<div style='width:1px;font:10px/10px Arial'>${html}</div>`;
      const h = stage.firstChild.clientHeight;
      stage.innerHTML = "";
      return h;
    };
    return [high("<b>xx</b>&#8203;<i>xx</i>"), high("<b>xx&shy;</b><i>xx</i>"), high("<b>xx</b><i>xx</i>"),
      high("<b>xx</b> <i style='white-space:nowrap'>xx xx</i>xx")].join();
  }, '20,20,10,20'],
  ["the space before preserved text shows", () => {
    stage.innerHTML = "<p style='font:16px Arial'>a <i style='white-space:pre'>b</i></p><p style='font:16px Arial'>a<i style='white-space:pre'>b</i></p>";
    const [a, b] = [...stage.querySelectorAll("i")].map((e) => e.getBoundingClientRect().left);
    stage.innerHTML = "";
    return a > b + 2;
  }, 'true'],
  ["floats a clearing element passed still give their box its height", () => {
    let html = "";
    for (let i = 0; i < 9; i++) html += `<p style='float:left;margin:0;width:90px;height:${50 + i}px'></p>`;
    stage.innerHTML = `<div style='overflow:hidden;width:300px'><div style='margin-bottom:-20px'>${html}<div style='clear:both'></div></div></div>`;
    const h = stage.firstChild.offsetHeight;
    stage.innerHTML = "";
    return h;
  }, '165'],
  ["text past an ellipsis is where it would be", () => {
    stage.innerHTML = "<div style='width:60px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font:16px Arial'>wwww wwww wwww <a>wwww</a> <b>ww</b></div>";
    const [d, a, b] = [stage.firstChild, ...stage.querySelectorAll("a,b")].map((e) => e.getBoundingClientRect());
    const range = document.createRange();
    range.selectNodeContents(stage.querySelector("b"));
    const r = range.getBoundingClientRect();
    stage.innerHTML = "";
    return [a.left > d.right, b.left > a.right, r.width > 0].join();
  }, 'true,true,true'],
  ["a scroller shown again keeps its place when asked about first", async () => {
    stage.innerHTML = "<div style='height:40px;overflow:auto'><p style='margin:0;height:300px'></p></div><p>x</p>";
    const [e, after] = stage.children;
    e.scrollTop = 100;
    await frame();
    e.style.display = "none";
    await frame();
    e.style.display = "";
    const o = [after.getBoundingClientRect().top > 0];
    after.textContent = "y";
    await frame();
    o.push(e.scrollTop);
    stage.innerHTML = "";
    return o.join();
  }, 'true,100'],
  ["a class that styles a sibling runs its transition", async () => {
    stage.innerHTML = "<style>.bs + p { opacity: 0; transition: opacity 40ms linear } .bs.on + p { opacity: 1 }</style><i class=bs></i><p>x</p>";
    const [, i, p] = stage.children;
    await frame();
    const o = [];
    for (let n = 0; n < 2; n++) {
      const end = new Promise((done) => {
        p.ontransitionend = (event) => done(event.propertyName);
        setTimeout(done, 1500, "nothing");
      });
      i.classList.toggle("on");
      o.push(await end);
      await frame();
    }
    stage.innerHTML = "";
    return o.join();
  }, 'opacity,opacity'],
  ["a frame at a fragment can be reloaded", async () => {
    const e = document.createElement("iframe");
    e.src = document.scripts[0].src + "#here";
    const load = () => new Promise((done) => {
      e.onload = () => done("loaded");
      setTimeout(done, 2000, "nothing");
    });
    let next = load();
    stage.append(e);
    const o = [await next];
    next = load();
    e.contentWindow.location.reload();
    o.push(await next, e.contentWindow.location.hash);
    e.remove();
    return o.join();
  }, 'loaded,loaded,#here'],
  ["a shorthand in a style survives a change beside it", () => {
    const e = document.createElement("div"), o = [];
    for (const [css, name, value] of [
      ["flex:1", "color", "red"], ["flex:1 1 0%", "color", "red"],
      ["margin:1px 2px 3px 4px", "marginLeft", "9px"],
      ["margin-block:3px", "marginTop", "5px"], ["margin-top:3px", "marginBlock", "5px"],
      ["inset-block:3px 4px", "top", "5px"], ["page-break-inside:avoid", "breakInside", ""],
      ["margin-left:1px;-webkit-margin-start:5px", "marginLeft", "9px"]]) {
      e.style.cssText = css;
      e.style[name] = value;
      o.push(e.style.cssText);
    }
    return o.join(" / ");
  }, 'flex: 1 1 0%; color: red; / flex: 1 1 0%; color: red; / margin: 1px 2px 3px 9px; / margin-block: 3px; margin-top: 5px; / margin-top: 3px; margin-block: 5px; / inset-block: 3px 4px; top: 5px; /  / margin-inline-start: 5px; margin-left: 9px;'],
  ["a longhand taken from a var() shorthand leaves the rest", () => {
    stage.innerHTML = "<div style='--v:4px;--m:linear-gradient(red,red) no-repeat 5px 6px/20px 10px;--c:3 40px;column-rule:0'></div>";
    const e = stage.firstChild, style = getComputedStyle(e), o = [];
    for (const [name, text, part, ...read] of [
      ["borderRadius", "var(--v)", "borderTopLeftRadius", "borderTopLeftRadius", "borderTopRightRadius"],
      ["mask", "var(--m)", "maskSize", "maskSize", "maskRepeat", "maskPosition"],
      ["columns", "var(--c)", "columnCount", "columnCount", "columnWidth"],
      ["margin", "var(--v) !important", "marginLeft", "marginLeft", "marginTop"]]) {
      if (/ !/.test(text)) e.style.setProperty(name, "var(--v)", "important");
      else e.style[name] = text;
      e.style[part] = "";
      o.push(read.map((at) => style[at]).join(" "));
      e.style[name] = "";
    }
    stage.innerHTML = "";
    return o.join(" / ");
  }, '0px 4px / auto no-repeat 5px 6px / auto 40px / 0px 4px'],
  ["a rule keeps the strings and addresses beside a change", () => {
    stage.innerHTML = "<style>.rk{background:url(\"a;b{c}.png\");color:red;--x:{a;b}}.rl::after{content:'};{'}</style>";
    const [a, b] = stage.firstChild.sheet.cssRules;
    a.style.color = "blue";
    b.style.width = "4px";
    const o = [a.style.length > 8, a.style.color, a.style.backgroundImage, b.style.content, b.style.width,
      stage.firstChild.sheet.cssRules.length];
    stage.innerHTML = "";
    return o.join("|");
  }, 'true|blue|url("a;b{c}.png")|"};{"|4px|2'],
  ["taking a value back runs its transition, but not to auto", async () => {
    const o = [];
    for (const [css, name] of [["margin-left:9px", "marginLeft"], ["opacity:.5", "opacity"],
      ["position:relative;left:9px", "left"], ["width:9px", "width"]]) {
      stage.innerHTML = `<div style="${css};transition:all 40ms linear">x</div>`;
      const e = stage.firstChild;
      await frame();
      const end = new Promise((done) => {
        e.ontransitionend = (event) => done(event.propertyName);
        setTimeout(done, 400, "nothing");
      });
      e.style[name] = "";
      o.push(await end);
    }
    stage.innerHTML = "";
    return o.join();
  }, 'margin-left,opacity,nothing,nothing'],
  ["computed masks tell each layer", () => {
    stage.innerHTML = "<div style='-webkit-mask:linear-gradient(red,red) no-repeat 5px 6px/20px 10px,linear-gradient(red,red) repeat-x center/cover'></div><div></div>";
    const o = [...stage.children].map((e) => ((s) =>
      [s.maskSize, s.maskRepeat, s.maskPosition, s.webkitMaskPositionX].join("|"))(getComputedStyle(e)));
    stage.innerHTML = "";
    return o.join(" / ");
  }, '20px 10px, cover|no-repeat, repeat-x|5px 6px, 50% 50%|5px, 50% / auto|repeat|0% 0%|0%'],
  ["an animation starts by its name alone", () => {
    stage.innerHTML = "<style>@keyframes an{from,to{opacity:.5}}.an{animation:an 9s both}.am{animation-name:an!important}" +
      ".at{animation-duration:9s!important;animation-fill-mode:both!important}.ao{animation:none!important}</style>" +
      "<p class=an></p><p class=at></p><p class='am at'></p><p class='an ao'></p><p class='an at'></p>";
    const o = [...stage.querySelectorAll("p")].map((e) => getComputedStyle(e).opacity);
    stage.innerHTML = "";
    return o.join();
  }, '0.5,1,0.5,1,0.5'],
  ["a class that hides a branch leaves the others their styles", async () => {
    stage.innerHTML = "<style>.hb .hx{color:red}.hb.on .hx{color:blue}.hb.off{display:none}</style>" +
      "<div class=hb><p class=hx>a</p></div><div class=hb><p class=hx>b</p></div>";
    const [, a, b] = stage.children, look = () => [a, b].map((e) =>
      getComputedStyle(e.firstChild).color + e.getClientRects().length).join(" ");
    const o = [look()];
    a.classList.add("on");
    await frame();
    o.push(look());
    b.classList.add("off", "on");
    await frame();
    o.push(look());
    b.className = a.className = "hb";
    o.push(look());
    stage.innerHTML = "";
    return o.join(" / ");
  }, 'rgb(255, 0, 0)1 rgb(255, 0, 0)1 / rgb(0, 0, 255)1 rgb(255, 0, 0)1 / rgb(0, 0, 255)1 rgb(0, 0, 255)0 / rgb(255, 0, 0)1 rgb(255, 0, 0)1'],
  ["an inline transition ends once whatever its handler clears", async () => {
    const o = [];
    for (const clear of [(e) => { e.style.willChange = ""; },
      (e) => { e.style.removeProperty("color"); },
      (e) => { e.classList.toggle("done"); }]) {
      stage.innerHTML = "<div style='opacity:0;color:red;will-change:opacity;transition:opacity 50ms'>x</div>";
      const e = stage.firstChild;
      let ends = 0;
      e.ontransitionend = () => { ends++; clear(e); };
      await frame();
      e.style.opacity = "1";
      await sleep(350);
      o.push(ends);
    }
    stage.innerHTML = "";
    return o.join();
  }, '1,1,1'],
  ["a picture's size moves between lengths, never to a keyword", async () => {
    const o = [];
    for (const [from, to] of [["auto 100%", "auto 120%"], ["auto", "50px 50px"],
      ["auto 50px", "50px auto"], ["auto 50px,10px 10px", "auto 60px,20px 20px"],
      ["cover", "120%"], ["10px", "20px"]]) {
      stage.innerHTML = "<div style='transition:background-size 50ms'>x</div><style>.bz{background-size:" +
        from + "}.bz.on{background-size:" + to + "}</style>";
      const e = stage.firstChild;
      let ends = 0;
      e.ontransitionend = () => ends++;
      e.className = "bz";
      await sleep(150);
      ends = 0;
      e.classList.add("on");
      await sleep(250);
      o.push(ends);
    }
    stage.innerHTML = "";
    return o.join();
  }, '1,0,0,1,0,1'],
  ["mask positions along one axis", () => {
    stage.innerHTML = "<style>.mx{-webkit-mask:linear-gradient(red,red) 1px 2px;-webkit-mask-position-x:10px}</style><p class=mx></p><p class=mx></p>";
    const [, a, b] = stage.children, o = [];
    b.style.webkitMaskPositionY = "7px";
    for (const e of [a, b]) {
      const s = getComputedStyle(e);
      o.push(s.webkitMaskPositionX + " " + s.webkitMaskPositionY + " " + s.maskPosition);
    }
    stage.innerHTML = "";
    return o.join();
  }, '10px 2px 10px 2px,10px 7px 10px 7px'],
  ["nested rules and declarations keep their order", () => {
    stage.innerHTML = "<style>.nr{color:red;&:hover{color:blue}--b:{a:b;c:d};left:0;.a{top:0}.b{content:';{'}right:0}</style>";
    const o = [...stage.firstChild.sheet.cssRules[0].cssRules].map((rule) =>
      rule.selectorText || "-");
    stage.innerHTML = "";
    return o.join();
  }, '&:hover,-,& .a,& .b,-'],
  /* The write drops the sibling's style before the :has() rule is asked,
     and its size must go too. Many nodes: small pages keep no sizes. */
  ["a :has() rule resizes a sibling whose style already went", async () => {
    stage.innerHTML = `<style>li:first-child{margin:0}.hr{display:flex}
      .hr>div{flex:none}.hr:has([aria-expanded=true]) .hd{padding-left:45px}
      </style><div style="float:left"><div class=hr><button>k</button><div
      class=hd>one</div><div>two</div></div></div>` + "<i></i>".repeat(300);
    const at = stage.querySelector(".hd"), outer = at.parentNode.parentNode;
    await frame();
    const width = at.offsetWidth, outside = outer.offsetWidth;
    at.previousSibling.setAttribute("aria-expanded", "true");
    await frame();
    const result = [at.offsetWidth - width, outer.offsetWidth - outside];
    stage.innerHTML = "";
    return result.join();
  }, "45,45"],
  ["hidden controls change what :has() sees of a form's state", async () => {
    stage.innerHTML = `<style>.hc{width:20px}.hn{display:none}
      .hc:has(input:indeterminate),.hc:has(textarea:invalid){width:80px}
      </style><form><div class=hc><input type=radio name=hr></div></form>
      <div class=hc><div class=hn><textarea required></textarea></div></div>`
      + "<i></i>".repeat(300);
    const [radio, text] = stage.querySelectorAll(".hc");
    await frame(); await frame();
    const seen = [radio.offsetWidth, text.offsetWidth];
    await frame();
    stage.querySelector("form").insertAdjacentHTML("beforeend",
      "<input type=radio name=hr checked class=hn>");
    await frame(); await frame();
    seen.push(getComputedStyle(radio).width);
    stage.querySelector("textarea").textContent = "q";
    await frame(); await frame();
    seen.push(getComputedStyle(text).width);
    stage.innerHTML = "";
    return seen.join();
  }, "80,80,20px,20px"],
  ["paused animations past the live bound are still their element's", async () => {
    const cards = [];
    let held;
    for (let i = 0; i < 131; i++) {
      const card = document.createElement("b");
      card.style.opacity = "0";
      const animation =
        card.animate({ opacity: [.5, 1] }, { duration: 20, fill: "both" });
      animation.pause();
      held ??= animation;
      cards.push(card);
    }
    await sleep(50);
    const [first, second] = cards;
    stage.append(...cards);
    held.finish();
    const at = [opacity(first)];
    await sleep(2600);
    at.push(opacity(second), second.getAnimations().length);
    stage.innerHTML = "";
    return at.join();
  }, "1,0.5,1"],
  ["paused animations past the live bound keep their order", async () => {
    const make = () => {
      const card = document.createElement("b");
      card.style.opacity = "0";
      return card;
    }, pause = (card, value) => card.animate({ opacity: [value, value] },
      { duration: 1000, fill: "both" }).pause();
    const both = make(), cards = [];
    pause(both, .25);
    pause(both, .75);
    for (let i = 0; i < 131; i++) {
      cards.push(make());
      pause(cards[i], 1);
    }
    await sleep(50);
    stage.append(both);
    await sleep(2600);
    const at = [both.getAnimations().length, opacity(both)];
    stage.innerHTML = "";
    return at.join();
  }, "2,0.75"],
  /* Its timer is due on every turn and leaves promise jobs behind. */
  ["a page busy on every turn is told it scrolled", async () => {
    const tall = document.createElement("div");
    tall.style.height = "3000px";
    document.body.append(tall);
    let turns = 0, seen = 0, at = 0;
    const told = () => { seen++; at ||= turns; };
    document.addEventListener("scroll", told);
    await new Promise((done) => {
      (function busy() {
        for (let i = 0; i < 100; i++) queueMicrotask(() => {});
        if (++turns === 20) scrollTo(0, 200);
        if (turns < 60) setTimeout(busy, 0); else done();
      })();
    });
    document.removeEventListener("scroll", told);
    const result = [seen > 0, at < 40, scrollY];
    scrollTo(0, 0);
    tall.remove();
    return result.join();
  }, "true,true,200"],
];

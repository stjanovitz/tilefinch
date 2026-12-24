/* Checks run by tests/test_page_script_behaviour.py in a page served over
   HTTP. Each entry is a name, what it computes, and what Chromium gives. */
const stage = document.getElementById("stage");
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const frame = () =>
  new Promise((done) => requestAnimationFrame(() => setTimeout(done, 20)));
const box = () => {
  stage.innerHTML = '<div style="width:20px;height:20px">x</div>';
  return stage.firstElementChild;
};
const opacity = (element) => getComputedStyle(element).opacity;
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
  }, '3|color|margin||blue|0|important||url("a;b:c")|color,margin,background|true|true|true|true~.zz { color: green; margin: 0 !important; top: 2px !important; }~.zz { left: 3px; }~top:1px~1px~[object CSSStyleDeclaration]'],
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
];

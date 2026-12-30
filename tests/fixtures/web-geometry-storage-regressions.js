const checkThrow = (fn, name) => {
  try { fn(); return false; } catch (error) { return error.name === name; }
};
const requestValue = request => new Promise((resolve, reject) => {
  request.onsuccess = () => resolve(request.result);
  request.onerror = event => { event.preventDefault(); reject(request.error); };
});
const opening = (name, version, upgrade) => {
  const request = indexedDB.open(name, version);
  request.onupgradeneeded = () => upgrade?.(request.result, request.transaction);
  return requestValue(request);
};
const completion = tx => new Promise(resolve => {
  tx.oncomplete = () => resolve(true);
  tx.onabort = () => resolve(false);
});
const settled = async (html, ids) => {
  const p = item(html);
  await new Promise(resolve => setTimeout(resolve, 16));
  const origin = p.getBoundingClientRect();
  return ids.map(id => {
    const box = p.querySelector('#' + id).getBoundingClientRect();
    return [box.left - origin.left, box.top - origin.top, box.width, box.height];
  });
};
const canvas = () => item('<canvas width=24 height=24></canvas>').getContext('2d');
const cases = {
  async supersededDuringAbort() {
    const started = e => {
      if (!e.destination.url.endsWith('#wait')) return;
      e.intercept({handler:()=>new Promise(()=>{})});
      e.signal.onabort = () => navigation.navigate('#latest');
    };
    navigation.addEventListener('navigate', started);
    try {
      const first = navigation.navigate('#wait');
      await first.committed;
      const next = navigation.navigate('#superseded');
      const outcomes = await Promise.all([first.finished, next.committed, next.finished]
        .map(p => p.then(()=>'ok',e=>e.name)));
      return outcomes.join() === 'AbortError,AbortError,AbortError' &&
        location.hash === '#latest' || outcomes.join() + ':' + location.hash;
    } finally { navigation.removeEventListener('navigate', started); }
  },
  async teeCancellationOwnsBothBranches() {
    let reject, reasons, settled = 0;
    const source = new ReadableStream({
      cancel(values) { reasons = values; return new Promise((_,r)=>reject=r); }
    });
    const branches = source.tee();
    await Promise.resolve();
    const results = branches.map((branch, i) =>
      branch.cancel(i).then(()=>++settled, e=>e));
    for (let i = 0; i < 12; i++) await Promise.resolve();
    const early = settled;
    reject('refused');
    return !early && reasons.join() === '0,1' &&
      (await Promise.all(results)).join() === 'refused,refused' || 'early: ' + early;
  },
  async transactionScopeOrdering() {
    const db = await opening('scopes',1,d=>{d.createObjectStore('a');d.createObjectStore('b');});
    const events = [];
    function write(store, name) {
      const tx = db.transaction(store, 'readwrite');
      tx.objectStore(store).put(name,1).onsuccess = () => events.push(name);
      return completion(tx);
    }
    const done = [write('a','first'),write('a','second'),write('b','free')];
    const read = db.transaction('a');
    read.objectStore('a').get(1).onsuccess = e => events.push('read-' + e.target.result);
    await Promise.all([...done,completion(read)]);
    db.close();
    return events.join() === 'first,free,second,read-second' || events.join();
  },
  async intersectionDisconnectRetainsRecords() {
    const target = item('<div style="width:6px;height:6px"></div>');
    let received = 0;
    const first = new IntersectionObserver(()=>{ second.disconnect(); });
    const second = new IntersectionObserver(entries=>{ received += entries.length; });
    first.observe(target);
    second.observe(target);
    await new Promise(resolve => setTimeout(resolve,32));
    first.disconnect(); second.disconnect();
    return received === 1 || 'entries: ' + received;
  },
  authoredPatternStyle() {
    const f = item('<form class="pattern-probe">' +
      '<input pattern="[a-z]+" value=123></form>');
    const n = f.lastChild;
    return getComputedStyle(n).color.replace(/ /g,'') === 'rgb(1,2,3)' &&
      n.validity.patternMismatch && !f.checkValidity();
  },
  internalConstraintChecks() {
    const f = item('<form><input required></form>');
    let invalid = 0;
    f.firstChild.oninvalid = e => { e.preventDefault(); invalid++; };
    Object.defineProperty(f.firstChild,'checkValidity',{value:() => true});
    return !f.checkValidity() && invalid === 1;
  },
  calendarConstraints() {
    const f = item('<form><input type=week min=2020-W53 step=2 value=2021-W01>' +
      '<input type=date min=2024-02-28 step=2 value=2024-03-01>' +
      '<input type=month min=2023-11 step=3 value=2024-02>' +
      '<input type=datetime-local min="2024-02-29T23:59" value="2024-03-01T00:00:00.001"></form>');
    const [w,d,m,t] = f.querySelectorAll('input');
    return w.validity.stepMismatch && d.validity.valid && m.validity.valid && t.validity.stepMismatch;
  },
  constraintAgreement() {
    const f = item('<form><input type=number min=1 step=2 value=2></form>');
    const n = f.firstChild;
    const agrees = valid => n.validity.valid === valid && f.checkValidity() === valid &&
      f.matches('form:valid') === valid && n.matches('input:invalid') !== valid;
    if (!agrees(false)) return false;
    n.step = 'any';
    if (!agrees(true)) return false;
    n.type = 'email';
    n.value = 'a@b.,two@example.org';
    if (!agrees(false)) return false;
    n.multiple = true;
    n.value = 'one@example.org, two@example.org';
    if (!agrees(true)) return false;
    n.type = 'time'; n.min = '22:00'; n.max = '03:00'; n.value = '12:00';
    return agrees(false) && n.matches('input:out-of-range');
  },
  constraintMutationAndReset() {
    const f = item('<form><input value=abc></form>'), n = f.firstChild;
    n.pattern = '[a-z]+';
    n.value = '1';
    if (!n.matches('input:invalid')) return false;
    f.reset();
    if (!n.matches('input:valid')) return false;
    n.pattern = '[0-9]+';
    if (!f.matches('form:invalid')) return false;
    n.removeAttribute('pattern');
    return f.matches('form:valid') && n.checkValidity();
  },
  validationEligibility() {
    const f = item('<form><datalist><input required></datalist>' +
      '<select required readonly><option value="">pick</option></select>' +
      '<input type=checkbox readonly required></form>');
    const [suggestion, box] = f.querySelectorAll('input');
    return !suggestion.willValidate && !suggestion.matches('input:invalid') &&
      box.willValidate && box.validity.valueMissing && box.matches('input:invalid') &&
      f.querySelector('select').validity.valueMissing;
  },
  submissionCannotBeShadowed() {
    const f = item('<form><input required><button>Go</button></form>');
    let submitted = 0, invalid = 0;
    f.addEventListener('submit', e => {e.preventDefault(); submitted++;});
    f.addEventListener('invalid', e => {e.preventDefault(); invalid++;}, true);
    f.checkValidity = f.firstChild.checkValidity = () => true;
    f.requestSubmit();
    f.lastChild.formNoValidate = true;
    f.requestSubmit(f.lastChild);
    return invalid === 1 && submitted === 1;
  },
  canvasLongDraw() {
    const c = canvas(), prefix = ' '.repeat(300);
    c.textAlign = 'right';
    c.fillText(prefix + 'A', 20, 15);
    return c.getImageData(0,0,24,24).data.some(v => v !== 0);
  },
  canvasLongStrokeAndClip() {
    const c = canvas();
    c.textAlign = 'right';
    c.beginPath(); c.rect(12,0,12,24); c.clip();
    c.strokeText(' '.repeat(1500) + 'AB', 22, 15);
    const row = c.getImageData(0,0,24,24).data;
    return row.some(v => v) && row.every((v,i) => !v || i % 96 >= 48);
  },
  canvasWholeRunInk() {
    const c = canvas();
    c.textAlign = 'right';
    c.fontKerning = 'none';
    c.letterSpacing = '1px';
    const text = 'é'.repeat(1024) + 'W', m = c.measureText(text);
    c.letterSpacing = '0px';
    c.strokeText(text,22,15,20);
    c.letterSpacing = '1e309px';
    const overflow = c.measureText('ab');
    return Math.abs(m.actualBoundingBoxRight) < 5 &&
      Number.isFinite(overflow.actualBoundingBoxRight) &&
      c.getImageData(0,0,24,24).data.some(v => v);
  },
  canvasTextBudget() {
    const c = canvas(), text = 'A'.repeat(16385);
    return checkThrow(() => c.measureText(text), 'RangeError') &&
      checkThrow(() => c.fillText(text,0,16), 'RangeError') &&
      checkThrow(() => c.strokeText(text,0,16), 'RangeError') &&
      !c.getImageData(0,0,24,24).data.some(v => v);
  },
  async canvasExportUsesRequestTimePixels() {
    const ctx = canvas(), el = ctx.canvas;
    ctx.fillStyle = 'red';
    ctx.fillRect(0, 0, 24, 24);
    const original = el.toDataURL().split(',')[1];
    const pending = new Promise(resolve => el.toBlob(resolve));
    ctx.clearRect(0,0,24,24);
    el.width = 2;
    const blob = await pending;
    return !!blob && btoa(String.fromCharCode(...new Uint8Array(await blob.arrayBuffer()))) === original;
  },
  canvasLongMetrics() {
    const ctx = canvas(), text = 'é'.repeat(1024);
    return ctx.measureText(text + text).width > ctx.measureText(text).width * 1.9;
  },
  async verticalFlexDirections() {
    let html = '<div>';
    const ids = [], expected = [];
    for (const mode of ['vertical-rl','vertical-lr']) {
      for (const dir of ['ltr','rtl']) {
        for (const axis of ['row','column','row-reverse','column-reverse']) {
          const id = 'b' + ids.length;
          html += '<div style="display:flex;width:80px;height:60px;writing-mode:' +
            mode + ';direction:' + dir + ';flex-direction:' + axis +
            '"><div id=' + id + ' style="width:20px;height:30px"></div></div>';
          const fromRight = (mode === 'vertical-rl') !== (axis === 'column-reverse');
          const fromBottom = (dir === 'rtl') !== (axis === 'row-reverse');
          expected.push([fromRight ? 60 : 0,ids.length * 60 + (fromBottom ? 30 : 0),20,30]);
          ids.push(id);
        }
      }
    }
    const boxes = await settled(html + '</div>', ids);
    return boxes.join() === expected.join() || boxes.join(';');
  },
  async verticalFlexGaps() {
    const boxes = await settled('<div style="display:flex;writing-mode:vertical-rl;gap:4px 9px;width:80px;height:60px">' +
      '<div id=a style="width:20px;height:10px"></div><div id=b style="width:20px;height:10px"></div></div>', ['a','b']);
    return boxes[1][1] - boxes[0][1] === 19 || boxes.join();
  },
  async svgSingleDimension() {
    const boxes = await settled('<div style="width:140px">' +
      '<svg id=a width=60 viewBox="0 0 3 2" style="display:block"></svg>' +
      '<svg id=b height=24 viewBox="0 0 3 2" style="display:block"></svg></div>', ['a','b']);
    return boxes.join() === '0,0,60,40,0,40,36,24' || boxes.join();
  },
  async svgPercentageDimensions() {
    const [box] = await settled('<div style="width:120px;height:80px">' +
      '<svg id=s width="50%" height="25%" viewBox="0 0 2 1" style="display:block"></svg></div>', ['s']);
    return box.join() === '0,0,60,20' || box.join();
  },
  async tableGroupSpan() {
    const [a,b,c] = await settled('<table style="border-spacing:0;table-layout:fixed;width:120px">' +
      '<tbody><tr style="height:20px"><td id=a rowspan="0"></td><td></td></tr>' +
      '<tr style="height:25px"><td id=b></td></tr></tbody>' +
      '<tbody><tr style="height:30px"><td id=c></td><td></td></tr></tbody></table>', ['a','b','c']);
    return [a[3],b[0],c[0],c[1]].join() === '45,60,0,45' || [a,b,c].join();
  },
  async transformOrder() {
    const [a,b] = await settled('<div style="position:relative;width:120px;height:80px">' +
      '<div id=a style="width:20px;height:10px;transform-origin:0 0;transform:translateX(10px) scale(2)"></div>' +
      '<div id=b style="width:20px;height:10px;transform-origin:0 0;transform:scale(2) translateX(10px)"></div></div>', ['a','b']);
    return a.join() === '10,0,40,20' && b.join() === '20,10,40,20' || [a,b].join();
  },
  cornerGradientSerialization() {
    const box = item('<div style="background-image:linear-gradient(to right top, red, blue)"></div>');
    const image = getComputedStyle(box).backgroundImage;
    return /to (top right|right top)/.test(image) || image;
  },
  async svgAndTableBoxes() {
    const [a,b,svg] = await settled('<table style="border-spacing:0;table-layout:fixed;width:96px">' +
      '<tr><td id=a style="padding:0;width:32px"><svg id=art width="32" height="16" ' +
      'style="display:block" viewBox="0 0 16 8"><rect width="16" height="8"/></svg></td>' +
      '<td id=b style="padding:0"></td></tr></table>', ['a','b','art']);
    return a[2] === 32 && b[0] === a[0]+32 && b[2] === 64 &&
      svg[0] === a[0] && svg[2] === 32 && svg[3] === 16;
  },
  async verticalLogicalBox() {
    const [rect] = await settled('<div style="display:flex;flex-direction:column;writing-mode:vertical-rl;width:80px;height:60px">' +
      '<div id=child style="inline-size:30px;block-size:20px"></div></div>', ['child']);
    return rect.join() === '60,0,20,30';
  },
  async subgridRepeatedNames() {
    const rects = await settled('<div style="display:grid;grid-template-columns:20px 30px 40px">' +
      '<div style="display:grid;grid-column:1/4;grid-template-columns:subgrid repeat(2,[col]) [end]">' +
      '<i id=a style="grid-column:col 2/end"></i></div>' +
      '<div style="display:grid;grid-column:1/4;grid-template-columns:subgrid repeat(auto-fill,[col]) [end]">' +
      '<i id=b style="grid-column:col 3/end"></i></div></div>', ['a','b']);
    return rects[0][0] === 20 && rects[0][2] === 30 && rects[1][0] === 50 && rects[1][2] === 40;
  },
  async rangeBeyondFirstBand() {
    const p = item('<div>' + '<span>x</span>'.repeat(270) + '</div>');
    await new Promise(resolve => setTimeout(resolve,16));
    const r = new Range();
    r.selectNodeContents(p);
    const rects = r.getClientRects();
    return rects.length >= 270 && r.getBoundingClientRect().bottom >= p.lastChild.getBoundingClientRect().bottom;
  },
  unicodeSegmentBoundaries() {
    const g = new Intl.Segmenter('en').segment('e\u0301👍🏽🇨🇦👩‍💻\r\n각');
    const words = new Intl.Segmenter('fr',{granularity:'word'}).segment("l’eau 3,14! e\u0301");
    return [...g].length === 6 && g.containing(3).index === 2 &&
      g.containing(8).segment === '🇨🇦' && [...g][3].segment === '👩‍💻' &&
      [...words].filter(w=>w.isWordLike).map(w=>w.segment).join('|') === "l’eau|3,14|e\u0301" &&
      checkThrow(()=>new Intl.Segmenter('en',{granularity:'line'}),'RangeError');
  },
  wordScriptBoundaries() {
    const words = (locale,s) => [...new Intl.Segmenter(locale,{granularity:'word'}).segment(s)]
      .filter(w=>w.isWordLike).map(w=>w.segment).join('|');
    return words('ja','abcあカレー2024') === 'abc|あ|カレー|2024' &&
      words('fr','3\u202f500 12,50 _ e_mail') === '3\u202f500|12,50|e_mail' &&
      words('en','אב״ג אב׳') === 'אב״ג|אב׳';
  },
  relativeTimeParts() {
    const opts = {numeric:'auto'};
    const de = new Intl.RelativeTimeFormat('de-DE',opts);
    const it = new Intl.RelativeTimeFormat('it');
    const ja = new Intl.RelativeTimeFormat('ja',opts);
    const parts = it.formatToParts(-2,'hours');
    return de.format(-2,'days') === 'vorgestern' && de.format(-4,'week') === 'vor 4 Wochen' &&
      parts.map(p=>p.value).join('') === '2 ore fa' && parts[0].unit === 'hour' &&
      ja.format(1,'month') === '来月' && ja.format(-3,'year') === '3 年前' &&
      new Intl.RelativeTimeFormat('pt-BR', opts).format(1,'day') === 'amanhã' &&
      new Intl.RelativeTimeFormat('en',opts).format(0,'hour') === 'this hour' &&
      new Intl.RelativeTimeFormat('en',{...opts,style:'short'}).format(-1,'week') === 'last wk.' &&
      ja.format(0,'minute') === '1 分以内';
  },
  unicodePatternSets() {
    const n = item('<input>');
    const accepts = (pattern, value) => {
      n.pattern = pattern; n.value = value;
      return !n.validity.patternMismatch && n.matches('input:valid');
    };
    return accepts('[\\p{Letter}&&\\p{ASCII}]+','abc') &&
      !accepts('[\\p{Letter}&&\\p{ASCII}]+','é') &&
      !accepts('[\\p{L}--[A-Z]]+','A') && accepts('[\\p{L}--[A-Z]]+','λ') &&
      accepts('[a-]','b') && accepts('\\p{L}+','𐐀') || 'sets: '+typeof RegExp.prototype.unicodeSets;
  },
  intlOptionsAndFallbacks() {
    return checkThrow(()=>new Intl.DateTimeFormat('en',{year:'numeric',timeStyle:'short'}),'TypeError') &&
      checkThrow(()=>new Intl.DateTimeFormat('en',{dateStyle:'long',dayPeriod:'short'}),'TypeError') &&
      checkThrow(()=>new Intl.DateTimeFormat('en',{timeStyle:'bad'}),'RangeError') &&
      new Intl.RelativeTimeFormat('fr',{numeric:'auto'}).format(-1,'day') === 'hier' &&
      new Intl.RelativeTimeFormat('es').format(-2,'month') === 'hace 2 meses' &&
      new Intl.RelativeTimeFormat('en').format(-0,'second') === '0 seconds ago' &&
      new Intl.RelativeTimeFormat('zz').resolvedOptions().locale === 'en-US';
  },
  async invalidSchemasDoNotPublish() {
    let ok;
    const db = await opening('schema-check', 1, d => {
      const store = d.createObjectStore('s');
      ok = checkThrow(() => d.createObjectStore('bad',{keyPath:'a..b'}),'SyntaxError')
        && checkThrow(() => d.createObjectStore('bad',{keyPath:['a'],autoIncrement:true}),'InvalidAccessError')
        && checkThrow(() => d.createObjectStore('bad',{keyPath:'',autoIncrement:true}),'InvalidAccessError')
        && checkThrow(() => store.createIndex('bad',[]),'SyntaxError')
        && checkThrow(() => store.createIndex('bad',['a','b'],{multiEntry:true}),'InvalidAccessError')
        && !store.indexNames.contains('bad') && !d.objectStoreNames.contains('bad');
      d.createObjectStore('identity',{keyPath:''}).put('kept');
    });
    const value = await requestValue(db.transaction('identity').objectStore('identity').get('kept'));
    db.close();
    return ok && value === 'kept';
  },
  async infiniteKeyExhaustsGenerator() {
    const db = await opening('end-key',1,d => d.createObjectStore('s',{autoIncrement:true}));
    const store = db.transaction('s','readwrite').objectStore('s');
    const explicit = requestValue(store.put('last',Infinity));
    const err = failure(requestValue(store.put('next')));
    const key = await explicit;
    db.close();
    return key === Infinity && (await err)?.name === 'ConstraintError';
  },
  absoluteObserverMargins() {
    const io = new IntersectionObserver(()=>{}, {rootMargin:'1in 12PT 2pc 5%', scrollMargin:'2.54cm'});
    return io.rootMargin === '96px 16px 32px 5%' && io.scrollMargin === '96px 96px 96px 96px';
  },
  publicHeadersAndBeacon() {
    return checkThrow(() => new Headers('name: value'), 'TypeError') &&
      checkThrow(() => new Headers(null), 'TypeError') &&
      checkThrow(() => navigator.sendBeacon('data:,test'), 'TypeError') &&
      checkThrow(() => navigator.sendBeacon('https://['), 'TypeError');
  },
  async byteStreamPullInto() {
    let saved, pulls = 0;
    const s = new ReadableStream({ type:'bytes', pull(c) {
      if (!(c instanceof ReadableByteStreamController)) throw Error('missing byte controller');
      const request = saved = c.byobRequest;
      request.view[0] = ++pulls;
      request.respond(1);
      if (pulls === 2) c.close();
    }});
    const reader = s.getReader({mode:'byob'}), buffer = new Uint8Array(4);
    const first = await reader.read(buffer,{min:2});
    const end = await reader.read(new Uint8Array(1));
    return first.value.join() === '1,2' && !first.done && !buffer.byteLength &&
      end.done && end.value.byteLength === 0 && saved.view === null &&
      checkThrow(() => saved.respond(1), 'TypeError');
  },
  async byteStreamTransferredResponse() {
    let eof;
    const stream = new ReadableStream({type:'bytes', pull(c) {
      const request = c.byobRequest;
      if (!eof) {
        const buffer = request.view.buffer;
        const moved = structuredClone(buffer, {transfer:[buffer]});
        const bytes = new Uint8Array(moved, 1, 1);
        bytes[0] = 42;
        request.respondWithNewView(bytes);
        eof = true;
      } else {
        eof = request.view;
        c.close();
        request.respond(0);
      }
    }});
    const reader = stream.getReader({mode:'byob'});
    const first = await reader.read(new Uint8Array(new ArrayBuffer(4), 1, 2));
    const end = await reader.read(new Uint8Array(1));
    return first.value.join() === '42' && first.value.byteOffset === 1 &&
      end.done && end.value.length === 0 && eof.byteLength === 0;
  },
  async byteStreamQueuedAndTee() {
    const s = new ReadableStream({ type:'bytes', start(c) {
      c.enqueue(new Uint8Array([1,2,3])); c.close();
    }});
    const [left,right] = s.tee(), reader = left.getReader({mode:'byob'});
    const a = await reader.read(new Uint8Array(2)), b = await reader.read(new Uint8Array(2));
    return a.value.join() === '1,2' && b.value.join() === '3' &&
      (await right.getReader().read()).value.join() === '1,2,3' &&
      checkThrow(() => new ReadableStream().getReader({mode:'byob'}), 'TypeError');
  },
  async byteStreamTeePullInto() {
    const stream = new ReadableStream({type:'bytes', pull(c) {
      const request = c.byobRequest;
      request.view[0] = 19;
      request.respond(1);
      c.close();
    }});
    const [a, b] = stream.tee();
    const reader = a.getReader({mode:'byob'});
    const first = await reader.read(new Uint8Array(1));
    const second = await b.getReader().read();
    first.value[0] = 0;
    return second.value[0] === 19 && (await reader.read(new Uint8Array(1))).done;
  },
  async byteStreamReleaseAndCancel() {
    let request;
    const stream = new ReadableStream({type:'bytes', pull(c) {
      request = c.byobRequest;
      if (!request) return;
      request.view[0] = 42;
      request.respond(1);
      request = c.byobRequest;
      return new Promise(() => {});
    }});
    const first = stream.getReader({mode:'byob'});
    const pending = failure(first.read(new Uint8Array(3), {min:2}));
    await drainMicrotasks();
    first.releaseLock();
    if ((await pending)?.name !== 'TypeError' || request.view !== null) return false;
    const second = stream.getReader({mode:'byob'});
    if ((await second.read(new Uint8Array(2))).value.join() !== '42') return false;
    const last = second.read(new Uint8Array(1));
    await second.cancel();
    const result = await last;
    return result.done && result.value === undefined;
  },
  async byteStreamBodyViews() {
    const blob = new Blob(['ab']);
    for (const stream of [blob.stream(), new Response('ab').body,
        new Request('https://a.test/', {method:'POST', body:'ab'}).body]) {
      const reader = stream.getReader({mode:'byob'});
      const target = new DataView(new ArrayBuffer(4),1,2);
      const {value} = await reader.read(target);
      if (!(value instanceof DataView) || value.byteOffset !== 1 ||
          value.getUint16(0) !== 0x6162 || !(await reader.read(new Uint8Array(1))).done)
        return false;
    }
    return await blob.text() === 'ab';
  },
  selectPlaceholderOnly() {
    const f = item('<form><select required><option value="">pick</option>' +
      '<option value="">real</option></select></form>');
    const s = f.firstChild;
    if (!s.validity.valueMissing) return false;
    s.selectedIndex = 1;
    if (!s.checkValidity() || !f.matches(':valid')) return false;
    s.selectedIndex = 0;
    s.size = 2;
    if (!s.checkValidity()) return false;
    s.multiple = true;
    s.selectedIndex = -1;
    return s.validity.valueMissing;
  },
  ownerValidityFollowsAssociation() {
    const a = item('<form id=owner></form><form id=other><input required form=owner></form>'),
      b = a.nextElementSibling, input = b.firstChild;
    if (!a.matches(':invalid') || !b.matches(':valid')) return false;
    input.removeAttribute('form');
    return a.matches(':valid') && b.matches(':invalid');
  },
  async validityAndRadioGroupHaveDistinctKeys() {
    const f = item('<form id=group><input type=radio name=":invalid"></form>' +
      '<input type=radio name=":invalid" required form=group>' +
      '<style>form:invalid input:indeterminate{width:53px}</style>');
    await new Promise(resolve => setTimeout(resolve, 16));
    const radio = f.firstChild;
    if (!f.matches(':invalid') || getComputedStyle(radio).width !== '53px') return false;
    f.nextElementSibling.checked = true;
    return f.matches(':valid') && !radio.matches(':indeterminate');
  },
  validationBooleansAndUnicodeSets() {
    const input = item('<input disabled>');
    if (input.validity.valueMissing !== false || input.validity.patternMismatch !== false)
      return false;
    input.disabled = false;
    input.pattern = '[[a-z]--[aeiou]]+';
    input.value = 'a';
    if (!input.validity.patternMismatch) return false;
    input.value = 'bc';
    return input.checkValidity();
  },
  equalityByNamespaceAndDoctype() {
    const el = ns => document.createElementNS(ns, 'p:tag'),
      dt = id => document.implementation.createDocumentType('x', id, '');
    const a = el('urn:a'), b = el('urn:a');
    if (!a.isEqualNode(b) || a.isEqualNode(el('urn:b')) ||
        !checkThrow(() => a.isEqualNode({}), 'TypeError')) return false;
    a.setAttributeNS('urn:a', 'p:z', 'same');
    b.setAttributeNS('urn:b', 'p:z', 'same');
    return !a.isEqualNode(b) && !dt('one').isEqualNode(dt('two'));
  },
  secondaryBaseFollowsFirstBase() {
    const doc = document.implementation.createHTMLDocument('');
    doc.head.innerHTML = '<base href="https://a.test/path/"><base href="https://b.test/">';
    const link = doc.createElement('a');
    link.setAttribute('href', 'x');
    doc.body.appendChild(link);
    if (doc.baseURI !== 'https://a.test/path/' || link.baseURI !== doc.baseURI ||
        link.href !== 'https://a.test/path/x') return false;
    doc.head.firstChild.remove();
    return link.href === 'https://b.test/x';
  },
  rangeNodeAndOffsetConversion() {
    const text = item('<p>abc</p>').firstChild, r = new Range();
    r.setStart(text, 1.9);
    r.setEnd(text, 4294967298);
    return r.startOffset === 1 && r.endOffset === 2 &&
      checkThrow(() => r.setEnd(document.doctype, 0), 'InvalidNodeTypeError') &&
      checkThrow(() => r.selectNodeContents(document.doctype), 'InvalidNodeTypeError') &&
      checkThrow(() => r.setStart({}, 0), 'TypeError');
  },
  async rangeRectBoundaries() {
    const p = item('<p><span><b>ab</b></span></p>'), r = new Range();
    const t = p.firstChild.firstChild.firstChild;
    t.splitText(1);
    await new Promise(resolve => setTimeout(resolve,16));
    r.selectNodeContents(t.parentNode);
    if (r.getClientRects().length !== 2) return false;
    r.selectNodeContents(p);
    return r.getClientRects().length === 3;
  },
  async countAndCursorBindings() {
    let deleted, badDeleted;
    const db = await opening('cursor-bindings', 1, d => {
      const s = d.createObjectStore('rows'); deleted = s.createIndex('gone','n');
      s.deleteIndex('gone');
      badDeleted = ['count','openCursor','openKeyCursor'].every(n =>
        checkThrow(() => deleted[n]({}), 'InvalidStateError'));
      s.createIndex('groups','n');
      for (const [key,n] of [[1,8],[2,8],[3,9]]) s.put({n},key);
    });
    const tx = db.transaction('rows'), done = completion(tx), s = tx.objectStore('rows'),
      i = s.index('groups'), work = [];
    for (const source of [s,i]) {
      for (const n of ['count','openCursor','openKeyCursor'])
        if (source[n].length !== 0 ||
            !checkThrow(() => source[n].call(source === i ? s : i), 'TypeError')) return false;
      work.push(requestValue(source.count()).then(v => v === 3));
      for (const n of ['openCursor','openKeyCursor']) {
        if (!checkThrow(() => source[n]({}, 'backwards'), 'TypeError')) return false;
        const r = source[n](null, 'prevunique'), seen = [];
        work.push(new Promise(resolve => { r.onsuccess = () => {
          const c = r.result;
          if (!c) return resolve(seen.join() === (source === s ? '3,2,1' : '3,1'));
          if (r.source !== source || c.source !== source || ('value' in c) !== (n === 'openCursor'))
            return resolve(false);
          seen.push(c.primaryKey); c.continue();
        }; }));
      }
    }
    if (!badDeleted || !(await Promise.all(work)).every(Boolean) || !await done) return false;
    for (const source of [s,i]) for (const n of ['count','openCursor','openKeyCursor'])
      if (!checkThrow(() => source[n]({}), 'TransactionInactiveError')) return false;
    const tx2 = db.transaction('rows'), aborted = completion(tx2), store = tx2.objectStore('rows');
    const key = [1]; let first = true;
    Object.defineProperty(key, 0, {get(){if(first){first=false;tx2.abort()} return 1}});
    const rejected = checkThrow(() => store.openCursor(key), 'TransactionInactiveError');
    await aborted; db.close(); return rejected;
  },
  async storeAndIndexReadBindingsAgree() {
    const db = await opening('read-bindings', 1, d => {
      const store = d.createObjectStore('rows');
      store.createIndex('byGroup', 'group');
      store.put({group:'a', n:2}, 2); store.put({group:'a', n:1}, 1);
    });
    const tx = db.transaction('rows'), done = completion(tx),
      store = tx.objectStore('rows'), index = store.index('byGroup');
    const pending = [];
    for (const [source, key] of [[store, 1], [index, 'a']]) {
      if (!checkThrow(() => source.get(), 'TypeError') ||
          !checkThrow(() => source.getKey(null), 'DataError')) return false;
      const range = source === store ? IDBKeyRange.bound(1, 2) : key;
      for (const [name, args, expect] of [
        ['get', [key], {group:'a', n:1}], ['getKey', [key], 1],
        ['getAll', [range, 1], [{group:'a', n:1}]], ['getAllKeys', [range], [1,2]]
      ]) {
        if (source[name].length !== (name === 'get' || name === 'getKey' ? 1 : 0) ||
            !checkThrow(() => source[name].call(source === store ? index : store, ...args), 'TypeError'))
          return false;
        const request = source[name](...args);
        if (request.source !== source) return false;
        pending.push(requestValue(request).then(v => JSON.stringify(v) === JSON.stringify(expect)));
      }
    }
    if (!(await Promise.all(pending)).every(Boolean) || !await done) return false;
    db.close();
    for (const source of [store,index]) {
      for (const name of ['get','getKey','getAll','getAllKeys'])
        if (!checkThrow(() => source[name]({}), 'TransactionInactiveError')) return false;
      if (!checkThrow(() => source.get(), 'TypeError') ||
          !checkThrow(() => source.getAll({}, -1), 'TypeError')) return false;
    }
    return true;
  },
  async commitCannotBeAborted() {
    const db = await opening('commit', 1, d => d.createObjectStore('store'));
    const tx = db.transaction('store', 'readwrite'), done = completion(tx);
    const write = requestValue(tx.objectStore('store').put('saved', 1)).catch(() => null);
    tx.commit();
    const rejects = checkThrow(() => tx.abort(), 'InvalidStateError');
    const saved = await done;
    await write;
    const value = await requestValue(db.transaction('store').objectStore('store').get(1));
    const blocker = db.transaction('store', 'readwrite');
    blocker.objectStore('store').put('blocker', 2);
    const queued = db.transaction('store', 'readwrite'), queuedDone = completion(queued);
    const queuedWrite = requestValue(queued.objectStore('store').put('queued', 3)).catch(() => null);
    queued.commit();
    const rejectsWhileQueued = checkThrow(() => queued.abort(), 'InvalidStateError');
    const queuedSaved = await queuedDone;
    await queuedWrite;
    const queried = await requestValue(db.transaction('store').objectStore('store').get(3));
    const explicit = db.transaction('store');
    const aborted = completion(explicit);
    explicit.abort();
    const repeat = checkThrow(() => explicit.abort(), 'InvalidStateError');
    await aborted;
    db.close();
    return rejects && saved && value === 'saved' && rejectsWhileQueued && queuedSaved &&
      queried === 'queued' && repeat && explicit.error === null &&
      checkThrow(() => tx.abort(), 'InvalidStateError');
  },
  async objectStoreRenameIsTransactional() {
    let during = false, abandoned;
    let db = await opening('rename', 1, d => d.createObjectStore('old').put('saved', 1));
    db.close();
    const rollback = await opening('rename', 2, (_d,t) => {
      abandoned = t.objectStore('old');
      abandoned.name = 'aborted';
      t.abort();
    }).then(() => false, e => e.name === 'AbortError');
    db = await opening('rename', 2, (d,t) => {
      const store = t.objectStore('old');
      store.name = 'new';
      during = d.objectStoreNames.contains('new') && t.objectStore('new') === store &&
        checkThrow(() => t.objectStore('old'), 'NotFoundError');
    });
    const tx = db.transaction('new'), store = tx.objectStore('new');
    const rejects = checkThrow(() => { store.name = 'wrong'; }, 'InvalidStateError');
    const value = await requestValue(store.get(1));
    db.close();
    return rollback && abandoned.name === 'old' && during && rejects && value === 'saved';
  },
  async returnedKeyPathsCannotMutateSchema() {
    const db = await opening('paths', 1, d => d.createObjectStore('s',
      {keyPath:['x','y']}).createIndex('i',['a','b']));
    const s = db.transaction('s','readwrite').objectStore('s');
    const storePath=s.keyPath; storePath[0] = 'bad';
    const index = s.index('i');
    const indexPath=index.keyPath; indexPath[0] = 'bad';
    const key = await requestValue(s.put({x:1,y:2,a:3,b:4}));
    const found = await requestValue(index.getKey([3,4]));
    db.close();
    return key.join() === '1,2' && found.join() === '1,2' &&
      s.keyPath===storePath && index.keyPath===indexPath;
  },
  async overflowClipsScriptHitTargets() {
    const p = item('<div style="position:relative;overflow:hidden;width:60px;height:50px">' +
      '<button style="position:absolute;left:45px;top:10px;width:50px;height:30px">x</button></div>');
    await new Promise(resolve => setTimeout(resolve, 16));
    const r = p.getBoundingClientRect(), button = p.firstChild;
    return document.elementFromPoint(r.left+50,r.top+20) === button &&
      !document.elementsFromPoint(r.left+70,r.top+20).includes(button);
  },
  async percentageRelativeUsesDefiniteHeight() {
    const html = h => '<div style="position:relative;width:120px;'+h+'"><div id=a style="position:relative;top:50%;height:30px"></div><div style="height:20px"></div></div>';
    const [a] = await settled(html(''),['a']), [b] = await settled(html('height:80px'),['a']);
    return a[1] === 0 && b[1] === 40;
  },
  async flexAutomaticMinimumIncludesFixedContent() {
    const [a,b] = await settled('<div style="width:70px;display:flex"><div id=a style="flex:1"><div style="width:100px;height:10px"></div></div><div id=b style="flex:none;width:20px;height:10px"></div></div>',['a','b']);
    return a[2] === 100 && b[0] === 100;
  },
  async rtlGridStartsOnTheRight() {
    const [a,b] = await settled('<div style="width:150px;direction:rtl;display:grid;grid-template-columns:30px 40px"><div id=a style="height:10px"></div><div id=b style="height:10px"></div></div>',['a','b']);
    return a[0] === 120 && a[2] === 30 && b[0] === 80 && b[2] === 40;
  },
  async autoFillRetainsEmptyTracks() {
    const html = state => '<div style="width:130px;display:grid;grid-template-columns:repeat('+state+',minmax(30px,1fr));column-gap:5px"><div id=a style="height:10px"></div><div id=b style="height:10px"></div></div>';
    const [a,b] = await settled(html('auto-fill'),['a','b']);
    const [c] = await settled(html('auto-fit'),['a']);
    return a[2] === 40 && b[0] === 45 && c[2] >= 62;
  },
  async absoluteGridAutoEndUsesPaddingEdge() {
    const html = end => '<div style="width:150px;position:relative;display:grid;grid-template-columns:30px 50px;grid-template-rows:18px 30px"><div id=a style="position:absolute;grid-column:2'+end+';grid-row:2;inset:0"></div></div>';
    const [a] = await settled(html(''),['a']), [b] = await settled(html(' / 3'),['a']);
    return a[0] === 30 && a[2] === 120 && b[0] === 30 && b[2] === 50;
  },
  canvasCurrentPathCapturesTransformOnInsertion() {
    const c = canvas();
    c.translate(8,0); c.beginPath(); c.rect(0,0,4,4); c.resetTransform(); c.fill();
    return c.getImageData(1,1,1,1).data[3] === 0 && c.getImageData(9,1,1,1).data[3] === 255;
  },
  forgivingIsFallbackDoesNotThrow() {
    const p = item('<div><i class=x></i></div>');
    return p.querySelector(':is(:invalidpseudoexample, .x)') === p.firstChild;
  },
  emailPatternChecksEveryAddress() {
    const i = item('<input type=email multiple pattern="[^@]+@example[.]test">');
    i.value = 'one@example.test,two@example.test';
    if (i.validity.patternMismatch) return false;
    i.value = 'one@example.test,two@other.test';
    return i.validity.patternMismatch;
  },
  temporalInputsRejectImpossibleValues() {
    return [['time','25:00'],['month','2025-13'],['week','2025-W54'],['week','2021-W53']]
      .every(([t,v]) => { const i = item('<input type='+t+'>'); i.value=v; return i.value===''; });
  },
  valueAsNumberFormatsTemporalValues() {
    return [['time',3723004,'01:02:03.004'],['month',661,'2025-02'],['week',1735516800000,'2025-W01']]
      .every(([t,n,s]) => { const i=item('<input type='+t+'>'); i.valueAsNumber=n; return i.value===s && i.valueAsNumber===n; });
  },
  valueAsDateUsesTimeAndISOWeekEpochs() {
    const d = new Date('2025-02-03T09:08:07.004Z'), w = item('<input type=week>');
    w.valueAsDate = d;
    if (w.value !== '2025-W06' || w.valueAsDate?.toISOString() !== '2025-02-03T00:00:00.000Z') return false;
    const t=item('<input type=time>'); t.valueAsDate=d;
    return t.valueAsDate?.toISOString() === '1970-01-01T09:08:07.004Z';
  },
  periodicTimeRangeIncludesTheAfterMidnightSegment() {
    const i=item('<input type=time min="22:00" max="02:00">');
    i.value='01:00'; if (!i.checkValidity()) return false;
    i.value='12:00'; return i.validity.rangeUnderflow && i.validity.rangeOverflow;
  },
  defaultInputStepsAreEnforced() {
    const n=item('<input type=number>'); n.value='1.5';
    if (!n.validity.stepMismatch) return false;
    n.step='any'; if (n.validity.stepMismatch) return false;
    const t=item('<input type=time>'); t.value='10:20:30';
    return t.validity.stepMismatch;
  },
  stepUpStaysOnTheStepLattice() {
    const n=item('<input type=number min=0 max=5 step=2 value=1>');
    n.stepUp(); if(n.value!=='2') return false;
    n.stepUp(); n.stepUp();
    return n.value==='4' && n.checkValidity();
  },
  async fractionalFlexFactorsLimitDistribution() {
    const [a,b] = await settled('<div style="width:100px;display:flex"><div id=a style="flex:.2 1 20px"></div><div id=b style="flex:.3 1 20px"></div></div>',['a','b']);
    const [c,d] = await settled('<div style="width:100px;display:flex"><div id=a style="flex:0 .2 80px"></div><div id=b style="flex:0 .3 60px"></div></div>',['a','b']);
    return a[2]===32 && b[2]===38 && Math.abs(c[2]-71)<=1 && Math.abs(d[2]-49)<=1 && c[2]+d[2]===120;
  },
  async indefiniteFlexBasisUsesContentNotDeclaredHeight() {
    const [a,b] = await settled('<div style="width:120px;display:flex;flex-direction:column"><div id=a style="height:20px;flex:0 0 50%"><div style="height:33px"></div></div><div id=b style="height:10px"></div></div>',['a','b']);
    return a[3]===33 && b[1]===33;
  },
  async flexBaselineTracksNestedAtomicInline() {
    const [a,b] = await settled('<div style="display:flex;align-items:baseline"><div id=a style="width:20px;height:30px"><span style="display:inline-block;width:4px;height:8px"></span></div><div id=b style="width:20px;height:24px"><span style="display:inline-block;width:4px;height:16px"></span></div></div>',['a','b']);
    return a[1]>b[1];
  },
  async opfsOrdinaryWritersHaveIndependentStaging() {
    const root=await navigator.storage.getDirectory(), file=await root.getFileHandle('twowriters',{create:true});
    const a=await file.createWritable(); let b;
    try {
      b=await file.createWritable();
      const blocksExclusive = () => file.createWritable({mode:'exclusive'}).then(
        async stream => { await stream.abort(); return false; },
        error => error.name === 'NoModificationAllowedError');
      if (!await blocksExclusive()) return false;
      await a.write('first'); await b.write('second'); await a.close();
      const first=await (await file.getFile()).text();
      if (!await blocksExclusive()) return false;
      await b.close();
      const last=await (await file.getFile()).text();
      const exclusive=await file.createWritable({mode:'exclusive'});
      await exclusive.abort();
      return first==='first' && last==='second';
    } finally {
      await a.abort().catch(()=>{}); if(b) await b.abort().catch(()=>{});
      await root.removeEntry('twowriters');
    }
  },
  async invalidCompoundKeysAreRejectedBeforeQueueing() {
    const db=await opening('invalid',1,d=>d.createObjectStore('s',{keyPath:['x','y']}));
    const s=db.transaction('s','readwrite').objectStore('s');
    const result=checkThrow(()=>s.put({x:1}),'DataError');
    db.close(); return result;
  },
  returnedKeyRangeBoundsDoNotChangeQueries() {
    const a=IDBKeyRange.bound(2,4), b=IDBKeyRange.lowerBound([2]);
    a.lower=50; b.lower[0]=50;
    return a.lower===2 && a.includes(3) && b.includes([3]);
  },
  async nameListsAndOldHandlesPreserveTheirSchemaRevision() {
    let current=false;
    let db=await opening('names',1,(d,t)=>{
      const stores=d.objectStoreNames, scope=t.objectStoreNames;
      const s=d.createObjectStore('s'), indexes=s.indexNames;
      s.createIndex('i','x');
      current=stores.length===0&&scope.length===0&&indexes.length===0&&
        d.objectStoreNames.contains('s')&&t.objectStoreNames.contains('s')&&s.indexNames.contains('i');
    });
    const tx=db.transaction('s'), old=tx.objectStore('s');
    await completion(tx); db.close();
    db=await opening('names',2,(_d,t)=>{
      const s=t.objectStore('s');
      s.deleteIndex('i');
      s.name='new';
    });
    const next=db.transaction('new').objectStore('new');
    db.close();
    return current && old.name==='s' && old.indexNames.contains('i') && next.indexNames.length===0;
  },
  async storeAndIndexHandlesAreStableWithinAScope() {
    let same=false;
    const db=await opening('identity',1,(d,t)=>{
      const s=d.createObjectStore('s'), i=s.createIndex('i','x');
      same=s===t.objectStore('s') && i===s.index('i');
    });
    const t=db.transaction('s'), s=t.objectStore('s');
    same=same&&s===t.objectStore('s')&&s.index('i')===s.index('i');
    db.close(); return same;
  },
  checkboxActivationTemporarilyClearsIndeterminate() {
    const i=item('<input type=checkbox>'); i.indeterminate=true; let seen=false;
    i.onclick=e=>{seen=i.checked&&!i.indeterminate; e.preventDefault();}; i.click();
    return seen&&!i.checked&&i.indeterminate;
  },
  canvasGradientSharesThePaintCoordinateSpace() {
    const c=canvas(); c.translate(8,0);
    const g=c.createLinearGradient(0,0,4,0);
    g.addColorStop(0,'red'); g.addColorStop(1,'blue'); c.fillStyle=g; c.fillRect(0,0,4,1);
    const a=c.getImageData(8,0,1,1).data, b=c.getImageData(11,0,1,1).data;
    return a[0]>a[2]&&b[2]>b[0];
  },
  modalDialogCannotBeShownAsNonmodal() {
    const d=item('<dialog>x</dialog>'); d.showModal(); d.showModal();
    return checkThrow(()=>d.show(),'InvalidStateError')&&d.open;
  },
  invalidCanvasDashPreservesThePreviousPattern() {
    const c=canvas(); c.setLineDash([2,3,4]); c.setLineDash([1,-1]);
    return c.getLineDash().join()==='2,3,4,2,3,4';
  },
  async byteStreamHardeningAndEdgeCases() {
    if (Object.getPrototypeOf(ReadableStreamDefaultReader.prototype) !== Object.prototype ||
        Object.getPrototypeOf(ReadableStreamBYOBReader.prototype) !== Object.prototype)
      return false;
    const brandStream = new ReadableStream({ type: 'bytes', start(c) { c.close(); } });
    const defReader = brandStream.getReader();
    const wrongRelease = checkThrow(
      () => ReadableStreamBYOBReader.prototype.releaseLock.call(defReader), 'TypeError');
    const wrongClosed = checkThrow(
      () => Object.getOwnPropertyDescriptor(ReadableStreamBYOBReader.prototype, 'closed').get.call(defReader), 'TypeError');
    defReader.releaseLock();
    if (!wrongRelease || !wrongClosed) return false;
    // respondWithNewView preserves previously filled prefix bytes and accepts 0-byte EOF view.
    let step = 0;
    const prefixStream = new ReadableStream({ type: 'bytes', pull(c) {
      const req = c.byobRequest;
      if (step === 0) {
        req.view[0] = 7;
        req.respond(1);
      } else if (step === 1) {
        const fresh = new Uint8Array(new ArrayBuffer(4), 1, 1);
        fresh[0] = 9;
        req.respondWithNewView(fresh);
      } else {
        c.close();
        req.respondWithNewView(new Uint8Array(new ArrayBuffer(0)));
      }
      step++;
    }});
    const pReader = prefixStream.getReader({ mode: 'byob' });
    const first = await pReader.read(new Uint8Array(4), { min: 2 });
    const eof = await pReader.read(new Uint8Array(1));
    if (first.value.join() !== '7,9' || !eof.done || eof.value.byteLength !== 0) return false;
    // Resizable ArrayBuffer transfers to fixed-length cleanly in BYOB reads.
    const rabStream = new ReadableStream({ type: 'bytes', start(c) {
      c.enqueue(new Uint8Array([3, 4])); c.close();
    }});
    const rabBuf = new ArrayBuffer(4, { maxByteLength: 16 });
    const rabRead = await rabStream.getReader({ mode: 'byob' }).read(new Uint8Array(rabBuf));
    if (rabRead.value.join() !== '3,4' || rabRead.value.buffer.resizable) return false;
    // Float16Array BYOB view succeeds when Float16Array exists.
    if (typeof Float16Array === 'function') {
      const f16Stream = new ReadableStream({ type: 'bytes', start(c) {
        c.enqueue(new Uint8Array([0, 60])); c.close();
      }});
      const f16Res = await f16Stream.getReader({ mode: 'byob' }).read(new Float16Array(1));
      if (!(f16Res.value instanceof Float16Array) || f16Res.value[0] !== 1) return false;
    }
    // tee() close isolates partial-element error on one branch from sibling branch.
    const teeStream = new ReadableStream({ type: 'bytes', start(c) {
      c.enqueue(new Uint8Array([55])); c.close();
    }});
    const [left, right] = teeStream.tee();
    const leftErr = await failure(left.getReader({ mode: 'byob' }).read(new Uint16Array(1)));
    const rightVal = await right.getReader({ mode: 'byob' }).read(new Uint8Array(1));
    return leftErr?.name === 'TypeError' && rightVal.value.join() === '55';
  },
  async createObjectStoreChecksUpgradeBeforeKeyPath() {
    const db = await opening('upgrade-order', 1, d => d.createObjectStore('s'));
    const ok = checkThrow(() => db.createObjectStore('bad', { keyPath: 'a..b' }), 'InvalidStateError');
    db.close();
    return ok;
  },
  formRadioStateBeyondFirstFourThousandNodes() {
    const host = item('<div>' + '<span></span>'.repeat(4200) +
      '<form><input type=radio name=g required><input type=radio name=g checked></form></div>');
    const form = host.querySelector('form'), radios = form.querySelectorAll('input');
    if (!form.matches(':valid') || radios[0].matches(':indeterminate')) return false;
    radios[1].checked = false;
    return form.matches(':invalid') && radios[0].matches(':indeterminate');
  },
  async svgIntegerViewBoxAutoWidthPreserved() {
    const rects = await settled(
      '<div style="width:140px">' +
      '<svg id=a viewBox="0 0 3 2" style="display:block;aspect-ratio:3/2"></svg>' +
      '<svg id=b viewBox="0 0 3 2" height="24" style="display:block;height:auto"></svg>' +
      '</div>', ['a', 'b']);
    return rects[0][2] >= 139 && rects[0][2] <= 140 && rects[0][3] >= 92 && rects[0][3] <= 94 &&
      rects[1][2] === 140 && rects[1][3] >= 92 && rects[1][3] <= 94;
  },
  async verticalFlexRtlAlignmentAndAutoMargin() {
    const [a] = await settled(
      '<div style="display:flex;writing-mode:vertical-rl;direction:rtl;flex-direction:column;width:80px;height:60px">' +
      '<div id=a style="width:20px;height:30px;margin-top:auto"></div></div>', ['a']);
    const [b] = await settled(
      '<div style="display:flex;writing-mode:vertical-rl;direction:rtl;flex-direction:column;flex-wrap:wrap;align-content:start;width:80px;height:60px">' +
      '<div id=b style="width:20px;height:30px"></div></div>', ['b']);
    const [c] = await settled(
      '<div style="display:flex;writing-mode:vertical-rl;direction:rtl;flex-direction:row;justify-content:start;width:80px;height:60px">' +
      '<div id=c style="width:20px;height:30px"></div></div>', ['c']);
    return a[1] === 30 && b[1] === 30 && c[1] === 30;
  },
  formImageCalendarEmailAndFragmentConstraints() {
    const img = item('<input type=image>');
    if (img.willValidate || img.matches(':valid') || img.matches(':invalid')) return false;
    const cal = item('<input type=date placeholder="x">');
    if (cal.matches(':placeholder-shown')) return false;
    const email = item('<input type=email value="a@&#10;b.com">');
    if (email.value !== 'a@b.com' || email.validity.typeMismatch || !email.matches(':valid'))
      return false;
    const form = item('<form></form>');
    form.insertAdjacentHTML('beforeend', '<input pattern="[a-z]+" value="123">');
    const fragInput = form.firstChild;
    if (!fragInput.matches(':invalid') || !form.matches(':invalid')) return false;
    const host = item('<div></div>');
    host.attachShadow({ mode: 'open' });
    host.innerHTML = '<form><input pattern="[a-z]+" value="999"></form>';
    const shadowLightInput = host.querySelector('input');
    return shadowLightInput.matches(':invalid');
  },
  intlRelativeTimeSubtagsAndSegmenterAscii() {
    const zhTw = new Intl.RelativeTimeFormat('zh-TW', { numeric: 'auto' }).format(1, 'day');
    const zhHant = new Intl.RelativeTimeFormat('zh-Hant', { numeric: 'auto' }).format(1, 'day');
    const zhHantTw = new Intl.RelativeTimeFormat('zh-Hant-TW', { numeric: 'auto' }).format(1, 'day');
    const zhExt = new Intl.RelativeTimeFormat('zh-TW-u-nu-latn', { numeric: 'auto' }).format(1, 'day');
    const ptPt = new Intl.RelativeTimeFormat('pt-PT', { numeric: 'always' }).format(0, 'day');
    const ptExt = new Intl.RelativeTimeFormat('pt-PT-u-nu-latn', { numeric: 'always' }).format(0, 'day');
    const ptBr = new Intl.RelativeTimeFormat('pt-BR', { numeric: 'always' }).format(0, 'day');
    const words = [...new Intl.Segmenter('en', { granularity: 'word' }).segment('foo_1 bar-2')]
      .filter(s => s.isWordLike).map(s => s.segment).join(',');
    return zhTw === zhHant && zhTw === zhHantTw && zhTw === zhExt
      && ptPt === ptExt && ptPt !== ptBr && words === 'foo_1,bar,2';
  },
};

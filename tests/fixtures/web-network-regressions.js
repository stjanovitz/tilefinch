const mount = document.getElementById('mount');
const wait = ms => new Promise(done => setTimeout(done, ms));
const event = (target, name) => new Promise(done => {
  target.addEventListener(name, done, {once: true});
});
const thrown = run => {
  try { run(); } catch (error) { return error.name; }
  return 'nothing';
};
const rejected = promise => promise.then(() => 'nothing', error => error.name);
/* undefined when equal, so a case returns what differed. */
const same = (actual, expected) => JSON.stringify(actual) === JSON.stringify(expected)
  || JSON.stringify(actual);
const finished = request => new Promise((resolve, reject) => {
  request.onsuccess = () => resolve(request.result);
  request.onerror = () => reject(request.error);
});
const cases = {
  async streamCancelOpaqueReason() {
    const reader = (await fetch('/stream?count=8')).body.getReader();
    if ((await reader.read()).done) return 'missing prefix';
    await reader.cancel(Object.create(null));
    await reader.closed;
    return same((await reader.read()).done, true);
  },
  async streamAbortKeepsTypeError() {
    const controller = new AbortController(), reason = new TypeError('stop reading');
    const response = await fetch('/stream?count=8', {signal: controller.signal});
    const reader = response.body.getReader();
    if ((await reader.read()).done) return 'missing prefix';
    controller.abort(reason);
    return same(await reader.closed.catch(error => error === reason), true);
  },
  async abortBeforeHeadersKeepsTypeError() {
    const controller = new AbortController(), reason = new TypeError('stop fetch');
    const result = fetch('/bytes?count=1', {signal: controller.signal});
    controller.abort(reason);
    return same(await result.catch(error => error === reason), true);
  },
  storageHoldsManyKeysInOrder() {
    for (let i = 0; i < 1500; i++) localStorage.setItem('key-' + i, 'value ' + i);
    const long = 'k'.repeat(200);
    localStorage.setItem(long, 'long');
    localStorage.removeItem('key-3');
    const seen = [localStorage.length, localStorage.key(3), localStorage['key-1499'],
      localStorage.getItem(long), localStorage.getItem('key-3'),
      Object.keys(localStorage).length];
    localStorage.clear();
    return same([...seen, localStorage.length],
      [1500, 'key-4', 'value 1499', 'long', null, 1500, 0]);
  },
  async cookiesOfALargeSiteAreAllSent() {
    for (let i = 0; i < 150; i++)
      document.cookie = 'cookie' + i + '=' + 'v'.repeat(70) + '; path=/';
    const count = text => text.split('cookie').length - 1;
    const here = count(document.cookie),
      sent = count((await (await fetch('/echo')).json()).headers.cookie);
    for (let i = 0; i < 150; i++) document.cookie = 'cookie' + i + '=; max-age=0; path=/';
    return same([here, sent, document.cookie], [150, 150, '']);
  },
  async databaseTakesManyRequestsAndNames() {
    for (let i = 0; i < 12; i++) (await finished(indexedDB.open('many-' + i))).close();
    const open = indexedDB.open('rows');
    open.onupgradeneeded = () => open.result.createObjectStore('rows');
    const db = await finished(open), work = db.transaction('rows', 'readwrite'),
      store = work.objectStore('rows');
    for (let i = 0; i < 1500; i++) store.put({i}, i);
    await event(work, 'complete');
    const rows = await finished(db.transaction('rows').objectStore('rows').count());
    db.close();
    return same(rows, 1500);
  },
  addressesParseAsTheStandardSays() {
    const read = (text, base) => {
      try {
        const url = new URL(text, base);
        return [url.href, url.username, url.password, url.host, url.port,
          url.pathname, url.search, url.hash, url.origin].join(' ');
      } catch (error) { return error.name; }
    };
    return same([
      read('page.html'), read('//host/'), read('http://256.256.256.256/'),
      read(' HTTP://User:p%40ss@EXAMPLE.com:80/a/../b?it\'s#"q" '),
      read('https:x/y', 'https://example.com/a/b'),
      read('http://b\u00fccher.example/\u00e4 b'), read('mailto:a@b.c?x#y'),
      read('file:///C|/a/../../b'), read('x:/.//a/..//b'),
      read('http://[1:0:0:0:0:0:0:1]:8080'), read('?n', 'http://a.test/x?y#z'),
    ], [
      'TypeError', 'TypeError', 'TypeError',
      'http://User:p%40ss@example.com/b?it%27s#%22q%22 User p%40ss example.com  ' +
        '/b ?it%27s #%22q%22 http://example.com',
      'https://example.com/a/x/y   example.com  /a/x/y   https://example.com',
      'http://xn--bcher-kva.example/%C3%A4%20b   xn--bcher-kva.example  ' +
        '/%C3%A4%20b   http://xn--bcher-kva.example',
      'mailto:a@b.c?x#y     a@b.c ?x #y null',
      'file:///C:/b     /C:/b   null', 'x:/.///b     ///b   null',
      'http://[1::1]:8080/   [1::1]:8080 8080 /   http://[1::1]:8080',
      'http://a.test/x?n   a.test  /x ?n  http://a.test',
    ]);
  },
  addressPartsCanBeReplaced() {
    const url = new URL('https://a.test:444/p?q#h'), seen = [];
    for (const [name, value] of [['protocol', 'ftp:'], ['protocol', 'x'],
      ['host', 'B.test:1/z'], ['hostname', 'c.test:9'], ['port', '443x'],
      ['port', 'x'], ['username', 'u:'], ['password', ''], ['pathname', 'a?b/../c'],
      ['search', ''], ['hash', '#a b']]) {
      url[name] = value;
      seen.push(url.href);
    }
    url.searchParams.append('k', '1 2');
    return same([...seen, url.href, url.hash], [
      'ftp://a.test:444/p?q#h', 'ftp://a.test:444/p?q#h', 'ftp://b.test:1/p?q#h',
      'ftp://b.test:1/p?q#h', 'ftp://b.test:443/p?q#h', 'ftp://b.test:443/p?q#h',
      'ftp://u%3A@b.test:443/p?q#h', 'ftp://u%3A@b.test:443/p?q#h',
      'ftp://u%3A@b.test:443/c?q#h', 'ftp://u%3A@b.test:443/c#h',
      'ftp://u%3A@b.test:443/c#a%20b', 'ftp://u%3A@b.test:443/c?k=1+2#a%20b', '#a%20b',
    ]);
  },
  longAddressesAndQueriesAreKept() {
    const url = new URL('/x?a=' + 'b'.repeat(20000), location.href), list = url.searchParams;
    for (let i = 0; i < 9000; i++) list.append('n', i);
    return same([url.href.length > 60000, list.size, list.get('a').length,
      String(list.entries()), new URLSearchParams('x=%E2%82%AC%zz%ff').get('x')],
    [true, 9001, 20000, '[object URLSearchParams Iterator]', '\u20ac%zz\ufffd']);
  },
  async markupAddressesAreEncoded() {
    const image = new Image(), script = document.createElement('script');
    script.src = '/script?body=globalThis.wrote="\u00e9 1"';
    mount.append(script, image);
    await event(script, 'load');
    return same([globalThis.wrote, script.src.endsWith('%22%C3%A9%201%22')],
      ['\u00e9 1', true]);
  },
  async credentialsReachNoRequest() {
    const own = new URL('/echo', location.href);
    own.username = 'user';
    own.password = 'pass';
    const link = document.createElement('a');
    link.href = own.href;
    return same([
      await rejected(fetch(own.href)), thrown(() => new Request(own.href)),
      thrown(() => history.pushState(null, '', own.href)),
      link.username, link.origin === location.origin,
      location.href.includes('@'),
    ], ['TypeError', 'TypeError', 'SecurityError', 'user', true, false]);
  },
  async longRequestsAreSent() {
    const path = '/echo?q=' + '\u00e9'.repeat(900),
      written = location.origin + '/echo?q=' + '%C3%A9'.repeat(900),
      response = await fetch(path + '#x'), echo = await response.json(),
      old = new XMLHttpRequest();
    old.open('POST', path, false);
    old.send('sent');
    return same([response.url === written, location.origin + echo.url === written,
      response.type, old.responseURL === written, JSON.parse(old.responseText).body,
      await rejected(fetch('/echo?q=' + 'x'.repeat(70000)))],
    [true, true, 'basic', true, 'sent', 'TypeError']);
  },
  async bodiesAreReadWhileTheyArrive() {
    const started = performance.now(), read = async (response) => {
      const reader = response.body.getReader(), sizes = [];
      for (let part; !(part = await reader.read()).done;) sizes.push(part.value.length);
      return [sizes.length > 2, sizes.reduce((sum, size) => sum + size)];
    };
    const early = await fetch('/stream?count=8'), taken = performance.now() - started,
      parts = await read(early), whole = performance.now() - started,
      twin = (await fetch('/stream?count=5')), copy = twin.clone(),
      left = await fetch('/stream?count=50');
    await left.body.cancel();
    return same([taken < whole - 200, parts, (await twin.text()).length,
      (await copy.text()).length, left.bodyUsed, (await read(await fetch('/bytes?count=3000000')))[1]],
    [true, [true, 56], 35, 35, true, 3000000]);
  },
  async streamedResourceSize() {
    const url = location.origin + '/stream?count=6';
    const size = (await (await fetch(url)).text()).length;
    return same([size, performance.getEntriesByName(url)[0].decodedBodySize], [42, 42]);
  },
  async abortReachesTheBody() {
    const during = new AbortController(), after = new AbortController(),
      stream = await fetch('/stream?count=50', {signal: during.signal}),
      done = await fetch('/status?code=200', {signal: after.signal}),
      reader = stream.body.getReader();
    await reader.read();
    setTimeout(() => during.abort());
    let failed;
    try { while (!(await reader.read()).done); } catch (error) { failed = error.name; }
    after.abort();
    return same([failed, await rejected(done.text())], ['AbortError', 'AbortError']);
  },
  async limitsFollowMemory() {
    const source = URL.createObjectURL(
        new Blob(['onmessage = event => postMessage(event.data * 2)'])),
      workers = Array.from({length: 6}, () => new Worker(source)),
      base = document.head.appendChild(document.createElement('base')),
      zip = (kind, body) => new Response(new Response(body).body.pipeThrough(kind));
    const answers = await Promise.all(workers.map((worker, index) => new Promise((done) => {
      let total = 0, left = 40;
      worker.onmessage = (event) => { total += event.data; if (!--left) done(total); };
      for (let count = 0; count < 40; count++) worker.postMessage(index);
    })));
    for (const worker of workers) worker.terminate();
    base.href = '/status';
    const address = new Request('?code=200').url;
    base.remove();
    const packed = await zip(new CompressionStream('gzip'), 'abc'.repeat(300000)).blob(),
      headers = new Headers({authorization: 'Bearer ' + 'a'.repeat(15000)}),
      signed = (await fetch('/status?code=200', {headers})).status;
    for (let count = 0; count < 600; count++) headers.set('x-' + count, 'v');
    return same([answers, address.endsWith('/status?code=200'), signed, [...headers].length,
      (await zip(new DecompressionStream('gzip'), packed).text()).length],
    [[0, 80, 160, 240, 320, 400], true, 200, 601, 900000]);
  },
  async deferredScriptsRunInAnInteractiveDocument() {
    while (document.readyState !== 'complete') await wait(20);
    return same(order, ['change:interactive', 'defer:interactive', 'module:interactive',
      'parsed:interactive', 'change:complete']);
  },
  async framesFollowTheirSource() {
    const frame = document.createElement('iframe'), seen = [];
    frame.srcdoc = '<title>local</title>';
    mount.append(frame);
    await event(frame, 'load');
    seen.push(frame.contentDocument.compatMode, frame.contentDocument.URL);
    frame.src = '/page?body=later';
    await wait(50);
    seen.push(frame.contentDocument.URL);
    frame.removeAttribute('srcdoc');
    await event(frame, 'load');
    seen.push(frame.contentDocument.URL.replace(location.origin, ''));
    return same(seen, ['CSS1Compat', 'about:srcdoc', 'about:srcdoc', '/page?body=later']);
  },
  formsSendWhatTheirControlsShow() {
    mount.innerHTML = '<form><input type=hidden name=_charset_><input name=_charset_ value=typed>'
      + '<textarea name=t wrap=hard cols=8>one two three\nabcdefghij</textarea>'
      + '<input type=submit name=go><input type=submit name=empty value=""></form>';
    const form = mount.firstChild,
      sent = (name) => [...new FormData(form, form.elements[name])].map(String);
    return same([sent('go'), sent('empty').at(-1)],
      [['_charset_,UTF-8', '_charset_,typed', 't,one two \nthree\nabcdefgh\nij', 'go,Submit'],
        'empty,']);
  },
  async responsesTellTheirStatus() {
    const old = new XMLHttpRequest(), lost = new XMLHttpRequest(), seen = [];
    for (const name of ['loadstart', 'readystatechange', 'progress', 'load', 'loadend'])
      old.addEventListener(name, () => seen.push(name + old.readyState));
    old.open('GET', '/status?code=418&reason=Tea%20pot', false);
    old.send();
    lost.open('GET', 'http://127.0.0.1:1/', false);
    return same([(await fetch('/status?code=404&reason=Not%20here')).statusText,
      old.statusText, seen, thrown(() => lost.send()), lost.readyState],
    ['Not here', 'Tea pot', ['readystatechange1', 'readystatechange4', 'load4', 'loadend4'],
      'NetworkError', 4]);
  },
};
globalThis.receipts = [];
globalThis.finished = false;
void (async () => {
  for (const name of Object.keys(cases)) {
    let timer;
    try {
      const late = new Promise(done => timer = setTimeout(done, 4000, 'pending'));
      const result = await Promise.race([Promise.resolve().then(cases[name]), late]);
      receipts.push([name, result === true ? 'ok' : String(result).slice(0, 600)]);
    } catch (error) {
      receipts.push([name, error.name + ': ' + error.message]);
    } finally {
      clearTimeout(timer);
      mount.textContent = '';
    }
  }
  globalThis.finished = true;
})();

// The driver supplies the expected tier independently of the page.
const scale = 1;
const cases = {
  resizeAndReuse() {
    const observer = new ResizeObserver(()=>{});
    const first = document.createElement('div');
    observer.observe(first);
    try {
      for (let i=1; i<128*scale; i++) observer.observe(document.createElement('div'));
      const extra = document.createElement('div');
      if (!expectThrow(()=>observer.observe(extra),'RangeError')) return false;
      observer.unobserve(first);
      observer.observe(extra);
      return true;
    } finally { observer.disconnect(); }
  },
  async pendingReads() {
    const reader = new ReadableStream().getReader(), pending = [];
    for (let i=0; i<=64*scale; i++)
      pending.push(reader.read().then(r=>r.done, e=>e.name));
    await reader.cancel();
    const results = await Promise.all(pending);
    return results.pop() === 'RangeError' && results.every(x=>x===true);
  },
  async automaticBuffer() {
    const size = 262144 * scale;
    const source = n=>new ReadableStream({type:'bytes',autoAllocateChunkSize:n,
      pull(c) {
        const req = c.byobRequest;
        req.view[0] = Number(req.view.length === n);
        req.respond(1);
        c.close();
      }});
    const reader = source(size).getReader();
    return (await reader.read()).value[0] === 1 && (await reader.read()).done &&
      expectThrow(()=>source(size+1),'TypeError');
  },
  async pressureThenCancel() {
    if (scale !== 2) return true;
    // The 32 MiB heap cannot admit all 90 half-MiB buffers. The refusal
    // must be catchable and earlier reads must still settle on cancel.
    const reader = new ReadableStream({type:'bytes',autoAllocateChunkSize:524288}).getReader();
    const pending = [];
    for (let i=0; i<90; i++)
      pending.push(reader.read().then(r=>r.done, e=>e.name));
    await reader.cancel();
    const results = await Promise.all(pending);
    return results[0] === true && results.includes('RangeError') &&
      results.every(x=>x===true || x==='RangeError') && (await reader.read()).done;
  },
  async databaseStores() {
    return new Promise(resolve=>{
      const req = indexedDB.open('tier',1);
      let refused = false;
      req.onupgradeneeded = () => {
        const db = req.result;
        for (let i=0; i<64*scale; i++) db.createObjectStore('s'+i);
        refused = expectThrow(()=>db.createObjectStore('extra'),'QuotaExceededError');
      };
      req.onerror = () => resolve(false);
      req.onsuccess = () => {
        resolve(refused && req.result.objectStoreNames.length === 64*scale);
        req.result.close();
      };
    });
  },
};

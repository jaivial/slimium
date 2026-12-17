// classic worker: echoes what it gets plus facts about its global scope
self.onmessage = e => {
  const d = e.data;
  if (d && d.cmd === 'close') { self.close(); return; }
  if (d && d.cmd === 'port') { const p = e.ports[0]; p.onmessage = m => p.postMessage('port:' + m.data); p.postMessage('port ready'); return; }
  postMessage({
    echo: d,
    facts: {
      self: self === globalThis, scope: typeof WorkerGlobalScope === 'function' && self instanceof WorkerGlobalScope,
      dedicated: self instanceof DedicatedWorkerGlobalScope, noDocument: typeof document === 'undefined', noWindow: typeof window === 'undefined',
      name: self.name, href: location.href, origin: location.origin,
      types: d && typeof d === 'object' ? [d.date instanceof Date, d.bytes instanceof Uint8Array, d.map instanceof Map, d.set instanceof Set, Array.isArray(d.list), d.list instanceof Array, d.re instanceof RegExp, d.buf instanceof ArrayBuffer, d.err instanceof TypeError].join() : '',
      cyc: d && d.self === d,
      apis: [typeof fetch, typeof setTimeout, typeof crypto.getRandomValues, typeof crypto.subtle.digest, typeof indexedDB, typeof importScripts, typeof WebAssembly, typeof TextEncoder, typeof localStorage].join(),
    },
  });
};

/* WebAssembly API checks for slimium-native (tests/native_wasm.sh). Runs in the page served by
 * server.py; also runs unchanged under node for cross-checking (`node tests.js URL`).
 * runWasmTests() resolves to lines "ok <name>" / "FAIL <name>: <detail>". */
async function runWasmTests(base) {
  const out = [];
  const get = async n => new Uint8Array(await (await fetch(base + '/mods/' + n + '.wasm')).arrayBuffer());
  const inst = async (n, imp) => (await WebAssembly.instantiate(await get(n), imp)).instance.exports;
  const throwsKind = (f, cls, re) => { try { f(); } catch (e) { return e instanceof cls && (!re || re.test(e.message)) ? 'ok' : 'threw ' + e; } return 'no throw'; };
  const rejectsKind = async (p, cls, re) => { try { await p; } catch (e) { return e instanceof cls && (!re || re.test(e.message)) ? 'ok' : 'rejected ' + e; } return 'resolved'; };
  const T = async (name, f) => {
    try { const r = await f(); out.push(r === true || r === 'ok' ? 'ok ' + name : 'FAIL ' + name + ': ' + r); }
    catch (e) { out.push('FAIL ' + name + ': threw ' + (e && e.stack || e)); }
  };
  const W = WebAssembly;

  await T('api-shape', () => {
    const fns = ['validate', 'compile', 'instantiate', 'compileStreaming', 'instantiateStreaming'];
    const cls = ['Module', 'Instance', 'Memory', 'Table', 'Global', 'CompileError', 'LinkError', 'RuntimeError'];
    if (typeof W !== 'object' || String(W) !== '[object WebAssembly]') return 'namespace ' + String(W);
    for (const k of fns.concat(cls)) if (typeof W[k] !== 'function') return k + ' missing';
    /* WebIDL namespace: operations are enumerable, interface objects are not */
    const keys = Object.keys(W);
    if (!fns.every(k => keys.includes(k)) || cls.some(k => keys.includes(k))) return 'enumerable keys ' + keys;
    if (!(new W.RuntimeError('x') instanceof Error) || new W.LinkError('x').name !== 'LinkError') return 'error classes';
    return true;
  });
  await T('whatsapp-probes', async () => {
    /* the three feature checks WhatsApp Web runs before using its wasm modules */
    const bulk = W.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 4, 1, 96, 0, 0, 3, 2, 1, 0, 5, 3, 1, 0, 1, 10, 14, 1, 12, 0, 65, 0, 65, 0, 65, 0, 252, 10, 0, 0, 11]));
    const ref = W.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 4, 1, 96, 0, 0, 3, 2, 1, 0, 10, 7, 1, 5, 0, 208, 112, 26, 11]));
    const {instance} = await W.instantiate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 126, 1, 126, 3, 2, 1, 0, 7, 5, 1, 1, 98, 0, 0, 10, 6, 1, 4, 0, 32, 0, 11]));
    return bulk && ref && instance.exports.b(BigInt(0)) === BigInt(0) || [bulk, ref].join();
  });
  await T('instantiate-exports', async () => {
    const bytes = await get('add');
    const r = await W.instantiate(bytes);
    const add = r.instance.exports.add;
    if (!(r.module instanceof W.Module) || !(r.instance instanceof W.Instance)) return 'result types';
    if (add(2, 3) !== 5 || add(0x7fffffff, 1) !== -0x80000000 || add('4', 1.9) !== 5) return 'add ' + add(2, 3);
    if (add.length !== 2 || add.name !== '0' || typeof add !== 'function') return 'fn props ' + add.length + add.name;
    if (r.instance.exports.add !== add || !Object.isFrozen(r.instance.exports)) return 'exports identity/frozen';
    const ex = W.Module.exports(r.module), im = W.Module.imports(r.module);
    if (JSON.stringify(ex) !== '[{"name":"add","kind":"function"}]' || im.length) return JSON.stringify(ex);
    const m = new W.Module(bytes), i2 = new W.Instance(m);
    if (i2.exports.add(40, 2) !== 42 || (await W.instantiate(m)).exports.add(1, 1) !== 2) return 'sync / Module overload';
    return true;
  });
  await T('values-i64-f32-multi', async () => {
    const e = await inst('values');
    if (e.i64(5n) !== 5n || e.i64(-1n) !== -1n || e.i64(2n ** 64n + 7n) !== 7n || e.i64(2n ** 63n) !== -(2n ** 63n)) return 'i64 ' + e.i64(2n ** 63n);
    if (e.add64(0x7fffffffffffffffn, 1n) !== -0x8000000000000000n) return 'add64';
    const t = throwsKind(() => e.i64(1), TypeError);
    if (t !== 'ok') return 'i64(Number) ' + t;
    if (e.f32(0.1) !== Math.fround(0.1) || !Number.isNaN(e.f32(NaN)) || e.f64(0.1) !== 0.1 || !Object.is(e.f64(-0), -0)) return 'floats';
    const mv = e.multi();
    return Array.isArray(mv) && mv[0] === 7 && mv[1] === -1n || 'multi ' + mv;
  });
  await T('imports-and-exceptions', async () => {
    let seen = [];
    const e = await inst('imports', {env: {f: (a, b) => { seen.push(a, b); return a * b; }}});
    if (e.call(7) !== 70 || seen.join() !== '7,10') return 'call ' + seen;
    const boom = new Error('from-js');
    const e2 = await inst('imports', {env: {f: () => { throw boom; }}});
    try { e2.call(1); return 'no throw'; } catch (x) { if (x !== boom) return 'wrong error ' + x; }
    if (await rejectsKind(W.instantiate(await get('imports'), {env: {}}), W.LinkError, /function import requires a callable/) !== 'ok') return 'missing import';
    if (await rejectsKind(W.instantiate(await get('imports')), TypeError) !== 'ok') return 'missing importObject';
    let started = 0;
    await inst('start', {env: {started: () => started++}});
    return started === 1 || 'start ' + started;
  });
  await T('memory-views-grow', async () => {
    const e = await inst('memory');
    const m = e.mem;
    if (!(m instanceof W.Memory) || m.buffer !== m.buffer || m.buffer.byteLength !== 65536) return 'buffer ' + m.buffer.byteLength;
    if (new TextDecoder().decode(new Uint8Array(m.buffer, 16, 5)) !== 'hello') return 'data segment';
    new Uint32Array(m.buffer)[25] = 0xcafe;
    if (e.load(100) !== 0xcafe) return 'js->wasm';
    e.store(200, -2);
    if (new Int32Array(m.buffer)[50] !== -2) return 'wasm->js';
    const old = m.buffer;
    if (e.grow(1) !== 1 || e.size() !== 2) return 'wasm grow';
    if (old.byteLength !== 0 || m.buffer.byteLength !== 131072 || m.buffer === old) return 'detach after wasm grow ' + old.byteLength;
    if (new Int32Array(m.buffer)[50] !== -2) return 'contents kept';
    const b2 = m.buffer;
    if (m.grow(1) !== 2 || b2.byteLength !== 0 || m.buffer.byteLength === 0) return 'js grow';
    if (throwsKind(() => m.grow(1), RangeError) !== 'ok' || e.grow(1) !== -1) return 'grow past maximum';
    const jm = new W.Memory({initial: 1, maximum: 2});
    new Uint8Array(jm.buffer)[5] = 99;
    const e2 = await inst('memimport', {env: {mem: jm}});
    if (e2.load8(5) !== 99 || jm.grow(1) !== 1 || jm.buffer.byteLength !== 131072) return 'imported memory';
    if (throwsKind(() => new W.Memory({initial: 2, maximum: 1}), RangeError) !== 'ok') return 'descriptor check';
    return true;
  });
  await T('traps', async () => {
    const e = await inst('traps');
    const checks = [
      [() => e.unreachable(), W.RuntimeError, /unreachable/],
      [() => e.div(1, 0), W.RuntimeError, /divide by zero/],
      [() => e.div(-0x80000000, -1), W.RuntimeError, /overflow|unrepresentable/],
      [() => e.load(65536), W.RuntimeError, /out of bounds/],
      [() => e.nullcall(), W.RuntimeError, /null function/],
      [() => e.recurse(), RangeError, /call stack/],
    ];
    for (const [f, cls, re] of checks) { const r = throwsKind(f, cls, re); if (r !== 'ok') return f + ' ' + r; }
    return e.ok() === 42 || 'instance unusable after traps';
  });
  await T('compile-and-link-errors', async () => {
    const bad = new Uint8Array([0, 97, 115, 109, 2, 0, 0, 0]);
    if (W.validate(bad) || W.validate(await get('typeerror')) || !W.validate(await get('add'))) return 'validate';
    if (throwsKind(() => new W.Module(bad), W.CompileError) !== 'ok') return 'sync CompileError';
    if (await rejectsKind(W.compile(await get('typeerror')), W.CompileError) !== 'ok') return 'async CompileError';
    if (await rejectsKind(W.compile('nope'), TypeError) !== 'ok') return 'non-buffer';
    if (await rejectsKind(W.instantiate(await get('memimport'), {env: {mem: {}}}), W.LinkError, /WebAssembly.Memory/) !== 'ok') return 'memory LinkError';
    if (await rejectsKind(W.instantiate(await get('globals'), {env: {g: 1, mg: 2}}), W.LinkError) !== 'ok') return 'mutable global from number';
    return true;
  });
  await T('tables', async () => {
    const e = await inst('table');
    const t = e.tbl;
    if (!(t instanceof W.Table) || t.length !== 2 || t.get(0) !== e.seven || t.get(1)() !== 8) return 'exported table';
    if (e.callt(1) !== 8) return 'call_indirect';
    t.set(0, e.eight);
    if (e.callt(0) !== 8) return 'table.set';
    if (t.grow(2) !== 2 || t.length !== 4 || t.get(3) !== null) return 'grow';
    if (throwsKind(() => e.callt(3), W.RuntimeError) !== 'ok' || throwsKind(() => t.get(10), RangeError) !== 'ok') return 'bounds';
    if (throwsKind(() => t.set(0, () => 1), TypeError) !== 'ok') return 'plain JS function in table';
    const jt = new W.Table({element: 'anyfunc', initial: 1});
    jt.set(0, e.seven);
    return jt.get(0)() === 7 || 'JS table';
  });
  await T('globals', async () => {
    const mg = new W.Global({value: 'i32', mutable: true}, 10);
    const e = await inst('globals', {env: {g: 41, mg}});
    if (e.getg() !== 41) return 'imported immutable';
    e.inc(); e.inc();
    if (mg.value !== 12) return 'wasm global.set visible in JS ' + mg.value;
    mg.value = 100; e.inc();
    if (mg.valueOf() !== 101) return 'shared mutable';
    if (!(e.g64 instanceof W.Global) || e.g64.value !== -5n) return 'i64 global ' + e.g64.value;
    return throwsKind(() => { e.g64.value = 1n; }, TypeError) === 'ok' || 'immutable set';
  });
  await T('bulk-memory', async () => {
    const e = await inst('bulk');
    const u = () => new TextDecoder().decode(new Uint8Array(e.mem.buffer, 0, 12)).replace(/\0/g, '.');
    e.init(2, 1, 4); e.fill(8, 0x7a, 2); e.copy(0, 2, 3);
    if (u() !== 'bcdcde..zz..') return u();
    e.drop();
    if (throwsKind(() => e.init(0, 0, 1), W.RuntimeError) !== 'ok') return 'init after drop';
    return throwsKind(() => e.fill(65530, 0, 100), W.RuntimeError) === 'ok' || 'fill bounds';
  });
  await T('wasm-to-wasm-import', async () => {
    const a = await inst('add');
    const b = await inst('reexport', {env: {add: a.add}});
    return b.twice(3, 4) === 11 || b.twice(3, 4);
  });
  await T('streaming', async () => {
    const r = await W.instantiateStreaming(fetch(base + '/mods/add.wasm'));
    if (r.instance.exports.add(20, 22) !== 42) return 'instantiateStreaming';
    const m = await W.compileStreaming(fetch(base + '/mods/add.wasm'));
    if (!(m instanceof W.Module)) return 'compileStreaming';
    const resp = new Response(await get('add'), {headers: {'content-type': 'application/wasm'}});
    if ((await W.instantiateStreaming(resp)).instance.exports.add(1, 2) !== 3) return 'from new Response';
    if (await rejectsKind(W.compileStreaming(fetch(base + '/mods/add.bin')), TypeError, /MIME/) !== 'ok') return 'MIME check';
    if (await rejectsKind(W.compileStreaming(fetch(base + '/mods/missing.wasm')), TypeError) !== 'ok') return 'HTTP 404';
    return await rejectsKind(W.compileStreaming(42), TypeError);
  });
  await T('numeric-vs-v8', async () => {
    const want = await (await fetch(base + '/numeric.expected.json')).json();
    let ex;
    const env = {cb: (depth, x, d) => ex.reenter(depth, x + BigInt(Math.round(d * 4))) * 2n};
    const {instance} = await W.instantiate(await (await fetch(base + '/numeric.wasm')).arrayBuffer(), {env});
    ex = instance.exports;
    const r = {};
    for (const k of ['ints32', 'ints64', 'floats', 'memory_ops']) r[k] = ex[k]().toString(16);
    r.control = ex.control(5000).toString(16);
    r.reenter = ex.reenter(30, 5n).toString();
    const bad = Object.keys(want).filter(k => want[k] !== r[k]);
    return !bad.length || bad.map(k => k + ' got ' + r[k] + ' want ' + want[k]).join('; ');
  });
  return out;
}
if (typeof process !== 'undefined' && process.argv && require.main === module) runWasmTests(process.argv[2]).then(r => console.log(r.join('\n')));

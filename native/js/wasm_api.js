/* slimium-native: the WebAssembly JS API (namespace, Module, Instance, Memory, Table, Global,
 * errors, async + streaming compilation). Evaluated only when a page first reads the
 * `WebAssembly` global; NW holds the native side (ne_wasm.c over the wasm.c interpreter).
 * Compilation and instantiation run synchronously; the promise-returning APIs settle in a
 * microtask, which pages cannot tell apart from a background compile. */
(function (NW) {
'use strict';
const G = globalThis;
function mkErr(name) {
  const C = class extends Error { constructor(message, options) { super(message, options); } };
  Object.defineProperty(C, 'name', {value: name});
  Object.defineProperty(C.prototype, 'name', {value: name, writable: true, configurable: true});
  return C;
}
const CompileError = mkErr('CompileError'), LinkError = mkErr('LinkError'), RuntimeError = mkErr('RuntimeError');
NW.init(CompileError, LinkError, RuntimeError);

const H = new WeakMap();    /* JS object -> native handle */
const W = new WeakMap();    /* native handle -> JS object (one Memory/Table/Global per native object) */
const EXP = new WeakMap();  /* Instance -> exports object */
const KINDS = ['function', 'table', 'memory', 'global'];
const VT = {i32: 0x7f, i64: 0x7e, f32: 0x7d, f64: 0x7c, anyfunc: 0x70, funcref: 0x70};
const VNAME = {0x7f: 'i32', 0x7e: 'i64', 0x7d: 'f32', 0x7c: 'f64', 0x70: 'anyfunc'};

function bytes(b, who) {
  if (b instanceof ArrayBuffer) return new Uint8Array(b);
  if (ArrayBuffer.isView(b)) return new Uint8Array(b.buffer, b.byteOffset, b.byteLength);
  if (G.SharedArrayBuffer && b instanceof G.SharedArrayBuffer) return new Uint8Array(b);
  throw new TypeError(who + ': Argument 0 must be a buffer source');
}
function own(o, cls, who) {
  const h = o !== null && typeof o === 'object' ? H.get(o) : undefined;
  if (h === undefined || !(o instanceof cls)) throw new TypeError(who + ': Receiver is not a WebAssembly.' + cls.name);
  return h;
}
function u32(v, who, what) {
  const n = Number(v);
  if (!Number.isFinite(n)) throw new TypeError(who + ": Property '" + what + "' must be convertible to a valid number");
  const t = Math.trunc(n);
  if (t < 0 || t > 0xffffffff) throw new TypeError(who + ": Property '" + what + "' must be in the unsigned long range");
  return t;
}
function descLimits(d, who, cap) {
  if (d === null || typeof d !== 'object') throw new TypeError(who + ': Argument 0 must be a ' + (who.includes('Memory') ? 'memory' : 'table') + ' descriptor');
  let init = d.initial;
  if (init === undefined) init = d.minimum; else if (d.minimum !== undefined) throw new TypeError(who + ": The properties 'initial' and 'minimum' are not allowed at the same time");
  if (init === undefined) throw new TypeError(who + ": Property 'initial' is required");
  init = u32(init, who, 'initial');
  if (init > cap) throw new RangeError(who + ": Property 'initial': value " + init + ' is above the upper bound ' + cap);
  let max = d.maximum;
  if (max !== undefined) {
    max = u32(max, who, 'maximum');
    if (max < init) throw new RangeError(who + ": Property 'maximum': value " + max + ' is below the lower bound ' + init);
    if (max > cap) throw new RangeError(who + ": Property 'maximum': value " + max + ' is above the upper bound ' + cap);
  }
  return [init, max === undefined ? -1 : max];
}
function wrap(kind, h) {
  let w = W.get(h);
  if (w) return w;
  w = Object.create((kind === 1 ? Table : kind === 2 ? Memory : Global).prototype);
  H.set(w, h); W.set(h, w);
  return w;
}
function fromHandle(cls, h) { const o = Object.create(cls.prototype); H.set(o, h); return o; }
function hide(o, names) { for (const k of names) Object.defineProperty(o, k, {enumerable: false}); }
function tag(c, t) { Object.defineProperty(c.prototype, Symbol.toStringTag, {value: t, configurable: true}); }

class Module {
  constructor(b) {
    if (new.target === undefined) throw new TypeError("WebAssembly.Module must be invoked with 'new'");
    H.set(this, NW.compile(bytes(b, 'WebAssembly.Module()')));
  }
  static imports(m) { return NW.imports(own(m, Module, 'WebAssembly.Module.imports()')).map(([module, name, k]) => ({module, name, kind: KINDS[k]})); }
  static exports(m) { return NW.exports(own(m, Module, 'WebAssembly.Module.exports()')).map(([name, k]) => ({name, kind: KINDS[k]})); }
  static customSections(m, name) {
    const h = own(m, Module, 'WebAssembly.Module.customSections()');
    if (name === undefined) throw new TypeError('WebAssembly.Module.customSections(): Argument 1 is required');
    return NW.customSections(h, String(name));
  }
}
function instantiate(mh, imports, who) {
  const list = NW.imports(mh);
  if (imports !== undefined && (imports === null || (typeof imports !== 'object' && typeof imports !== 'function')))
    throw new TypeError(who + ': Argument 1 must be an object');
  if (list.length && imports === undefined) throw new TypeError(who + ': Imports argument must be present and must be an object');
  const vals = list.map(([mod, name, k], i) => {
    const ns = imports[mod];
    if (ns === null || (typeof ns !== 'object' && typeof ns !== 'function'))
      throw new TypeError(who + ': Import #' + i + ' "' + mod + '": module is not an object or function');
    const v = ns[name];
    if (k === 0) {
      if (typeof v !== 'function') throw new LinkError(who + ': Import #' + i + ' "' + mod + '" "' + name + '": function import requires a callable');
      return v;
    }
    if (k === 1) { if (!(v instanceof Table) || !H.has(v)) throw new LinkError(who + ': Import #' + i + ' "' + mod + '" "' + name + '": table import requires a WebAssembly.Table'); return H.get(v); }
    if (k === 2) { if (!(v instanceof Memory) || !H.has(v)) throw new LinkError(who + ': Import #' + i + ' "' + mod + '" "' + name + '": memory import must be a WebAssembly.Memory object'); return H.get(v); }
    if (v instanceof Global && H.has(v)) return H.get(v);
    if (typeof v === 'number' || typeof v === 'bigint') return v;
    throw new LinkError(who + ': Import #' + i + ' "' + mod + '" "' + name + '": global import must be a number, valid Wasm reference, or WebAssembly.Global object');
  });
  const [ih, ex] = NW.instantiate(mh, vals);
  const exports = Object.create(null);
  for (let i = 0; i < ex.length; i += 3) exports[ex[i]] = ex[i + 1] === 0 ? ex[i + 2] : wrap(ex[i + 1], ex[i + 2]);
  return [ih, Object.freeze(exports)];
}
class Instance {
  constructor(module, imports) {
    if (new.target === undefined) throw new TypeError("WebAssembly.Instance must be invoked with 'new'");
    const [ih, exports] = instantiate(own(module, Module, 'WebAssembly.Instance()'), imports, 'WebAssembly.Instance()');
    H.set(this, ih); EXP.set(this, exports);
  }
  get exports() { own(this, Instance, 'WebAssembly.Instance.exports'); return EXP.get(this); }
}
function newInstance(module, imports, who) {
  const [ih, exports] = instantiate(own(module, Module, who), imports, who);
  const o = fromHandle(Instance, ih);
  EXP.set(o, exports);
  return o;
}
class Memory {
  constructor(d) {
    if (new.target === undefined) throw new TypeError("WebAssembly.Memory must be invoked with 'new'");
    const [init, max] = descLimits(d, 'WebAssembly.Memory()', 65536);
    if (d.shared) throw new TypeError('WebAssembly.Memory(): shared memory is not supported by slimium-native');
    const h = NW.memNew(init, max);
    H.set(this, h); W.set(h, this);
  }
  get buffer() { return NW.memBuffer(own(this, Memory, 'WebAssembly.Memory.buffer')); }
  grow(delta) { const h = own(this, Memory, 'WebAssembly.Memory.grow()'); return NW.memGrow(h, u32(delta, 'WebAssembly.Memory.grow()', 'delta')); }
  type() { const [min, max] = NW.memInfo(own(this, Memory, 'WebAssembly.Memory.type()')); const t = {minimum: min, shared: false, index: 'i32'}; if (max >= 0) t.maximum = max; return t; }
}
class Table {
  constructor(d, value) {
    if (new.target === undefined) throw new TypeError("WebAssembly.Table must be invoked with 'new'");
    if (d === null || typeof d !== 'object') throw new TypeError('WebAssembly.Table(): Argument 0 must be a table descriptor');
    const el = String(d.element);
    if (el === 'externref') throw new TypeError('WebAssembly.Table(): externref tables are not supported by slimium-native');
    if (el !== 'anyfunc' && el !== 'funcref') throw new TypeError("WebAssembly.Table(): Descriptor property 'element' must be a WebAssembly reference type");
    const [init, max] = descLimits(d, 'WebAssembly.Table()', 10000000);
    const h = NW.tabNew(init, max, value === undefined ? null : value);
    H.set(this, h); W.set(h, this);
  }
  get length() { return NW.tabLength(own(this, Table, 'WebAssembly.Table.length')); }
  get(i) { const h = own(this, Table, 'WebAssembly.Table.get()'); return NW.tabGet(h, u32(i, 'WebAssembly.Table.get()', 'index')); }
  set(i, v) { const h = own(this, Table, 'WebAssembly.Table.set()'); NW.tabSet(h, u32(i, 'WebAssembly.Table.set()', 'index'), arguments.length < 2 ? null : v); }
  grow(d, v) { const h = own(this, Table, 'WebAssembly.Table.grow()'); return NW.tabGrow(h, u32(d, 'WebAssembly.Table.grow()', 'delta'), v === undefined ? null : v); }
  type() { const h = own(this, Table, 'WebAssembly.Table.type()'); return {minimum: NW.tabLength(h), element: 'anyfunc'}; }
}
class Global {
  constructor(d, v) {
    if (new.target === undefined) throw new TypeError("WebAssembly.Global must be invoked with 'new'");
    if (d === null || typeof d !== 'object') throw new TypeError('WebAssembly.Global(): Argument 0 must be a global descriptor');
    const mut = !!d.mutable, t = VT[String(d.value)];
    if (d.value === 'externref') throw new TypeError('WebAssembly.Global(): externref is not supported by slimium-native');
    if (!t) throw new TypeError("WebAssembly.Global(): Descriptor property 'value' must be a WebAssembly type");
    const h = NW.globNew(t, mut, v === undefined ? (t === 0x7e ? 0n : t === 0x70 ? null : 0) : v);
    H.set(this, h); W.set(h, this);
  }
  get value() { return NW.globGet(own(this, Global, 'get WebAssembly.Global.value')); }
  set value(v) {
    const h = own(this, Global, 'set WebAssembly.Global.value');
    if (!NW.globInfo(h)[1]) throw new TypeError("set WebAssembly.Global.value: Can't set the value of an immutable global.");
    NW.globSet(h, v);
  }
  valueOf() { return NW.globGet(own(this, Global, 'WebAssembly.Global.valueOf()')); }
  type() { const [t, mut] = NW.globInfo(own(this, Global, 'WebAssembly.Global.type()')); return {value: VNAME[t], mutable: mut}; }
}
tag(Module, 'WebAssembly.Module'); tag(Instance, 'WebAssembly.Instance'); tag(Memory, 'WebAssembly.Memory');
/* postMessage of a Module (page <-> worker): the compiled module is shared, not copied; the
 * receiving realm wraps the same native handle (dom_web.js clone) */
Object.defineProperty(Module.prototype, Symbol.for('slimium.native.kind'), {value: 'WasmModule', configurable: true});
Object.defineProperty(Module.prototype, Symbol.for('slimium.native.wasmHandle'), {value() { return H.get(this); }, configurable: true});
Object.defineProperty(G, '__ne_wasmModule', {value: h => fromHandle(Module, h), configurable: true});
tag(Table, 'WebAssembly.Table'); tag(Global, 'WebAssembly.Global');

function responseBytes(src, who) {
  return Promise.resolve(src).then(r => {
    if (!G.Response || !(r instanceof G.Response)) throw new TypeError(who + ': Argument 0 must be provided and must be a Response');
    if (!r.ok) throw new TypeError(who + ': HTTP status code is not ok');
    const ct = (r.headers.get('content-type') || '').split(';')[0].trim().toLowerCase();
    if (ct !== 'application/wasm') throw new TypeError(who + ": Incorrect response MIME type. Expected 'application/wasm'.");
    if (r.bodyUsed) throw new TypeError(who + ': Response body is already used');
    return r.arrayBuffer();
  }).then(ab => new Uint8Array(ab));
}
const WebAssembly = {
  Module, Instance, Memory, Table, Global, CompileError, LinkError, RuntimeError,
  validate(b) { return NW.validate(bytes(b, 'WebAssembly.validate()')); },
  compile(b) {
    return new Promise(res => res(fromHandle(Module, NW.compile(bytes(b, 'WebAssembly.compile()')))));
  },
  instantiate(src, imports) {
    if (src instanceof Module && H.has(src)) return new Promise(res => res(newInstance(src, imports, 'WebAssembly.instantiate()')));
    return new Promise(res => {
      const module = fromHandle(Module, NW.compile(bytes(src, 'WebAssembly.instantiate()')));
      res(Promise.resolve().then(() => ({module, instance: newInstance(module, imports, 'WebAssembly.instantiate()')})));
    });
  },
  compileStreaming(src) {
    return responseBytes(src, 'WebAssembly.compileStreaming()').then(b => fromHandle(Module, NW.compile(b)));
  },
  instantiateStreaming(src, imports) {
    return responseBytes(src, 'WebAssembly.instantiateStreaming()').then(b => {
      const module = fromHandle(Module, NW.compile(b));
      return {module, instance: newInstance(module, imports, 'WebAssembly.instantiateStreaming()')};
    });
  },
};
hide(WebAssembly, ['Module', 'Instance', 'Memory', 'Table', 'Global', 'CompileError', 'LinkError', 'RuntimeError']);
Object.defineProperty(WebAssembly, Symbol.toStringTag, {value: 'WebAssembly', configurable: true});
return WebAssembly;
})

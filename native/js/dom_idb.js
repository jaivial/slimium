/* slimium-native dom.js: IndexedDB, kept in memory and persisted per origin in the user data dir. Enough of the API for apps that require it to boot: databases, versionchange
 * upgrades, object stores (keyPath / autoIncrement), indexes (unique, multiEntry), key ranges,
 * cursors, transactions with auto-commit. Values are structured-cloned. */
'use strict';
(function () {
const G = globalThis;
const C = G.__ne_core;
const {hide, fire, defineOn, DOMEx, EventTarget} = C;
const setTimeout = (f, ms, ...a) => C.timeout(f, ms, ...a);
const Promise = G.Promise;
const clone = v => G.__ne_web.clone(v);

/* ---- keys ---- */
function keyType(k) {
  if (typeof k === 'number') return isNaN(k) ? 0 : 1;
  if (k instanceof Date) return isNaN(k.getTime()) ? 0 : 2;
  if (typeof k === 'string') return 3;
  if (k instanceof ArrayBuffer || ArrayBuffer.isView(k)) return 4;
  if (Array.isArray(k)) return 5;
  return 0;
}
function validKey(k) { const t = keyType(k); if (!t) return false; if (t === 5) return k.every(validKey); return true; }
function bytes(k) { return k instanceof ArrayBuffer ? new Uint8Array(k) : new Uint8Array(k.buffer, k.byteOffset, k.byteLength); }
function cmp(a, b) {
  const ta = keyType(a), tb = keyType(b);
  if (!ta || !tb) throw DOMEx('The parameter is not a valid key.', 'DataError');
  if (ta !== tb) return ta < tb ? -1 : 1;
  switch (ta) {
    case 1: return a < b ? -1 : a > b ? 1 : 0;
    case 2: { const x = a.getTime(), y = b.getTime(); return x < y ? -1 : x > y ? 1 : 0; }
    case 3: return a < b ? -1 : a > b ? 1 : 0;
    case 4: { const x = bytes(a), y = bytes(b); for (let i = 0; i < Math.min(x.length, y.length); i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1; return x.length === y.length ? 0 : x.length < y.length ? -1 : 1; }
    case 5: { for (let i = 0; i < Math.min(a.length, b.length); i++) { const c = cmp(a[i], b[i]); if (c) return c; } return a.length === b.length ? 0 : a.length < b.length ? -1 : 1; }
  }
  return 0;
}
function copyKey(k) { if (k instanceof Date) return new Date(k.getTime()); if (Array.isArray(k)) return k.map(copyKey); if (k instanceof ArrayBuffer) return k.slice(0); if (ArrayBuffer.isView(k)) return bytes(k).slice().buffer; return k; }
function evalPath(v, path) {
  if (Array.isArray(path)) { const r = path.map(p => evalPath(v, p)); return r.some(x => x === undefined) ? undefined : r; }
  if (path === '') return v;
  let o = v;
  for (const p of path.split('.')) { if (o === null || o === undefined || typeof o !== 'object' && typeof o !== 'string') return undefined; o = p === 'length' && typeof o === 'string' ? o.length : o[p]; }
  return o;
}
function setPath(v, path, k) { const ps = path.split('.'); let o = v; for (let i = 0; i < ps.length - 1; i++) { if (o[ps[i]] === undefined) o[ps[i]] = {}; o = o[ps[i]]; } o[ps[ps.length - 1]] = k; }

class IDBKeyRange {
  constructor(lower, upper, lo, uo) { this.lower = lower; this.upper = upper; this.lowerOpen = !!lo; this.upperOpen = !!uo; }
  includes(k) {
    if (this.lower !== undefined) { const c = cmp(k, this.lower); if (c < 0 || (c === 0 && this.lowerOpen)) return false; }
    if (this.upper !== undefined) { const c = cmp(k, this.upper); if (c > 0 || (c === 0 && this.upperOpen)) return false; }
    return true;
  }
  static only(k) { if (!validKey(k)) throw DOMEx('The parameter is not a valid key.', 'DataError'); return new IDBKeyRange(k, k, false, false); }
  static lowerBound(k, o) { if (!validKey(k)) throw DOMEx('The parameter is not a valid key.', 'DataError'); return new IDBKeyRange(k, undefined, o, true); }
  static upperBound(k, o) { if (!validKey(k)) throw DOMEx('The parameter is not a valid key.', 'DataError'); return new IDBKeyRange(undefined, k, true, o); }
  static bound(a, b, ao, bo) { if (!validKey(a) || !validKey(b)) throw DOMEx('The parameter is not a valid key.', 'DataError'); if (cmp(a, b) > 0) throw DOMEx('The lower key is greater than the upper key.', 'DataError'); return new IDBKeyRange(a, b, ao, bo); }
}
function toRange(q) {
  if (q === undefined || q === null) return null;
  if (q instanceof IDBKeyRange) return q;
  if (!validKey(q)) throw DOMEx("Failed to execute on 'IDBObjectStore': The parameter is not a valid key.", 'DataError');
  return IDBKeyRange.only(q);
}

/* ---- storage model ---- */
/* name -> {name, version, stores: Map(name -> store)}. Persisted per origin in the user data dir
 * (next to localStorage) after every committed write, and loaded on first use, so apps that keep
 * their keys in IndexedDB (WhatsApp Web) survive a reload or a restart. */
const NE = C.NE;
const TRACE = (() => { try { return !!NE.pageInfo().debug; } catch (e) { return false; } })();
const T = (...a) => { if (TRACE) try { NE.log('idb: ' + a.map(x => typeof x === 'string' ? x : (() => { try { return JSON.stringify(x); } catch (e) { return String(x); } })()).join(' ').slice(0, 8000)); } catch (e) {} };
const DBS = new Map();
let LOADED = false, SAVING = false;
const idbKey = () => { try { return location.origin === 'null' ? null : location.origin + '#indexeddb'; } catch (e) { return null; } };
function enc(v) {
  if (v === undefined) return {$u: 1};
  if (typeof v === 'number') return Number.isFinite(v) && !Object.is(v, -0) ? v : {$n: String(v === 0 ? '-0' : v)};
  if (typeof v !== 'object' || v === null) return v;
  if (v instanceof Date) return {$d: v.getTime()};
  if (v instanceof ArrayBuffer) return {$ab: NE.b64enc(v)};
  if (ArrayBuffer.isView(v)) return {$ta: v.constructor.name, b: NE.b64enc(v.buffer.slice(v.byteOffset, v.byteOffset + v.byteLength))};
  if (G.CryptoKey && v instanceof G.CryptoKey) return {$ck: [v.type, enc(v.algorithm), v.usages, NE.b64enc(v._raw), v.extractable]};
  if (v instanceof Map) return {$m: [...v].map(([a, b]) => [enc(a), enc(b)])};
  if (v instanceof Set) return {$s: [...v].map(enc)};
  if (v instanceof RegExp) return {$r: [v.source, v.flags]};
  if (Array.isArray(v)) return v.map(enc);
  const o = {}; for (const k of Object.keys(v)) o[k] = enc(v[k]);
  return Object.keys(o).some(k => k[0] === '$') ? {$o: o} : o;
}
function dec(v) {
  if (typeof v !== 'object' || v === null) return v;
  if (Array.isArray(v)) return v.map(dec);
  if ('$u' in v) return undefined;
  if ('$n' in v) return v.$n === '-0' ? -0 : Number(v.$n);
  if ('$d' in v) return new Date(v.$d);
  if ('$ab' in v) return NE.b64dec(v.$ab).slice(0);
  if ('$ta' in v) { const T = G[v.$ta] || Uint8Array; return new T(NE.b64dec(v.b).slice(0)); }
  if ('$ck' in v) { const [t, a, u, r, e] = v.$ck; return new G.CryptoKey(t, dec(a), u, NE.b64dec(r).slice(0), e); }
  if ('$m' in v) return new Map(v.$m.map(([a, b]) => [dec(a), dec(b)]));
  if ('$s' in v) return new Set(v.$s.map(dec));
  if ('$r' in v) return new RegExp(v.$r[0], v.$r[1]);
  const src = '$o' in v ? v.$o : v, o = {};
  for (const k of Object.keys(src)) o[k] = dec(src[k]);
  return o;
}
function loadAll() {
  if (LOADED) return;
  LOADED = true;
  const key = idbKey(); if (!key) return;
  let raw = null; try { raw = NE.storageLoad(key); } catch (e) {}
  if (!raw) return;
  try {
    for (const d of JSON.parse(raw)) {
      const stores = new Map();
      for (const s of d.stores) {
        const st = newStore(s.name, s.keyPath, s.autoIncrement); st.next = s.next;
        st.recs = s.recs.map(([k, v]) => [dec(k), dec(v)]);
        for (const ix of s.indexes) st.indexes.set(ix.name, ix);
        stores.set(s.name, st);
      }
      DBS.set(d.name, {name: d.name, version: d.version, stores});
    }
  } catch (e) { DBS.clear(); }
}
function saveAll() {
  if (SAVING) return;
  SAVING = true;
  Promise.resolve().then(() => {
    SAVING = false;
    const key = idbKey(); if (!key) return;
    const out = [];
    for (const d of DBS.values()) out.push({name: d.name, version: d.version, stores: [...d.stores.values()].map(st => ({
      name: st.name, keyPath: st.keyPath, autoIncrement: st.autoIncrement, next: st.next,
      recs: st.recs.map(([k, v]) => [enc(k), enc(v)]), indexes: [...st.indexes.values()]}))});
    try { NE.storageSave(key, JSON.stringify(out)); } catch (e) {}
  });
}
function newStore(name, keyPath, autoIncrement) { return {name, keyPath: keyPath === undefined ? null : keyPath, autoIncrement: !!autoIncrement, next: 1, recs: [], indexes: new Map()}; }
function find(recs, key) { let lo = 0, hi = recs.length; while (lo < hi) { const m = (lo + hi) >> 1; const c = cmp(recs[m][0], key); if (c === 0) return m; if (c < 0) lo = m + 1; else hi = m; } return -(lo + 1); }
function indexEntries(st, ix) {
  const out = [];
  for (const [pk, v] of st.recs) {
    const k = evalPath(v, ix.keyPath);
    if (k === undefined) continue;
    if (ix.multiEntry && Array.isArray(k)) { const seen = []; for (const x of k) if (validKey(x) && !seen.some(s => cmp(s, x) === 0)) { seen.push(x); out.push([x, pk, v]); } }
    else if (validKey(k)) out.push([k, pk, v]);
  }
  out.sort((a, b) => cmp(a[0], b[0]) || cmp(a[1], b[1]));
  return out;
}

/* ---- requests / transactions ---- */
class IDBRequest extends EventTarget {
  constructor(source, tx) { super(); hide(this, '_res', undefined); hide(this, '_err', null); hide(this, '_rs', 'pending'); this.source = source || null; this.transaction = tx || null; }
  get result() { if (this._rs !== 'done') throw DOMEx("Failed to read the 'result' property from 'IDBRequest': The request has not finished.", 'InvalidStateError'); return this._res; }
  get error() { if (this._rs !== 'done') throw DOMEx("Failed to read the 'error' property from 'IDBRequest': The request has not finished.", 'InvalidStateError'); return this._err; }
  get readyState() { return this._rs; }
}
defineOn(IDBRequest.prototype, ['success', 'error']);
class IDBOpenDBRequest extends IDBRequest {}
defineOn(IDBOpenDBRequest.prototype, ['upgradeneeded', 'blocked']);
class IDBVersionChangeEvent extends G.Event { constructor(t, i) { super(t, i); hide(this, 'oldVersion', i && i.oldVersion || 0); hide(this, 'newVersion', i && i.newVersion !== undefined ? i.newVersion : null); } }

class IDBTransaction extends EventTarget {
  constructor(db, names, mode) { super(); this.db = db; this.mode = mode; this.durability = 'default'; hide(this, '_names', names); hide(this, '_q', []); hide(this, '_state', 'active'); hide(this, '_pending', 0); hide(this, '_err', null); hide(this, '_sched', false); this._kick(); }
  get objectStoreNames() { return domList(this._names); }
  get error() { return this._err; }
  objectStore(n) {
    if (this._state === 'finished') throw DOMEx("Failed to execute 'objectStore' on 'IDBTransaction': The transaction has finished.", 'InvalidStateError');
    if (!this._names.includes(n)) throw DOMEx("Failed to execute 'objectStore' on 'IDBTransaction': The specified object store was not found.", 'NotFoundError');
    return new IDBObjectStore(this, this.db._db.stores.get(n));
  }
  _req(source, op) {
    if (this._state !== 'active') throw DOMEx("Failed to execute on 'IDBObjectStore': The transaction is not active.", 'TransactionInactiveError');
    const r = new IDBRequest(source, this);
    this._q.push([r, op]);
    this._kick();
    return r;
  }
  _kick() { if (this._sched) return; this._sched = true; setTimeout(() => { this._sched = false; this._run(); }, 0); }
  _run() {
    if (this._state === 'finished') return;
    if (this._q.length) {
      const [r, op] = this._q.shift();
      try { r._res = op(); r._rs = 'done'; fire(r, 'success'); }
      catch (e) {
        r._err = e instanceof Error ? e : DOMEx(String(e), 'UnknownError'); r._rs = 'done'; r._res = undefined;
        if (NE.pageInfo().debug) NE.log('idb error: ' + this.db.name + ' [' + this._names.join(',') + '] ' + this.mode + ': ' + r._err.name + ': ' + r._err.message + (e && e.stack ? '\n' + e.stack : ''));
        const ok = fire(r, 'error', {bubbles: true, cancelable: true});
        if (ok) { this._err = r._err; this.abort(); return; }
      }
      this._kick();
      return;
    }
    /* nothing queued after the last callbacks (and their microtasks): commit */
    this._state = 'finished';
    if (this.mode !== 'readonly') saveAll();
    fire(this, 'complete');
    if (this._onDone) this._onDone();
  }
  abort() {
    T('abort', this.db && this.db.name, this._names, this.mode, this._err ? this._err.name + ': ' + this._err.message : '(explicit)', new Error().stack.split('\n').slice(1, 4).join(' | '));
    if (this._state === 'finished') return;
    this._state = 'finished';
    if (this._snap) this.db._db.stores = this._snap;
    for (const [r] of this._q) { r._rs = 'done'; r._err = DOMEx('The transaction was aborted, so the request cannot be fulfilled.', 'AbortError'); fire(r, 'error', {bubbles: true, cancelable: true}); }
    this._q = [];
    if (!this._err) this._err = DOMEx('The transaction was aborted.', 'AbortError');
    setTimeout(() => { fire(this, 'abort', {bubbles: true}); if (this._onDone) this._onDone(); }, 0);
  }
  commit() { }
}
defineOn(IDBTransaction.prototype, ['complete', 'error', 'abort']);
function domList(a) { const l = a.slice().sort(); l.contains = n => l.includes(n); l.item = i => l[i] === undefined ? null : l[i]; return l; }

class IDBDatabase extends EventTarget {
  constructor(db) { super(); hide(this, '_db', db); hide(this, '_vtx', null); hide(this, '_closed', false); }
  get name() { return this._db.name; } get version() { return this._db.version; }
  get objectStoreNames() { return domList([...this._db.stores.keys()]); }
  createObjectStore(name, o) {
    if (!this._vtx) throw DOMEx("Failed to execute 'createObjectStore' on 'IDBDatabase': The database is not running a version change transaction.", 'InvalidStateError');
    name = String(name);
    if (this._db.stores.has(name)) throw DOMEx("Failed to execute 'createObjectStore' on 'IDBDatabase': An object store with the specified name already exists.", 'ConstraintError');
    const kp = o && o.keyPath !== undefined ? o.keyPath : null;
    if (o && o.autoIncrement && (kp === '' || Array.isArray(kp))) throw DOMEx("Failed to execute 'createObjectStore' on 'IDBDatabase': The autoIncrement option was set but the keyPath option was empty or an array.", 'InvalidAccessError');
    const st = newStore(name, kp, o && o.autoIncrement);
    this._db.stores.set(name, st);
    this._vtx._names.push(name);
    return new IDBObjectStore(this._vtx, st);
  }
  deleteObjectStore(name) { if (!this._vtx) throw DOMEx('not in a version change transaction', 'InvalidStateError'); if (!this._db.stores.delete(String(name))) throw DOMEx("Failed to execute 'deleteObjectStore' on 'IDBDatabase': The specified object store was not found.", 'NotFoundError'); }
  transaction(names, mode, o) {
    if (this._closed) throw DOMEx("Failed to execute 'transaction' on 'IDBDatabase': The database connection is closing.", 'InvalidStateError');
    names = typeof names === 'string' ? [names] : [...names];
    for (const n of names) if (!this._db.stores.has(n)) throw DOMEx("Failed to execute 'transaction' on 'IDBDatabase': One of the specified object stores was not found.", 'NotFoundError');
    const tx = new IDBTransaction(this, names, mode === 'readwrite' ? 'readwrite' : 'readonly');
    if (o && o.durability) tx.durability = o.durability;
    return tx;
  }
  close() { T('close', this._db.name); this._closed = true; }
}
defineOn(IDBDatabase.prototype, ['abort', 'close', 'error', 'versionchange']);

class IDBObjectStore {
  constructor(tx, st) { hide(this, '_tx', tx); hide(this, '_st', st); }
  get name() { return this._st.name; } set name(v) { const db = this._tx.db._db; db.stores.delete(this._st.name); this._st.name = String(v); db.stores.set(this._st.name, this._st); }
  get keyPath() { return this._st.keyPath; } get autoIncrement() { return this._st.autoIncrement; }
  get indexNames() { return domList([...this._st.indexes.keys()]); }
  get transaction() { return this._tx; }
  _w() { if (this._tx.mode === 'readonly') throw DOMEx("Failed to execute on 'IDBObjectStore': The transaction is read-only.", 'ReadOnlyError'); }
  _put(value, key, noOverwrite) {
    this._w();
    const st = this._st;
    let v = clone(value), k;
    if (st.keyPath !== null) {
      if (key !== undefined) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': The object store uses in-line keys and the key parameter was provided.", 'DataError');
      k = evalPath(v, st.keyPath);
      if (k === undefined && st.autoIncrement) { k = st.next; setPath(v, st.keyPath, k); }
      else if (!validKey(k)) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': Evaluating the object store's key path did not yield a value.", 'DataError');
    } else {
      if (key === undefined) { if (!st.autoIncrement) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': The object store uses out-of-line keys and has no key generator and the key parameter was not provided.", 'DataError'); k = st.next; }
      else { if (!validKey(key)) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError'); k = copyKey(key); }
    }
    return this._tx._req(this, () => {
      if (typeof k === 'number' && st.autoIncrement && k >= st.next) st.next = Math.floor(k) + 1;
      const i = find(st.recs, k);
      if (i >= 0 && noOverwrite) throw DOMEx('Key already exists in the object store.', 'ConstraintError');
      for (const ix of st.indexes.values()) if (ix.unique) {
        const nk = evalPath(v, ix.keyPath);
        if (nk !== undefined && validKey(nk)) for (const [ek, pk] of indexEntries(st, ix)) if (cmp(ek, nk) === 0 && cmp(pk, k) !== 0) throw DOMEx("Unable to add key to index '" + ix.name + "': at least one key does not satisfy the uniqueness requirements.", 'ConstraintError');
      }
      if (i >= 0) st.recs[i][1] = v; else st.recs.splice(-i - 1, 0, [k, v]);
      return copyKey(k);
    });
  }
  put(v, k) { return this._put(v, k, false); }
  add(v, k) { return this._put(v, k, true); }
  _sel(q) { const r = toRange(q); return this._st.recs.filter(([k]) => !r || r.includes(k)); }
  get(q) { const r = toRange(q); if (!r) throw DOMEx("Failed to execute 'get' on 'IDBObjectStore': No key or key range specified.", 'DataError'); return this._tx._req(this, () => { const x = this._st.recs.find(([k]) => r.includes(k)); return x ? clone(x[1]) : undefined; }); }
  getKey(q) { const r = toRange(q); return this._tx._req(this, () => { const x = this._st.recs.find(([k]) => !r || r.includes(k)); return x ? copyKey(x[0]) : undefined; }); }
  getAll(q, n) { return this._tx._req(this, () => { const a = this._sel(q); return (n ? a.slice(0, n) : a).map(x => clone(x[1])); }); }
  getAllKeys(q, n) { return this._tx._req(this, () => { const a = this._sel(q); return (n ? a.slice(0, n) : a).map(x => copyKey(x[0])); }); }
  count(q) { return this._tx._req(this, () => this._sel(q).length); }
  delete(q) { this._w(); const r = toRange(q); return this._tx._req(this, () => { this._st.recs = this._st.recs.filter(([k]) => !r.includes(k)); return undefined; }); }
  clear() { this._w(); return this._tx._req(this, () => { this._st.recs = []; return undefined; }); }
  openCursor(q, dir) { return cursor(this, this._tx, () => this._sel(q).map(([k, v]) => [k, k, v]), dir, true); }
  openKeyCursor(q, dir) { return cursor(this, this._tx, () => this._sel(q).map(([k, v]) => [k, k, v]), dir, false); }
  createIndex(name, keyPath, o) {
    if (!this._tx.db._vtx) throw DOMEx("Failed to execute 'createIndex' on 'IDBObjectStore': The database is not running a version change transaction.", 'InvalidStateError');
    if (this._st.indexes.has(name)) throw DOMEx("Failed to execute 'createIndex' on 'IDBObjectStore': An index with the specified name already exists.", 'ConstraintError');
    const ix = {name: String(name), keyPath, unique: !!(o && o.unique), multiEntry: !!(o && o.multiEntry)};
    this._st.indexes.set(ix.name, ix);
    return new IDBIndex(this, ix);
  }
  index(name) { const ix = this._st.indexes.get(name); if (!ix) throw DOMEx("Failed to execute 'index' on 'IDBObjectStore': The specified index was not found.", 'NotFoundError'); return new IDBIndex(this, ix); }
  deleteIndex(name) { if (!this._st.indexes.delete(name)) throw DOMEx("Failed to execute 'deleteIndex' on 'IDBObjectStore': The specified index was not found.", 'NotFoundError'); }
}
class IDBIndex {
  constructor(store, ix) { hide(this, '_s', store); hide(this, '_ix', ix); }
  get name() { return this._ix.name; } get keyPath() { return this._ix.keyPath; } get unique() { return this._ix.unique; } get multiEntry() { return this._ix.multiEntry; } get objectStore() { return this._s; }
  _sel(q) { const r = toRange(q); return indexEntries(this._s._st, this._ix).filter(([k]) => !r || r.includes(k)); }
  get(q) { return this._s._tx._req(this, () => { const x = this._sel(q)[0]; return x ? clone(x[2]) : undefined; }); }
  getKey(q) { return this._s._tx._req(this, () => { const x = this._sel(q)[0]; return x ? copyKey(x[1]) : undefined; }); }
  getAll(q, n) { return this._s._tx._req(this, () => { const a = this._sel(q); return (n ? a.slice(0, n) : a).map(x => clone(x[2])); }); }
  getAllKeys(q, n) { return this._s._tx._req(this, () => { const a = this._sel(q); return (n ? a.slice(0, n) : a).map(x => copyKey(x[1])); }); }
  count(q) { return this._s._tx._req(this, () => this._sel(q).length); }
  openCursor(q, dir) { return cursor(this, this._s._tx, () => this._sel(q), dir, true); }
  openKeyCursor(q, dir) { return cursor(this, this._s._tx, () => this._sel(q), dir, false); }
}
class IDBCursor {
  get key() { return copyKey(this._cur[0]); } get primaryKey() { return copyKey(this._cur[1]); } get direction() { return this._dir; } get source() { return this._src; } get request() { return this._req; }
  advance(n) { this._step(n | 0, undefined); }
  continue(k) { this._step(1, k); }
  continuePrimaryKey(k, pk) { this._step(1, k, pk); }
  _step(n, key, pk) {
    if (this._got) throw DOMEx("Failed to execute 'continue' on 'IDBCursor': The cursor is being iterated or has iterated past its end.", 'InvalidStateError');
    this._got = true;
    const self = this;
    const r = this._req;
    r._rs = 'pending';
    this._tx._q.push([r, () => {
      const list = self._list;
      let i = self._i;
      for (;;) {
        i += n > 0 ? 1 : 0;
        if (n > 1) { i += n - 1; n = 1; }
        if (i >= list.length) { self._i = i; return null; }
        const e = list[i];
        if (key !== undefined) { const c = cmp(e[0], key) * (self._rev ? -1 : 1); if (c < 0 || (c === 0 && pk !== undefined && cmp(e[1], pk) * (self._rev ? -1 : 1) < 0)) continue; }
        if (self._uniq && i > 0 && cmp(list[i - 1][0], e[0]) === 0) continue;
        self._i = i; self._cur = e; self._got = false;
        return self;
      }
    }]);
    this._tx._kick();
  }
  update(v) { if (this._tx.mode === 'readonly') throw DOMEx('The transaction is read-only.', 'ReadOnlyError'); const st = this._st(); return new IDBObjectStore(this._tx, st).put(v, st.keyPath === null ? this._cur[1] : undefined); }
  delete() { if (this._tx.mode === 'readonly') throw DOMEx('The transaction is read-only.', 'ReadOnlyError'); return new IDBObjectStore(this._tx, this._st()).delete(this._cur[1]); }
  _st() { return this._src instanceof IDBIndex ? this._src._s._st : this._src._st; }
}
class IDBCursorWithValue extends IDBCursor { get value() { return clone(this._cur[2]); } }
function cursor(src, tx, listFn, dir, withValue) {
  dir = dir || 'next';
  const c = Object.create((withValue ? IDBCursorWithValue : IDBCursor).prototype);
  Object.assign(c, {_src: src, _tx: tx, _dir: dir, _rev: dir.startsWith('prev'), _uniq: dir.endsWith('unique'), _i: -1, _cur: null, _got: true, _list: null});
  const r = tx._req(src, () => {
    let l = listFn();
    if (c._rev) l = l.reverse();
    c._list = l;
    c._got = false;
    c._i = -1;
    c._got = true;
    /* first step */
    for (let i = 0; i < l.length; i++) { if (c._uniq && i > 0 && cmp(l[i - 1][0], l[i][0]) === 0) continue; c._i = i; c._cur = l[i]; c._got = false; return c; }
    return null;
  });
  c._req = r;
  return r;
}

/* ---- factory ---- */
const indexedDB = {
  open(name, version) {
    T('open', name, version);
    name = String(name);
    if (version !== undefined && (!(version >= 1) || version !== Math.floor(version))) throw new TypeError("Failed to execute 'open' on 'IDBFactory': The optional version provided (" + version + ') is not a valid integer version.');
    const req = new IDBOpenDBRequest(null, null);
    setTimeout(() => {
      loadAll();
      let db = DBS.get(name);
      const old = db ? db.version : 0;
      const nv = version === undefined ? (old || 1) : version;
      if (nv < old) { req._rs = 'done'; req._err = DOMEx('The requested version (' + nv + ') is less than the existing version (' + old + ').', 'VersionError'); fire(req, 'error', {bubbles: true, cancelable: true}); return; }
      if (!db) { db = {name, version: 0, stores: new Map()}; DBS.set(name, db); }
      const conn = new IDBDatabase(db);
      if (nv > old) {
        const tx = new IDBTransaction(conn, [...db.stores.keys()], 'versionchange');
        conn._vtx = tx;
        db.version = nv;
        req.transaction = tx;
        req._res = conn; req._rs = 'done';
        fire(req, 'upgradeneeded', {oldVersion: old, newVersion: nv}, IDBVersionChangeEvent);
        tx._onDone = () => {
          conn._vtx = null; req.transaction = null;
          if (tx._err && tx._state === 'finished' && tx._err.name === 'AbortError') { DBS.delete(name); req._res = undefined; req._err = DOMEx('Version change transaction was aborted in upgradeneeded event handler.', 'AbortError'); fire(req, 'error', {bubbles: true, cancelable: true}); return; }
          fire(req, 'success');
        };
        return;
      }
      req._res = conn; req._rs = 'done';
      fire(req, 'success');
    }, 0);
    return req;
  },
  deleteDatabase(name) {
    T('deleteDatabase', name, new Error().stack.split('\n').slice(1, 40).join(' | '));
    const req = new IDBOpenDBRequest(null, null);
    setTimeout(() => { loadAll(); const db = DBS.get(String(name)); DBS.delete(String(name)); saveAll(); req._res = undefined; req._rs = 'done'; fire(req, 'success', {oldVersion: db ? db.version : 0, newVersion: null}, IDBVersionChangeEvent); }, 0);
    return req;
  },
  databases() { loadAll(); return Promise.resolve([...DBS.values()].map(d => ({name: d.name, version: d.version}))); },
  cmp(a, b) { return cmp(a, b); },
};
Object.assign(G, {indexedDB, IDBKeyRange, IDBRequest, IDBOpenDBRequest, IDBTransaction, IDBDatabase, IDBObjectStore, IDBIndex, IDBCursor, IDBCursorWithValue, IDBVersionChangeEvent, IDBFactory: function IDBFactory() {}});
})();

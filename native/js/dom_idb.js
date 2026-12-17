/* slimium-native dom.js: IndexedDB, kept in memory and persisted per origin in the user data dir, shared by a page and its workers. Enough of the API for apps that require it to boot: databases, versionchange
 * upgrades, object stores (keyPath / autoIncrement), indexes (unique, multiEntry), key ranges,
 * cursors, transactions with auto-commit. Values are structured-cloned. */
'use strict';
(function () {
const G = globalThis;
const C = G.__ne_core;
const {hide, fire, defineOn, DOMEx, EventTarget} = C;
const setTimeout = (f, ms, ...a) => C.timeout(f, ms, ...a);
const Promise = G.Promise;
const W = G.__ne_web;
const clone = v => W.clone(v);
/* keys and values may belong to another realm (a worker shares the page's databases), so no
 * instanceof here: built-ins are told apart by their brand */
const OTAG = Object.prototype.toString;
const isDate = k => OTAG.call(k) === '[object Date]';
const isAB = k => OTAG.call(k) === '[object ArrayBuffer]';
const dateMs = k => Date.prototype.getTime.call(k);
function setPath(v, path, k) { const ps = path.split('.'); let o = v; for (let i = 0; i < ps.length - 1; i++) { if (o[ps[i]] === undefined) o[ps[i]] = {}; o = o[ps[i]]; } o[ps[ps.length - 1]] = k; }

/* ---- keys ---- */
function keyType(k) {
  if (typeof k === 'number') return isNaN(k) ? 0 : 1;
  if (typeof k === 'string') return 3;
  if (typeof k !== 'object' || k === null) return 0;
  if (isDate(k)) return isNaN(dateMs(k)) ? 0 : 2;
  if (isAB(k) || ArrayBuffer.isView(k)) return 4;
  if (Array.isArray(k)) return 5;
  return 0;
}
function validKey(k) { const t = keyType(k); if (!t) return false; if (t === 5) return k.every(validKey); return true; }
function bytes(k) { return isAB(k) ? new Uint8Array(k) : new Uint8Array(k.buffer, k.byteOffset, k.byteLength); }
function cmp(a, b) {
  const ta = keyType(a), tb = keyType(b);
  if (!ta || !tb) throw DOMEx('The parameter is not a valid key.', 'DataError');
  if (ta !== tb) return ta < tb ? -1 : 1;
  switch (ta) {
    case 1: return a < b ? -1 : a > b ? 1 : 0;
    case 2: { const x = dateMs(a), y = dateMs(b); return x < y ? -1 : x > y ? 1 : 0; }
    case 3: return a < b ? -1 : a > b ? 1 : 0;
    case 4: { const x = bytes(a), y = bytes(b); for (let i = 0; i < Math.min(x.length, y.length); i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1; return x.length === y.length ? 0 : x.length < y.length ? -1 : 1; }
    case 5: { for (let i = 0; i < Math.min(a.length, b.length); i++) { const c = cmp(a[i], b[i]); if (c) return c; } return a.length === b.length ? 0 : a.length < b.length ? -1 : 1; }
  }
  return 0;
}
/* a key as this realm sees it: binary keys come back as ArrayBuffer */
function copyKey(k) {
  if (typeof k !== 'object' || k === null) return k;
  if (Array.isArray(k)) { const r = []; for (let i = 0; i < k.length; i++) r.push(copyKey(k[i])); return r; }
  if (isDate(k)) return new Date(dateMs(k));
  if (isAB(k)) return W.copyBuf(k);
  if (ArrayBuffer.isView(k)) return W.copyBuf(k.buffer, k.byteOffset, k.byteLength);
  return k;
}
function evalPath(v, path) {
  if (Array.isArray(path)) { const r = path.map(p => evalPath(v, p)); return r.some(x => x === undefined) ? undefined : r; }
  if (path === '') return v;
  let o = v;
  for (const p of path.split('.')) { if (o === null || o === undefined || typeof o !== 'object' && typeof o !== 'string') return undefined; o = p === 'length' && typeof o === 'string' ? o.length : o[p]; }
  return o;
}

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

/* ---- storage model ----
 * One backend object per origin owns the databases: name -> {name, version, stores}. A store keeps
 * its records sorted by key ([key, value] pairs, binary searched) and each index keeps sorted
 * [indexKey, primaryKey] entries, built on first use and maintained on every write. The backend
 * lives in the page's realm; a worker reaches the same object through the host (NE.idbShared),
 * so page and workers see one store. Everything the backend keeps is made by its own functions
 * (adopt, put, newStore, ...), never by a worker, so a terminated worker leaves nothing of its
 * realm behind. The backend also orders transactions (a readwrite transaction waits for earlier
 * overlapping ones, in any context) and persists the databases per origin in the user data dir,
 * a moment after the last write and when the document goes away. */
const NE = C.NE;
const TRACE = (() => { try { return !!NE.pageInfo().debug; } catch (e) { return false; } })();
const T = (...a) => { if (TRACE) try { NE.log('idb: ' + a.map(x => typeof x === 'string' ? x : (() => { try { return JSON.stringify(x); } catch (e) { return String(x); } })()).join(' ').slice(0, 8000)); } catch (e) {} };
const REALM = Math.random();
/* sorted-array search: first position whose key is >= k (> k when open) / > k (>= k when open) */
function lowerPos(a, k, open, f) { let lo = 0, hi = a.length; while (lo < hi) { const m = (lo + hi) >> 1; const c = cmp(f(a[m]), k); if (c < 0 || (open && c === 0)) lo = m + 1; else hi = m; } return lo; }
function upperPos(a, k, open, f) { let lo = 0, hi = a.length; while (lo < hi) { const m = (lo + hi) >> 1; const c = cmp(f(a[m]), k); if (c < 0 || (!open && c === 0)) lo = m + 1; else hi = m; } return lo; }
const K0 = e => e[0];
function span(a, r) { return r ? [r.lower === undefined ? 0 : lowerPos(a, r.lower, r.lowerOpen, K0), r.upper === undefined ? a.length : upperPos(a, r.upper, r.upperOpen, K0)] : [0, a.length]; }
function find(recs, key) { let lo = 0, hi = recs.length; while (lo < hi) { const m = (lo + hi) >> 1; const c = cmp(recs[m][0], key); if (c === 0) return m; if (c < 0) lo = m + 1; else hi = m; } return -(lo + 1); }
function ixKeys(ix, v) {
  const k = evalPath(v, ix.keyPath);
  if (k === undefined) return [];
  if (ix.multiEntry && Array.isArray(k)) { const out = []; for (const x of k) if (validKey(x) && !out.some(s => cmp(s, x) === 0)) out.push(x); return out; }
  return validKey(k) ? [k] : [];
}
const cmp2 = (e, ik, pk) => cmp(e[0], ik) || cmp(e[1], pk);
function entPos(ents, ik, pk) { let lo = 0, hi = ents.length; while (lo < hi) { const m = (lo + hi) >> 1; if (cmp2(ents[m], ik, pk) < 0) lo = m + 1; else hi = m; } return lo; }

function mkBackend() {
const DBS = new Map();
let LOADED = false, SAVE_T = 0;
const TXS = [];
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
function newStore(name, keyPath, autoIncrement) {
  const st = {name, keyPath: keyPath === undefined ? null : keyPath, autoIncrement: !!autoIncrement, next: 1, recs: [], indexes: new Map()};
  hide(st, '_json', null);
  return st;
}
function newIndex(name, keyPath, unique, multiEntry) { const ix = {name, keyPath, unique: !!unique, multiEntry: !!multiEntry}; hide(ix, '_ents', null); return ix; }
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
        for (const ix of s.indexes) st.indexes.set(ix.name, newIndex(ix.name, ix.keyPath, ix.unique, ix.multiEntry));
        stores.set(s.name, st);
      }
      DBS.set(d.name, {name: d.name, version: d.version, stores});
    }
  } catch (e) { DBS.clear(); }
}
/* each store's JSON is cached until it changes, so a save re-encodes only what was written */
function storeJSON(st) {
  if (st._json === null) st._json = JSON.stringify({name: st.name, keyPath: st.keyPath, autoIncrement: st.autoIncrement, next: st.next,
    recs: st.recs.map(([k, v]) => [enc(k), enc(v)]), indexes: [...st.indexes.values()].map(ix => ({name: ix.name, keyPath: ix.keyPath, unique: ix.unique, multiEntry: ix.multiEntry}))});
  return st._json;
}
/* a save rewrites the origin's file, so while an app keeps writing (a sync) saves are spaced at
 * least 10x their own cost apart: at most ~10% of the time goes to persistence */
let DIRTY = false, GAP = 1000;
function flush() {
  if (!DIRTY) return;
  DIRTY = false;
  const key = idbKey(); if (!key || !LOADED) return;
  const t0 = Date.now();
  const out = [];
  for (const d of DBS.values()) out.push('{"name":' + JSON.stringify(d.name) + ',"version":' + d.version + ',"stores":[' + [...d.stores.values()].map(storeJSON).join(',') + ']}');
  try { NE.storageSave(key, '[' + out.join(',') + ']'); } catch (e) {}
  GAP = Math.min(30000, Math.max(1000, (Date.now() - t0) * 10));
}
function saveSoon() { DIRTY = true; if (!SAVE_T) SAVE_T = setTimeout(() => { SAVE_T = 0; flush(); }, GAP); }
function dirty(st) { st._json = null; saveSoon(); }
function ents(st, ix) {
  if (ix._ents) return ix._ents;
  const out = [];
  for (const [pk, v] of st.recs) for (const k of ixKeys(ix, v)) out.push([k, pk]);
  out.sort((a, b) => cmp(a[0], b[0]) || cmp(a[1], b[1]));
  ix._ents = out;
  return out;
}
function entDel(st, ix, v, pk) { const e = ix._ents; if (!e) return; for (const k of ixKeys(ix, v)) { const i = entPos(e, k, pk); if (i < e.length && cmp2(e[i], k, pk) === 0) e.splice(i, 1); } }
function entAdd(st, ix, v, pk) { const e = ix._ents; if (!e) return; for (const k of ixKeys(ix, v)) e.splice(entPos(e, k, pk), 0, [k, pk]); }
const uniqErr = ix => DOMEx("Unable to add key to index '" + ix.name + "': at least one key does not satisfy the uniqueness requirements.", 'ConstraintError');
/* scheduling: a transaction starts when no earlier unfinished one overlaps it with a writer */
function overlaps(a, b) {
  if (a.db !== b.db) return false;
  if (a.all || b.all) return true;
  for (const n of a.names) if (b.names.includes(n)) return true;
  return false;
}
function pump() {
  for (let i = 0; i < TXS.length; i++) {
    const t = TXS[i];
    if (t.started) continue;
    let ok = true;
    for (let j = 0; j < i && ok; j++) if ((TXS[j].rw || t.rw) && overlaps(TXS[j], t)) ok = false;
    if (!ok) continue;
    t.started = true;
    const w = t.wake; t.wake = null;
    try { w(); } catch (e) {}
  }
}
return {DBS, loadAll, flush,
  saveAll: saveSoon,
  adopt: v => clone(v),
  newDb(name) { const db = {name, version: 0, stores: new Map()}; DBS.set(name, db); saveSoon(); return db; },
  dropDb(name) { DBS.delete(name); saveSoon(); },
  setVersion(db, v) { db.version = v; saveSoon(); },
  newStore(db, name, keyPath, ai) { const st = newStore(name, clone(keyPath), ai); db.stores.set(name, st); dirty(st); return st; },
  dropStore(db, name) { const r = db.stores.delete(name); saveSoon(); return r; },
  renameStore(db, st, name) { db.stores.delete(st.name); st.name = name; db.stores.set(name, st); dirty(st); },
  newIndex(st, name, keyPath, unique, multiEntry) {
    const ix = newIndex(name, clone(keyPath), unique, multiEntry);
    if (ix.unique) { const e = ents(st, ix); for (let i = 1; i < e.length; i++) if (cmp(e[i - 1][0], e[i][0]) === 0) throw uniqErr(ix); }
    st.indexes.set(name, ix); dirty(st);
    return ix;
  },
  dropIndex(st, name) { const r = st.indexes.delete(name); dirty(st); return r; },
  ents,
  /* the write itself, when the request runs: key generator, uniqueness, indexes, record */
  put(st, k, v, noOverwrite, gen) {
    if (gen) { k = st.next; if (st.keyPath !== null) setPath(v, st.keyPath, k); }
    const i = find(st.recs, k);
    if (i >= 0 && noOverwrite) throw DOMEx('Key already exists in the object store.', 'ConstraintError');
    for (const ix of st.indexes.values()) if (ix.unique) {
      const e = ents(st, ix);
      for (const nk of ixKeys(ix, v)) { const p = lowerPos(e, nk, false, K0); if (p < e.length && cmp(e[p][0], nk) === 0 && cmp(e[p][1], k) !== 0) throw uniqErr(ix); }
    }
    if (typeof k === 'number' && st.autoIncrement && k >= st.next) st.next = Math.floor(k) + 1;
    for (const ix of st.indexes.values()) { if (i >= 0) entDel(st, ix, st.recs[i][1], k); entAdd(st, ix, v, k); }
    if (i >= 0) st.recs[i][1] = v; else st.recs.splice(-i - 1, 0, [k, v]);
    dirty(st);
    return k;
  },
  del(st, r) {
    const [a, b] = span(st.recs, r);
    if (b <= a) return;
    const gone = st.recs.splice(a, b - a);
    for (const ix of st.indexes.values()) { if (gone.length > 64) ix._ents = null; else for (const [k, v] of gone) entDel(st, ix, v, k); }
    dirty(st);
  },
  clear(st) { st.recs = []; for (const ix of st.indexes.values()) ix._ents = null; dirty(st); },
  txBegin(db, names, mode, wake, realm) {
    const t = {db, names: names.slice(), rw: mode !== 'readonly', all: mode === 'versionchange', started: false, wake, realm};
    TXS.push(t);
    pump();
    return t;
  },
  txEnd(t) { const i = TXS.indexOf(t); if (i >= 0) { TXS.splice(i, 1); pump(); } },
  dropRealm(realm) { for (let i = TXS.length - 1; i >= 0; i--) if (TXS[i].realm === realm) TXS.splice(i, 1); pump(); },
};
}
let BK = null;
G.__ne_idbBackend = () => BK || (BK = mkBackend());
const IS_WORKER = !!NE.pageInfo().worker;
const B = () => BK || (BK = IS_WORKER ? NE.idbShared() : mkBackend());
G.__ne_idbFlush = () => { if (BK && !IS_WORKER) BK.flush(); };
{ const prev = G.__ne_ctxShutdown; G.__ne_ctxShutdown = () => { try { if (BK) BK.dropRealm(REALM); } catch (e) {} if (prev) prev(); }; }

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

/* requests run one after another: the first in a task, the next ones each after the microtasks
 * of the previous success callback (promise wrappers like Dexie/idb chain on those) */
class IDBTransaction extends EventTarget {
  constructor(db, names, mode) {
    super(); this.db = db; this.mode = mode; this.durability = 'default';
    hide(this, '_names', names); hide(this, '_q', []); hide(this, '_state', 'active'); hide(this, '_err', null); hide(this, '_sched', 0);
    hide(this, '_ent', B().txBegin(db.name, names, mode, () => this._kick(), REALM));
    this._kick();
  }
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
  _kick(micro) {
    if (this._sched) return;
    this._sched = 1;
    if (micro) Promise.resolve().then(() => { this._sched = 0; this._run(); });
    else setTimeout(() => { this._sched = 0; this._run(); }, 0);
  }
  _run() {
    if (this._state === 'finished' || !this._ent.started) return;
    if (this._q.length) {
      const [r, op] = this._q.shift();
      try { r._res = op(); r._rs = 'done'; fire(r, 'success'); }
      catch (e) {
        r._err = e instanceof Error ? e : DOMEx(String(e), 'UnknownError'); r._rs = 'done'; r._res = undefined;
        if (TRACE) NE.log('idb error: ' + this.db.name + ' [' + this._names.join(',') + '] ' + this.mode + ': ' + r._err.name + ': ' + r._err.message + (e && e.stack ? '\n' + e.stack : ''));
        const ok = fire(r, 'error', {bubbles: true, cancelable: true});
        if (ok) { this._err = r._err; this.abort(); return; }
      }
      this._kick(this._q.length > 0);
      return;
    }
    /* nothing queued after the last callbacks (and their microtasks): commit */
    this._state = 'finished';
    B().txEnd(this._ent);
    if (this.mode !== 'readonly') B().saveAll();
    fire(this, 'complete');
    if (this._onDone) this._onDone();
  }
  abort() {
    T('abort', this.db && this.db.name, this._names, this.mode, this._err ? this._err.name + ': ' + this._err.message : '(explicit)', new Error().stack.split('\n').slice(1, 4).join(' | '));
    if (this._state === 'finished') return;
    this._state = 'finished';
    B().txEnd(this._ent);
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
    const st = B().newStore(this._db, name, kp, !!(o && o.autoIncrement));
    this._vtx._names.push(name);
    return new IDBObjectStore(this._vtx, st);
  }
  deleteObjectStore(name) { if (!this._vtx) throw DOMEx("Failed to execute 'deleteObjectStore' on 'IDBDatabase': The database is not running a version change transaction.", 'InvalidStateError'); if (!B().dropStore(this._db, String(name))) throw DOMEx("Failed to execute 'deleteObjectStore' on 'IDBDatabase': The specified object store was not found.", 'NotFoundError'); }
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

const recValue = (st, pk) => { const i = find(st.recs, pk); return i >= 0 ? st.recs[i][1] : undefined; };
class IDBObjectStore {
  constructor(tx, st) { hide(this, '_tx', tx); hide(this, '_st', st); }
  get name() { return this._st.name; } set name(v) { if (!this._tx.db._vtx) throw DOMEx("Failed to set the 'name' property on 'IDBObjectStore': The database is not running a version change transaction.", 'InvalidStateError'); B().renameStore(this._tx.db._db, this._st, String(v)); }
  get keyPath() { return copyKey(this._st.keyPath); } get autoIncrement() { return this._st.autoIncrement; }
  get indexNames() { return domList([...this._st.indexes.keys()]); }
  get transaction() { return this._tx; }
  _w() { if (this._tx.mode === 'readonly') throw DOMEx("Failed to execute on 'IDBObjectStore': The transaction is read-only.", 'ReadOnlyError'); }
  _put(value, key, noOverwrite) {
    this._w();
    const st = this._st;
    const bk = B();
    let v = bk.adopt(value), k, gen = false;
    if (st.keyPath !== null) {
      if (key !== undefined) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': The object store uses in-line keys and the key parameter was provided.", 'DataError');
      k = evalPath(v, st.keyPath);
      if (k === undefined && st.autoIncrement) gen = true;
      else if (!validKey(k)) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': Evaluating the object store's key path did not yield a value.", 'DataError');
    } else {
      if (key === undefined) { if (!st.autoIncrement) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': The object store uses out-of-line keys and has no key generator and the key parameter was not provided.", 'DataError'); gen = true; }
      else { if (!validKey(key)) throw DOMEx("Failed to execute 'put' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError'); k = bk.adopt(copyKey(key)); }
    }
    /* the key generator runs when the request executes (several adds may be queued) */
    return this._tx._req(this, () => copyKey(bk.put(st, k, v, noOverwrite, gen)));
  }
  put(v, k) { return this._put(v, k, false); }
  add(v, k) { return this._put(v, k, true); }
  _span(q) { return span(this._st.recs, toRange(q)); }
  get(q) { const r = toRange(q); if (!r) throw DOMEx("Failed to execute 'get' on 'IDBObjectStore': No key or key range specified.", 'DataError'); return this._tx._req(this, () => { const [a, b] = span(this._st.recs, r); return a < b ? clone(this._st.recs[a][1]) : undefined; }); }
  getKey(q) { const r = toRange(q); return this._tx._req(this, () => { const [a, b] = span(this._st.recs, r); return a < b ? copyKey(this._st.recs[a][0]) : undefined; }); }
  getAll(q, n) { return this._tx._req(this, () => { const [a, b] = this._span(q), out = []; for (let i = a; i < b && (!n || out.length < n); i++) out.push(clone(this._st.recs[i][1])); return out; }); }
  getAllKeys(q, n) { return this._tx._req(this, () => { const [a, b] = this._span(q), out = []; for (let i = a; i < b && (!n || out.length < n); i++) out.push(copyKey(this._st.recs[i][0])); return out; }); }
  count(q) { return this._tx._req(this, () => { const [a, b] = this._span(q); return b - a; }); }
  delete(q) { this._w(); const r = toRange(q); if (!r) throw DOMEx("Failed to execute 'delete' on 'IDBObjectStore': No key or key range specified.", 'DataError'); return this._tx._req(this, () => { B().del(this._st, r); return undefined; }); }
  clear() { this._w(); return this._tx._req(this, () => { B().clear(this._st); return undefined; }); }
  _list(q) { const [a, b] = this._span(q), out = []; for (let i = a; i < b; i++) { const e = this._st.recs[i]; out.push([e[0], e[0], e[1]]); } return out; }
  openCursor(q, dir) { return cursor(this, this._tx, () => this._list(q), dir, true); }
  openKeyCursor(q, dir) { return cursor(this, this._tx, () => this._list(q), dir, false); }
  createIndex(name, keyPath, o) {
    if (!this._tx.db._vtx) throw DOMEx("Failed to execute 'createIndex' on 'IDBObjectStore': The database is not running a version change transaction.", 'InvalidStateError');
    if (this._st.indexes.has(name)) throw DOMEx("Failed to execute 'createIndex' on 'IDBObjectStore': An index with the specified name already exists.", 'ConstraintError');
    return new IDBIndex(this, B().newIndex(this._st, String(name), keyPath, !!(o && o.unique), !!(o && o.multiEntry)));
  }
  index(name) { const ix = this._st.indexes.get(name); if (!ix) throw DOMEx("Failed to execute 'index' on 'IDBObjectStore': The specified index was not found.", 'NotFoundError'); return new IDBIndex(this, ix); }
  deleteIndex(name) { if (!this._tx.db._vtx) throw DOMEx("Failed to execute 'deleteIndex' on 'IDBObjectStore': The database is not running a version change transaction.", 'InvalidStateError'); if (!B().dropIndex(this._st, name)) throw DOMEx("Failed to execute 'deleteIndex' on 'IDBObjectStore': The specified index was not found.", 'NotFoundError'); }
}
class IDBIndex {
  constructor(store, ix) { hide(this, '_s', store); hide(this, '_ix', ix); }
  get name() { return this._ix.name; } get keyPath() { return copyKey(this._ix.keyPath); } get unique() { return this._ix.unique; } get multiEntry() { return this._ix.multiEntry; } get objectStore() { return this._s; }
  _span(q) { const e = B().ents(this._s._st, this._ix); return [e, ...span(e, toRange(q))]; }
  get(q) { return this._s._tx._req(this, () => { const [e, a, b] = this._span(q); return a < b ? clone(recValue(this._s._st, e[a][1])) : undefined; }); }
  getKey(q) { return this._s._tx._req(this, () => { const [e, a, b] = this._span(q); return a < b ? copyKey(e[a][1]) : undefined; }); }
  getAll(q, n) { return this._s._tx._req(this, () => { const [e, a, b] = this._span(q), out = []; for (let i = a; i < b && (!n || out.length < n); i++) out.push(clone(recValue(this._s._st, e[i][1]))); return out; }); }
  getAllKeys(q, n) { return this._s._tx._req(this, () => { const [e, a, b] = this._span(q), out = []; for (let i = a; i < b && (!n || out.length < n); i++) out.push(copyKey(e[i][1])); return out; }); }
  count(q) { return this._s._tx._req(this, () => { const [, a, b] = this._span(q); return b - a; }); }
  _list(q, values) { const [e, a, b] = this._span(q), out = []; for (let i = a; i < b; i++) out.push([e[i][0], e[i][1], values ? recValue(this._s._st, e[i][1]) : undefined]); return out; }
  openCursor(q, dir) { return cursor(this, this._s._tx, () => this._list(q, true), dir, true); }
  openKeyCursor(q, dir) { return cursor(this, this._s._tx, () => this._list(q, false), dir, false); }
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
      const bk = B();
      bk.loadAll();
      let db = bk.DBS.get(name);
      const old = db ? db.version : 0;
      const nv = version === undefined ? (old || 1) : version;
      if (nv < old) { req._rs = 'done'; req._err = DOMEx('The requested version (' + nv + ') is less than the existing version (' + old + ').', 'VersionError'); fire(req, 'error', {bubbles: true, cancelable: true}); return; }
      if (!db) db = bk.newDb(name);
      const conn = new IDBDatabase(db);
      if (nv > old) {
        const tx = new IDBTransaction(conn, [...db.stores.keys()], 'versionchange');
        conn._vtx = tx;
        bk.setVersion(db, nv);
        req.transaction = tx;
        req._res = conn; req._rs = 'done';
        fire(req, 'upgradeneeded', {oldVersion: old, newVersion: nv}, IDBVersionChangeEvent);
        tx._onDone = () => {
          conn._vtx = null; req.transaction = null;
          if (tx._err && tx._state === 'finished' && tx._err.name === 'AbortError') {
            /* an aborted upgrade leaves the database as it was (a new one is not created) */
            if (old === 0) bk.dropDb(name); else bk.setVersion(db, old);
            req._res = undefined; req._err = DOMEx('Version change transaction was aborted in upgradeneeded event handler.', 'AbortError'); fire(req, 'error', {bubbles: true, cancelable: true}); return;
          }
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
    setTimeout(() => { const bk = B(); bk.loadAll(); const db = bk.DBS.get(String(name)); bk.dropDb(String(name)); req._res = undefined; req._rs = 'done'; fire(req, 'success', {oldVersion: db ? db.version : 0, newVersion: null}, IDBVersionChangeEvent); }, 0);
    return req;
  },
  databases() { const bk = B(); bk.loadAll(); return Promise.resolve([...bk.DBS.values()].map(d => ({name: d.name, version: d.version}))); },
  cmp(a, b) { return cmp(a, b); },
};
Object.assign(G, {indexedDB, IDBKeyRange, IDBRequest, IDBOpenDBRequest, IDBTransaction, IDBDatabase, IDBObjectStore, IDBIndex, IDBCursor, IDBCursorWithValue, IDBVersionChangeEvent, IDBFactory: function IDBFactory() {}});
})();

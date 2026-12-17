/* slimium-native dom.js, part 3: window and Web APIs (URL, timers, fetch, XHR, WebSocket,
 * storage, observers, encoding, crypto, blobs, messaging, custom elements, misc). */
'use strict';
(function () {
const G = globalThis;
const C = G.__ne_core;
const NE = C.NE;
const Promise = G.Promise;
const {hide, fire, dispatch, defineOn, WINEVENTS, DOMEx, EventTarget, Event} = C;

/* ================= URL ================= */
const SPECIAL = {'http:': 80, 'https:': 443, 'ws:': 80, 'wss:': 443, 'ftp:': 21, 'file:': null};
const pctEnc = (s, re) => s.replace(re, c => { const b = NE.utf8Encode(c); return [...new Uint8Array(b)].map(x => '%' + x.toString(16).toUpperCase().padStart(2, '0')).join(''); });
const PATH_RE = /[\x00-\x20"#<>?`{}\x7f-\uffff]/g, QUERY_RE = /[\x00-\x20"#<>\x7f-\uffff]/g, SQUERY_RE = /[\x00-\x20"#<>'\x7f-\uffff]/g, FRAG_RE = /[\x00-\x20"<>`\x7f-\uffff]/g, USER_RE = /[\x00-\x20"#<>?`{}\/:;=@\[\\\]^|\x7f-\uffff]/g;
function normPath(segs) {
  const out = [];
  for (let i = 0; i < segs.length; i++) {
    const s = segs[i], l = s.toLowerCase();
    if (s === '..' || l === '.%2e' || l === '%2e.' || l === '%2e%2e') { if (out.length) out.pop(); if (i === segs.length - 1) out.push(''); }
    else if (s === '.' || l === '%2e') { if (i === segs.length - 1) out.push(''); }
    else out.push(s);
  }
  return '/' + out.join('/');
}
function parseURL(input, base) {
  let s = String(input).replace(/^[\x00-\x20]+|[\x00-\x20]+$/g, '').replace(/[\t\n\r]/g, '');
  const m = /^([a-zA-Z][a-zA-Z0-9+\-.]*):(.*)$/.exec(s);
  let u = {protocol: '', username: '', password: '', hostname: '', port: '', pathname: '', search: '', hash: '', opaque: false};
  let rest;
  if (m && !(base && m[1].length === 1 && /^[a-zA-Z]$/.test(m[1]) && false)) {
    u.protocol = m[1].toLowerCase() + ':';
    rest = m[2];
    if (!(u.protocol in SPECIAL)) {
      if (rest.startsWith('//')) { rest = rest.slice(2); const e = rest.search(/[\/?#]/); const auth = e < 0 ? rest : rest.slice(0, e); rest = e < 0 ? '' : rest.slice(e); parseAuth(u, auth, false); }
      else if (!rest.startsWith('/')) { u.opaque = true; }
      splitTail(u, rest);
      if (!u.opaque) u.pathname = normPath(u.pathname.slice(1).split('/'));
      return u;
    }
    if (base && base.protocol === u.protocol && !/^[\/\\]/.test(rest)) { return relative(rest, base, u); }
    rest = rest.replace(/\\/g, '/');
    rest = rest.replace(/^\/*/, '');
    const e = rest.search(/[\/?#]/);
    const auth = e < 0 ? rest : rest.slice(0, e);
    rest = e < 0 ? '' : rest.slice(e);
    if (u.protocol !== 'file:' && !auth) throw new TypeError("Failed to construct 'URL': Invalid URL");
    parseAuth(u, auth, true);
    splitTail(u, rest);
    u.pathname = normPath(u.pathname.replace(/^\//, '').split('/'));
    return u;
  }
  if (!base) throw new TypeError("Failed to construct 'URL': Invalid URL");
  u.protocol = base.protocol;
  if (base.opaque) { if (s.startsWith('#')) { Object.assign(u, base, {hash: s}); return u; } throw new TypeError("Failed to construct 'URL': Invalid URL"); }
  return relative(s, base, u);
}
function relative(s, base, u) {
  const special = u.protocol in SPECIAL;
  if (special) s = s.replace(/\\/g, '/');
  if (s.startsWith('//')) {
    s = s.slice(2);
    const e = s.search(/[\/?#]/);
    const auth = e < 0 ? s : s.slice(0, e);
    parseAuth(u, auth, special);
    splitTail(u, e < 0 ? '' : s.slice(e));
    u.pathname = normPath(u.pathname.replace(/^\//, '').split('/'));
    return u;
  }
  u.username = base.username; u.password = base.password; u.hostname = base.hostname; u.port = base.port;
  if (s === '') { u.pathname = base.pathname; u.search = base.search; return u; }
  if (s[0] === '#') { u.pathname = base.pathname; u.search = base.search; u.hash = encFrag(s); return u; }
  if (s[0] === '?') { u.pathname = base.pathname; splitTail(u, s); return u; }
  splitTail(u, s);
  let p = u.pathname;
  if (!p.startsWith('/')) { const bp = base.pathname; p = bp.slice(0, bp.lastIndexOf('/') + 1) + p; }
  u.pathname = normPath(p.replace(/^\//, '').split('/'));
  return u;
}
const encFrag = h => h ? '#' + pctEnc(h.slice(1), FRAG_RE) : '';
function splitTail(u, rest) {
  const hi = rest.indexOf('#');
  if (hi >= 0) { u.hash = encFrag(rest.slice(hi)); rest = rest.slice(0, hi); }
  const qi = rest.indexOf('?');
  if (qi >= 0) { const q = rest.slice(qi + 1); u.search = q ? '?' + pctEnc(q, u.protocol in SPECIAL ? SQUERY_RE : QUERY_RE) : ''; rest = rest.slice(0, qi); }
  u.pathname = u.opaque ? rest.replace(/[\x00-\x1f\x7f-\uffff]/g, c => pctEnc(c, /./g)) : pctEnc(rest, PATH_RE);
}
function parseAuth(u, auth, special) {
  const at = auth.lastIndexOf('@');
  if (at >= 0) { const ui = auth.slice(0, at); auth = auth.slice(at + 1); const c = ui.indexOf(':'); u.username = pctEnc(c < 0 ? ui : ui.slice(0, c), USER_RE); u.password = c < 0 ? '' : pctEnc(ui.slice(c + 1), USER_RE); }
  let host = auth, port = '';
  const pm = /^(\[[^\]]*\]|[^:]*)(?::(\d*))?$/.exec(auth);
  if (pm) { host = pm[1]; port = pm[2] || ''; } else if (special) throw new TypeError("Failed to construct 'URL': Invalid URL");
  if (special) {
    host = decodeURIComponent(host).toLowerCase();
    if (/[\x00\t\n\r #\/:<>?@[\\\]^|%]/.test(host.replace(/^\[.*\]$/, '')) && !/^\[.*\]$/.test(host)) throw new TypeError("Failed to construct 'URL': Invalid URL");
    if (/^\d+$/.test(host)) { const n = +host; host = [n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255].join('.'); }
  }
  u.hostname = host;
  if (port !== '') { const n = parseInt(port, 10); if (n > 65535) throw new TypeError("Failed to construct 'URL': Invalid URL"); u.port = SPECIAL[u.protocol] === n ? '' : String(n); }
}
class URLSearchParams {
  constructor(init) {
    hide(this, '_l', []); hide(this, '_u', null);
    if (init == null) return;
    if (typeof init === 'object' && !(init instanceof String)) {
      if (init instanceof URLSearchParams) { this._l = init._l.map(x => x.slice()); return; }
      if (typeof init[Symbol.iterator] === 'function') { for (const p of init) { const a = [...p]; if (a.length !== 2) throw new TypeError("Failed to construct 'URLSearchParams': Sequence initializer must only contain pair elements"); this._l.push([String(a[0]), String(a[1])]); } return; }
      for (const k of Object.keys(init)) this._l.push([k, String(init[k])]);
      return;
    }
    this._parse(String(init));
  }
  _parse(s) {
    this._l = [];
    if (s.startsWith('?')) s = s.slice(1);
    for (const part of s.split('&')) {
      if (!part) continue;
      const i = part.indexOf('=');
      const k = i < 0 ? part : part.slice(0, i), v = i < 0 ? '' : part.slice(i + 1);
      this._l.push([dec(k), dec(v)]);
    }
  }
  _upd() { if (this._u) { const s = this.toString(); this._u._u.search = s ? '?' + s : ''; } }
  append(k, v) { this._l.push([String(k), String(v)]); this._upd(); }
  delete(k, v) { k = String(k); this._l = this._l.filter(x => x[0] !== k || (v !== undefined && x[1] !== String(v))); this._upd(); }
  get(k) { k = String(k); const x = this._l.find(x => x[0] === k); return x ? x[1] : null; }
  getAll(k) { k = String(k); return this._l.filter(x => x[0] === k).map(x => x[1]); }
  has(k, v) { k = String(k); return this._l.some(x => x[0] === k && (v === undefined || x[1] === String(v))); }
  set(k, v) { k = String(k); v = String(v); const i = this._l.findIndex(x => x[0] === k); if (i < 0) this._l.push([k, v]); else { this._l[i][1] = v; this._l = this._l.filter((x, j) => j <= i || x[0] !== k); } this._upd(); }
  sort() { this._l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); this._upd(); }
  forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
  keys() { return this._l.map(x => x[0])[Symbol.iterator](); } values() { return this._l.map(x => x[1])[Symbol.iterator](); }
  entries() { return this._l.map(x => [x[0], x[1]])[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); }
  get size() { return this._l.length; }
  toString() { return this._l.map(([k, v]) => enc(k) + '=' + enc(v)).join('&'); }
}
function dec(s) { try { return decodeURIComponent(s.replace(/\+/g, ' ')); } catch (e) { return s.replace(/\+/g, ' '); } }
function enc(s) { return encodeURIComponent(s).replace(/%20/g, '+').replace(/[!'()~]/g, c => '%' + c.charCodeAt(0).toString(16).toUpperCase()); }
class URL {
  constructor(u, base) {
    if (arguments.length < 1) throw new TypeError("Failed to construct 'URL': 1 argument required, but only 0 present.");
    let b = null;
    if (base !== undefined) b = base instanceof URL ? base._u : parseURL(String(base), null);
    hide(this, '_u', parseURL(u instanceof URL ? u.href : String(u), b));
    hide(this, '_sp', null);
  }
  static canParse(u, b) { try { new URL(u, b); return true; } catch (e) { return false; } }
  static parse(u, b) { try { return new URL(u, b); } catch (e) { return null; } }
  get href() {
    const u = this._u;
    if (u.opaque) return u.protocol + u.pathname + u.search + u.hash;
    const auth = u.username || u.password ? u.username + (u.password ? ':' + u.password : '') + '@' : '';
    const hasHost = u.protocol in SPECIAL || u.hostname || auth;
    return u.protocol + (hasHost ? '//' + auth + this.host : '') + u.pathname + u.search + u.hash;
  }
  set href(v) { this._u = parseURL(String(v), null); if (this._sp) this._sp._parse(this._u.search); }
  get origin() { const u = this._u; if (u.protocol === 'blob:') { try { return new URL(u.pathname).origin; } catch (e) { return 'null'; } } return u.protocol in SPECIAL && u.protocol !== 'file:' ? u.protocol + '//' + this.host : 'null'; }
  get protocol() { return this._u.protocol; } set protocol(v) { v = String(v).replace(/:.*$/, '').toLowerCase(); if (/^[a-z][a-z0-9+\-.]*$/.test(v) && ((v + ':') in SPECIAL) === (this._u.protocol in SPECIAL)) { this._u.protocol = v + ':'; if (SPECIAL[this._u.protocol] === +this._u.port) this._u.port = ''; } }
  get username() { return this._u.username; } set username(v) { this._u.username = pctEnc(String(v), USER_RE); }
  get password() { return this._u.password; } set password(v) { this._u.password = pctEnc(String(v), USER_RE); }
  get host() { return this._u.hostname + (this._u.port ? ':' + this._u.port : ''); } set host(v) { try { const t = parseURL(this._u.protocol + '//' + v, null); this._u.hostname = t.hostname; this._u.port = t.port; } catch (e) {} }
  get hostname() { return this._u.hostname; } set hostname(v) { this._u.hostname = String(v).toLowerCase(); }
  get port() { return this._u.port; } set port(v) { v = String(v); if (v === '') { this._u.port = ''; return; } const n = parseInt(v, 10); if (!isNaN(n) && n <= 65535) this._u.port = SPECIAL[this._u.protocol] === n ? '' : String(n); }
  get pathname() { return this._u.pathname; } set pathname(v) { if (this._u.opaque) return; v = String(v); this._u.pathname = normPath(pctEnc(v, PATH_RE).replace(/^\//, '').split('/')); }
  get search() { return this._u.search.length > 1 ? this._u.search : ''; } set search(v) { v = String(v).replace(/^\?/, ''); this._u.search = v ? '?' + pctEnc(v, SQUERY_RE) : ''; if (this._sp) this._sp._parse(this._u.search); }
  get searchParams() { if (!this._sp) { const p = new URLSearchParams(this._u.search); p._u = this; hide(this, '_sp', p); } return this._sp; }
  get hash() { return this._u.hash.length > 1 ? this._u.hash : ''; } set hash(v) { v = String(v).replace(/^#/, ''); this._u.hash = v ? '#' + pctEnc(v, FRAG_RE) : ''; }
  toString() { return this.href; } toJSON() { return this.href; }
  static createObjectURL(b) { const id = 'blob:' + (G.location ? G.location.origin : 'null') + '/' + G.crypto.randomUUID(); BLOBS.set(id, b); return id; }
  static revokeObjectURL(u) { BLOBS.delete(String(u)); }
}
const BLOBS = new Map();
G.URL = URL; G.URLSearchParams = URLSearchParams; G.webkitURL = URL;

/* ================= Location / History ================= */
let DOC_URL = 'about:blank';
class Location {
  get href() { return DOC_URL; } set href(v) { navigate(v); }
  get origin() { return new URL(DOC_URL).origin; }
  toString() { return DOC_URL; } valueOf() { return this; }
  assign(u) { navigate(u); } replace(u) { navigate(u, true); } reload() { NE.historyGo(0); }
  get ancestorOrigins() { return {length: 0, item() { return null; }, contains() { return false; }}; }
}
for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash'])
  Object.defineProperty(Location.prototype, k, {get() { try { return new URL(DOC_URL)[k]; } catch (e) { return ''; } },
    set(v) { const u = new URL(DOC_URL); u[k] = v; navigate(u.href); }, enumerable: true, configurable: true});
function navigate(u, replace) {
  const abs = new URL(String(u), G.document ? G.document.baseURI : DOC_URL).href;
  NE.navigate(abs, 'GET', null, null, !!replace);
}
const location = new Location();
let HSTATE = null;
const history = {
  get length() { return NE.historyLength(); },
  get state() { return HSTATE; },
  get scrollRestoration() { return 'auto'; }, set scrollRestoration(v) {},
  pushState(st, t, u) { this._ps(st, u, false); }, replaceState(st, t, u) { this._ps(st, u, true); },
  _ps(st, u, rep) {
    HSTATE = st === undefined ? null : structuredClone(st);
    if (u !== undefined && u !== null) {
      const abs = new URL(String(u), DOC_URL);
      if (abs.origin !== new URL(DOC_URL).origin) throw DOMEx("Failed to execute 'pushState' on 'History': A history state object with URL '" + abs.href + "' cannot be created in a document with origin '" + new URL(DOC_URL).origin + "'.", 'SecurityError');
      DOC_URL = abs.href; G.document._url = DOC_URL;
    }
    NE.pushState(DOC_URL, rep);
  },
  back() { NE.historyGo(-1); }, forward() { NE.historyGo(1); }, go(d) { NE.historyGo(d | 0); },
};
Object.defineProperty(G, 'location', {get() { return location; }, set(v) { location.href = v; }, configurable: true, enumerable: true});
G.history = history; G.Location = Location;
G.__ne_setURL = u => { DOC_URL = u; if (G.document) G.document._url = u; };

/* ================= timers ================= */
const TIMERS = new Map();
let TID = 1;
function addTimer(fn, ms, args, repeat) {
  const id = TID++;
  ms = Math.max(0, +ms || 0);
  TIMERS.set(id, {fn, ms, args, repeat});
  NE.setTimer(id, ms);
  return id;
}
G.__ne_timer = function (id) {
  const t = TIMERS.get(id);
  if (!t) return;
  if (t.repeat) NE.setTimer(id, Math.max(t.ms, 4)); else TIMERS.delete(id);
  try { if (typeof t.fn === 'function') t.fn.apply(G, t.args); else (0, eval)(String(t.fn)); } catch (e) { reportError(e); }
};
const setTimeout = (fn, ms, ...a) => addTimer(fn, ms, a, false);
const clearTimeout = id => { if (TIMERS.delete(+id)) NE.clearTimer(+id); };
C.timeout = setTimeout;
G.setTimeout = (fn, ms, ...a) => addTimer(fn, ms, a, false);
G.setInterval = (fn, ms, ...a) => addTimer(fn, ms, a, true);
G.clearTimeout = G.clearInterval = id => { if (TIMERS.delete(+id)) NE.clearTimer(+id); };
G.queueMicrotask = fn => { Promise.resolve().then(() => { try { fn(); } catch (e) { reportError(e); } }); };
let RAF = new Map(), RAFID = 1, RAF_T = 0;
G.requestAnimationFrame = fn => {
  const id = RAFID++;
  RAF.set(id, fn);
  if (!RAF_T) RAF_T = setTimeout(() => { RAF_T = 0; const l = RAF; RAF = new Map(); const ts = G.performance.now(); for (const f of l.values()) try { f(ts); } catch (e) { reportError(e); } }, 16);
  return id;
};
G.cancelAnimationFrame = id => { RAF.delete(id); };
G.webkitRequestAnimationFrame = G.requestAnimationFrame;
G.requestIdleCallback = (fn, o) => setTimeout(() => fn({didTimeout: false, timeRemaining: () => 50}), 1);
G.cancelIdleCallback = id => clearTimeout(id);
G.setImmediate = (fn, ...a) => setTimeout(fn, 0, ...a);
G.scheduler = {postTask(fn, o) { return new Promise((res, rej) => setTimeout(() => { try { res(fn()); } catch (e) { rej(e); } }, (o && o.delay) || 0)); }, yield() { return new Promise(r => setTimeout(r, 0)); }};

/* ================= console ================= */
const CONSOLE_BUF = [];
let EXEC_ID = 1;
/* console arguments get object handles only while a client has Runtime enabled, and at most a
 * bounded number of them (handles keep their objects alive) */
function remoteArg(v, live) { try { return G.__ne_remote(v, false, true, live ? 'console' : null); } catch (e) { return {type: 'string', value: String(v)}; } }
let CDBG = null;
function consoleCall(type, args) {
  if (CDBG === null) CDBG = !!NE.pageInfo().debug;
  if (CDBG && (type === 'error' || type === 'warning')) { try { NE.log('console.' + type + ': ' + args.map(a => a && a.stack ? String(a) + ' ' + a.stack : typeof a === 'string' ? a : (() => { try { return JSON.stringify(a); } catch (e) { return String(a); } })()).join(' ').slice(0, 2000)); } catch (e) {} }
  const live = NE.has('Runtime');
  const params = {type, args: args.map(a => remoteArg(a, live)), executionContextId: EXEC_ID, timestamp: Date.now(), stackTrace: {callFrames: []}};
  const s = JSON.stringify(params);
  CONSOLE_BUF.push(s);
  if (CONSOLE_BUF.length > 300) CONSOLE_BUF.shift();
  NE.emit('Runtime', 'Runtime.consoleAPICalled', s);
}
const counts = new Map(), timers = new Map();
const fmt = a => a.map(x => typeof x === 'string' ? x : (() => { try { return JSON.stringify(x); } catch (e) { return String(x); } })()).join(' ');
G.console = {
  log: (...a) => consoleCall('log', a), info: (...a) => consoleCall('info', a), warn: (...a) => consoleCall('warning', a), error: (...a) => consoleCall('error', a),
  debug: (...a) => consoleCall('debug', a), trace: (...a) => consoleCall('trace', a), dir: (...a) => consoleCall('dir', a), dirxml: (...a) => consoleCall('dirxml', a),
  table: (...a) => consoleCall('table', a), group: (...a) => consoleCall('startGroup', a), groupCollapsed: (...a) => consoleCall('startGroupCollapsed', a), groupEnd: () => consoleCall('endGroup', []),
  assert: (c, ...a) => { if (!c) consoleCall('assert', a.length ? a : ['Assertion failed']); },
  count: (l = 'default') => { const n = (counts.get(l) || 0) + 1; counts.set(l, n); consoleCall('count', [l + ': ' + n]); }, countReset: (l = 'default') => counts.delete(l),
  time: (l = 'default') => timers.set(l, G.performance.now()), timeEnd: (l = 'default') => { const t = timers.get(l); if (t !== undefined) { consoleCall('timeEnd', [l + ': ' + (G.performance.now() - t) + ' ms']); timers.delete(l); } },
  timeLog: (l = 'default', ...a) => { const t = timers.get(l); if (t !== undefined) consoleCall('log', [l + ': ' + (G.performance.now() - t) + ' ms', ...a]); },
  clear: () => consoleCall('clear', []), profile() {}, profileEnd() {}, timeStamp() {}, context() { return G.console; },
};
let DBG = null;
function reportError(e) {
  if (DBG === null) DBG = !!NE.pageInfo().debug;
  if (DBG) NE.log('error: ' + (e && e.stack ? String(e) + '\n' + e.stack : String(e)));
  const ev = new G.ErrorEvent('error', {cancelable: true, message: e && e.message ? (e.name || 'Error') + ': ' + e.message : String(e), error: e, filename: DOC_URL});
  let handled = false;
  try { handled = !dispatch(G, ev); } catch (x) {}
  if (handled) return;
  G.__ne_emitException(e, 'Uncaught');
}
G.reportError = reportError;
C.hooks.error = reportError;
G.__ne_reportError = reportError;
G.__ne_unhandled = function (reason) {
  const ev = new G.PromiseRejectionEvent('unhandledrejection', {cancelable: true, reason, promise: null});
  if (!dispatch(G, ev)) return;
  G.__ne_emitException(reason, 'Uncaught (in promise)');
};
G.__ne_consoleReplay = () => { for (const s of CONSOLE_BUF) NE.emit('Runtime', 'Runtime.consoleAPICalled', s); };
G.__ne_setExec = id => { EXEC_ID = id; };

/* ================= encoding, base64 ================= */
class TextEncoder {
  get encoding() { return 'utf-8'; }
  encode(s) { return new Uint8Array(NE.utf8Encode(s === undefined ? '' : String(s))); }
  encodeInto(s, u8) { const b = this.encode(s); const n = Math.min(b.length, u8.length); u8.set(b.subarray(0, n)); return {read: s.length, written: n}; }
}
class TextDecoder {
  constructor(label, o) { const l = String(label || 'utf-8').toLowerCase(); this._enc = l === 'utf8' || l === 'unicode-1-1-utf-8' ? 'utf-8' : l; this._fatal = !!(o && o.fatal); this._ignoreBOM = !!(o && o.ignoreBOM); this._pend = null; }
  get encoding() { return this._enc; } get fatal() { return this._fatal; } get ignoreBOM() { return this._ignoreBOM; }
  decode(b, o) {
    if (b === undefined) return '';
    let u8 = b instanceof ArrayBuffer ? new Uint8Array(b) : ArrayBuffer.isView(b) ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength) : new Uint8Array(0);
    if (this._enc === 'utf-16le' || this._enc === 'utf-16') { let s = ''; for (let i = 0; i + 1 < u8.length; i += 2) s += String.fromCharCode(u8[i] | u8[i + 1] << 8); return s; }
    if (this._enc === 'latin1' || this._enc === 'iso-8859-1' || this._enc === 'ascii' || this._enc === 'us-ascii' || this._enc === 'windows-1252') { let s = ''; for (let i = 0; i < u8.length; i++) s += String.fromCharCode(u8[i]); return s; }
    if (this._pend) { const m = new Uint8Array(this._pend.length + u8.length); m.set(this._pend); m.set(u8, this._pend.length); u8 = m; this._pend = null; }
    if (o && o.stream) {
      let cut = u8.length;
      for (let k = 1; k <= 3 && k <= u8.length; k++) { const c = u8[u8.length - k]; if ((c & 0xC0) === 0xC0) { const need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2; if (need > k) cut = u8.length - k; break; } if ((c & 0xC0) !== 0x80) break; }
      if (cut < u8.length) { this._pend = u8.slice(cut); u8 = u8.subarray(0, cut); }
    }
    const s = NE.utf8Decode(u8);
    if (this._fatal && s.includes('\ufffd') && !u8.includes(0xEF)) throw new TypeError("Failed to execute 'decode' on 'TextDecoder': The encoded data was not valid.");
    return s;
  }
}
G.TextEncoder = TextEncoder; G.TextDecoder = TextDecoder;
G.btoa = function (s) {
  s = String(s);
  const b = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) { const c = s.charCodeAt(i); if (c > 255) throw DOMEx("Failed to execute 'btoa' on 'Window': The string to be encoded contains characters outside of the Latin1 range.", 'InvalidCharacterError'); b[i] = c; }
  return NE.b64enc(b.buffer);
};
G.atob = function (s) {
  s = String(s).replace(/[\t\n\f\r ]/g, '');
  if (s.length % 4 === 1 || /[^A-Za-z0-9+\/=]/.test(s)) throw DOMEx("Failed to execute 'atob' on 'Window': The string to be decoded is not correctly encoded.", 'InvalidCharacterError');
  const b = NE.b64dec(s);
  if (!b) throw DOMEx("Failed to execute 'atob' on 'Window': The string to be decoded is not correctly encoded.", 'InvalidCharacterError');
  const u = new Uint8Array(b); let r = '';
  for (let i = 0; i < u.length; i += 8192) r += String.fromCharCode.apply(null, u.subarray(i, i + 8192));
  return r;
};

/* ================= crypto ================= */
const toBuf = d => d instanceof ArrayBuffer ? d : ArrayBuffer.isView(d) ? d.buffer.slice(d.byteOffset, d.byteOffset + d.byteLength) : new TextEncoder().encode(String(d)).buffer;
class CryptoKey { constructor(type, alg, usages, raw, ext) { this.type = type; this.algorithm = alg; this.usages = usages; this.extractable = !!ext; hide(this, '_raw', raw); } }
const u8 = d => new Uint8Array(toBuf(d));
const cat = (...a) => { let n = 0; for (const x of a) n += x.length; const o = new Uint8Array(n); let i = 0; for (const x of a) { o.set(x, i); i += x.length; } return o; };
const hashOf = h => String(typeof h === 'string' ? h : h && h.name || 'SHA-256').toUpperCase();
const hashLen = h => ({'SHA-1': 20, 'SHA-256': 32, 'SHA-384': 48, 'SHA-512': 64})[hashOf(h)] || 32;
const algName = a => { const n = String(typeof a === 'string' ? a : a && a.name).toUpperCase(); return ({'AES-GCM': 'AES-GCM', 'AES-CBC': 'AES-CBC', 'AES-CTR': 'AES-CTR', 'AES-KW': 'AES-KW', HMAC: 'HMAC', HKDF: 'HKDF', PBKDF2: 'PBKDF2'})[n] || n; };
const notSup = what => Promise.reject(DOMEx('slimium-native: crypto.subtle ' + what + ' is not supported', 'NotSupportedError'));
const b64u = b => NE.b64enc(b).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
const unb64u = s => NE.b64dec(String(s).replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((String(s).length + 3) % 4));
const hmac = (h, k, m) => new Uint8Array(NE.hmac(hashOf(h), k.buffer.slice(k.byteOffset, k.byteOffset + k.byteLength), m.buffer.slice(m.byteOffset, m.byteOffset + m.byteLength)));
function hkdf(h, ikm, salt, info, len) {
  const hl = hashLen(h);
  const prk = hmac(h, salt && salt.length ? salt : new Uint8Array(hl), ikm);
  const out = new Uint8Array(len);
  let t = new Uint8Array(0), o = 0;
  for (let i = 1; o < len; i++) { t = hmac(h, prk, cat(t, info, new Uint8Array([i]))); out.set(t.subarray(0, Math.min(t.length, len - o)), o); o += t.length; }
  return out;
}
function pbkdf2(h, pw, salt, iter, len) {
  const hl = hashLen(h), out = new Uint8Array(len);
  for (let blk = 1, o = 0; o < len; blk++) {
    let u = hmac(h, pw, cat(salt, new Uint8Array([blk >>> 24, (blk >>> 16) & 255, (blk >>> 8) & 255, blk & 255])));
    const t = u.slice();
    for (let i = 1; i < iter; i++) { u = hmac(h, pw, u); for (let k = 0; k < hl; k++) t[k] ^= u[k]; }
    out.set(t.subarray(0, Math.min(hl, len - o)), o); o += hl;
  }
  return out;
}
function mkKey(alg, raw, ext, usages) {
  const n = algName(alg);
  let a;
  if (n.startsWith('AES-')) { if (![16, 24, 32].includes(raw.length)) throw DOMEx('AES key data must be 128 or 256 bits', 'DataError'); a = {name: n, length: raw.length * 8}; }
  else if (n === 'HMAC') a = {name: n, hash: {name: hashOf(alg.hash)}, length: raw.length * 8};
  else if (n === 'HKDF' || n === 'PBKDF2') a = {name: n};
  else throw DOMEx('slimium-native: crypto.subtle key algorithm ' + n + ' is not supported', 'NotSupportedError');
  return new CryptoKey('secret', a, [...(usages || [])], raw.slice().buffer, ext);
}
function aesArgs(alg, key, data, enc) {
  const n = algName(alg);
  if (key.algorithm.name !== n) throw DOMEx('The requested operation is not valid for the provided key', 'InvalidAccessError');
  const mode = n === 'AES-GCM' ? 0 : n === 'AES-CBC' ? 1 : n === 'AES-CTR' ? 2 : -1;
  if (mode < 0) throw DOMEx('slimium-native: ' + n + ' encryption is not supported', 'NotSupportedError');
  const iv = toBuf(mode === 2 ? alg.counter : alg.iv);
  return NE.aes(mode, enc, key._raw, iv, toBuf(data), alg.additionalData ? toBuf(alg.additionalData) : null, mode === 0 ? (alg.tagLength || 128) / 8 : 0);
}
const subtle = {
  digest(alg, data) { const n = typeof alg === 'string' ? alg : alg.name; try { return Promise.resolve(NE.digest(n, toBuf(data))); } catch (e) { return Promise.reject(DOMEx('Algorithm: Unrecognized name ' + n, 'NotSupportedError')); } },
  async importKey(fmt, data, alg, ext, usages) {
    let raw;
    if (fmt === 'raw') raw = u8(data);
    else if (fmt === 'jwk' && data && data.kty === 'oct') raw = new Uint8Array(unb64u(data.k));
    else return notSup('importKey(' + fmt + ', ' + algName(alg) + ')');
    return mkKey(alg, raw, ext, usages);
  },
  async exportKey(fmt, key) {
    if (!key.extractable) throw DOMEx('key is not extractable', 'InvalidAccessError');
    if (fmt === 'raw') return key._raw.slice(0);
    if (fmt === 'jwk') return {kty: 'oct', k: b64u(key._raw), ext: true, key_ops: key.usages, alg: key.algorithm.name === 'HMAC' ? 'HS' + key.algorithm.hash.name.slice(4) : 'A' + key.algorithm.length + key.algorithm.name.slice(4)};
    return notSup('exportKey(' + fmt + ')');
  },
  async generateKey(alg, ext, usages) {
    const n = algName(alg);
    if (n.startsWith('AES-')) return mkKey(alg, new Uint8Array(NE.random((alg.length || 256) / 8)), ext, usages);
    if (n === 'HMAC') return mkKey(alg, new Uint8Array(NE.random(alg.length ? alg.length / 8 : (hashOf(alg.hash) === 'SHA-384' || hashOf(alg.hash) === 'SHA-512' ? 128 : 64))), ext, usages);
    return notSup('generateKey(' + n + ')');
  },
  async sign(alg, key, data) { if (algName(alg) !== 'HMAC') return notSup('sign(' + algName(alg) + ')'); return hmac(key.algorithm.hash, new Uint8Array(key._raw), u8(data)).buffer; },
  async verify(alg, key, sig, data) { const s = new Uint8Array(await this.sign(alg, key, data)); const g = u8(sig); return s.length === g.length && s.every((x, i) => x === g[i]); },
  async encrypt(alg, key, data) { try { return aesArgs(alg, key, data, true); } catch (e) { throw e instanceof DOMException ? e : DOMEx(String(e.message || e), 'OperationError'); } },
  async decrypt(alg, key, data) { try { return aesArgs(alg, key, data, false); } catch (e) { throw e instanceof DOMException ? e : DOMEx(String(e.message || e).replace(/^OperationError: /, ''), 'OperationError'); } },
  async deriveBits(alg, key, length) {
    const n = algName(alg), raw = new Uint8Array(key._raw), len = (length || 256) / 8;
    if (n === 'HKDF') return hkdf(alg.hash, raw, u8(alg.salt || new Uint8Array(0)), u8(alg.info || new Uint8Array(0)), len).buffer;
    if (n === 'PBKDF2') return pbkdf2(alg.hash, raw, u8(alg.salt), alg.iterations | 0, len).buffer;
    return notSup('deriveBits(' + n + ')');
  },
  async deriveKey(alg, key, dAlg, ext, usages) {
    const dn = algName(dAlg);
    const bits = dn === 'HMAC' ? (dAlg.length || hashLen(dAlg.hash) * 8) : (dAlg.length || 256);
    const raw = new Uint8Array(await this.deriveBits(alg, key, bits));
    return mkKey(dAlg, raw, ext, usages);
  },
  wrapKey() { return notSup('wrapKey'); }, unwrapKey() { return notSup('unwrapKey'); },
};
if (NE.pageInfo().debug) for (const m of Object.keys(subtle)) { const f = subtle[m]; subtle[m] = function (...a) { let r; try { r = f.apply(this, a); } catch (e) { NE.log('subtle.' + m + ' threw ' + e); throw e; } return Promise.resolve(r).then(v => v, e => { let d = ''; try { d = JSON.stringify(a.map(x => x && x.name ? x.name : x instanceof CryptoKey ? x.algorithm : typeof x === 'string' ? x : (x && x.byteLength !== undefined ? 'bytes' + x.byteLength : x))).slice(0, 300); } catch (_) {} NE.log('subtle.' + m + ' rejected ' + (e && e.name) + ': ' + (e && e.message) + ' args ' + d); throw e; }); }; }
G.crypto = {
  getRandomValues(a) {
    if (!ArrayBuffer.isView(a) || a instanceof Float32Array || a instanceof Float64Array) throw DOMEx("Failed to execute 'getRandomValues' on 'Crypto': The provided ArrayBufferView is of type 'Float32Array', which is not an integer array type.", 'TypeMismatchError');
    if (a.byteLength > 65536) throw DOMEx("Failed to execute 'getRandomValues' on 'Crypto': The ArrayBufferView's byte length (" + a.byteLength + ') exceeds the number of bytes of entropy available via this API (65536).', 'QuotaExceededError');
    new Uint8Array(a.buffer, a.byteOffset, a.byteLength).set(new Uint8Array(NE.random(a.byteLength)));
    return a;
  },
  randomUUID() { const b = new Uint8Array(NE.random(16)); b[6] = (b[6] & 15) | 64; b[8] = (b[8] & 63) | 128; const h = [...b].map(x => x.toString(16).padStart(2, '0')).join(''); return h.slice(0, 8) + '-' + h.slice(8, 12) + '-' + h.slice(12, 16) + '-' + h.slice(16, 20) + '-' + h.slice(20); },
  subtle,
};
G.Crypto = function Crypto() {}; G.CryptoKey = CryptoKey; G.SubtleCrypto = function SubtleCrypto() {};

/* ================= Blob / File / FormData ================= */
function bytesOf(parts) {
  const chunks = []; let n = 0;
  for (const p of parts || []) {
    let u;
    if (p instanceof Blob) u = p._b;
    else if (p instanceof ArrayBuffer) u = new Uint8Array(p);
    else if (ArrayBuffer.isView(p)) u = new Uint8Array(p.buffer, p.byteOffset, p.byteLength);
    else u = new Uint8Array(NE.utf8Encode(String(p)));
    chunks.push(u); n += u.length;
  }
  const out = new Uint8Array(n); let o = 0;
  for (const c of chunks) { out.set(c, o); o += c.length; }
  return out;
}
class Blob {
  constructor(parts, o) { hide(this, '_b', bytesOf(parts)); hide(this, '_t', o && o.type ? String(o.type).toLowerCase() : ''); }
  get size() { return this._b.length; } get type() { return this._t; }
  slice(a, b, t) { const s = new Blob([]); s._b = this._b.slice(a, b); s._t = t || ''; return s; }
  text() { return Promise.resolve(NE.utf8Decode(this._b)); }
  arrayBuffer() { return Promise.resolve(this._b.slice().buffer); }
  bytes() { return Promise.resolve(this._b.slice()); }
  stream() { const b = this._b; return new ReadableStream({start(c) { c.enqueue(b.slice()); c.close(); }}); }
}
class File extends Blob {
  constructor(parts, name, o) { super(parts, o); hide(this, '_n', String(name)); hide(this, '_lm', o && o.lastModified || Date.now()); }
  get name() { return this._n; } get lastModified() { return this._lm; } get webkitRelativePath() { return ''; }
}
G.Blob = Blob; G.File = File;
G.__ne_mkFileList = a => { const l = [...a]; l.item = i => l[i] || null; return l; };
G.FileList = function FileList() {};
class FileReader extends EventTarget {
  constructor() { super(); this.readyState = 0; this.result = null; this.error = null; }
  _go(b, kind) {
    this.readyState = 1;
    setTimeout(() => {
      const u = b._b;
      this.result = kind === 'text' ? NE.utf8Decode(u) : kind === 'buf' ? u.slice().buffer : kind === 'bin' ? String.fromCharCode.apply(null, Array.from(u)) : 'data:' + (b.type || 'application/octet-stream') + ';base64,' + NE.b64enc(u.slice().buffer);
      this.readyState = 2;
      fire(this, 'load', {}, G.ProgressEvent); fire(this, 'loadend', {}, G.ProgressEvent);
    }, 0);
  }
  readAsText(b) { this._go(b, 'text'); } readAsArrayBuffer(b) { this._go(b, 'buf'); } readAsDataURL(b) { this._go(b, 'url'); } readAsBinaryString(b) { this._go(b, 'bin'); }
  abort() { this.readyState = 2; }
}
defineOn(FileReader.prototype, ['load', 'loadend', 'loadstart', 'error', 'abort', 'progress']);
G.FileReader = FileReader;
class FormData {
  constructor(form, submitter) { hide(this, '_l', []); if (form) for (const [k, v] of G.__ne_forms.entries(form, submitter)) this._l.push([k, v]); }
  append(k, v, fn) { this._l.push([String(k), v instanceof Blob ? (v instanceof File && fn === undefined ? v : new File([v], fn === undefined ? 'blob' : fn, {type: v.type})) : String(v)]); }
  delete(k) { this._l = this._l.filter(x => x[0] !== String(k)); }
  get(k) { const x = this._l.find(x => x[0] === String(k)); return x ? x[1] : null; }
  getAll(k) { return this._l.filter(x => x[0] === String(k)).map(x => x[1]); }
  has(k) { return this._l.some(x => x[0] === String(k)); }
  set(k, v, fn) { const i = this._l.findIndex(x => x[0] === String(k)); this.delete(k); this.append(k, v, fn); if (i >= 0) { const last = this._l.pop(); this._l.splice(i, 0, last); } }
  forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
  keys() { return this._l.map(x => x[0])[Symbol.iterator](); } values() { return this._l.map(x => x[1])[Symbol.iterator](); }
  entries() { return this._l.map(x => [x[0], x[1]])[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); }
}
G.FormData = FormData;

/* ================= streams (minimal) ================= */
class ReadableStream {
  constructor(src, strategy) {
    hide(this, '_q', []); hide(this, '_closed', false); hide(this, '_err', null); hide(this, '_waiters', []); hide(this, '_locked', false); hide(this, '_src', src || {});
    const self = this;
    this._ctl = {enqueue(c) { self._q.push(c); self._wake(); }, close() { self._closed = true; self._wake(); }, error(e) { self._err = e || new TypeError('errored'); self._wake(); }, get desiredSize() { return 1; }};
    try { const r = this._src.start && this._src.start(this._ctl); if (r && r.then) r.catch(e => this._ctl.error(e)); } catch (e) { this._err = e; }
  }
  _wake() { const w = this._waiters; this._waiters = []; for (const f of w) f(); }
  get locked() { return this._locked; }
  _pull() { if (this._src.pull && !this._q.length && !this._closed && !this._err) { try { const r = this._src.pull(this._ctl); if (r && r.then) r.catch(e => this._ctl.error(e)); } catch (e) { this._ctl.error(e); } } }
  getReader() {
    if (this._locked) throw new TypeError('ReadableStream is locked');
    this._locked = true;
    const s = this;
    return {
      read() {
        return new Promise((res, rej) => {
          const step = () => {
            if (s._q.length) return res({value: s._q.shift(), done: false});
            if (s._err) return rej(s._err);
            if (s._closed) return res({value: undefined, done: true});
            s._waiters.push(step); s._pull();
          };
          step();
        });
      },
      releaseLock() { s._locked = false; }, cancel() { s._closed = true; s._q = []; s._wake(); return Promise.resolve(); },
      get closed() { return new Promise(r => { const c = () => s._closed ? r() : s._waiters.push(c); c(); }); },
    };
  }
  cancel() { this._closed = true; this._q = []; this._wake(); return Promise.resolve(); }
  async *[Symbol.asyncIterator]() { const r = this.getReader(); for (;;) { const {value, done} = await r.read(); if (done) return; yield value; } }
  values() { return this[Symbol.asyncIterator](); }
  tee() { const parts = []; const r = this.getReader(); const mk = () => new ReadableStream({start(c) { parts.push(c); }}); const a = mk(), b = mk(); (async () => { for (;;) { const {value, done} = await r.read(); if (done) { for (const c of parts) c.close(); return; } for (const c of parts) c.enqueue(value); } })(); return [a, b]; }
  pipeThrough(t) { this.pipeTo(t.writable); return t.readable; }
  async pipeTo(w) { const r = this.getReader(); const wr = w.getWriter(); for (;;) { const {value, done} = await r.read(); if (done) { await wr.close(); return; } await wr.write(value); } }
}
class WritableStream {
  constructor(sink) { this._sink = sink || {}; this._locked = false; if (this._sink.start) this._sink.start({error() {}}); }
  get locked() { return this._locked; }
  getWriter() { const s = this._sink; this._locked = true; return {write: c => Promise.resolve(s.write && s.write(c, {error() {}})), close: () => Promise.resolve(s.close && s.close()), abort: r => Promise.resolve(s.abort && s.abort(r)), releaseLock: () => { this._locked = false; }, get ready() { return Promise.resolve(); }, get closed() { return Promise.resolve(); }, get desiredSize() { return 1; }}; }
  close() { return Promise.resolve(this._sink.close && this._sink.close()); }
  abort(r) { return Promise.resolve(this._sink.abort && this._sink.abort(r)); }
}
class TransformStream {
  constructor(t) {
    t = t || {};
    let ctl;
    this.readable = new ReadableStream({start(c) { ctl = c; }});
    const tc = {enqueue: c => ctl.enqueue(c), error: e => ctl.error(e), terminate: () => ctl.close()};
    this.writable = new WritableStream({write: c => t.transform ? t.transform(c, tc) : ctl.enqueue(c), close: () => { if (t.flush) t.flush(tc); ctl.close(); }});
  }
}
G.ReadableStream = ReadableStream; G.WritableStream = WritableStream; G.TransformStream = TransformStream;
G.TextDecoderStream = class extends TransformStream { constructor(l) { const d = new TextDecoder(l); super({transform(c, ctl) { ctl.enqueue(d.decode(c, {stream: true})); }}); } };
G.TextEncoderStream = class extends TransformStream { constructor() { const e = new TextEncoder(); super({transform(c, ctl) { ctl.enqueue(e.encode(c)); }}); } };
G.ByteLengthQueuingStrategy = class { constructor(o) { this.highWaterMark = o.highWaterMark; } size(c) { return c.byteLength; } };
G.CountQueuingStrategy = class { constructor(o) { this.highWaterMark = o.highWaterMark; } size() { return 1; } };
G.CompressionStream = class { constructor() { throw new TypeError('slimium-native: CompressionStream is not supported'); } };
G.DecompressionStream = G.CompressionStream;

/* ================= AbortController ================= */
class AbortSignal extends EventTarget {
  constructor() { super(); hide(this, '_ab', false); hide(this, '_r', undefined); }
  get aborted() { return this._ab; } get reason() { return this._r; }
  throwIfAborted() { if (this._ab) throw this._r; }
  _abort(r) { if (this._ab) return; this._ab = true; this._r = r === undefined ? DOMEx('signal is aborted without reason', 'AbortError') : r; fire(this, 'abort'); }
  static abort(r) { const s = new AbortSignal(); s._abort(r); return s; }
  static timeout(ms) { const s = new AbortSignal(); setTimeout(() => s._abort(DOMEx('signal timed out', 'TimeoutError')), ms); return s; }
  static any(list) { const s = new AbortSignal(); for (const x of list) { if (x.aborted) { s._abort(x.reason); break; } x.addEventListener('abort', () => s._abort(x.reason)); } return s; }
}
defineOn(AbortSignal.prototype, ['abort']);
class AbortController { constructor() { hide(this, '_s', new AbortSignal()); } get signal() { return this._s; } abort(r) { this._s._abort(r); } }
G.AbortSignal = AbortSignal; G.AbortController = AbortController;

/* ================= fetch ================= */
class Headers {
  constructor(init) {
    hide(this, '_l', []);
    if (!init) return;
    if (init instanceof Headers) { this._l = init._l.map(x => x.slice()); return; }
    if (typeof init[Symbol.iterator] === 'function') { for (const [k, v] of init) this.append(k, v); return; }
    for (const k of Object.keys(init)) this.append(k, init[k]);
  }
  append(k, v) { this._l.push([String(k).toLowerCase(), String(v).trim()]); }
  delete(k) { k = String(k).toLowerCase(); this._l = this._l.filter(x => x[0] !== k); }
  get(k) { k = String(k).toLowerCase(); const v = this._l.filter(x => x[0] === k).map(x => x[1]); return v.length ? v.join(k === 'set-cookie' ? '\n' : ', ') : null; }
  getSetCookie() { return this._l.filter(x => x[0] === 'set-cookie').map(x => x[1]); }
  has(k) { k = String(k).toLowerCase(); return this._l.some(x => x[0] === k); }
  set(k, v) { this.delete(k); this.append(k, v); }
  forEach(f, t) { for (const [k, v] of this.entries()) f.call(t, v, k, this); }
  *entries() { const ks = [...new Set(this._l.map(x => x[0]))].sort(); for (const k of ks) yield [k, this.get(k)]; }
  keys() { return [...this.entries()].map(x => x[0])[Symbol.iterator](); } values() { return [...this.entries()].map(x => x[1])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
}
G.Headers = Headers;
function bodyInit(b, headers) {
  if (b === undefined || b === null) return null;
  if (typeof b === 'string') { if (headers && !headers.has('content-type')) headers.set('content-type', 'text/plain;charset=UTF-8'); return b; }
  if (b instanceof URLSearchParams) { if (headers && !headers.has('content-type')) headers.set('content-type', 'application/x-www-form-urlencoded;charset=UTF-8'); return b.toString(); }
  if (b instanceof FormData) {
    const bd = '----SlimiumNativeFormBoundary' + G.crypto.randomUUID().replace(/-/g, '').slice(0, 16);
    const parts = [];
    for (const [k, v] of b) {
      if (v instanceof File) parts.push('--' + bd + '\r\nContent-Disposition: form-data; name="' + k + '"; filename="' + v.name + '"\r\nContent-Type: ' + (v.type || 'application/octet-stream') + '\r\n\r\n', v, '\r\n');
      else parts.push('--' + bd + '\r\nContent-Disposition: form-data; name="' + k + '"\r\n\r\n' + v + '\r\n');
    }
    parts.push('--' + bd + '--\r\n');
    if (headers) headers.set('content-type', 'multipart/form-data; boundary=' + bd);
    return bytesOf(parts).buffer;
  }
  if (b instanceof Blob) { if (headers && !headers.has('content-type') && b.type) headers.set('content-type', b.type); return b._b.slice().buffer; }
  if (b instanceof ArrayBuffer) return b.slice(0);
  if (ArrayBuffer.isView(b)) return b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength);
  if (b instanceof ReadableStream) return b;
  const s = String(b);
  if (headers && !headers.has('content-type')) headers.set('content-type', 'text/plain;charset=UTF-8');
  return s;
}
const bodyMixin = {
  _bytes() {
    if (this._used) return Promise.reject(new TypeError("Failed to execute 'text' on 'Response': body stream already read"));
    hide(this, '_used', true);
    const b = this._body;
    if (b === null || b === undefined) return Promise.resolve(new Uint8Array(0));
    if (typeof b === 'string') return Promise.resolve(new Uint8Array(NE.utf8Encode(b)));
    if (b instanceof ArrayBuffer) return Promise.resolve(new Uint8Array(b));
    if (b instanceof ReadableStream) return (async () => { const ch = []; for await (const c of b) ch.push(typeof c === 'string' ? new TextEncoder().encode(c) : new Uint8Array(c.buffer || c)); return bytesOf(ch); })();
    return Promise.resolve(new Uint8Array(0));
  },
  get bodyUsed() { return !!this._used; },
  get body() {
    if (this._body === null || this._body === undefined) return null;
    if (this._body instanceof ReadableStream) return this._body;
    const self = this;
    const s = new ReadableStream({start(c) { self._bytes().then(u => { c.enqueue(u); c.close(); }, e => c.error(e)); }});
    hide(this, '_body', s);
    return s;
  },
  text() { return this._bytes().then(u => NE.utf8Decode(u)); },
  json() { return this.text().then(t => JSON.parse(t)); },
  arrayBuffer() { return this._bytes().then(u => u.buffer.byteLength === u.byteLength ? u.buffer : u.slice().buffer); },
  bytes() { return this._bytes(); },
  blob() { return this._bytes().then(u => { const b = new Blob([]); b._b = u; b._t = (this.headers.get('content-type') || '').toLowerCase(); return b; }); },
  formData() { return this.text().then(t => { const f = new FormData(); for (const [k, v] of new URLSearchParams(t)) f.append(k, v); return f; }); },
};
class Request {
  constructor(input, init) {
    init = init || {};
    const src = input instanceof Request ? input : null;
    hide(this, '_url', src ? src.url : new URL(String(input), G.document ? G.document.baseURI : DOC_URL).href);
    hide(this, '_m', String(init.method || (src ? src.method : 'GET')).toUpperCase());
    hide(this, '_h', new Headers(init.headers || (src ? src.headers : undefined)));
    hide(this, '_body', init.body !== undefined ? bodyInit(init.body, this._h) : src ? src._body : null);
    hide(this, '_cred', init.credentials || (src ? src.credentials : 'same-origin'));
    hide(this, '_redir', init.redirect || (src ? src.redirect : 'follow'));
    hide(this, '_sig', init.signal || (src ? src.signal : null) || new AbortSignal());
    hide(this, '_mode', init.mode || (src ? src.mode : 'cors'));
    hide(this, '_cache', init.cache || 'default');
    hide(this, '_ref', init.referrer === undefined ? 'about:client' : init.referrer);
    hide(this, '_ka', !!init.keepalive);
    hide(this, '_int', init.integrity || '');
  }
  get url() { return this._url; } get method() { return this._m; } get headers() { return this._h; } get credentials() { return this._cred; } get redirect() { return this._redir; }
  get signal() { return this._sig; } get mode() { return this._mode; } get cache() { return this._cache; } get referrer() { return this._ref; } get keepalive() { return this._ka; } get integrity() { return this._int; }
  get destination() { return ''; } get referrerPolicy() { return ''; } get priority() { return 'auto'; } get duplex() { return 'half'; }
  clone() { return new Request(this); }
}
C.mixin(Request, bodyMixin);
class Response {
  constructor(body, init) {
    init = init || {};
    hide(this, '_h', new Headers(init.headers));
    hide(this, '_body', bodyInit(body, this._h));
    hide(this, '_st', init.status === undefined ? 200 : init.status | 0);
    hide(this, '_stt', init.statusText === undefined ? '' : String(init.statusText));
    hide(this, '_url', ''); hide(this, '_type', 'default'); hide(this, '_redir', false);
  }
  get status() { return this._st; } get ok() { return this._st >= 200 && this._st < 300; } get statusText() { return this._stt; } get headers() { return this._h; }
  get url() { return this._url; } get type() { return this._type; } get redirected() { return this._redir; }
  clone() { if (this._used) throw new TypeError('Response body is already used'); const r = new Response(null, {status: this._st, statusText: this._stt, headers: this._h}); r._body = this._body; r._url = this._url; r._type = this._type; return r; }
  static error() { const r = new Response(null, {status: 0}); r._type = 'error'; return r; }
  static redirect(u, s) { return new Response(null, {status: s || 302, headers: {location: new URL(u, DOC_URL).href}}); }
  static json(d, i) { const r = new Response(JSON.stringify(d), i); r._h.set('content-type', 'application/json'); return r; }
}
C.mixin(Response, bodyMixin);
G.Request = Request; G.Response = Response;
const FETCHES = new Map();
let FID = 1;
function hdrLines(h) { let s = ''; for (const [k, v] of h._l) if (!/^(host|content-length|connection|cookie|user-agent|accept-encoding)$/i.test(k)) s += k + ': ' + v.replace(/[\r\n]/g, ' ') + '\r\n'; return s; }
function parseHeaders(raw) { const h = new Headers(); for (const l of raw.split('\n')) { const i = l.indexOf(':'); if (i > 0) h.append(l.slice(0, i).trim(), l.slice(i + 1).trim()); } return h; }
G.__ne_fetchDone = function (id, status, statusText, url, headers, body, err) {
  const f = FETCHES.get(id);
  if (!f) return;
  FETCHES.delete(id);
  f(status, statusText, url, headers, body, err);
};
function rawFetch(method, url, headersStr, body, opts, cb) {
  const id = FID++;
  FETCHES.set(id, cb);
  NE.fetch(id, method, url, headersStr, body, opts);
  return id;
}
G.__ne_rawFetch = rawFetch;
G.fetch = function (input, init) {
  let req;
  try { req = new Request(input, init); } catch (e) { return Promise.reject(e); }
  return new Promise(async (resolve, reject) => {
    if (req.signal.aborted) { reject(req.signal.reason); return; }
    const u = req.url;
    if (u.startsWith('blob:')) { const b = BLOBS.get(u); if (!b) { reject(new TypeError('Failed to fetch')); return; } const r = new Response(b); r._url = u; resolve(r); return; }
    if (u.startsWith('data:')) { /* handled natively */ }
    let body = req._body;
    if (body instanceof ReadableStream) body = (await req._bytes()).buffer;
    let done = false;
    const sameOrigin = (() => { try { return new URL(u).origin === location.origin; } catch (e) { return false; } })();
    const cred = req.credentials === 'include' || (req.credentials === 'same-origin' && sameOrigin);
    const id = rawFetch(req.method, u, hdrLines(req.headers), body, {credentials: cred, manual: req.redirect !== 'follow', rtype: 'Fetch'}, (status, st, url, headers, buf, err) => {
      done = true;
      if (err) { reject(new TypeError('Failed to fetch')); return; }
      if (req.redirect === 'error' && status >= 300 && status < 400) { reject(new TypeError('Failed to fetch')); return; }
      const r = new Response(null, {status: status === 0 ? 200 : status, statusText: st});
      r._h = parseHeaders(headers);
      r._body = buf;
      r._url = url; r._redir = url !== u; r._type = sameOrigin ? 'basic' : 'cors';
      if (req.redirect === 'manual' && status >= 300 && status < 400) { r._type = 'opaqueredirect'; r._st = 0; }
      resolve(r);
    });
    req.signal.addEventListener('abort', () => { if (!done) { NE.abortFetch(id); FETCHES.delete(id); reject(req.signal.reason); } });
  });
};
G.navigator_sendBeacon = (u, d) => { G.fetch(u, {method: 'POST', body: d, keepalive: true}).catch(() => {}); return true; };

/* ================= XMLHttpRequest ================= */
class XMLHttpRequestEventTarget extends EventTarget {}
defineOn(XMLHttpRequestEventTarget.prototype, ['loadstart', 'progress', 'abort', 'error', 'load', 'timeout', 'loadend']);
class XMLHttpRequest extends XMLHttpRequestEventTarget {
  constructor() {
    super();
    Object.assign(this, {readyState: 0, status: 0, statusText: '', responseURL: '', responseType: '', timeout: 0, withCredentials: false});
    hide(this, '_h', new Headers()); hide(this, '_rh', new Headers()); hide(this, '_buf', null); hide(this, '_id', 0); hide(this, '_send', false); hide(this, '_up', new XMLHttpRequestEventTarget());
  }
  get upload() { return this._up; }
  open(m, u, async, user, pw) {
    this._m = String(m).toUpperCase(); this._u = new URL(String(u), G.document ? G.document.baseURI : DOC_URL).href;
    this._async = async === undefined ? true : !!async;
    this._h = new Headers(); this._rh = new Headers(); this._buf = null; this._send = false;
    this.status = 0; this.statusText = ''; this.responseURL = '';
    this._state(1);
  }
  _state(s) { this.readyState = s; fire(this, 'readystatechange'); }
  setRequestHeader(k, v) { if (this.readyState !== 1 || this._send) throw DOMEx("Failed to execute 'setRequestHeader' on 'XMLHttpRequest': The object's state must be OPENED.", 'InvalidStateError'); this._h.append(k, v); }
  overrideMimeType(m) { this._mime = m; }
  getResponseHeader(k) { return this.readyState >= 2 ? this._rh.get(k) : null; }
  getAllResponseHeaders() { if (this.readyState < 2) return ''; let s = ''; for (const [k, v] of this._rh) if (k !== 'set-cookie') s += k + ': ' + v + '\r\n'; return s; }
  send(body) {
    if (this.readyState !== 1 || this._send) throw DOMEx("Failed to execute 'send' on 'XMLHttpRequest': The object's state must be OPENED.", 'InvalidStateError');
    this._send = true;
    let b = this._m === 'GET' || this._m === 'HEAD' ? null : G.Document && body instanceof G.Document ? body.documentElement.outerHTML : bodyInit(body, this._h);
    if (b instanceof ReadableStream) b = null;
    const finish = (status, st, url, headers, buf, err) => {
      if (this.readyState === 0 || this._aborted) return;
      if (err) { this._state(4); fire(this, 'error', {}, G.ProgressEvent); fire(this, 'loadend', {}, G.ProgressEvent); return; }
      this.status = status; this.statusText = st; this.responseURL = url;
      this._rh = parseHeaders(headers);
      this._buf = new Uint8Array(buf);
      this._state(2); this._state(3);
      fire(this, 'progress', {lengthComputable: true, loaded: this._buf.length, total: this._buf.length}, G.ProgressEvent);
      this._state(4);
      fire(this, 'load', {lengthComputable: true, loaded: this._buf.length, total: this._buf.length}, G.ProgressEvent);
      fire(this, 'loadend', {lengthComputable: true, loaded: this._buf.length, total: this._buf.length}, G.ProgressEvent);
    };
    if (!this._async) {
      try {
        const r = NE.fetchSync(this._m, this._u, hdrLines(this._h), b);
        this.status = r[0]; this.statusText = r[1]; this.responseURL = r[2]; this._rh = parseHeaders(r[3]); this._buf = new Uint8Array(r[4]); this.readyState = 4;
      } catch (e) { this.readyState = 4; throw DOMEx("Failed to execute 'send' on 'XMLHttpRequest': Failed to load '" + this._u + "'.", 'NetworkError'); }
      fire(this, 'readystatechange'); fire(this, 'load', {}, G.ProgressEvent); fire(this, 'loadend', {}, G.ProgressEvent);
      return;
    }
    fire(this, 'loadstart', {}, G.ProgressEvent);
    if (this._u.startsWith('blob:')) { const bl = BLOBS.get(this._u); setTimeout(() => bl ? finish(200, 'OK', this._u, 'content-type: ' + bl.type, bl._b.slice().buffer, null) : finish(0, '', '', '', null, 'blob'), 0); return; }
    let sameOrigin = false; try { sameOrigin = new URL(this._u).origin === location.origin; } catch (e) {}
    this._id = rawFetch(this._m, this._u, hdrLines(this._h), b, {credentials: sameOrigin || this.withCredentials, rtype: 'XHR'}, finish);
    if (this.timeout > 0) setTimeout(() => { if (this.readyState !== 4 && this._send) { NE.abortFetch(this._id); FETCHES.delete(this._id); this._state(4); fire(this, 'timeout', {}, G.ProgressEvent); fire(this, 'loadend', {}, G.ProgressEvent); } }, this.timeout);
  }
  abort() { if (this._id) { NE.abortFetch(this._id); FETCHES.delete(this._id); } this._aborted = true; if (this.readyState > 0 && this.readyState < 4 && this._send) { this._state(4); fire(this, 'abort', {}, G.ProgressEvent); fire(this, 'loadend', {}, G.ProgressEvent); } this.readyState = 0; }
  get responseText() { if (this.responseType !== '' && this.responseType !== 'text') throw DOMEx("Failed to read the 'responseText' property from 'XMLHttpRequest': The value is only accessible if the object's 'responseType' is '' or 'text' (was '" + this.responseType + "').", 'InvalidStateError'); return this._buf ? (this._txt !== undefined ? this._txt : (this._txt = NE.utf8Decode(this._buf))) : ''; }
  get response() {
    if (this.readyState < 3 && this.responseType !== '' && this.responseType !== 'text') return null;
    const t = this.responseType;
    if (t === '' || t === 'text') return this.responseText;
    if (!this._buf) return null;
    if (t === 'json') { try { return JSON.parse(NE.utf8Decode(this._buf)); } catch (e) { return null; } }
    if (t === 'arraybuffer') return this._buf.slice().buffer;
    if (t === 'blob') { const b = new Blob([]); b._b = this._buf; b._t = this._rh.get('content-type') || ''; return b; }
    if (t === 'document') return new G.DOMParser().parseFromString(NE.utf8Decode(this._buf), 'text/html');
    return null;
  }
  get responseXML() { return this.responseType === 'document' ? this.response : null; }
}
defineOn(XMLHttpRequest.prototype, ['readystatechange']);
Object.assign(XMLHttpRequest, {UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4});
G.XMLHttpRequest = XMLHttpRequest; G.XMLHttpRequestEventTarget = XMLHttpRequestEventTarget; G.XMLHttpRequestUpload = XMLHttpRequestEventTarget;

/* ================= WebSocket ================= */
const SOCKS = new Map();
class WebSocket extends EventTarget {
  constructor(url, protocols) {
    super();
    let u;
    try { u = new URL(String(url), DOC_URL); } catch (e) { throw DOMEx("Failed to construct 'WebSocket': The URL '" + url + "' is invalid.", 'SyntaxError'); }
    if (u.protocol === 'http:') u.protocol = 'ws:'; else if (u.protocol === 'https:') u.protocol = 'wss:';
    if (u.protocol !== 'ws:' && u.protocol !== 'wss:') throw DOMEx("Failed to construct 'WebSocket': The URL's scheme must be either 'http', 'https', 'ws', or 'wss'. '" + u.protocol + "' is not allowed.", 'SyntaxError');
    if (u.hash) throw DOMEx("Failed to construct 'WebSocket': The URL contains a fragment identifier ('" + u.hash + "'). Fragment identifiers are not allowed in WebSocket URLs.", 'SyntaxError');
    hide(this, '_url', u.href); hide(this, '_rs', 0); hide(this, '_proto', ''); hide(this, '_bt', 'blob'); hide(this, '_ext', '');
    const pr = protocols === undefined ? [] : Array.isArray(protocols) ? protocols : [protocols];
    const id = NE.wsOpen(u.href, pr.join(', '));
    hide(this, '_id', id);
    if (id < 0) { setTimeout(() => { this._rs = 3; fire(this, 'error'); fire(this, 'close', {code: 1006, reason: '', wasClean: false}, G.CloseEvent); }, 0); return; }
    SOCKS.set(id, this);
    NE.emit('Network', 'Network.webSocketCreated', JSON.stringify({requestId: 'ws.' + id, url: u.href}));
  }
  get url() { return this._url; } get readyState() { return this._rs; } get protocol() { return this._proto; } get extensions() { return this._ext; } get bufferedAmount() { return 0; }
  get binaryType() { return this._bt; } set binaryType(v) { if (v === 'blob' || v === 'arraybuffer') this._bt = v; }
  send(d) {
    if (this._rs === 0) throw DOMEx("Failed to execute 'send' on 'WebSocket': Still in CONNECTING state.", 'InvalidStateError');
    if (this._rs !== 1) return;
    if (typeof d === 'string') NE.wsSend(this._id, d);
    else if (d instanceof Blob) NE.wsSend(this._id, d._b.slice().buffer);
    else if (d instanceof ArrayBuffer) NE.wsSend(this._id, d);
    else if (ArrayBuffer.isView(d)) NE.wsSend(this._id, d.buffer.slice(d.byteOffset, d.byteOffset + d.byteLength));
    else NE.wsSend(this._id, String(d));
  }
  close(code, reason) {
    if (code !== undefined && code !== 1000 && (code < 3000 || code > 4999)) throw DOMEx("Failed to execute 'close' on 'WebSocket': The code must be either 1000, or between 3000 and 4999. " + code + ' is neither.', 'InvalidAccessError');
    if (this._rs >= 2) return;
    this._rs = 2;
    NE.wsClose(this._id, code || 1000, reason || '');
  }
}
Object.assign(WebSocket, {CONNECTING: 0, OPEN: 1, CLOSING: 2, CLOSED: 3});
Object.assign(WebSocket.prototype, {CONNECTING: 0, OPEN: 1, CLOSING: 2, CLOSED: 3});
defineOn(WebSocket.prototype, ['open', 'message', 'close', 'error']);
G.WebSocket = WebSocket;
G.__ne_ws = function (id, kind, data, bin, code) {
  const s = SOCKS.get(id);
  if (!s) return;
  if (kind === 1) { s._rs = 1; s._proto = data; fire(s, 'open'); }
  else if (kind === 2) {
    let d = data;
    if (bin && s._bt === 'blob') { const b = new Blob([]); b._b = new Uint8Array(data); d = b; }
    fire(s, 'message', {data: d, origin: new URL(s._url).origin}, G.MessageEvent);
  } else if (kind === 4) { fire(s, 'error'); }
  else if (kind === 3) { SOCKS.delete(id); s._rs = 3; fire(s, 'close', {code: code || 1006, reason: code === 1006 ? '' : data, wasClean: code !== 1006}, G.CloseEvent); NE.emit('Network', 'Network.webSocketClosed', JSON.stringify({requestId: 'ws.' + id, timestamp: Date.now() / 1000})); }
};
G.EventSource = class EventSource extends EventTarget {
  constructor(url) { super(); this.url = new URL(url, DOC_URL).href; this.readyState = 0; this.withCredentials = false; setTimeout(() => this._go(), 0); }
  _go() {
    rawFetch('GET', this.url, 'Accept: text/event-stream\r\n', null, {credentials: true, rtype: 'EventSource'}, (st, stt, url, h, buf, err) => {
      if (err || st !== 200) { this.readyState = 2; fire(this, 'error'); return; }
      this.readyState = 1; fire(this, 'open');
      for (const block of NE.utf8Decode(buf).split(/\r?\n\r?\n/)) {
        let ev = 'message', data = [];
        for (const l of block.split(/\r?\n/)) { if (l.startsWith('data:')) data.push(l.slice(5).replace(/^ /, '')); else if (l.startsWith('event:')) ev = l.slice(6).trim(); }
        if (data.length) fire(this, ev, {data: data.join('\n'), origin: new URL(this.url).origin}, G.MessageEvent);
      }
      this.readyState = 2;
    });
  }
  close() { this.readyState = 2; }
};
defineOn(G.EventSource.prototype, ['open', 'message', 'error']);

/* ================= Storage ================= */
function mkStorage(kind) {
  let origin, map = null, timer = 0;
  const load = () => {
    if (map && origin === location.origin) return map;
    origin = location.origin;
    map = new Map();
    const raw = kind === 'local' ? NE.storageLoad(origin) : (() => { const s = NE.sessionLoad(); if (!s) return null; try { return JSON.stringify(JSON.parse(s)[origin] || {}); } catch (e) { return null; } })();
    if (raw) { try { const o = JSON.parse(raw); for (const k of Object.keys(o)) map.set(k, String(o[k])); } catch (e) {} }
    return map;
  };
  const save = () => {
    if (timer) return;
    timer = 1;
    Promise.resolve().then(() => {
      timer = 0;
      const o = {}; for (const [k, v] of map) o[k] = v;
      if (kind === 'local') NE.storageSave(origin, JSON.stringify(o));
      else { let all = {}; try { all = JSON.parse(NE.sessionLoad() || '{}'); } catch (e) {} all[origin] = o; NE.sessionSave(JSON.stringify(all)); }
    });
  };
  const opaque = () => { if (location.origin === 'null' && kind === 'local' && !DOC_URL.startsWith('about:')) throw DOMEx("Failed to read the 'localStorage' property from 'Window': Storage is disabled inside 'data:' URLs.", 'SecurityError'); };
  const api = {
    getItem(k) { const v = load().get(String(k)); return v === undefined ? null : v; },
    setItem(k, v) { load().set(String(k), String(v)); save(); },
    removeItem(k) { if (load().delete(String(k))) save(); },
    clear() { load().clear(); save(); },
    key(i) { const ks = [...load().keys()]; return i >= 0 && i < ks.length ? ks[i] : null; },
    get length() { return load().size; },
  };
  const target = Object.create(Storage.prototype);
  return new Proxy(target, {
    get(t, k) { if (typeof k === 'symbol') return t[k]; if (k in api) { const d = Object.getOwnPropertyDescriptor(api, k); return d.get ? d.get() : d.value; } if (k in t) return t[k]; const v = load().get(k); return v === undefined ? undefined : v; },
    set(t, k, v) { if (typeof k === 'symbol' || k in api) return true; api.setItem(k, v); return true; },
    has(t, k) { return typeof k === 'string' && (k in api || load().has(k)); },
    deleteProperty(t, k) { api.removeItem(k); return true; },
    ownKeys() { return [...load().keys()]; },
    getOwnPropertyDescriptor(t, k) { const v = load().get(k); return v === undefined ? undefined : {value: v, enumerable: true, configurable: true, writable: true}; },
  });
}
function Storage() { throw new TypeError('Illegal constructor'); }
G.Storage = Storage;
let LS = null, SS = null;
Object.defineProperty(G, 'localStorage', {get() { return LS || (LS = mkStorage('local')); }, configurable: true, enumerable: true});
Object.defineProperty(G, 'sessionStorage', {get() { return SS || (SS = mkStorage('session')); }, configurable: true, enumerable: true});

/* ================= performance ================= */
const T0 = NE.now(), EPOCH0 = Date.now();
C.setTime0(T0);
const ENTRIES = [];
G.performance = {
  now: () => NE.now() - T0,
  get timeOrigin() { return EPOCH0; },
  timing: {navigationStart: EPOCH0, fetchStart: EPOCH0, domLoading: EPOCH0, domInteractive: 0, domContentLoadedEventStart: 0, domContentLoadedEventEnd: 0, domComplete: 0, loadEventStart: 0, loadEventEnd: 0, responseStart: EPOCH0, responseEnd: EPOCH0, requestStart: EPOCH0, connectStart: EPOCH0, connectEnd: EPOCH0, domainLookupStart: EPOCH0, domainLookupEnd: EPOCH0, unloadEventStart: 0, unloadEventEnd: 0, redirectStart: 0, redirectEnd: 0, secureConnectionStart: 0},
  navigation: {type: 0, redirectCount: 0},
  mark(n, o) { const e = {name: n, entryType: 'mark', startTime: o && o.startTime !== undefined ? o.startTime : this.now(), duration: 0, detail: o && o.detail || null, toJSON() { return this; }}; ENTRIES.push(e); return e; },
  measure(n, a, b) { const f = x => typeof x === 'string' ? ((ENTRIES.filter(e => e.name === x).pop() || {}).startTime || 0) : x === undefined ? undefined : x; let s = 0, e = this.now(); if (a && typeof a === 'object') { s = f(a.start) || 0; e = a.end !== undefined ? f(a.end) : a.duration !== undefined ? s + a.duration : e; } else { if (a !== undefined) s = f(a); if (b !== undefined) e = f(b); } const m = {name: n, entryType: 'measure', startTime: s, duration: e - s, detail: null}; ENTRIES.push(m); return m; },
  getEntries() { return ENTRIES.slice(); }, getEntriesByType(t) { return ENTRIES.filter(e => e.entryType === t); }, getEntriesByName(n, t) { return ENTRIES.filter(e => e.name === n && (!t || e.entryType === t)); },
  clearMarks(n) { for (let i = ENTRIES.length - 1; i >= 0; i--) if (ENTRIES[i].entryType === 'mark' && (!n || ENTRIES[i].name === n)) ENTRIES.splice(i, 1); },
  clearMeasures(n) { for (let i = ENTRIES.length - 1; i >= 0; i--) if (ENTRIES[i].entryType === 'measure' && (!n || ENTRIES[i].name === n)) ENTRIES.splice(i, 1); },
  clearResourceTimings() {}, setResourceTimingBufferSize() {},
  get memory() { const m = NE.memory(); return {usedJSHeapSize: m.used, totalJSHeapSize: m.total, jsHeapSizeLimit: 4294705152}; },
  toJSON() { return {timeOrigin: EPOCH0}; },
  addEventListener() {}, removeEventListener() {}, eventCounts: new Map(),
};
G.__ne_mem = () => NE.memory();
G.__ne_perfMark = k => { G.performance.timing[k] = Date.now(); };
G.PerformanceObserver = class PerformanceObserver { constructor(cb) { this.cb = cb; } observe() {} disconnect() {} takeRecords() { return []; } static get supportedEntryTypes() { return ['mark', 'measure', 'navigation', 'resource']; } };
G.PerformanceEntry = function PerformanceEntry() {}; G.PerformanceMark = function PerformanceMark() {}; G.PerformanceNavigationTiming = function PerformanceNavigationTiming() {}; G.PerformanceResourceTiming = function PerformanceResourceTiming() {};

/* ================= observers ================= */
class MutationRecord {}
G.MutationRecord = MutationRecord;
class MutationObserver {
  constructor(cb) { if (typeof cb !== 'function') throw new TypeError("Failed to construct 'MutationObserver': parameter 1 is not of type 'Function'."); hide(this, '_cb', cb); hide(this, '_t', []); hide(this, '_q', []); }
  observe(target, o) {
    o = Object.assign({}, o || {});
    if (o.attributeOldValue || o.attributeFilter) o.attributes = o.attributes !== false;
    if (o.characterDataOldValue) o.characterData = o.characterData !== false;
    if (!o.childList && !o.attributes && !o.characterData) throw new TypeError("Failed to execute 'observe' on 'MutationObserver': The options object must set at least one of 'attributes', 'characterData', or 'childList' to true.");
    const i = this._t.findIndex(x => x.n === target);
    if (i >= 0) this._t[i].o = o; else this._t.push({n: target, o});
    if (!MOS.includes(this)) MOS.push(this);
    C.hooks.moActive(MOS);
  }
  disconnect() { this._t = []; this._q = []; const i = MOS.indexOf(this); if (i >= 0) MOS.splice(i, 1); C.hooks.moActive(MOS); }
  takeRecords() { const q = this._q; this._q = []; return q; }
}
const MOS = [];
let MO_PENDING = false;
C.hooks.record = function (target, r) {
  for (const mo of MOS) {
    let hit = null;
    for (const t of mo._t) {
      if (t.n !== target && !(t.o.subtree && t.n.contains(target))) continue;
      const o = t.o;
      if (r.type === 'childList' && !o.childList) continue;
      if (r.type === 'attributes' && (!o.attributes || (o.attributeFilter && !o.attributeFilter.includes(r.attributeName)))) continue;
      if (r.type === 'characterData' && !o.characterData) continue;
      hit = o; break;
    }
    if (!hit) continue;
    const rec = Object.assign(new MutationRecord(), r);
    if ((r.type === 'attributes' && !hit.attributeOldValue) || (r.type === 'characterData' && !hit.characterDataOldValue)) rec.oldValue = null;
    mo._q.push(rec);
  }
  if (!MO_PENDING && MOS.some(m => m._q.length)) {
    MO_PENDING = true;
    Promise.resolve().then(() => {
      MO_PENDING = false;
      for (const mo of MOS.slice()) { const q = mo.takeRecords(); if (q.length) try { mo._cb.call(mo, q, mo); } catch (e) { reportError(e); } }
    });
  }
};
C.hooks.moActive = l => { /* core checks MO_LIST length */ };
G.MutationObserver = MutationObserver; G.WebKitMutationObserver = MutationObserver;
class ResizeObserver {
  constructor(cb) { this._cb = cb; this._t = new Set(); }
  observe(t) { if (this._t.has(t)) return; this._t.add(t); setTimeout(() => { if (!this._t.has(t)) return; const r = t.getBoundingClientRect(); const sz = [{inlineSize: r.width, blockSize: r.height}]; try { this._cb([{target: t, contentRect: r, borderBoxSize: sz, contentBoxSize: sz, devicePixelContentBoxSize: sz}], this); } catch (e) { reportError(e); } }, 0); }
  unobserve(t) { this._t.delete(t); } disconnect() { this._t.clear(); }
}
class IntersectionObserver {
  constructor(cb, o) { this._cb = cb; this._t = new Set(); this.root = o && o.root || null; this.rootMargin = o && o.rootMargin || '0px'; this.thresholds = [].concat(o && o.threshold || 0); }
  observe(t) {
    if (this._t.has(t)) return; this._t.add(t);
    setTimeout(() => { if (!this._t.has(t)) return; const r = t.getBoundingClientRect(); const vis = r.width > 0 && r.height > 0; const vr = {x: 0, y: 0, top: 0, left: 0, width: G.innerWidth, height: G.innerHeight, right: G.innerWidth, bottom: G.innerHeight};
      try { this._cb([{target: t, isIntersecting: vis, intersectionRatio: vis ? 1 : 0, boundingClientRect: r, intersectionRect: vis ? r : {x: 0, y: 0, width: 0, height: 0, top: 0, left: 0, right: 0, bottom: 0}, rootBounds: vr, time: G.performance.now()}], this); } catch (e) { reportError(e); } }, 0);
  }
  unobserve(t) { this._t.delete(t); } disconnect() { this._t.clear(); } takeRecords() { return []; }
}
G.ResizeObserver = ResizeObserver; G.IntersectionObserver = IntersectionObserver;
G.ReportingObserver = class { constructor() {} observe() {} disconnect() {} takeRecords() { return []; } };

/* ================= messaging ================= */
/* Structured clone that works across realms: a worker is a second JS context on the same runtime,
 * so values posted between them (and IndexedDB values shared with the page) are objects of another
 * realm. No instanceof: built-ins are recognised by their brand (Object.prototype.toString) and
 * engine classes by a registered symbol, and every copy is made with this realm's constructors. */
const KIND = Symbol.for('slimium.native.kind');
const OTAG = Object.prototype.toString;
const ERRS = {Error, EvalError, RangeError, ReferenceError, SyntaxError, TypeError, URIError, AggregateError: G.AggregateError || Error};
Blob.prototype[KIND] = 'Blob'; File.prototype[KIND] = 'File'; CryptoKey.prototype[KIND] = 'CryptoKey'; C.Node.prototype[KIND] = 'Node'; G.DOMException.prototype[KIND] = 'DOMException';
const cloneErr = what => DOMEx("Failed to execute 'postMessage': " + what + ' could not be cloned.', 'DataCloneError');
function copyBuf(ab, off, len) {
  const src = off === undefined ? new Uint8Array(ab) : new Uint8Array(ab, off, len);
  const r = new ArrayBuffer(src.length);
  new Uint8Array(r).set(src);
  return r;
}
function clone(v, seen) {
  if (typeof v !== 'object' || v === null) { if (typeof v === 'function' || typeof v === 'symbol') throw cloneErr(typeof v === 'function' ? 'function' : 'Symbol'); return v; }
  seen = seen || new Map();
  if (seen.has(v)) return seen.get(v);
  let o;
  const k = v[KIND];
  if (k) {
    if (k === 'Blob' || k === 'File') { const b = new Uint8Array(v._b.length); b.set(v._b); o = k === 'File' ? new File([], v.name, {type: v.type, lastModified: v.lastModified}) : new Blob([], {type: v.type}); o._b = b; }
    else if (k === 'CryptoKey') { o = new CryptoKey(v.type, null, [...v.usages], copyBuf(v._raw), v.extractable); seen.set(v, o); o.algorithm = clone(v.algorithm, seen); return o; }
    else if (k === 'MessagePort') o = adoptPort(v);
    else if (k === 'DOMException') o = DOMEx(String(v.message), String(v.name));
    else if (k === 'WasmModule') { const h = v[Symbol.for('slimium.native.wasmHandle')](); if (h === undefined || !G.WebAssembly) throw cloneErr('WebAssembly.Module'); o = G.__ne_wasmModule(h); }
    else throw cloneErr(k + ' object');
    seen.set(v, o);
    return o;
  }
  if (Array.isArray(v)) { o = []; seen.set(v, o); for (let i = 0; i < v.length; i++) o[i] = clone(v[i], seen); return o; }
  const tag = OTAG.call(v).slice(8, -1);
  if (ArrayBuffer.isView(v)) {
    const buf = copyBuf(v.buffer, v.byteOffset, v.byteLength);
    const T = tag === 'DataView' ? DataView : G[tag];
    if (typeof T !== 'function') throw cloneErr(tag);
    o = T === DataView ? new DataView(buf) : new T(buf);
  } else switch (tag) {
    case 'Date': o = new Date(Date.prototype.getTime.call(v)); break;
    case 'RegExp': o = new RegExp(v.source, v.flags); break;
    case 'ArrayBuffer': o = copyBuf(v); break;
    case 'Boolean': o = Object(Boolean.prototype.valueOf.call(v)); break;
    case 'Number': o = Object(Number.prototype.valueOf.call(v)); break;
    case 'String': o = Object(String.prototype.valueOf.call(v)); break;
    case 'BigInt': o = Object(BigInt.prototype.valueOf.call(v)); break;
    case 'Map': o = new Map(); seen.set(v, o); Map.prototype.forEach.call(v, (x, key) => o.set(clone(key, seen), clone(x, seen))); return o;
    case 'Set': o = new Set(); seen.set(v, o); Set.prototype.forEach.call(v, x => o.add(clone(x, seen))); return o;
    case 'Error': { const n = String(v.name); o = new (ERRS[n] || Error)(String(v.message)); if (!ERRS[n]) o.name = n; if (v.stack !== undefined) Object.defineProperty(o, 'stack', {value: String(v.stack), writable: true, configurable: true}); break; }
    case 'WeakMap': case 'WeakSet': case 'WeakRef': case 'Promise': case 'Generator': case 'AsyncGenerator': throw cloneErr(tag + ' object');
    default: o = {}; seen.set(v, o); for (const key of Object.keys(v)) o[key] = clone(v[key], seen); return o;
  }
  seen.set(v, o);
  return o;
}
G.structuredClone = (v, o) => { const seen = new Map(); for (const p of transferList(o)) seen.set(p, adoptPort(p)); return clone(v, seen); };
function transferList(t) { const l = Array.isArray(t) ? t : t && Array.isArray(t.transfer) ? t.transfer : []; return l.filter(x => x && x[KIND] === 'MessagePort'); }
/* MessagePort: _recv runs in the receiving port's realm (its prototype's method), so a channel
 * whose ends live in different contexts clones into the right realm without host help. */
const LOCAL_PORTS = new Set();   /* ports made in this context, disentangled when a worker dies */
class MessagePort extends EventTarget {
  constructor() { super(); hide(this, '_other', null); hide(this, '_q', []); hide(this, '_started', false); hide(this, '_dead', false); LOCAL_PORTS.add(this); }
  postMessage(d, t) {
    const o = this._other;
    const ports = transferList(t);
    if (ports.includes(this)) throw DOMEx("Failed to execute 'postMessage' on 'MessagePort': Port at index 0 contains the source port.", 'DataCloneError');
    if (!o) { clone(d); return; }
    o._recv(d, ports);
  }
  _recv(d, ports) {
    const seen = new Map(), ps = [];
    for (const p of ports || []) { const a = adoptPort(p); seen.set(p, a); ps.push(a); }
    const data = clone(d, seen);
    setTimeout(() => { if (this._dead) return; if (this._started) fire(this, 'message', {data, ports: ps}, G.MessageEvent); else this._q.push([data, ps]); }, 0);
  }
  start() { if (this._started) return; this._started = true; const q = this._q; this._q = []; for (const [data, ps] of q) fire(this, 'message', {data, ports: ps}, G.MessageEvent); }
  close() { const o = this._other; this._other = null; if (o && o._other === this) o._other = null; LOCAL_PORTS.delete(this); }
}
MessagePort.prototype[KIND] = 'MessagePort';
Object.defineProperty(MessagePort.prototype, 'onmessage', {get() { return this._on && this._on.message || null; }, set(f) { if (!this._on) hide(this, '_on', {}); this._on.message = f; this.start(); }, configurable: true});
defineOn(MessagePort.prototype, ['messageerror']);
/* transfer: a new port of this realm takes the source port's place in its channel */
function adoptPort(src) {
  if (src._dead) throw DOMEx("Failed to execute 'postMessage': A MessagePort could not be cloned because it was detached.", 'DataCloneError');
  const p = new MessagePort();
  const peer = src._other;
  p._other = peer;
  if (peer) peer._other = p;
  for (const [d, ps] of src._q) p._q.push([clone(d), ps.map(x => adoptPort(x))]);
  src._q.length = 0; src._other = null; src._dead = true;
  if (src._started) p.start();
  return p;
}
class MessageChannel { constructor() { this.port1 = new MessagePort(); this.port2 = new MessagePort(); this.port1._other = this.port2; this.port2._other = this.port1; } }
G.MessagePort = MessagePort; G.MessageChannel = MessageChannel;
/* BroadcastChannel: same-origin contexts of this process (pages and workers); the host walks the
 * contexts and each one clones the message into its own realm */
const BCS = new Set();
class BroadcastChannel extends EventTarget {
  constructor(n) { super(); if (arguments.length < 1) throw new TypeError("Failed to construct 'BroadcastChannel': 1 argument required, but only 0 present."); hide(this, '_name', String(n)); hide(this, '_id', Math.random()); hide(this, '_closed', false); BCS.add(this); }
  get name() { return this._name; }
  postMessage(d) { if (this._closed) throw DOMEx("Failed to execute 'postMessage' on 'BroadcastChannel': Channel is closed", 'InvalidStateError'); clone(d); NE.bcPost(this._name, d, this._id); }
  close() { this._closed = true; BCS.delete(this); }
}
defineOn(BroadcastChannel.prototype, ['message', 'messageerror']);
G.BroadcastChannel = BroadcastChannel;
G.__ne_bcDeliver = function (name, d, from) {
  let data, any = false;
  for (const c of BCS) {
    if (c._name !== name || c._id === from) continue;
    if (!any) { any = true; data = clone(d); }
    const x = data;
    setTimeout(() => { if (!c._closed) fire(c, 'message', {data: x, origin: location.origin}, G.MessageEvent); }, 0);
  }
};
G.postMessage = function (data, origin, transfer) {
  const seen = new Map(), ps = [];
  for (const p of transferList(transfer || (origin && typeof origin === 'object' ? origin : null))) { const a = adoptPort(p); seen.set(p, a); ps.push(a); }
  const d = clone(data, seen);
  setTimeout(() => fire(G, 'message', {data: d, origin: location.origin, source: G, ports: ps}, G.MessageEvent), 0);
};

/* ================= Worker ================= */
/* A dedicated worker is a second QuickJS context on the same runtime and event loop (no threads):
 * the host creates it and passes calls across (NE.worker*); each side clones into its own realm. */
const WORKERS = new Map();
const baseURL = () => G.document ? G.document.baseURI : DOC_URL;
class Worker extends EventTarget {
  constructor(url, opts) {
    super();
    if (arguments.length < 1) throw new TypeError("Failed to construct 'Worker': 1 argument required, but only 0 present.");
    opts = opts || {};
    let abs;
    try { abs = new URL(String(url), baseURL()); } catch (e) { throw DOMEx("Failed to construct 'Worker': The URL '" + url + "' is invalid.", 'SyntaxError'); }
    if (abs.protocol !== 'blob:' && abs.protocol !== 'data:' && abs.origin !== location.origin)
      throw DOMEx("Failed to construct 'Worker': Script at '" + abs.href + "' cannot be accessed from origin '" + location.origin + "'.", 'SecurityError');
    const type = opts.type === 'module' ? 'module' : 'classic';
    const name = opts.name === undefined ? '' : String(opts.name);
    const id = NE.workerNew(abs.href, name, type);
    hide(this, '_id', id);
    WORKERS.set(id, this);
    const fail = () => setTimeout(() => { fire(this, 'error', {cancelable: true}); this.terminate(); }, 0);
    if (abs.protocol === 'blob:') {
      const b = BLOBS.get(abs.href);
      if (!b) fail(); else { const t = NE.utf8Decode(b._b); setTimeout(() => NE.workerPost(id, 'run', t, null), 0); }
      return;
    }
    rawFetch('GET', abs.href, '', null, {credentials: true, rtype: 'Script'}, (status, st, u, headers, buf, err) => {
      if (!WORKERS.has(id)) return;
      if (err || status < 200 || status > 299) { if (C.NE.pageInfo().debug) NE.log('worker script failed: ' + abs.href + ' ' + (err || status)); fail(); return; }
      NE.workerPost(id, 'run', NE.utf8Decode(buf), u);
    });
  }
  postMessage(d, t) { if (!WORKERS.has(this._id)) { clone(d); return; } NE.workerPost(this._id, 'message', d, transferList(t)); }
  terminate() { if (!WORKERS.delete(this._id)) return; NE.workerClose(this._id); }
}
defineOn(Worker.prototype, ['message', 'messageerror', 'error']);
G.Worker = Worker;
/* the host calls this when a worker of this context posts a message or fails */
G.__ne_workerEvent = function (id, kind, d, ports) {
  const w = WORKERS.get(id);
  if (!w) return;
  if (kind === 'message') {
    const seen = new Map(), ps = [];
    for (const p of ports || []) { const a = adoptPort(p); seen.set(p, a); ps.push(a); }
    const data = clone(d, seen);
    setTimeout(() => { if (WORKERS.has(id)) fire(w, 'message', {data, ports: ps}, G.MessageEvent); }, 0);
  } else if (kind === 'error') {
    const i = clone(d);
    setTimeout(() => {
      if (!WORKERS.has(id)) return;
      const ev = new G.ErrorEvent('error', {cancelable: true, message: i.message, filename: i.filename, lineno: i.lineno, colno: i.colno});
      if (dispatch(w, ev) && C.NE.pageInfo().debug) NE.log('worker error (unhandled): ' + i.message);
    }, 0);
  } else if (kind === 'loadfail') setTimeout(() => { if (WORKERS.has(id)) { fire(w, 'error', {cancelable: true}); w.terminate(); } }, 0);
  else if (kind === 'closed') WORKERS.delete(id);
};
G.__ne_ctxShutdown = () => { for (const p of LOCAL_PORTS) { const o = p._other; p._dead = true; p._other = null; if (o && o._other === p) o._other = null; } LOCAL_PORTS.clear(); for (const c of BCS) c._closed = true; BCS.clear(); for (const id of [...WORKERS.keys()]) WORKERS.get(id).terminate(); };

/* ================= custom elements ================= */
const CE_REG = C.CE_REG;
const CE_BY_CLASS = new Map();
C.setCE(CE_BY_CLASS);
const CE_WAIT = new Map();
G.customElements = {
  define(name, cls, o) {
    name = String(name);
    if (!/^[a-z][a-z0-9._\-\u00b7-\uffff]*-[a-z0-9._\-\u00b7-\uffff]*$/.test(name)) throw DOMEx("Failed to execute 'define' on 'CustomElementRegistry': \"" + name + '" is not a valid custom element name', 'SyntaxError');
    if (CE_REG.has(name)) throw DOMEx("Failed to execute 'define' on 'CustomElementRegistry': the name \"" + name + '" has already been used with this registry', 'NotSupportedError');
    const observed = cls.observedAttributes ? [...cls.observedAttributes] : [];
    CE_REG.set(name, {cls, observed});
    CE_BY_CLASS.set(cls, name);
    /* upgrade existing elements */
    if (G.document) for (const el of G.document.querySelectorAll(name)) upgrade(el, name);
    const w = CE_WAIT.get(name); if (w) { w.forEach(f => f(cls)); CE_WAIT.delete(name); }
  },
  get(name) { const d = CE_REG.get(String(name)); return d ? d.cls : undefined; },
  getName(cls) { return CE_BY_CLASS.get(cls) || null; },
  whenDefined(name) { const d = CE_REG.get(String(name)); if (d) return Promise.resolve(d.cls); return new Promise(r => { const a = CE_WAIT.get(name) || []; a.push(r); CE_WAIT.set(name, a); }); },
  upgrade(root) { for (const el of root.querySelectorAll('*')) if (CE_REG.has(el._ln)) upgrade(el, el._ln); },
};
function upgrade(el, name) {
  const d = CE_REG.get(name);
  if (!d || el._ce) return;
  Object.setPrototypeOf(el, d.cls.prototype);
  hide(el, '_ce', d);
  try {
    G.__ne_upgrading = el;
    Reflect.construct(d.cls, [], d.cls);
  } catch (e) { if (!(e && e.__neUpgrade)) reportError(e); } finally { G.__ne_upgrading = null; }
  if (d.observed.length && typeof el.attributeChangedCallback === 'function') for (const a of d.observed) if (el.hasAttribute(a)) try { el.attributeChangedCallback(a, null, el.getAttribute(a)); } catch (e) { reportError(e); }
  if (el.isConnected && typeof el.connectedCallback === 'function') try { el.connectedCallback(); } catch (e) { reportError(e); }
}
G.__ne_ce = function (ln, opt) {
  const d = CE_REG.get(ln);
  if (!d) return null;
  const el = new d.cls();
  hide(el, '_ce', d);
  return el;
};
G.__ne_ceConnected = el => { if (el._ce && typeof el.connectedCallback === 'function') try { el.connectedCallback(); } catch (e) { reportError(e); } else if (!el._ce && el._ln.includes('-') && CE_REG.has(el._ln)) upgrade(el, el._ln); };
G.__ne_ceDisconnected = el => { if (el._ce && typeof el.disconnectedCallback === 'function') try { el.disconnectedCallback(); } catch (e) { reportError(e); } };
G.CustomElementRegistry = function CustomElementRegistry() {};
G.ElementInternals = function ElementInternals() {};

/* ================= DOMParser / XMLSerializer ================= */
G.DOMParser = class DOMParser {
  parseFromString(s, type) {
    const d = G.__ne_html.IMPL.createHTMLDocument();
    while (d._f) C.remove(d._f);
    const b = C.makeBuilder(d, d);
    const prev = C.CUR_DOC; C.setCurDoc(d);
    try { NE.parseHTML(String(s), null, b); } finally { C.setCurDoc(prev); }
    for (const sc of b.scripts) { sc._started = true; sc._parser = false; }
    if (type && type !== 'text/html') d._ct = type;
    C.bumpMV();
    return d;
  }
};
G.XMLSerializer = class XMLSerializer { serializeToString(n) { return C.serialize(n); } };

/* ================= Web Locks ================= */
/* the lock manager is the host's (one per origin across pages and workers); here: this context's
 * requests by id, granted / stolen through __ne_lockGrant / __ne_lockStolen */
const LOCKREQ = new Map();
let LOCKID = 0;
class Lock { constructor(name, mode) { this.name = name; this.mode = mode; } }
G.Lock = Lock; G.LockManager = function LockManager() {};
function lockDone(id) { if (LOCKREQ.delete(id)) NE.lockRelease(id); }
const locks = {
  request(name, o, cb) {
    if (typeof o === 'function') { cb = o; o = {}; }
    o = o || {};
    name = String(name);
    if (typeof cb !== 'function') return Promise.reject(new TypeError("Failed to execute 'request' on 'LockManager': The callback provided as parameter 2 is not a function."));
    if (name.startsWith('-')) return Promise.reject(DOMEx("Failed to execute 'request' on 'LockManager': Names cannot start with '-'.", 'NotSupportedError'));
    const mode = o.mode === 'shared' ? 'shared' : 'exclusive';
    if (o.steal && o.ifAvailable) return Promise.reject(DOMEx("Failed to execute 'request' on 'LockManager': The 'steal' and 'ifAvailable' options cannot be used together.", 'NotSupportedError'));
    if (o.steal && mode !== 'exclusive') return Promise.reject(DOMEx("Failed to execute 'request' on 'LockManager': The 'steal' option may only be used with 'exclusive' locks.", 'NotSupportedError'));
    if (o.signal && (o.steal || o.ifAvailable)) return Promise.reject(DOMEx("Failed to execute 'request' on 'LockManager': The 'signal' and 'steal' or 'ifAvailable' options cannot be used together.", 'NotSupportedError'));
    if (o.signal && o.signal.aborted) return Promise.reject(o.signal.reason);
    return new Promise((resolve, reject) => {
      const id = ++LOCKID;
      const e = {name, mode, cb, resolve, reject, signal: o.signal || null, granted: false, stolen: false};
      LOCKREQ.set(id, e);
      if (e.signal) { e.onAbort = () => { if (e.granted || !LOCKREQ.has(id)) return; lockDone(id); reject(e.signal.reason); }; e.signal.addEventListener('abort', e.onAbort); }
      if (!NE.lockRequest(id, name, mode === 'shared', o.ifAvailable ? 1 : o.steal ? 2 : 0)) {
        LOCKREQ.delete(id);
        setTimeout(() => { let r; try { r = Promise.resolve(cb(null)); } catch (x) { r = Promise.reject(x); } r.then(resolve, reject); }, 0);
      }
    });
  },
  query() { return Promise.resolve(JSON.parse(NE.lockQuery())); },
};
G.__ne_lockGrant = function (id) {
  const e = LOCKREQ.get(id);
  if (!e) { NE.lockRelease(id); return; }
  e.granted = true;
  if (e.signal) e.signal.removeEventListener('abort', e.onAbort);
  setTimeout(() => {
    if (e.stolen) return;
    let r;
    try { r = Promise.resolve(e.cb(new Lock(e.name, e.mode))); } catch (x) { r = Promise.reject(x); }
    r.then(v => { lockDone(id); e.resolve(v); }, x => { lockDone(id); e.reject(x); });
  }, 0);
};
G.__ne_lockStolen = function (id) {
  const e = LOCKREQ.get(id);
  if (!e) return;
  e.stolen = true;
  LOCKREQ.delete(id);
  e.reject(DOMEx('The lock request was aborted: the lock was stolen.', 'AbortError'));
};

/* ================= navigator, screen, misc ================= */
const UA = NE.ua();
let LANG = 'en-US';
const platform = /Windows/.test(UA) ? 'Win32' : /Mac/.test(UA) ? 'MacIntel' : 'Linux x86_64';
const chromeVer = (/Chrome\/(\d+)/.exec(UA) || [0, '143'])[1];
const brands = [{brand: 'Chromium', version: chromeVer}, {brand: 'Google Chrome', version: chromeVer}, {brand: 'Not_A Brand', version: '24'}];
const permissions = {query(d) { const n = d && d.name; return Promise.resolve({name: n, state: n === 'notifications' ? 'denied' : 'prompt', onchange: null, addEventListener() {}, removeEventListener() {}}); }};
G.navigator = {
  get userAgent() { return G.__ne_uaOverride || UA; }, get appVersion() { return (G.__ne_uaOverride || UA).replace(/^Mozilla\//, ''); }, appName: 'Netscape', appCodeName: 'Mozilla', product: 'Gecko', productSub: '20030107',
  vendor: 'Google Inc.', vendorSub: '', get platform() { return platform; }, get language() { return LANG; }, get languages() { return [LANG, LANG.split('-')[0]]; },
  get onLine() { return !G.__ne_offline; }, cookieEnabled: true, doNotTrack: null, hardwareConcurrency: 8, deviceMemory: 8, maxTouchPoints: 0, webdriver: false, pdfViewerEnabled: true,
  plugins: Object.assign([], {item() { return null; }, namedItem() { return null; }, refresh() {}}), mimeTypes: Object.assign([], {item() { return null; }, namedItem() { return null; }}),
  javaEnabled() { return false; }, sendBeacon: (u, d) => G.navigator_sendBeacon(u, d), vibrate() { return false; }, registerProtocolHandler() {},
  userAgentData: {brands, mobile: false, platform: platform === 'Win32' ? 'Windows' : platform === 'MacIntel' ? 'macOS' : 'Linux', getHighEntropyValues() { return Promise.resolve({brands, mobile: false, platform: 'Linux', architecture: 'x86', bitness: '64', model: '', platformVersion: '6.0.0', uaFullVersion: chromeVer + '.0.0.0', fullVersionList: brands}); }, toJSON() { return {brands, mobile: false, platform: 'Linux'}; }},
  permissions,
  clipboard: {writeText(t) { G.__ne_clip = String(t); return Promise.resolve(); }, readText() { return Promise.resolve(G.__ne_clip || ''); }, write() { return Promise.resolve(); }, read() { return Promise.resolve([]); }},
  serviceWorker: {register() { return Promise.reject(DOMEx('slimium-native: service workers are not supported', 'NotSupportedError')); }, getRegistration() { return Promise.resolve(undefined); }, getRegistrations() { return Promise.resolve([]); }, get ready() { return new Promise(() => {}); }, controller: null, addEventListener() {}, removeEventListener() {}, startMessages() {}},
  storage: {estimate() { return Promise.resolve({quota: 2 ** 31, usage: 0}); }, persist() { return Promise.resolve(true); }, persisted() { return Promise.resolve(true); }, getDirectory() { return Promise.reject(DOMEx('not supported', 'NotSupportedError')); }},
  mediaDevices: {enumerateDevices() { return Promise.resolve([]); }, getUserMedia() { return Promise.reject(DOMEx('Requested device not found', 'NotFoundError')); }, addEventListener() {}, removeEventListener() {}},
  geolocation: {getCurrentPosition(ok, err) { if (G.__ne_geo) setTimeout(() => ok({coords: G.__ne_geo, timestamp: Date.now()}), 0); else if (err) setTimeout(() => err({code: 1, message: 'User denied Geolocation'}), 0); }, watchPosition() { return 0; }, clearWatch() {}},
  connection: {effectiveType: '4g', downlink: 10, rtt: 50, saveData: false, type: 'wifi', addEventListener() {}, removeEventListener() {}},
  credentials: {get() { return Promise.resolve(null); }, store() { return Promise.resolve(); }, create() { return Promise.reject(DOMEx('not supported', 'NotSupportedError')); }, preventSilentAccess() { return Promise.resolve(); }},
  locks,
  wakeLock: {request() { return Promise.reject(DOMEx('not supported', 'NotSupportedError')); }},
  getBattery() { return Promise.resolve({charging: true, level: 1, chargingTime: 0, dischargingTime: Infinity, addEventListener() {}}); },
  getGamepads() { return []; }, requestMIDIAccess() { return Promise.reject(DOMEx('not supported', 'NotSupportedError')); },
  share() { return Promise.reject(DOMEx('not supported', 'NotSupportedError')); }, canShare() { return false; },
  scheduling: {isInputPending() { return false; }}, keyboard: {getLayoutMap() { return Promise.resolve(new Map()); }, lock() { return Promise.resolve(); }, unlock() {}},
};
G.__ne_setLang = l => { LANG = l || 'en-US'; };
G.Navigator = function Navigator() {};
G.screen = {width: 1920, height: 1080, availWidth: 1920, availHeight: 1040, availLeft: 0, availTop: 0, colorDepth: 24, pixelDepth: 24, isExtended: false, orientation: {type: 'landscape-primary', angle: 0, addEventListener() {}, removeEventListener() {}, lock() { return Promise.reject(); }, unlock() {}}, addEventListener() {}, removeEventListener() {}};
G.Screen = function Screen() {};
G.Notification = class Notification extends EventTarget { constructor(t, o) { super(); this.title = t; Object.assign(this, o || {}); } close() {} static get permission() { return 'denied'; } static requestPermission() { return Promise.resolve('denied'); } };
G.SharedWorker = class SharedWorker extends EventTarget { constructor() { super(); throw DOMEx('slimium-native: SharedWorker is not supported (dedicated Worker is)', 'NotSupportedError'); } };
G.CSS = {supports(p, v) { return true; }, escape(s) { return String(s).replace(/([\0-\x1f\x7f]|^-?\d)|^-$|[^\x80-\uffff\w-]/g, (m, c) => c ? (c === '\0' ? '\ufffd' : '\\' + c.charCodeAt(c.length - 1).toString(16) + ' ') : '\\' + m); }, registerProperty() {}, px: v => v + 'px', highlights: new Map()};
G.CSSStyleSheet = class CSSStyleSheet { constructor() { this.cssRules = []; this.rules = this.cssRules; this.disabled = false; } insertRule(r, i) { this.cssRules.splice(i || 0, 0, {cssText: r}); return i || 0; } deleteRule(i) { this.cssRules.splice(i, 1); } replace(t) { return Promise.resolve(this); } replaceSync() {} addRule() { return -1; } removeRule() {} };
G.CSSRule = function CSSRule() {}; G.StyleSheet = function StyleSheet() {}; G.MediaList = function MediaList() {}; G.StyleSheetList = function StyleSheetList() {};
G.Range = class Range {
  constructor(d) { this.startContainer = this.endContainer = d || G.document; this.startOffset = this.endOffset = 0; this.collapsed = true; this.commonAncestorContainer = this.startContainer; }
  setStart(n, o) { this.startContainer = n; this.startOffset = o; this._u(); } setEnd(n, o) { this.endContainer = n; this.endOffset = o; this._u(); }
  setStartBefore(n) { this.setStart(n._p, [...n._p.childNodes].indexOf(n)); } setStartAfter(n) { this.setStart(n._p, [...n._p.childNodes].indexOf(n) + 1); }
  setEndBefore(n) { this.setEnd(n._p, [...n._p.childNodes].indexOf(n)); } setEndAfter(n) { this.setEnd(n._p, [...n._p.childNodes].indexOf(n) + 1); }
  _u() { this.collapsed = this.startContainer === this.endContainer && this.startOffset === this.endOffset; this.commonAncestorContainer = this.startContainer; }
  selectNode(n) { this.setStartBefore(n); this.setEndAfter(n); } selectNodeContents(n) { this.setStart(n, 0); this.setEnd(n, n.nodeType === 3 ? n._d.length : n.childNodes.length); }
  collapse(toStart) { if (toStart) this.setEnd(this.startContainer, this.startOffset); else this.setStart(this.endContainer, this.endOffset); }
  cloneRange() { const r = new G.Range(); Object.assign(r, this); return r; }
  toString() { const s = this.startContainer; if (s === this.endContainer && s.nodeType === 3) return s._d.slice(this.startOffset, this.endOffset); return s.textContent || ''; }
  deleteContents() { const s = this.startContainer; if (s === this.endContainer && s.nodeType === 3) s.data = s._d.slice(0, this.startOffset) + s._d.slice(this.endOffset); else if (s === this.endContainer) { const k = [...s.childNodes].slice(this.startOffset, this.endOffset); k.forEach(x => x.remove()); } this.collapse(true); }
  extractContents() { const f = G.document.createDocumentFragment(); const s = this.startContainer; if (s === this.endContainer && s.nodeType !== 3) for (const k of [...s.childNodes].slice(this.startOffset, this.endOffset)) f.appendChild(k); return f; }
  cloneContents() { const f = G.document.createDocumentFragment(); const s = this.startContainer; if (s === this.endContainer && s.nodeType !== 3) for (const k of [...s.childNodes].slice(this.startOffset, this.endOffset)) f.appendChild(k.cloneNode(true)); return f; }
  insertNode(n) { const s = this.startContainer; if (s.nodeType === 3) { const t = s.splitText(this.startOffset); s._p.insertBefore(n, t); } else s.insertBefore(n, s.childNodes[this.startOffset] || null); }
  surroundContents(n) { n.appendChild(this.extractContents()); this.insertNode(n); }
  createContextualFragment(h) { return C.parseFragment(String(h), this.startContainer.nodeType === 1 ? this.startContainer : G.document.body); }
  getBoundingClientRect() { const n = this.startContainer.nodeType === 1 ? this.startContainer : this.startContainer._p; return n && n.getBoundingClientRect ? n.getBoundingClientRect() : new G.DOMRect(); }
  getClientRects() { return [this.getBoundingClientRect()]; }
  compareBoundaryPoints() { return 0; } comparePoint() { return 0; } isPointInRange() { return false; } intersectsNode() { return true; } detach() {}
};
G.StaticRange = G.Range; G.AbstractRange = G.Range;
let SELECTION = null;
G.getSelection = () => SELECTION || (SELECTION = {
  _r: [], get rangeCount() { return this._r.length; }, getRangeAt(i) { if (!this._r[i]) throw DOMEx('index out of range', 'IndexSizeError'); return this._r[i]; },
  addRange(r) { this._r = [r]; }, removeAllRanges() { this._r = []; }, removeRange() { this._r = []; }, empty() { this._r = []; },
  collapse(n, o) { const r = new G.Range(); if (n) { r.setStart(n, o || 0); r.collapse(true); } this._r = [r]; }, collapseToEnd() {}, collapseToStart() {}, extend() {}, setBaseAndExtent(a, ao, b, bo) { const r = new G.Range(); r.setStart(a, ao); r.setEnd(b, bo); this._r = [r]; },
  selectAllChildren(n) { const r = new G.Range(); r.selectNodeContents(n); this._r = [r]; }, deleteFromDocument() { if (this._r[0]) this._r[0].deleteContents(); },
  containsNode() { return false; }, modify() {}, toString() { return this._r[0] ? this._r[0].toString() : ''; },
  get anchorNode() { return this._r[0] ? this._r[0].startContainer : null; }, get anchorOffset() { return this._r[0] ? this._r[0].startOffset : 0; },
  get focusNode() { return this._r[0] ? this._r[0].endContainer : null; }, get focusOffset() { return this._r[0] ? this._r[0].endOffset : 0; },
  get isCollapsed() { return !this._r[0] || this._r[0].collapsed; }, get type() { return !this._r[0] ? 'None' : this._r[0].collapsed ? 'Caret' : 'Range'; },
});
G.Selection = function Selection() {};
G.DOMRect = class DOMRect { constructor(x = 0, y = 0, w = 0, h = 0) { this.x = x; this.y = y; this.width = w; this.height = h; } get left() { return Math.min(this.x, this.x + this.width); } get top() { return Math.min(this.y, this.y + this.height); } get right() { return Math.max(this.x, this.x + this.width); } get bottom() { return Math.max(this.y, this.y + this.height); } toJSON() { return {x: this.x, y: this.y, width: this.width, height: this.height, top: this.top, right: this.right, bottom: this.bottom, left: this.left}; } static fromRect(r) { r = r || {}; return new G.DOMRect(r.x, r.y, r.width, r.height); } };
G.DOMRectReadOnly = G.DOMRect; G.DOMRectList = Array;
G.DOMPoint = class DOMPoint { constructor(x = 0, y = 0, z = 0, w = 1) { Object.assign(this, {x, y, z, w}); } }; G.DOMPointReadOnly = G.DOMPoint;
G.DOMMatrix = class DOMMatrix { constructor() { Object.assign(this, {a: 1, b: 0, c: 0, d: 1, e: 0, f: 0, m11: 1, m12: 0, m21: 0, m22: 1, m41: 0, m42: 0, is2D: true, isIdentity: true}); } multiply() { return this; } translate() { return this; } scale() { return this; } rotate() { return this; } inverse() { return this; } transformPoint(p) { return p; } toString() { return 'matrix(1, 0, 0, 1, 0, 0)'; } };
G.DOMMatrixReadOnly = G.DOMMatrix; G.WebKitCSSMatrix = G.DOMMatrix;
G.DOMStringList = Array;
G.DOMImplementation = function DOMImplementation() {};
G.matchMedia = q => G.__ne_css.matchMedia(String(q));
G.alert = msg => { dialog('alert', msg); };
G.confirm = msg => dialog('confirm', msg) !== false;
G.prompt = (msg, def) => { const r = dialog('prompt', msg, def); return r === undefined ? (def === undefined ? '' : String(def)) : r; };
G.print = () => {};
let DIALOG_POLICY = null;
function dialog(type, msg, def) {
  const m = msg === undefined ? '' : String(msg);
  NE.emit('Page', 'Page.javascriptDialogOpening', JSON.stringify({url: DOC_URL, frameId: NE.pageInfo().id, message: m, type, hasBrowserHandler: false, defaultPrompt: def === undefined ? '' : String(def)}));
  const accept = DIALOG_POLICY ? DIALOG_POLICY.accept : true;
  const text = DIALOG_POLICY && DIALOG_POLICY.promptText !== undefined ? DIALOG_POLICY.promptText : def === undefined ? '' : String(def);
  NE.emit('Page', 'Page.javascriptDialogClosed', JSON.stringify({result: accept, userInput: type === 'prompt' ? text : '', frameId: NE.pageInfo().id}));
  G.__ne_lastDialog = {type, message: m};
  if (type === 'confirm') return accept;
  if (type === 'prompt') return accept ? text : null;
}
G.__ne_dialogPolicy = p => { DIALOG_POLICY = p; };
G.open = (u, t) => { if (u && (t === '_self' || t === '_top' || t === '_parent')) { navigate(u); return G; } return null; };
G.close = () => {}; G.stop = () => {}; G.focus = () => {}; G.blur = () => {}; G.find = () => false;
G.moveTo = G.moveBy = G.resizeTo = G.resizeBy = () => {};
G.captureEvents = G.releaseEvents = () => {};
G.getComputedStyle = (el, pseudo) => G.__ne_css.computed(el, pseudo);
G.indexedDB = undefined;
/* Cache API in memory (per document) */
class Cache {
  constructor() { hide(this, '_e', []); }
  _key(r) { return (r instanceof Request ? r.url : new URL(String(r), DOC_URL).href).replace(/#.*$/, ''); }
  async match(r, o) { const k = this._key(r); const ign = o && o.ignoreSearch; const e = this._e.find(x => ign ? x[0].split('?')[0] === k.split('?')[0] : x[0] === k); return e ? e[1].clone() : undefined; }
  async matchAll(r, o) { if (r === undefined) return this._e.map(x => x[1].clone()); const k = this._key(r); return this._e.filter(x => x[0] === k).map(x => x[1].clone()); }
  async put(r, res) { const k = this._key(r); const u = await res.clone().arrayBuffer(); const c = new Response(u, {status: res.status, statusText: res.statusText, headers: res.headers}); c._url = res.url || k; this._e = this._e.filter(x => x[0] !== k); this._e.push([k, c]); }
  async add(r) { const res = await G.fetch(r); if (!res.ok) throw new TypeError('Request failed'); await this.put(r, res); }
  async addAll(rs) { for (const r of rs) await this.add(r); }
  async delete(r) { const k = this._key(r); const n = this._e.length; this._e = this._e.filter(x => x[0] !== k); return n !== this._e.length; }
  async keys() { return this._e.map(x => new Request(x[0])); }
}
const CACHES = new Map();
G.caches = {
  async open(n) { n = String(n); if (!CACHES.has(n)) CACHES.set(n, new Cache()); return CACHES.get(n); },
  async match(r, o) { for (const c of CACHES.values()) { const m = await c.match(r, o); if (m) return m; } return undefined; },
  async has(n) { return CACHES.has(String(n)); }, async keys() { return [...CACHES.keys()]; }, async delete(n) { return CACHES.delete(String(n)); },
};
G.Cache = Cache; G.CacheStorage = function CacheStorage() {};
G.isSecureContext = true; G.crossOriginIsolated = false; G.originAgentCluster = false;
G.name = ''; G.status = ''; G.closed = false; G.length = 0; G.opener = null; G.frameElement = null;
G.external = {AddSearchProvider() {}, IsSearchProviderInstalled() {}};
G.visualViewport = {get width() { return G.innerWidth; }, get height() { return G.innerHeight; }, offsetLeft: 0, offsetTop: 0, pageLeft: 0, pageTop: 0, scale: 1, addEventListener() {}, removeEventListener() {}};
G.speechSynthesis = {speak() {}, cancel() {}, getVoices() { return []; }, addEventListener() {}, pending: false, speaking: false, paused: false};
G.trustedTypes = {createPolicy(n, r) { return {createHTML: s => r && r.createHTML ? r.createHTML(s) : s, createScript: s => r && r.createScript ? r.createScript(s) : s, createScriptURL: s => r && r.createScriptURL ? r.createScriptURL(s) : s, name: n}; }, isHTML() { return false; }, isScript() { return false; }, isScriptURL() { return false; }, emptyHTML: '', emptyScript: '', defaultPolicy: null, getAttributeType() { return null; }, getPropertyType() { return null; }};
G.chrome = {app: {isInstalled: false, InstallState: {}, RunningState: {}}, runtime: {}, loadTimes() { return {}; }, csi() { return {}; }};
G.AudioContext = G.webkitAudioContext = class AudioContext { constructor() { throw DOMEx('slimium-native: Web Audio is not supported', 'NotSupportedError'); } };
G.OffscreenCanvas = class OffscreenCanvas { constructor(w, h) { this.width = w; this.height = h; } getContext() { return null; } };
G.WebGLRenderingContext = function WebGLRenderingContext() {}; G.WebGL2RenderingContext = function WebGL2RenderingContext() {};
G.CanvasRenderingContext2D = function CanvasRenderingContext2D() {};
G.__ne_canvas2d = canvas => {
  const noop = () => {};
  const ctx = {canvas, fillStyle: '#000', strokeStyle: '#000', lineWidth: 1, font: '10px sans-serif', textAlign: 'start', textBaseline: 'alphabetic', globalAlpha: 1, globalCompositeOperation: 'source-over', imageSmoothingEnabled: true,
    measureText: t => ({width: String(t).length * 6, actualBoundingBoxAscent: 8, actualBoundingBoxDescent: 2, fontBoundingBoxAscent: 8, fontBoundingBoxDescent: 2}),
    getImageData: (x, y, w, h) => ({width: w, height: h, data: new Uint8ClampedArray(Math.max(0, w * h * 4))}), createImageData: (w, h) => ({width: w, height: h, data: new Uint8ClampedArray(Math.max(0, w * h * 4))}),
    createLinearGradient: () => ({addColorStop: noop}), createRadialGradient: () => ({addColorStop: noop}), createConicGradient: () => ({addColorStop: noop}), createPattern: () => ({}),
    getTransform: () => new G.DOMMatrix(), isPointInPath: () => false, isPointInStroke: () => false, getLineDash: () => [], getContextAttributes: () => ({alpha: true})};
  for (const k of ['fillRect', 'strokeRect', 'clearRect', 'fillText', 'strokeText', 'beginPath', 'closePath', 'moveTo', 'lineTo', 'arc', 'arcTo', 'rect', 'roundRect', 'ellipse', 'quadraticCurveTo', 'bezierCurveTo', 'fill', 'stroke', 'clip', 'save', 'restore', 'translate', 'rotate', 'scale', 'transform', 'setTransform', 'resetTransform', 'drawImage', 'putImageData', 'setLineDash', 'drawFocusIfNeeded', 'reset']) ctx[k] = noop;
  return ctx;
};
G.ImageData = class ImageData { constructor(a, b, c) { if (typeof a === 'number') { this.width = a; this.height = b; this.data = new Uint8ClampedArray(a * b * 4); } else { this.data = a; this.width = b; this.height = c || a.length / 4 / b; } } };
G.createImageBitmap = () => Promise.reject(DOMEx('not supported', 'NotSupportedError'));
G.Path2D = class Path2D { addPath() {} moveTo() {} lineTo() {} arc() {} rect() {} closePath() {} bezierCurveTo() {} quadraticCurveTo() {} };
G.FontFace = class FontFace { constructor(f, s) { this.family = f; this.status = 'loaded'; this.loaded = Promise.resolve(this); } load() { return Promise.resolve(this); } };
G.XPathResult = {ANY_TYPE: 0, NUMBER_TYPE: 1, STRING_TYPE: 2, BOOLEAN_TYPE: 3, UNORDERED_NODE_ITERATOR_TYPE: 4, ORDERED_NODE_ITERATOR_TYPE: 5, UNORDERED_NODE_SNAPSHOT_TYPE: 6, ORDERED_NODE_SNAPSHOT_TYPE: 7, ANY_UNORDERED_NODE_TYPE: 8, FIRST_ORDERED_NODE_TYPE: 9};
G.WeakRef = G.WeakRef || class WeakRef { constructor(o) { this._o = o; } deref() { return this._o; } };
G.FinalizationRegistry = G.FinalizationRegistry || class FinalizationRegistry { register() {} unregister() {} };
defineOn(G, WINEVENTS.concat(C.ONEVENTS));
G.__ne_web = {URL, parseHeaders, hdrLines, rawFetch, BLOBS, reportError, navigate, Headers, bytesOf, Blob, clone, copyBuf, KIND, LOCAL_PORTS, transferList, adoptPort, get DOC_URL() { return DOC_URL; }};
})();

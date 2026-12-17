/* slimium-native dom.js, part 4: CSS cascade (subset), row layout + hit testing, input,
 * forms, page boot (scripts, events), CDP methods served from JS, remote objects. */
'use strict';
(function () {
const G = globalThis;
const C = G.__ne_core;
const setTimeout = (f, ms, ...a) => C.timeout(f, ms, ...a);
const Promise = G.Promise;
const NE = C.NE;
const H = G.__ne_html;
const W = G.__ne_web;
const {hide, fire, dispatch, next, nextSkip, parseSel, matchSel, HTML_NS, DOMEx, FOCUSABLE, isDisabled, EventTarget} = C;

/* ================= window object ================= */
function Window() { throw new TypeError('Illegal constructor'); }
Window.prototype = Object.create(EventTarget.prototype, {constructor: {value: Window, writable: true, configurable: true}});
try { Object.setPrototypeOf(G, Window.prototype); } catch (e) { for (const k of ['addEventListener', 'removeEventListener', 'dispatchEvent']) G[k] = EventTarget.prototype[k]; }
G.Window = Window;
for (const k of ['window', 'self', 'top', 'parent', 'frames', 'globalThis']) Object.defineProperty(G, k, {get() { return G; }, set() {}, configurable: true, enumerable: k !== 'globalThis'});
let DOC = null;
Object.defineProperty(G, 'document', {get() { return DOC; }, configurable: true, enumerable: true});
let VW = 1280, VH = 720, DPR = 1, SX = 0, SY = 0;
Object.defineProperties(G, {
  innerWidth: {get() { return VW; }, configurable: true, enumerable: true}, innerHeight: {get() { return VH; }, configurable: true, enumerable: true},
  outerWidth: {get() { return VW; }, configurable: true, enumerable: true}, outerHeight: {get() { return VH + 85; }, configurable: true, enumerable: true},
  devicePixelRatio: {get() { return DPR; }, configurable: true, enumerable: true},
  scrollX: {get() { return SX; }, configurable: true, enumerable: true}, scrollY: {get() { return SY; }, configurable: true, enumerable: true},
  pageXOffset: {get() { return SX; }, configurable: true, enumerable: true}, pageYOffset: {get() { return SY; }, configurable: true, enumerable: true},
  screenX: {value: 0, writable: true, configurable: true}, screenY: {value: 0, writable: true, configurable: true}, screenLeft: {value: 0, writable: true, configurable: true}, screenTop: {value: 0, writable: true, configurable: true},
});
function setScroll(x, y) {
  const maxY = Math.max(0, LAYOUT.height() - VH);
  const nx = Math.max(0, +x || 0), ny = Math.min(maxY, Math.max(0, +y || 0));
  if (nx === SX && ny === SY) return;
  SX = nx; SY = ny;
  setTimeout(() => { fire(DOC, 'scroll', {bubbles: true}); fire(DOC, 'scrollend', {bubbles: true}); }, 0);
}
G.scrollTo = G.scroll = (x, y) => { if (x && typeof x === 'object') setScroll(x.left === undefined ? SX : x.left, x.top === undefined ? SY : x.top); else setScroll(x, y); };
G.scrollBy = (x, y) => { if (x && typeof x === 'object') setScroll(SX + (x.left || 0), SY + (x.top || 0)); else setScroll(SX + (+x || 0), SY + (+y || 0)); };

/* ================= CSS subset ================= */
const UA_DISPLAY = {
  none: ['head', 'script', 'style', 'meta', 'link', 'title', 'base', 'template', 'noscript', 'datalist', 'param', 'source', 'track', 'area', 'map', 'noembed', 'noframes', 'rp', 'dialog'],
  block: ['html', 'body', 'div', 'p', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'ul', 'ol', 'dl', 'dd', 'dt', 'pre', 'form', 'fieldset', 'legend', 'section', 'article', 'aside', 'header', 'footer', 'nav', 'main', 'address', 'blockquote', 'figure', 'figcaption', 'hr', 'details', 'summary', 'menu', 'hgroup', 'center', 'listing', 'xmp', 'plaintext', 'search', 'optgroup', 'frameset', 'frame'],
  'list-item': ['li'], table: ['table'], 'table-row': ['tr'], 'table-cell': ['td', 'th'], 'table-row-group': ['tbody'], 'table-header-group': ['thead'], 'table-footer-group': ['tfoot'], 'table-caption': ['caption'], 'table-column': ['col'], 'table-column-group': ['colgroup'],
  'inline-block': ['button', 'input', 'select', 'textarea', 'img', 'video', 'audio', 'canvas', 'iframe', 'embed', 'object', 'meter', 'progress', 'svg'],
};
const UA = new Map();
for (const d in UA_DISPLAY) for (const t of UA_DISPLAY[d]) UA.set(t, d);
const INHERITED = new Set(['visibility', 'color', 'font-size', 'font-family', 'font-weight', 'font-style', 'line-height', 'cursor', 'pointer-events', 'direction', 'text-align', 'white-space', 'letter-spacing', 'word-spacing', 'text-transform', 'list-style-type', 'font', 'user-select', '-webkit-user-select', 'color-scheme', 'writing-mode', 'quotes']);
const DEFAULTS = {display: 'inline', visibility: 'visible', opacity: '1', position: 'static', color: 'rgb(0, 0, 0)', 'background-color': 'rgba(0, 0, 0, 0)', 'background-image': 'none', 'font-size': '16px', 'font-family': 'Arial, sans-serif', 'font-weight': '400', 'font-style': 'normal', 'line-height': 'normal',
  'pointer-events': 'auto', cursor: 'auto', overflow: 'visible', 'overflow-x': 'visible', 'overflow-y': 'visible', 'z-index': 'auto', transform: 'none', 'box-sizing': 'content-box', float: 'none', clear: 'none', content: 'normal', 'text-align': 'start', 'white-space': 'normal', direction: 'ltr',
  'margin-top': '0px', 'margin-right': '0px', 'margin-bottom': '0px', 'margin-left': '0px', 'padding-top': '0px', 'padding-right': '0px', 'padding-bottom': '0px', 'padding-left': '0px', 'border-top-width': '0px', 'border-right-width': '0px', 'border-bottom-width': '0px', 'border-left-width': '0px',
  top: 'auto', left: 'auto', right: 'auto', bottom: 'auto', 'user-select': 'auto', 'text-decoration': 'none solid rgb(0, 0, 0)', 'flex-direction': 'row', 'justify-content': 'normal', 'align-items': 'normal', 'clip-path': 'none', filter: 'none', 'mix-blend-mode': 'normal', 'transition-duration': '0s', 'animation-name': 'none', 'animation-duration': '0s', 'max-width': 'none', 'max-height': 'none', 'min-width': '0px', 'min-height': '0px', 'list-style-type': 'disc', 'outline-style': 'none', 'color-scheme': 'normal', 'will-change': 'auto', contain: 'none', 'content-visibility': 'visible'};
/* properties the cascade keeps from author sheets; others answer from inline style or defaults */
const CASCADED = new Set(['display', 'visibility', 'opacity', 'pointer-events', 'white-space', 'content-visibility', 'position', 'cursor', 'overflow', 'overflow-x', 'overflow-y', 'z-index', 'user-select', '-webkit-user-select', 'hidden']);
let SHEETS = null;           /* parsed author sheets: [{owner, text, rules, media}] */
let LINK_CSS = new Map();     /* link element -> css text (emptied once parsed) */
const PARSED = new WeakMap(); /* link element -> parsed rules */
let INDEX = null, INDEX_V = -1;
let SHEETV = 1;
function bumpSheets() { SHEETV++; C.bumpStyle(); }
function stripComments(t) { return t.replace(/\/\*[\s\S]*?\*\//g, ''); }
function parseCSS(text, mediaAcc, out) {
  text = stripComments(text);
  let i = 0;
  const n = text.length;
  while (i < n) {
    while (i < n && /\s|;/.test(text[i])) i++;
    if (i >= n) break;
    if (text[i] === '}') { i++; continue; }
    if (text[i] === '@') {
      let j = i; while (j < n && text[j] !== '{' && text[j] !== ';') j++;
      const prelude = text.slice(i, j).trim();
      if (text[j] === ';') { i = j + 1; continue; }
      const end = blockEnd(text, j);
      const inner = text.slice(j + 1, end);
      const kw = (/^@([\w-]+)/.exec(prelude) || [0, ''])[1].toLowerCase();
      if (kw === 'media') { const q = prelude.slice(6).trim(); parseCSS(inner, mediaAcc ? mediaAcc.concat(q) : [q], out); }
      else if (kw === 'supports' || kw === 'layer' || kw === 'container' || kw === 'scope' || kw === 'document' || kw === '-moz-document') parseCSS(inner, mediaAcc, out);
      i = end + 1;
      continue;
    }
    let j = i; while (j < n && text[j] !== '{') { if (text[j] === '"' || text[j] === "'") { const q = text[j]; j++; while (j < n && text[j] !== q) j++; } j++; }
    if (j >= n) break;
    const sel = text.slice(i, j).trim();
    const end = blockEnd(text, j);
    const body = text.slice(j + 1, end);
    i = end + 1;
    /* nested rules (CSS nesting) are skipped; only declarations that change what an automation
     * client can see or hit are kept (RAM: a 13k-rule atomic sheet costs ~20 MB of JS objects
     * when every property is kept, ~2 MB with this filter) */
    const decls = parseDeclsLite(body);
    let keep = null;
    for (const [k, v] of decls) if (CASCADED.has(k)) (keep || (keep = new Map())).set(k, v);
    if (keep) out.push({sel, decls: keep, media: mediaAcc});
  }
  return out;
}
function blockEnd(t, open) { let d = 0; for (let k = open; k < t.length; k++) { const ch = t[k]; if (ch === '{') d++; else if (ch === '}') { d--; if (!d) return k; } else if (ch === '"' || ch === "'") { k++; while (k < t.length && t[k] !== ch) { if (t[k] === '\\') k++; k++; } } } return t.length; }
function parseDeclsLite(body) {
  if (body.indexOf('{') >= 0) body = body.replace(/[^;{}]*\{[^{}]*\}/g, '');
  return C.parseDecls(body);
}
function collectSheets() {
  if (SHEETS && SHEETS.v === SHEETV) return SHEETS;
  const list = [];
  if (DOC) for (let n = DOC._f; n; n = next(n, DOC)) {
    if (n.nodeType !== 1) continue;
    if (n._ln === 'style' && n._ns === HTML_NS) { if (!isDisabledSheet(n)) list.push({owner: n, text: n.textContent, media: n.getAttribute('media')}); }
    else if (n._ln === 'link' && LINK_CSS.has(n)) { if (!isDisabledSheet(n)) list.push({owner: n, text: LINK_CSS.get(n), media: n.getAttribute('media')}); }
  }
  for (const s of list) { s.rules = PARSED.get(s.owner) || null; }
  list.v = SHEETV;
  SHEETS = list;
  return list;
}
function isDisabledSheet(n) { return n.hasAttribute('disabled') && n._ln === 'link'; }
function buildIndex() {
  const v = SHEETV + ':' + VW + 'x' + VH;
  if (INDEX && INDEX_V === v) return INDEX;
  const idx = {id: new Map(), cls: new Map(), tag: new Map(), any: []};
  let order = 0;
  for (const sh of collectSheets()) {
    if (sh.media && !mediaMatches(sh.media)) continue;
    if (!sh.rules) { try { sh.rules = parseCSS(sh.text, null, []); } catch (e) { sh.rules = []; } if (sh.owner._ln === 'link') { PARSED.set(sh.owner, sh.rules); LINK_CSS.set(sh.owner, ''); } }
    for (const r of sh.rules) {
      if (r.media && !r.media.every(mediaMatches)) continue;
      let list;
      try { list = parseSel(r.sel); } catch (e) { continue; }
      for (const cx of list) {
        const last = cx[cx.length - 1];
        if (last.pseudo.some(p => p.el)) continue;   /* ::before etc. */
        const ent = {cx, spec: cx.spec, order: order++, decls: r.decls};
        if (last.id) push(idx.id, last.id, ent);
        else if (last.cls.length) push(idx.cls, last.cls[0], ent);
        else if (last.tag) push(idx.tag, last.tag, ent);
        else idx.any.push(ent);
      }
    }
  }
  INDEX = idx; INDEX_V = v;
  return idx;
}
function push(m, k, v) { const a = m.get(k); if (a) a.push(v); else m.set(k, [v]); }
function matchedDecls(el) {
  const idx = buildIndex();
  const cand = [];
  const id = el.getAttribute('id');
  if (id && idx.id.has(id)) cand.push(...idx.id.get(id));
  for (const c of el._cls()) { const a = idx.cls.get(c); if (a) cand.push(...a); }
  const t = idx.tag.get(el._ln); if (t) cand.push(...t);
  cand.push(...idx.any);
  const hits = [];
  for (const e of cand) { try { if (matchCompoundCx(e.cx, el)) hits.push(e); } catch (x) {} }
  hits.sort((a, b) => a.spec - b.spec || a.order - b.order);
  return hits;
}
function matchCompoundCx(cx, el) { return matchSel([cx], el, null); }
function own(el) {
  const key = C.MV + ':' + C.STYLEV_EL + ':' + SHEETV;
  if (el._own && el._ownk === key) return el._own;
  const m = new Map(), imp = new Map();
  if (el._ns === HTML_NS) {
    if (el.hasAttribute('hidden') && el.getAttribute('hidden') !== 'until-found') m.set('display', 'none');
    if (el._ln === 'input' && (el.getAttribute('type') || '').toLowerCase() === 'hidden') m.set('display', 'none');
    if (el._ln === 'dialog' && el.hasAttribute('open')) m.set('display', 'block');
    if (el._ln === 'details' || el._ln === 'summary') {}
    if (el.hasAttribute('popover') && !el._popOpen) m.set('display', 'none');
  }
  for (const h of matchedDecls(el)) for (const [k, v] of h.decls) { if (Array.isArray(v)) imp.set(k, v[0]); else m.set(k, v); }
  const st = el.getAttribute('style');
  if (st) for (const [k, v] of C.parseDecls(st)) { if (Array.isArray(v)) imp.set(k, v[0]); else m.set(k, v); }
  for (const [k, v] of imp) m.set(k, v);
  expandShorthands(m);
  hide(el, '_own', m); hide(el, '_ownk', key);
  return m;
}
function expandShorthands(m) {
  const box = (p, sfx) => { const v = m.get(p); if (v === undefined) return; const a = v.split(/\s+(?![^(]*\))/); const [t, r = t, b = t, l = r] = a; for (const [s, x] of [['top', t], ['right', r], ['bottom', b], ['left', l]]) if (!m.has(p + '-' + s + (sfx || ''))) m.set(p + '-' + s + (sfx || ''), x); };
  box('margin'); box('padding');
  if (m.has('overflow')) { const [x, y = x] = m.get('overflow').split(/\s+/); if (!m.has('overflow-x')) m.set('overflow-x', x); if (!m.has('overflow-y')) m.set('overflow-y', y); }
  if (m.has('background') && !m.has('background-color')) { const bg = m.get('background'); const c = /(#[0-9a-f]{3,8}|rgba?\([^)]*\)|hsla?\([^)]*\)|\b(?:transparent|white|black|red|green|blue|gray|grey)\b)/i.exec(bg); if (c) m.set('background-color', c[1]); }
  if (m.has('inset')) { const [t, r = t, b = t, l = r] = m.get('inset').split(/\s+/); for (const [s, x] of [['top', t], ['right', r], ['bottom', b], ['left', l]]) if (!m.has(s)) m.set(s, x); }
}
function resolveVar(v, el) {
  if (v.indexOf('var(') < 0) return v;
  return v.replace(/var\(\s*(--[\w-]+)\s*(?:,\s*([^)]*))?\)/g, (s, name, fb) => { for (let n = el; n && n.nodeType === 1; n = n._p) { const x = own(n).get(name); if (x !== undefined) return x; } return fb !== undefined ? fb : ''; });
}
function prop(el, k) {
  const m = own(el);
  let v = m.get(k);
  if (v !== undefined && v !== 'inherit' && v !== 'initial' && v !== 'unset' && v !== 'revert') return resolveVar(v, el);
  if ((v === 'inherit' || (v === undefined && INHERITED.has(k)) || (v === 'unset' && INHERITED.has(k))) && el._p && el._p.nodeType === 1) return prop(el._p, k);
  if (k === 'display') return el._ns === HTML_NS ? (UA.get(el._ln) || 'inline') : (el._ln === 'svg' ? 'inline' : 'inline');
  if (k === 'cursor' && el._ln === 'a' && el.hasAttribute('href')) return 'pointer';
  if (k === 'font-weight' && /^(b|strong|h[1-6]|th)$/.test(el._ln)) return '700';
  if (k === 'font-style' && /^(i|em|cite|var|dfn)$/.test(el._ln)) return 'italic';
  if (k === 'color' && el._ln === 'a' && el.hasAttribute('href')) return 'rgb(0, 0, 238)';
  return DEFAULTS[k] === undefined ? '' : DEFAULTS[k];
}
function displayOf(el) {
  let d = prop(el, 'display');
  if (d === 'contents' || !d) d = d || 'inline';
  return d.split(/\s+/)[0];
}
const CSSD = G.CSSStyleDeclaration;
function computed(el, pseudo) {
  if (!el || el.nodeType !== 1) throw new TypeError("Failed to execute 'getComputedStyle' on 'Window': parameter 1 is not of type 'Element'.");
  const rendered = LAYOUT.rendered(el);
  const box = LAYOUT.rect(el);
  const get = k => {
    k = String(k);
    if (!k.startsWith('--')) k = k.toLowerCase();
    if (pseudo) return k === 'content' ? 'none' : k === 'display' ? 'none' : DEFAULTS[k] || '';
    if (k === 'display') return rendered || displayOf(el) === 'none' ? displayOf(el) : displayOf(el);
    if (k === 'width') { const w = own(el).get('width'); return rendered ? box.width + 'px' : (w && /px$/.test(w) ? w : 'auto'); }
    if (k === 'height') { const h = own(el).get('height'); return rendered ? box.height + 'px' : (h && /px$/.test(h) ? h : 'auto'); }
    return prop(el, k);
  };
  const base = Object.create(CSSD.prototype);
  const api = {
    getPropertyValue: get, getPropertyPriority: () => '', item: i => Object.keys(DEFAULTS)[i] || '', get length() { return Object.keys(DEFAULTS).length; },
    setProperty() { throw DOMEx("Failed to execute 'setProperty' on 'CSSStyleDeclaration': These styles are computed, and therefore read-only.", 'NoModificationAllowedError'); },
    removeProperty() { throw DOMEx('These styles are computed, and therefore read-only.', 'NoModificationAllowedError'); },
    get cssText() { return ''; }, get cssFloat() { return get('float'); }, get parentRule() { return null; },
  };
  return new Proxy(base, {
    get(t, k) {
      if (typeof k === 'symbol') { if (k === Symbol.iterator) return function* () { yield* Object.keys(DEFAULTS); }; return t[k]; }
      if (k in api) { const d = Object.getOwnPropertyDescriptor(api, k); return d.get ? d.get() : d.value; }
      if (/^\d+$/.test(k)) return api.item(+k);
      if (k === 'font') return get('font-style') + ' ' + get('font-weight') + ' ' + get('font-size') + ' / ' + get('line-height') + ' ' + get('font-family');
      return get(C.kebab(k));
    },
    set() { return true; },
    has(t, k) { return typeof k === 'string'; },
  });
}
function mediaMatches(q) {
  q = String(q).trim().toLowerCase();
  if (!q || q === 'all' || q === 'screen') return true;
  return q.split(',').some(part => {
    part = part.trim();
    let neg = false;
    if (part.startsWith('not ')) { neg = true; part = part.slice(4); }
    part = part.replace(/^only\s+/, '');
    const ok = part.split(/\s+and\s+/).every(term => {
      term = term.trim();
      if (term === 'all' || term === 'screen') return true;
      if (term === 'print' || term === 'speech') return false;
      const m = /^\(\s*([\w-]+)\s*(?::\s*([^)]+))?\)$/.exec(term);
      if (!m) { const r = /^\(\s*([\w-]+)\s*(<=|>=|<|>)\s*([\d.]+)(px|em|rem)?\s*\)$/.exec(term); if (r) { const v = r[1] === 'width' ? VW : r[1] === 'height' ? VH : NaN; const n = +r[3] * (r[4] === 'em' || r[4] === 'rem' ? 16 : 1); return r[2] === '<=' ? v <= n : r[2] === '>=' ? v >= n : r[2] === '<' ? v < n : v > n; } return false; }
      const f = m[1], val = (m[2] || '').trim();
      const px = s => { const x = /^([\d.]+)(px|em|rem)?$/.exec(s); return x ? +x[1] * (x[2] === 'em' || x[2] === 'rem' ? 16 : 1) : NaN; };
      switch (f) {
        case 'min-width': return VW >= px(val); case 'max-width': return VW <= px(val);
        case 'min-height': return VH >= px(val); case 'max-height': return VH <= px(val);
        case 'width': return VW === px(val); case 'height': return VH === px(val);
        case 'orientation': return val === (VW >= VH ? 'landscape' : 'portrait');
        case 'prefers-color-scheme': return val === MEDIA.colorScheme;
        case 'prefers-reduced-motion': return val === (MEDIA.reducedMotion ? 'reduce' : 'no-preference');
        case 'prefers-contrast': return val === 'no-preference';
        case 'hover': return val ? val === 'hover' : true; case 'any-hover': return val ? val === 'hover' : true;
        case 'pointer': case 'any-pointer': return val ? val === 'fine' : true;
        case 'display-mode': return val === 'browser';
        case 'min-resolution': case 'max-resolution': case 'resolution': { const r = parseFloat(val) * (/dpi/.test(val) ? 1 / 96 : 1); return f === 'min-resolution' ? DPR >= r : f === 'max-resolution' ? DPR <= r : DPR === r; }
        case '-webkit-min-device-pixel-ratio': return DPR >= +val; case '-webkit-max-device-pixel-ratio': return DPR <= +val;
        case 'forced-colors': return val === 'none'; case 'inverted-colors': return val === 'none';
        case 'color': return true; case 'scripting': return val === 'enabled';
        default: return false;
      }
    });
    return neg ? !ok : ok;
  });
}
const MEDIA = {colorScheme: 'light', reducedMotion: false};
const MQLS = [];
function matchMedia(q) {
  const mql = Object.create(EventTarget.prototype);
  EventTarget.call ? 0 : 0;
  hide(mql, '_q', q);
  hide(mql, '_last', mediaMatches(q));
  Object.defineProperties(mql, {matches: {get() { return mediaMatches(q); }, enumerable: true}, media: {value: q, enumerable: true}});
  mql.onchange = null;
  mql.addListener = f => mql.addEventListener('change', f);
  mql.removeListener = f => mql.removeEventListener('change', f);
  MQLS.push(new WeakRef(mql));
  if (MQLS.length > 500) MQLS.splice(0, MQLS.length - 500);
  return mql;
}
G.MediaQueryList = function MediaQueryList() {};
function mediaChanged() {
  for (const r of MQLS) { const m = r.deref(); if (!m) continue; const now = mediaMatches(m._q); if (now !== m._last) { m._last = now; const ev = new G.MediaQueryListEvent('change', {media: m._q, matches: now}); dispatch(m, ev, true); if (typeof m.onchange === 'function') try { m.onchange(ev); } catch (e) { W.reportError(e); } } }
}
G.__ne_css = {
  computed, matchMedia, sheets(doc) { return collectSheets().map(s => ({ownerNode: s.owner, href: s.owner._ln === 'link' ? s.owner.href : null, media: s.media, disabled: false, get cssRules() { return (s.rules || (s.rules = parseCSS(s.text, null, []))).map(r => ({selectorText: r.sel, cssText: r.sel + ' {}', style: {}})); }, insertRule() { return 0; }, deleteRule() {}})); },
  sheetOf(el) { return collectSheets().find(s => s.owner === el) ? {ownerNode: el, cssRules: [], insertRule() { return 0; }, deleteRule() {}, disabled: false} : null; },
};

/* ================= row layout ================= */
const RH = 20;   /* every rendered element starts a row; its box spans its subtree's rows */
const NONRENDER = new Set(['head', 'script', 'style', 'meta', 'link', 'title', 'base', 'template', 'noscript', 'param', 'source', 'track', 'datalist']);
let L = null;
const LAYOUT = {
  ensure() {
    const key = C.MV + ':' + C.STYLEV_EL + ':' + SHEETV + ':' + VW + ':' + VH;
    if (L && L.key === key) return L;
    const rows = [];
    const info = new Map();
    const root = DOC && DOC.documentElement;
    const walk = (el, depth) => {
      if (el._ns === HTML_NS && NONRENDER.has(el._ln)) return;
      const d = displayOf(el);
      if (d === 'none') return;
      if (el._ln === 'option' || el._ln === 'optgroup') { info.set(el, {row: -1}); return; }
      const rec = {row: rows.length, end: 0, depth, fixed: false};
      rows.push(el);
      info.set(el, rec);
      const kids = el._shadow ? el._shadow : el;
      if (el._ln !== 'select' && el._ln !== 'textarea' && el._ln !== 'svg') for (let c = kids._f; c; c = c._n) if (c.nodeType === 1) walk(c, depth + 1);
      if (el._shadow) for (let c = el._f; c; c = c._n) if (c.nodeType === 1) walk(c, depth + 1);
      rec.end = Math.max(rows.length, rec.row + 1);
    };
    if (root) walk(root, 0);
    L = {key, rows, info};
    return L;
  },
  rendered(el) { const l = this.ensure(); const r = l.info.get(el); return !!r; },
  rect(el) {
    const l = this.ensure();
    const r = l.info.get(el);
    if (!r || r.row < 0) {
      if (r && r.row < 0) { let p = el._p; while (p && !(l.info.get(p) && l.info.get(p).row >= 0)) p = p._p; if (p) { const pr = this.rect(p); return new G.DOMRect(pr.x, pr.y, 0, 0); } }
      return new G.DOMRect(0, 0, 0, 0);
    }
    const x = Math.min(r.depth * 2, VW / 4);
    const w = Math.max(VW - 2 * x, 8);
    const top = r.row * RH - SY;
    return new G.DOMRect(x - SX, top, w, (r.end - r.row) * RH);
  },
  height() { return this.ensure().rows.length * RH; },
  hit(x, y) {
    const l = this.ensure();
    const row = Math.floor((y + SY) / RH);
    let el = l.rows[row];
    if (!el) return null;
    for (;;) {
      const r = this.rect(el);
      const pe = prop(el, 'pointer-events');
      if (x >= r.left && x < r.right && pe !== 'none' && prop(el, 'visibility') !== 'hidden') return el;
      let p = el._p;
      if (p && p.nodeType === 11 && p.host) p = p.host;
      if (!p || p.nodeType !== 1) return el;
      el = p;
    }
  },
  scrollInto(el, o) {
    const l = this.ensure();
    const r = l.info.get(el);
    if (!r || r.row < 0) return;
    const block = o && typeof o === 'object' ? o.block || 'start' : o === false ? 'end' : 'start';
    const top = r.row * RH, h = (r.end - r.row) * RH;
    let y = block === 'center' ? top + Math.min(h, RH) / 2 - VH / 2 : block === 'end' ? top + Math.min(h, VH) - VH : block === 'nearest' ? (top < SY ? top : top + RH > SY + VH ? top + RH - VH : SY) : top;
    setScroll(SX, y);
  },
};
G.__ne_layout = LAYOUT;
C.hooks.rect = el => LAYOUT.rect(el);
C.hooks.rendered = el => LAYOUT.rendered(el) && prop(el, 'visibility') !== 'hidden';
C.hooks.scrollInto = (el, o) => LAYOUT.scrollInto(el, o);
C.hooks.docURL = () => W.DOC_URL;
const BLOCKY = /^(block|flex|grid|list-item|table|table-row|table-caption|flow-root|table-row-group|table-header-group|table-footer-group)$/;
C.hooks.innerText = function (el) {
  if (!LAYOUT.rendered(el)) return el.textContent;
  const out = [];
  const pre = n => { for (let p = n; p && p.nodeType === 1; p = p._p) { const w = prop(p, 'white-space'); if (w !== 'normal') return /^pre/.test(w); if (p._ln === 'pre' || p._ln === 'textarea' || p._ln === 'listing') return true; } return false; };
  const walk = n => {
    for (let c = n._f; c; c = c._n) {
      if (c.nodeType === 3) { out.push(pre(n) ? c._d : c._d.replace(/[ \t\n\r\f]+/g, ' ')); continue; }
      if (c.nodeType !== 1) continue;
      if (!LAYOUT.rendered(c)) continue;
      if (prop(c, 'visibility') === 'hidden') { walk(c); continue; }
      if (c._ln === 'br') { out.push('\n'); continue; }
      const d = displayOf(c);
      const blk = BLOCKY.test(d);
      const mark = c._ln === 'p' ? 2 : 1;
      if (blk) out.push(mark);
      if (c._ln === 'input' || c._ln === 'textarea' || c._ln === 'select') { /* form controls contribute no text */ }
      else walk(c._shadow || c);
      if (d === 'table-cell') out.push('\t');
      if (blk) out.push(mark);
    }
  };
  walk(el._shadow || el);
  /* join: numbers are required line breaks */
  let s = '', pend = 0;
  for (const x of out) {
    if (typeof x === 'number') { pend = Math.max(pend, x); continue; }
    if (!x) continue;
    if ((pend || !s || s.endsWith('\n')) && !x.trim() && x.indexOf('\n') < 0) continue;
    if (pend) { if (s) s = s.replace(/[ ]+$/, '') + '\n'.repeat(pend); pend = 0; }
    if (s.endsWith('\n') || !s) s += x.replace(/^ +/, ''); else if (s.endsWith(' ') && x.startsWith(' ')) s += x.slice(1); else s += x;
  }
  return s.replace(/[ \t]+\n/g, '\n').replace(/\t+$/g, '').trim();
};

/* ================= focus / input ================= */
let ACTIVE = null;
let MOUSE = {x: 0, y: 0, over: null, down: null, buttons: 0};
const BTN = {none: 0, left: 0, middle: 1, right: 2, back: 3, forward: 4};
const BTNS = {left: 1, right: 2, middle: 4, back: 8, forward: 16};
function focusTarget(el) {
  for (let n = el; n && n.nodeType === 1; n = n._p || (n._p === null && n.getRootNode && n.getRootNode().host)) {
    if (FOCUSABLE(n) && !isDisabled(n)) return n;
    if (n.hasAttribute && n.hasAttribute('tabindex')) return n;
  }
  return null;
}
function doFocus(el, o) {
  if (!el || !el.isConnected) return;
  if (!(FOCUSABLE(el) || el.hasAttribute('tabindex') || el === DOC.body) || isDisabled(el)) return;
  if (DOC._active === el) return;
  const old = DOC._active && DOC._active.isConnected ? DOC._active : null;
  if (old) { DOC._active = null; fire(old, 'blur', {relatedTarget: el}, G.FocusEvent); fire(old, 'focusout', {bubbles: true, relatedTarget: el}, G.FocusEvent); if (old._chgPending) { old._chgPending = false; fire(old, 'change', {bubbles: true}); } }
  DOC._active = el;
  if (el._sel === undefined && 'value' in el && typeof el.value === 'string') { /* caret at end */ }
  fire(el, 'focus', {relatedTarget: old}, G.FocusEvent);
  fire(el, 'focusin', {bubbles: true, relatedTarget: old}, G.FocusEvent);
  if (!(o && o.preventScroll)) { const r = el.getBoundingClientRect(); if (r.top < 0 || r.bottom > VH) LAYOUT.scrollInto(el, {block: 'center'}); }
}
function doBlur(el) {
  if (DOC._active !== el) return;
  DOC._active = null;
  fire(el, 'blur', {}, G.FocusEvent); fire(el, 'focusout', {bubbles: true}, G.FocusEvent);
  if (el._chgPending) { el._chgPending = false; fire(el, 'change', {bubbles: true}); }
}
function mods(m) { m = m | 0; return {altKey: !!(m & 1), ctrlKey: !!(m & 2), metaKey: !!(m & 4), shiftKey: !!(m & 8)}; }
function mouseInit(x, y, extra) { return Object.assign({bubbles: true, cancelable: true, composed: true, view: G, clientX: x, clientY: y, screenX: x, screenY: y + 85, detail: 1}, extra); }
function activationOf(path) {
  for (const n of path) {
    if (n.nodeType !== 1) continue;
    const t = n._ln;
    if (t === 'a' || t === 'area') { if (n.hasAttribute('href')) return n; continue; }
    if (t === 'button' || t === 'label' || t === 'summary') return n;
    if (t === 'input') return n;
  }
  return null;
}
function synthClick(target, init, isTrusted) {
  init = init || mouseInit(0, 0, {});
  const path = [];
  for (let n = target; n; n = n._p || (n.host || null)) path.push(n);
  const act = activationOf(path);
  /* legacy pre-activation for checkbox / radio */
  let undo = null;
  if (act && act._ln === 'input' && !isDisabled(act)) {
    const t = act.type;
    if (t === 'checkbox') { const was = act.checked, ind = act.indeterminate; act.checked = !was; act._ind = false; undo = () => { act.checked = was; act._ind = ind; }; }
    else if (t === 'radio') { const prev = H.formOwner ? null : null; const group = G.__ne_forms_base.formRadios(act); const old = group.find(r => r.checked); const was = act.checked; act.checked = true; undo = () => { act.checked = was; if (old) old.checked = true; }; }
  }
  const ev = new G.PointerEvent('click', Object.assign({}, init, {pointerType: 'mouse', button: 0, buttons: 0}));
  const ok = dispatch(target, ev, isTrusted !== false);
  if (!ok) { if (undo) undo(); return false; }
  if (act && !isDisabled(act)) activate(act, target, ev);
  return true;
}
function activate(el, target, ev) {
  const t = el._ln;
  if (t === 'input') {
    const ty = el.type;
    if (ty === 'checkbox' || ty === 'radio') { fire(el, 'input', {bubbles: true, composed: true}); fire(el, 'change', {bubbles: true}); return; }
    if (ty === 'submit' || ty === 'image') { const f = el.form; if (f) f.requestSubmit(el); return; }
    if (ty === 'reset') { const f = el.form; if (f) f.reset(); return; }
    if (ty === 'file') return;
    return;
  }
  if (t === 'button') {
    const cmdFor = el.getAttribute('commandfor') || el.getAttribute('popovertarget');
    if (cmdFor) { const tgt = DOC.getElementById(cmdFor); if (tgt) { if (tgt._ln === 'dialog') { const c = el.getAttribute('command'); if (c === 'close') tgt.close(); else tgt.showModal(); } else if (tgt.togglePopover) { tgt.togglePopover(); C.bumpStyle(); } } }
    const ty = el.type;
    if (ty === 'submit') { const f = el.form; if (f) f.requestSubmit(el); }
    else if (ty === 'reset') { const f = el.form; if (f) f.reset(); }
    return;
  }
  if (t === 'a' || t === 'area') {
    const href = el.getAttribute('href');
    if (href === null || el.hasAttribute('download')) return;
    const trimmed = href.trim();
    if (trimmed.toLowerCase().startsWith('javascript:')) { try { (0, eval)(decodeURIComponent(trimmed.slice(11))); } catch (e) { W.reportError(e); } return; }
    let u; try { u = new URL(href, DOC.baseURI).href; } catch (e) { return; }
    W.navigate(u);
    return;
  }
  if (t === 'label') {
    const c = el.control;
    if (!c || c === target || c.contains(target)) return;
    if (c._ln === 'input' && /^(checkbox|radio|submit|reset|button|image|file)$/.test(c.type) || c._ln === 'button') synthClick(c, ev ? mouseInit(ev.clientX, ev.clientY, {}) : undefined, true);
    else doFocus(c);
    return;
  }
  if (t === 'summary') {
    const d = el._p;
    if (d && d._ln === 'details') { d.toggleAttribute('open'); setTimeout(() => fire(d, 'toggle'), 0); }
  }
}
function setHover(el) {
  const a = [];
  for (let n = el; n && n.nodeType === 1; n = n._p) a.push(n);
  C.setHover(a);
}
function mouse(p) {
  const x = +p.x || 0, y = +p.y || 0;
  const m = mods(p.modifiers);
  const target = LAYOUT.hit(x, y) || DOC.body || DOC.documentElement;
  if (!target) return;
  const button = BTN[p.button || 'none'] || 0;
  const buttons = p.buttons !== undefined ? p.buttons : 0;
  const base = Object.assign(mouseInit(x, y, {button, buttons, detail: p.clickCount || 0}), m);
  if (MOUSE.over !== target) {
    const old = MOUSE.over;
    if (old && old.isConnected) { fire(old, 'pointerout', Object.assign({}, base, {relatedTarget: target}), G.PointerEvent); fire(old, 'mouseout', Object.assign({}, base, {relatedTarget: target}), G.MouseEvent);
      for (let n = old; n && n.nodeType === 1 && !n.contains(target); n = n._p) { fire(n, 'pointerleave', Object.assign({}, base, {bubbles: false, relatedTarget: target}), G.PointerEvent); fire(n, 'mouseleave', Object.assign({}, base, {bubbles: false, relatedTarget: target}), G.MouseEvent); } }
    fire(target, 'pointerover', Object.assign({}, base, {relatedTarget: old}), G.PointerEvent); fire(target, 'mouseover', Object.assign({}, base, {relatedTarget: old}), G.MouseEvent);
    const enter = []; for (let n = target; n && n.nodeType === 1 && !(old && n.contains(old)); n = n._p) enter.unshift(n);
    for (const n of enter) { fire(n, 'pointerenter', Object.assign({}, base, {bubbles: false, relatedTarget: old}), G.PointerEvent); fire(n, 'mouseenter', Object.assign({}, base, {bubbles: false, relatedTarget: old}), G.MouseEvent); }
    MOUSE.over = target; setHover(target);
  }
  MOUSE.x = x; MOUSE.y = y;
  if (p.type === 'mouseMoved') { fire(target, 'pointermove', base, G.PointerEvent); fire(target, 'mousemove', base, G.MouseEvent); return; }
  if (p.type === 'mouseWheel') {
    const ok = fire(target, 'wheel', Object.assign({}, base, {deltaX: +p.deltaX || 0, deltaY: +p.deltaY || 0, deltaMode: 0}), G.WheelEvent);
    if (ok) G.scrollBy(+p.deltaX || 0, +p.deltaY || 0);
    return;
  }
  if (p.type === 'mousePressed') {
    const pd = fire(target, 'pointerdown', Object.assign({}, base, {pointerType: 'mouse', isPrimary: true, pressure: 0.5}), G.PointerEvent);
    const ok = (pd ? fire(target, 'mousedown', base, G.MouseEvent) : false);
    C.setActive(target);
    MOUSE.down = target; MOUSE.downBtn = button;
    if (ok) {
      const f = focusTarget(target);
      if (f) doFocus(f); else if (DOC._active && DOC._active !== DOC.body) doBlur(DOC._active);
    }
    if (button === 2) fire(target, 'contextmenu', base, G.PointerEvent);
    return;
  }
  if (p.type === 'mouseReleased') {
    fire(target, 'pointerup', Object.assign({}, base, {pointerType: 'mouse', isPrimary: true}), G.PointerEvent);
    fire(target, 'mouseup', base, G.MouseEvent);
    C.setActive(null);
    const down = MOUSE.down;
    MOUSE.down = null;
    if (!down) return;
    let common = target;
    while (common && !common.contains(down)) common = common._p;
    if (!common || common.nodeType !== 1) return;
    if (button === 0) {
      if (isDisabled(common) || (common.closest && common.closest('button:disabled,input:disabled,select:disabled,textarea:disabled'))) return;
      synthClick(common, base, true);
      if ((p.clickCount | 0) === 2) fire(common, 'dblclick', Object.assign({}, base, {detail: 2}), G.MouseEvent);
    } else if (button === 1) fire(common, 'auxclick', base, G.PointerEvent);
  }
}
function touch(p) {
  const pts = p.touchPoints || [];
  if (p.type === 'touchStart' && pts[0]) { TOUCH = {x: pts[0].x, y: pts[0].y}; const t = LAYOUT.hit(pts[0].x, pts[0].y); if (t) fire(t, 'touchstart', {bubbles: true, cancelable: true}, G.TouchEvent); }
  else if (p.type === 'touchEnd' && TOUCH) { const {x, y} = TOUCH; TOUCH = null; const t = LAYOUT.hit(x, y); if (!t) return; if (fire(t, 'touchend', {bubbles: true, cancelable: true}, G.TouchEvent)) { mouse({type: 'mouseMoved', x, y}); mouse({type: 'mousePressed', x, y, button: 'left', buttons: 1, clickCount: 1}); mouse({type: 'mouseReleased', x, y, button: 'left', clickCount: 1}); } }
}
let TOUCH = null;
const isText = el => el && ((el._ln === 'input' && G.__ne_forms_base.TEXTY.has(el.type)) || el._ln === 'textarea');
function editTarget() { const a = DOC._active; if (!a || !a.isConnected) return null; if (isText(a) && !a.readOnly && !isDisabled(a)) return a; if (a.isContentEditable) return a; return null; }
function insertText(text, inputType) {
  const el = editTarget();
  if (!el) return false;
  inputType = inputType || 'insertText';
  if (!fire(el, 'beforeinput', {bubbles: true, cancelable: true, composed: true, data: text, inputType}, G.InputEvent)) return true;
  if (isText(el)) {
    let v = el.value;
    const a = el.selectionStart, b = el.selectionEnd;
    let t = text;
    if (el._ln === 'input') t = t.replace(/[\r\n]/g, '');
    const ml = parseInt(el.getAttribute('maxlength'), 10);
    if (!isNaN(ml) && ml >= 0) t = t.slice(0, Math.max(0, ml - (v.length - (b - a))));
    if (el._ln === 'input' && el.type === 'number' && !/^[-+0-9.eE]*$/.test(t)) t = '';
    v = v.slice(0, a) + t + v.slice(b);
    el.value = v;
    el._sel = [a + t.length, a + t.length];
    el._chgPending = true;
  } else {
    const last = el.lastChild;
    if (last && last.nodeType === 3) last.data += text; else el.appendChild(DOC.createTextNode(text));
  }
  fire(el, 'input', {bubbles: true, composed: true, data: text, inputType}, G.InputEvent);
  return true;
}
function deleteText(back) {
  const el = editTarget();
  if (!el) return;
  const inputType = back ? 'deleteContentBackward' : 'deleteContentForward';
  if (!fire(el, 'beforeinput', {bubbles: true, cancelable: true, composed: true, inputType}, G.InputEvent)) return;
  if (isText(el)) {
    const v = el.value; let a = el.selectionStart, b = el.selectionEnd;
    if (a === b) { if (back) a = Math.max(0, a - 1); else b = Math.min(v.length, b + 1); }
    if (a === b) return;
    el.value = v.slice(0, a) + v.slice(b);
    el._sel = [a, a];
    el._chgPending = true;
  } else {
    const last = el.lastChild;
    if (last && last.nodeType === 3) last.data = last._d.slice(0, -1);
  }
  fire(el, 'input', {bubbles: true, composed: true, inputType}, G.InputEvent);
}
const KEYCODES = {Backspace: 8, Tab: 9, Enter: 13, Shift: 16, Control: 17, Alt: 18, Escape: 27, ' ': 32, PageUp: 33, PageDown: 34, End: 35, Home: 36, ArrowLeft: 37, ArrowUp: 38, ArrowRight: 39, ArrowDown: 40, Delete: 46, Meta: 91};
function tabNext(back) {
  const all = [...DOC.querySelectorAll('*')].filter(e => (FOCUSABLE(e) || e.hasAttribute('tabindex')) && e.tabIndex >= 0 && LAYOUT.rendered(e) && !isDisabled(e));
  if (!all.length) return;
  const i = all.indexOf(DOC._active);
  const n = back ? (i <= 0 ? all.length - 1 : i - 1) : (i + 1) % all.length;
  doFocus(all[n]);
}
function implicitSubmit(el) {
  const f = el.form;
  if (!f) return;
  const sub = [...f.elements].find(e => (e._ln === 'button' && e.type === 'submit') || (e._ln === 'input' && (e.type === 'submit' || e.type === 'image')));
  if (sub) { if (!isDisabled(sub)) synthClick(sub, mouseInit(0, 0, {}), true); return; }
  const fields = [...f.elements].filter(e => e._ln === 'input' && /^(text|search|url|tel|email|password|date|month|week|time|datetime-local|number)$/.test(e.type));
  if (fields.length === 1) f.requestSubmit();
}
function key(p) {
  const target = (DOC._active && DOC._active.isConnected ? DOC._active : null) || DOC.body || DOC.documentElement;
  const k = p.key || '';
  const m = mods(p.modifiers);
  const code = p.windowsVirtualKeyCode || p.nativeVirtualKeyCode || KEYCODES[k] || (k.length === 1 ? k.toUpperCase().charCodeAt(0) : 0);
  const init = Object.assign({bubbles: true, cancelable: true, composed: true, view: G, key: k, code: p.code || '', keyCode: code, which: code, location: p.location || 0, repeat: !!p.autoRepeat}, m);
  if (p.type === 'keyUp') {
    const ok = fire(target, 'keyup', init, G.KeyboardEvent);
    if (ok && k === ' ' && (target._ln === 'button' || (target._ln === 'input' && /^(checkbox|radio|submit|reset|button|image)$/.test(target.type)))) synthClick(target, mouseInit(0, 0, {}), true);
    return;
  }
  if (p.type === 'char') { insertText(p.text || k); return; }
  const ok = fire(target, 'keydown', init, G.KeyboardEvent);
  if (!ok || p.type === 'rawKeyDown' && !p.text) { if (ok) defaultKey(target, k, m); return; }
  const text = p.text !== undefined ? p.text : (k.length === 1 && !m.ctrlKey && !m.metaKey ? k : '');
  if (text && text !== '\r' && text !== '\n') {
    const charCode = text.charCodeAt(0);
    if (fire(target, 'keypress', Object.assign({}, init, {charCode, keyCode: charCode, which: charCode}), G.KeyboardEvent)) insertText(text);
    return;
  }
  if (k === 'Enter') { if (!fire(target, 'keypress', Object.assign({}, init, {charCode: 13, keyCode: 13, which: 13}), G.KeyboardEvent)) return; }
  defaultKey(target, k, m);
}
function defaultKey(target, k, m) {
  const el = editTarget();
  if (k === 'Backspace') { deleteText(true); return; }
  if (k === 'Delete') { deleteText(false); return; }
  if (k === 'Tab') { tabNext(m.shiftKey); return; }
  if (k === 'Enter') {
    if (el && el._ln === 'textarea') { insertText('\n', 'insertLineBreak'); return; }
    if (el && el._ln === 'input') { if (el._chgPending) { el._chgPending = false; fire(el, 'change', {bubbles: true}); } implicitSubmit(el); return; }
    if (el && el.isContentEditable) { insertText('\n', 'insertParagraph'); return; }
    if (target._ln === 'button' || (target._ln === 'a' && target.hasAttribute('href')) || target.getAttribute('role') === 'button' || target.getAttribute('role') === 'link') synthClick(target, mouseInit(0, 0, {}), true);
    return;
  }
  if (el && isText(el)) {
    const v = el.value, a = el.selectionStart, b = el.selectionEnd;
    if (k === 'ArrowLeft') el._sel = m.shiftKey ? [Math.max(0, a - 1), b] : [Math.max(0, a - 1), Math.max(0, a - 1)];
    else if (k === 'ArrowRight') el._sel = m.shiftKey ? [a, Math.min(v.length, b + 1)] : [Math.min(v.length, b + 1), Math.min(v.length, b + 1)];
    else if (k === 'Home' || (k === 'ArrowUp' && el._ln === 'input')) el._sel = [0, m.shiftKey ? b : 0];
    else if (k === 'End' || (k === 'ArrowDown' && el._ln === 'input')) el._sel = [m.shiftKey ? a : v.length, v.length];
    else if ((m.ctrlKey || m.metaKey) && (k === 'a' || k === 'A')) el._sel = [0, v.length];
    return;
  }
  if (k === 'Escape') { const d = DOC.querySelector('dialog[open]'); if (d && d._modal) d.requestClose(); return; }
  if (!el) {
    if (k === 'PageDown' || (k === ' ' && target === DOC.body)) G.scrollBy(0, VH * 0.875);
    else if (k === 'PageUp') G.scrollBy(0, -VH * 0.875);
    else if (k === 'ArrowDown') G.scrollBy(0, 40); else if (k === 'ArrowUp') G.scrollBy(0, -40);
    else if (k === 'End') G.scrollTo(0, LAYOUT.height()); else if (k === 'Home') G.scrollTo(0, 0);
    if (target._ln === 'select' && (k === 'ArrowDown' || k === 'ArrowUp')) { const s = target; const i = s.selectedIndex + (k === 'ArrowDown' ? 1 : -1); if (i >= 0 && i < s.options.length) { s.selectedIndex = i; fire(s, 'input', {bubbles: true}); fire(s, 'change', {bubbles: true}); } }
  }
}
function execCommand(cmd, val) {
  cmd = cmd.toLowerCase();
  if (cmd === 'inserttext') return insertText(String(val === undefined ? '' : val));
  if (cmd === 'delete') { const el = editTarget(); if (!el) return false; if (isText(el) && el.selectionStart !== el.selectionEnd) deleteText(true); else if (!isText(el)) { while (el.firstChild) el.firstChild.remove(); fire(el, 'input', {bubbles: true, inputType: 'deleteContentBackward'}, G.InputEvent); } else deleteText(true); return true; }
  if (cmd === 'forwarddelete') { deleteText(false); return true; }
  if (cmd === 'selectall') { const el = editTarget(); if (el && isText(el)) el._sel = [0, el.value.length]; return true; }
  if (cmd === 'inserthtml') { const el = editTarget(); if (!el || isText(el)) return insertText(String(val)); el.insertAdjacentHTML('beforeend', String(val)); fire(el, 'input', {bubbles: true, inputType: 'insertHTML'}, G.InputEvent); return true; }
  if (cmd === 'copy' || cmd === 'cut' || cmd === 'paste') return true;
  return false;
}
G.__ne_input = {focus: doFocus, blur: doBlur, synthClick: el => synthClick(el, mouseInit(0, 0, {detail: 0}), false), execCommand, insertText};

/* ================= forms ================= */
function entries(form, submitter) {
  const out = [];
  for (const e of form.elements) {
    if (isDisabled(e) || e._ln === 'fieldset' || e._ln === 'output' || e._ln === 'object') continue;
    if ((e._ln === 'button' || (e._ln === 'input' && /^(submit|image|reset|button)$/.test(e.type))) && e !== submitter) continue;
    const name = e.getAttribute('name');
    if (e._ln === 'input' && e.type === 'image' && e === submitter) { const p = name ? name + '.' : ''; out.push([p + 'x', '0'], [p + 'y', '0']); continue; }
    if (!name) continue;
    if (e._ln === 'input' && (e.type === 'checkbox' || e.type === 'radio') && !e.checked) continue;
    if (e._ln === 'select') { for (const o of e.options) if (o.selected && !o.disabled) out.push([name, o.value]); continue; }
    if (e._ln === 'input' && e.type === 'file') { const fl = e._files || []; if (!fl.length) out.push([name, new G.File([], '', {type: 'application/octet-stream'})]); for (const f of fl) out.push([name, f]); continue; }
    out.push([name, e._ln === 'textarea' ? e.value.replace(/\r?\n/g, '\r\n') : e.value]);
  }
  return out;
}
function submit(form, submitter, interactive) {
  if (!form.isConnected) return;
  if (interactive) {
    const novalidate = form.noValidate || (submitter && submitter.hasAttribute && submitter.hasAttribute('formnovalidate'));
    if (!novalidate && !form.checkValidity()) return;
    if (!dispatch(form, new G.SubmitEvent('submit', {bubbles: true, cancelable: true, submitter}), true)) return;
  }
  const attr = (n, a) => submitter && submitter.hasAttribute && submitter.hasAttribute(n) ? submitter.getAttribute(n) : form.getAttribute(a);
  let method = (attr('formmethod', 'method') || 'get').toLowerCase();
  if (method === 'dialog') { const d = form.closest('dialog'); if (d) d.close(submitter ? submitter.value : undefined); return; }
  const action = new URL(attr('formaction', 'action') || DOC._url, DOC.baseURI);
  const enctype = (attr('formenctype', 'enctype') || 'application/x-www-form-urlencoded').toLowerCase();
  const data = entries(form, submitter);
  if (method !== 'post') {
    const q = new URLSearchParams(); for (const [k, v] of data) q.append(k, typeof v === 'string' ? v : v.name);
    action.search = q.toString();
    W.navigate(action.href);
    return;
  }
  if (enctype === 'multipart/form-data') {
    const fd = new G.FormData(); for (const [k, v] of data) fd.append(k, v);
    const h = new W.Headers();
    const r = new G.Request(action.href, {method: 'POST', body: fd, headers: h});
    NE.navigate(action.href, 'POST', r._body, r.headers.get('content-type'), false);
    return;
  }
  const body = enctype === 'text/plain' ? data.map(([k, v]) => k + '=' + v).join('\r\n') : new URLSearchParams(data.map(([k, v]) => [k, typeof v === 'string' ? v : v.name])).toString();
  NE.navigate(action.href, 'POST', body, enctype === 'text/plain' ? 'text/plain' : 'application/x-www-form-urlencoded', false);
}
function labels(el) {
  const out = [];
  if (!el.isConnected) return C.mkList(G.NodeList, out);
  const id = el.getAttribute('id');
  for (const l of DOC.querySelectorAll('label')) if ((id && l.getAttribute('for') === id) || (!l.hasAttribute('for') && l.contains(el) && l.control === el)) out.push(l);
  return C.mkList(G.NodeList, out);
}
G.__ne_forms = {entries, submit, labels};

/* ================= page boot: scripts, styles, events ================= */
const JS_TYPES = /^(|text\/javascript|application\/javascript|text\/ecmascript|application\/ecmascript|application\/x-javascript|text\/x-javascript|text\/jscript|text\/livescript|module)$/;
const PRELOAD = new Map();
const BLK = new Map(); let BLKID = 0;
function block(what) { const k = ++BLKID; BLK.set(k, what); return k; }
let LOADED = false, PARSING = true, DYN_ORDERED = [];
let PENDING_SCRIPTS = [], WRITE_POINT = null;
function scriptKind(el) {
  if (el.hasAttribute('nomodule') && (el.getAttribute('type') || '').toLowerCase() !== 'module') return null;
  let t = (el.getAttribute('type') || '').trim().toLowerCase();
  if (!el.hasAttribute('type')) { const lang = el.getAttribute('language'); t = lang ? 'text/' + lang.toLowerCase() : ''; }
  t = t.split(';')[0].trim();
  if (!JS_TYPES.test(t)) return null;
  return t === 'module' ? 'module' : 'classic';
}
const INFLIGHT = new Set();
G.__ne_debug = () => ({blockers: [...BLK.values()].map(String), parsing: PARSING, loaded: LOADED, pendingScripts: PENDING_SCRIPTS.length, inflight: [...INFLIGHT], preload: [...PRELOAD.keys()]});
function fetchText(url, rtype) {
  if (PRELOAD.has(url)) { const p = PRELOAD.get(url); PRELOAD.delete(url); return p; }
  INFLIGHT.add(url);
  return new Promise(res0 => {
    const res = r => { INFLIGHT.delete(url); res0(r); };
    if (url.startsWith('blob:')) { const b = W.BLOBS.get(url); res(b ? {ok: true, text: NE.utf8Decode(b._b)} : {ok: false}); return; }
    W.rawFetch('GET', url, '', null, {credentials: true, rtype: rtype || 'Script'}, (st, stt, u, h, buf, err) => res({ok: !err && st < 400 && st > 0, text: buf ? NE.utf8Decode(buf) : '', status: st}));
  });
}
function runScript(el, text, url, kind) {
  const prev = DOC._cs;
  DOC._cs = kind === 'module' ? null : el;
  try {
    const r = NE.evalScript(text, url, kind === 'module');
    if (kind === 'module' && r && typeof r.then === 'function') r.then(null, e => W.reportError(e));
  } catch (e) { W.reportError(e); }
  DOC._cs = prev;
}
let SCRIPT_SEQ = 0;
function prepareScript(el) {
  if (el._started) return;
  const kind = scriptKind(el);
  if (!kind) return;
  const src = el.getAttribute('src');
  if (src === null && !el.textContent) return;   /* empty inline: wait for text */
  el._started = true;
  if (src === null) {
    const n = ++SCRIPT_SEQ;
    runScript(el, el.text, DOC._url + '#inline' + n, kind);
    return;
  }
  let url;
  try { url = new URL(src, DOC.baseURI).href; } catch (e) { setTimeout(() => fire(el, 'error'), 0); return; }
  const bk = block('script ' + url);
  const ordered = el._forceAsync === false && !el.hasAttribute('async');
  const p = fetchText(url, 'Script');
  const ent = {el, p, url, kind, done: false, res: null, bk};
  if (ordered) DYN_ORDERED.push(ent);
  p.then(r => {
    ent.done = true; ent.res = r;
    if (ordered) { while (DYN_ORDERED.length && DYN_ORDERED[0].done) { const e = DYN_ORDERED.shift(); finishScript(e); } }
    else finishScript(ent);
  });
}
function finishScript(e) {
  setTimeout(() => {
    if (e.res.ok) { const t = e.res.text; e.res.text = null; e.p = null; runScript(e.el, t, e.url, e.kind); fire(e.el, 'load'); }
    else fire(e.el, 'error');
    unblock(e.bk);
  }, 0);
}
function unblock(k) { BLK.delete(k); maybeLoad(); }
function maybeLoad() {
  if (PARSING || LOADED || BLK.size > 0) return;
  LOADED = true;
  setTimeout(() => {
    DOC._rs = 'complete';
    G.__ne_perfMark('domComplete');
    fire(DOC, 'readystatechange');
    G.__ne_perfMark('loadEventStart');
    const ev = new G.Event('load');
    dispatch(G, ev, true);
    G.__ne_perfMark('loadEventEnd');
    fire(G, 'pageshow', {persisted: false}, G.PageTransitionEvent);
    NE.title(DOC.title);
    NE.loaded('load');
  }, 0);
}
function loadStylesheet(el) {
  if (el._cssStarted) return;
  const rel = (el.getAttribute('rel') || '').toLowerCase().split(/\s+/);
  const href = el.getAttribute('href');
  if (!href) return;
  let url; try { url = new URL(href, DOC.baseURI).href; } catch (e) { return; }
  if (rel.includes('stylesheet')) {
    el._cssStarted = true;
    const bk = block('css ' + url);
    fetchText(url, 'Stylesheet').then(r => {
      if (r.ok) { LINK_CSS.set(el, r.text.length > 4 << 20 ? '' : r.text); bumpSheets(); }
      setTimeout(() => { fire(el, r.ok ? 'load' : 'error'); unblock(bk); }, 0);
    });
  } else if ((rel.includes('preload') || rel.includes('modulepreload')) && (el.getAttribute('as') === 'script' || rel.includes('modulepreload'))) {
    el._cssStarted = true;
    if (!PRELOAD.has(url) && PRELOAD.size < 200) PRELOAD.set(url, fetchText(url, 'Script'));
    setTimeout(() => fire(el, 'load'), 0);
  } else if (rel.includes('preload') || rel.includes('prefetch') || rel.includes('icon') || rel.includes('manifest')) {
    el._cssStarted = true;
    setTimeout(() => fire(el, 'load'), 0);
  }
}
function fakeImageLoad(el) {
  if (!el.getAttribute('src') && !el.getAttribute('srcset')) return;
  el._complete = false;
  const tok = el._imgTok = (el._imgTok || 0) + 1;
  const bk = PARSING || !LOADED ? block('img ' + el.getAttribute('src')) : 0;
  setTimeout(() => {
    if (el._imgTok === tok) {
      el._complete = true;
      const s = el.getAttribute('src') || '';
      if (s.startsWith('data:image/svg') || /\.(svg|png|gif|jpe?g|webp|avif|ico)(\?|$)/i.test(s) || s.startsWith('blob:') || s.startsWith('data:')) { el._nw = el._nw || 1; el._nh = el._nh || 1; }
      fire(el, 'load');
    }
    if (bk) unblock(bk);
  }, 0);
}
const imgAttr = G.HTMLImageElement.prototype._attrChanged;
G.HTMLImageElement.prototype._attrChanged = function (n, o, v) { C.Element.prototype._attrChanged.call(this, n, o, v); if ((n === 'src' || n === 'srcset') && v !== null && v !== o) fakeImageLoad(this); };
G.HTMLLinkElement.prototype._attrChanged = function (n, o, v) { C.Element.prototype._attrChanged.call(this, n, o, v); if (n === 'href' && this.isConnected) { this._cssStarted = false; loadStylesheet(this); } };
G.HTMLScriptElement.prototype._attrChanged = function (n, o, v) { C.Element.prototype._attrChanged.call(this, n, o, v); if (n === 'src' && this.isConnected && !this._started && !this._parser) prepareScript(this); };
void imgAttr;
C.hooks.connected = function (n) {
  if (n.nodeType !== 1 && n.nodeType !== 11) { if (n.nodeType === 3 && n._p && n._p._ln === 'script' && n._p.isConnected && !n._p._parser) prepareScript(n._p); else if (n.nodeType === 3 && n._p && n._p._ln === 'style') bumpSheets(); return; }
  if (!n.isConnected) return;
  for (let e = n; e; e = next(e, n)) {
    if (e.nodeType !== 1) continue;
    const t = e._ln;
    if (t === 'script' && e._ns === HTML_NS) { if (!e._parser) prepareScript(e); }
    else if (t === 'style') bumpSheets();
    else if (t === 'link') { loadStylesheet(e); }
    else if (t === 'iframe') { setTimeout(() => fire(e, 'load'), 0); }
    if (t.includes('-')) G.__ne_ceConnected(e);
    if (e._a && e.hasAttribute('autofocus') && LOADED) doFocus(e);
  }
};
C.hooks.disconnected = function (n, p) {
  if (n.nodeType !== 1) return;
  for (let e = n; e; e = next(e, n)) {
    if (e.nodeType !== 1) continue;
    if (e._ln === 'style' || (e._ln === 'link' && LINK_CSS.has(e))) { LINK_CSS.delete(e); bumpSheets(); }
    if (DOC && DOC._active === e) DOC._active = null;
    if (e._ln.includes('-')) G.__ne_ceDisconnected(e);
  }
};
G.__ne_boot_api = {
  docWrite(doc, html) {
    if (doc !== DOC) return;
    const cs = DOC._cs;
    if (PARSING && cs && cs._parser && cs.isConnected) {
      const f = C.parseFragment(html, cs._p && cs._p.nodeType === 1 ? cs._p : DOC.body);
      const scripts = [];
      for (let e = f._f; e; e = next(e, f)) if (e.nodeType === 1 && e._ln === 'script') { e._started = false; e._parser = true; scripts.push(e); }
      const ref = (WRITE_POINT && WRITE_POINT._p === cs._p ? WRITE_POINT : cs)._n;
      const last = f._l;
      C.insert(cs._p, f, ref);
      WRITE_POINT = last || WRITE_POINT;
      PENDING_SCRIPTS.unshift(...scripts);
      return;
    }
    if (!DOC.body) return;
    const f = C.parseFragment(html, DOC.body);
    C.insert(DOC.body, f, null);
  },
};

function buildDocument(info, d) {
  const mime = (info.mime || 'text/html').toLowerCase();
  if (mime === 'text/html' || mime === 'application/xhtml+xml' || mime === '' || (mime === 'text/plain' && /^\s*</.test(info.body) && info.url.startsWith('file:') && /\.html?$/.test(info.url))) {
    const b = C.makeBuilder(d, d);
    NE.parseHTML(info.body, null, b);
    return b.scripts;
  }
  if (mime === 'application/xml' || mime === 'text/xml' || mime.endsWith('+xml')) {
    const b = C.makeBuilder(d, d);
    NE.parseHTML(info.body, null, b);
    d._ct = mime;
    return [];
  }
  const h = d.createElement('html'); d.appendChild(h);
  const head = d.createElement('head'); h.appendChild(head);
  const body = d.createElement('body'); h.appendChild(body);
  if (mime.startsWith('image/')) { const img = d.createElement('img'); img.setAttribute('src', info.url); body.appendChild(img); }
  else { const pre = d.createElement('pre'); pre.setAttribute('style', 'word-wrap: break-word; white-space: pre-wrap;'); pre.textContent = info.body; body.appendChild(pre); }
  d._ct = mime;
  return [];
}
G.__ne_boot = function (info) {
  const pi = NE.pageInfo();
  VW = pi.vw; VH = pi.vh; DPR = pi.dpr;
  G.__ne_setExec(pi.exec);
  G.__ne_setLang(pi.lang.split(',')[0]);
  OBJS.clear();
  /* scripts registered with Page.addScriptToEvaluateOnNewDocument run before the document's own,
   * against the (still empty) document that the parser then fills */
  const d = new H.HTMLDocument();
  C.setCurDoc(d);
  DOC = d;
  d._url = info.url; d._rs = 'loading';
  G.__ne_setURL(info.url);
  for (const s of info.init) { if (!s) continue; try { NE.evalScript(s, 'init-script', false); } catch (e) { W.reportError(e); } }
  const scripts = buildDocument(info, d);
  C.bumpMV();
  NE.title(DOC.title);
  PARSING = true; LOADED = false; BLK.clear();
  for (const el of DOC.querySelectorAll('link[rel]')) loadStylesheet(el);
  /* external parser scripts: fetch all up front, execute in document order */
  const queue = [];
  for (const el of scripts) {
    const kind = scriptKind(el);
    if (!kind) continue;
    const src = el.getAttribute('src');
    if (src !== null) {
      let url; try { url = new URL(src, DOC.baseURI).href; } catch (e) { continue; }
      queue.push({el, kind, url, p: fetchText(url, 'Script'), async: el.hasAttribute('async'), defer: el.hasAttribute('defer') || kind === 'module'});
    } else queue.push({el, kind, text: null, async: kind === 'module' && el.hasAttribute('async'), defer: kind === 'module' && !el.hasAttribute('async')});
  }
  for (const el of DOC.querySelectorAll('img[src],img[srcset]')) fakeImageLoad(el);
  for (const el of DOC.querySelectorAll('iframe')) { const bk = block('iframe'); setTimeout(() => { fire(el, 'load'); unblock(bk); }, 0); }
  const deferred = [];
  for (const q of queue) {
    q.el._started = true;
    if (q.async && q.p) { const bk = block('async ' + q.url); q.p.then(r => setTimeout(() => { if (r.ok) { const t = r.text; r.text = null; q.p = null; runScript(q.el, t, q.url, q.kind); fire(q.el, 'load'); } else fire(q.el, 'error'); unblock(bk); }, 0)); }
  }
  PENDING_SCRIPTS = queue.filter(q => !q.async).map(q => q);
  const runNext = async () => {
    while (PENDING_SCRIPTS.length) {
      let q = PENDING_SCRIPTS.shift();
      if (q instanceof C.Element) {
        /* written by document.write */
        const el = q, kind = scriptKind(el);
        el._started = true;
        if (!kind) continue;
        const src = el.getAttribute('src');
        q = {el, kind, url: src !== null ? new URL(src, DOC.baseURI).href : null, p: src !== null ? fetchText(new URL(src, DOC.baseURI).href, 'Script') : null};
      }
      if (q.defer) { deferred.push(q); continue; }
      await execQueued(q);
    }
    WRITE_POINT = null;
    PARSING = false;
    DOC._rs = 'interactive';
    G.__ne_perfMark('domInteractive');
    fire(DOC, 'readystatechange');
    for (const q of deferred) await execQueued(q);
    G.__ne_perfMark('domContentLoadedEventStart');
    fire(DOC, 'DOMContentLoaded', {bubbles: true});
    G.__ne_perfMark('domContentLoadedEventEnd');
    NE.title(DOC.title);
    NE.loaded('dom');
    for (const el of DOC.querySelectorAll('[autofocus]')) { doFocus(el); break; }
    maybeLoad();
  };
  /* each script runs in its own task so microtasks and I/O run in between */
  const tick = () => new Promise(r => setTimeout(r, 0));
  async function execQueued(q) {
    await tick();
    if (q.p) {
      const r = await q.p;
      q.p = null;
      await tick();
      if (r.ok) { const t = r.text; r.text = null; runScript(q.el, t, q.url, q.kind); fire(q.el, 'load'); } else fire(q.el, 'error');
    } else runScript(q.el, q.el.text, DOC._url, q.kind);
  }
  runNext().catch(e => W.reportError(e));
};
G.__ne_unload = function () {
  try { fire(G, 'pagehide', {persisted: false}, G.PageTransitionEvent); fire(G, 'unload'); } catch (e) {}
  try { G.__ne_idbFlush(); } catch (e) {}
};
G.__ne_hash = function (oldU, newU) {
  G.__ne_setURL(newU);
  setTimeout(() => { fire(G, 'popstate', {state: null}, G.PopStateEvent); fire(G, 'hashchange', {oldURL: oldU, newURL: newU}, G.HashChangeEvent); }, 0);
  const t = DOC.getElementById(decodeURIComponent(new URL(newU).hash.slice(1)));
  if (t) LAYOUT.scrollInto(t, {block: 'start'});
};
G.__ne_title = () => DOC ? DOC.title : '';

/* ================= remote objects ================= */
const OBJS = new Map();
let OID = 1;
const GROUPS = new Map();
function keep(v, group) {
  const id = '{"injectedScriptId":' + EXEC() + ',"id":' + (OID++) + '}';
  OBJS.set(id, v);
  if (group) { let g = GROUPS.get(group); if (!g) GROUPS.set(group, g = []); g.push(id); }
  if (OBJS.size > 20000) { const k = OBJS.keys().next().value; OBJS.delete(k); }
  return id;
}
const EXEC = () => NE.pageInfo().exec;
function className(v) {
  if (v === G) return 'Window';
  try { const c = v.constructor; if (c && c.name) return c.name; } catch (e) {}
  return 'Object';
}
function subtype(v) {
  if (v === null) return 'null';
  if (Array.isArray(v) || v instanceof C.NodeList || v instanceof C.HTMLCollection) return 'array';
  if (v instanceof C.Node) return 'node';
  if (v instanceof RegExp) return 'regexp';
  if (v instanceof Date) return 'date';
  if (v instanceof Map) return 'map'; if (v instanceof Set) return 'set';
  if (v instanceof WeakMap) return 'weakmap'; if (v instanceof WeakSet) return 'weakset';
  if (v instanceof Error) return 'error';
  if (v instanceof Promise) return 'promise';
  if (ArrayBuffer.isView(v)) return 'typedarray';
  if (v instanceof ArrayBuffer) return 'arraybuffer';
  return undefined;
}
function nodeDesc(n) {
  if (n.nodeType === 1) { let s = n._ln; const id = n.getAttribute('id'); if (id) s += '#' + id; const c = n.getAttribute('class'); if (c) s += '.' + c.trim().split(/\s+/).join('.'); return s; }
  return n.nodeName;
}
function describe(v, st) {
  if (typeof v === 'function') { let s; try { s = Function.prototype.toString.call(v); } catch (e) { s = 'function'; } return s.length > 200 ? s.slice(0, 200) + '…' : s; }
  if (st === 'node') return nodeDesc(v);
  if (st === 'array') return className(v) + '(' + v.length + ')';
  if (st === 'error') return (v.stack ? String(v.name || 'Error') + ': ' + v.message + '\n' + v.stack : String(v));
  if (st === 'regexp') return String(v);
  if (st === 'date') return String(v);
  if (st === 'map' || st === 'set') return className(v) + '(' + v.size + ')';
  return className(v);
}
function preview(v, st) {
  const props = [];
  let overflow = false;
  try {
    const keys = st === 'array' ? [...Array(Math.min(v.length, 100)).keys()].map(String) : Object.keys(v);
    for (const k of keys) {
      if (props.length >= 5) { overflow = true; break; }
      let x; try { x = v[k]; } catch (e) { continue; }
      const t = typeof x;
      props.push({name: k, type: x === null ? 'object' : t === 'bigint' ? 'bigint' : t, value: t === 'object' && x ? (Array.isArray(x) ? 'Array(' + x.length + ')' : className(x)) : t === 'function' ? '' : String(x), subtype: x === null ? 'null' : t === 'object' ? subtype(x) : undefined});
    }
  } catch (e) {}
  return {type: 'object', subtype: st, description: describe(v, st), overflow, properties: props};
}
function jsonValue(v) {
  if (v === undefined) return undefined;
  if (v instanceof C.Node) return {};
  const s = JSON.stringify(v, function (k, x) { if (x instanceof C.Node) return {}; if (x === G) return {}; if (typeof x === 'bigint') return Number(x); return x; });
  return s === undefined ? undefined : JSON.parse(s);
}
function remote(v, byValue, withPreview, group) {
  const t = typeof v;
  if (v === undefined) return {type: 'undefined'};
  if (v === null) return {type: 'object', subtype: 'null', value: null};
  if (t === 'number') { if (Number.isNaN(v) || !isFinite(v) || Object.is(v, -0)) return {type: 'number', unserializableValue: Object.is(v, -0) ? '-0' : String(v), description: Object.is(v, -0) ? '-0' : String(v)}; return {type: 'number', value: v, description: String(v)}; }
  if (t === 'string' || t === 'boolean') return {type: t, value: v};
  if (t === 'bigint') return {type: 'bigint', unserializableValue: v + 'n', description: v + 'n'};
  if (t === 'symbol') return {type: 'symbol', description: v.toString(), objectId: keep(v, group)};
  const st = t === 'function' ? undefined : subtype(v);
  if (byValue) {
    if (t === 'function') return {type: 'function', value: {}};
    let val;
    try { val = jsonValue(v); } catch (e) { throw new Error(/circular|cyclic/i.test(e.message) ? 'Object reference chain is too long' : e.message); }
    const r = {type: 'object', value: val === undefined ? {} : val};
    if (st) r.subtype = st;
    if (st === 'node' || st === 'error' || st === 'date' || st === 'regexp') { r.description = describe(v, st); r.className = className(v); }
    return r;
  }
  const r = {type: t === 'function' ? 'function' : 'object', className: t === 'function' ? 'Function' : className(v), description: describe(v, st), objectId: keep(v, group)};
  if (st) r.subtype = st;
  if (withPreview && t === 'object') r.preview = preview(v, st);
  return r;
}
G.__ne_remote = (v, byValue, prev, group) => {
  if (group === null) { const r = remote(v, byValue, prev, '__drop'); dropGroup('__drop'); if (r.objectId) delete r.objectId; return r; }
  const r = remote(v, byValue, prev, group);
  capGroup(group, 200);
  return r;
};
function dropGroup(g) { const a = GROUPS.get(g); if (a) for (const id of a) OBJS.delete(id); GROUPS.delete(g); }
function capGroup(g, n) { const a = GROUPS.get(g); if (a && a.length > n) for (const id of a.splice(0, a.length - n)) OBJS.delete(id); }
function excDetails(e, text) {
  const msg = e instanceof Error ? (e.name || 'Error') + ': ' + e.message : String(e);
  let line = 0, col = 0, url = '';
  const m = e && e.stack ? /\(?([^()\s]+):(\d+)(?::(\d+))?\)?/.exec(String(e.stack)) : null;
  if (m) { url = m[1]; line = (+m[2] || 1) - 1; col = (+m[3] || 1) - 1; }
  let ex;
  try { ex = remote(e, false, false, 'exceptions'); capGroup('exceptions', 100); } catch (x) { ex = {type: 'string', value: msg}; }
  if (e instanceof Error) ex.description = msg + (e.stack ? '\n' + e.stack : '');
  return {exceptionId: OID++, text: text || 'Uncaught', lineNumber: line, columnNumber: col, scriptId: '0', url, exception: ex, executionContextId: EXEC(), stackTrace: {callFrames: []}};
}
G.__ne_emitException = (e, text) => {
  const d = excDetails(e, text);
  const params = JSON.stringify({timestamp: Date.now(), exceptionDetails: d});
  NE.emit('Runtime', 'Runtime.exceptionThrown', params);
};
function lookup(id) {
  if (!OBJS.has(id)) throw new Error('Could not find object with given id');
  return OBJS.get(id);
}
function callArg(a) {
  if (!a) return undefined;
  if ('objectId' in a) return lookup(a.objectId);
  if ('unserializableValue' in a) { const u = a.unserializableValue; return u === 'NaN' ? NaN : u === 'Infinity' ? Infinity : u === '-Infinity' ? -Infinity : u === '-0' ? -0 : /n$/.test(u) ? BigInt(u.slice(0, -1)) : undefined; }
  return a.value;
}
function finishEval(run, p, token) {
  let v;
  try { v = run(); } catch (e) { return JSON.stringify({result: safeRemote(e, false, p), exceptionDetails: excDetails(e)}); }
  if (p.awaitPromise && v && typeof v.then === 'function') {
    Promise.resolve(v).then(x => { NE.reply(token, packResult(x, p)); }, e => { NE.reply(token, JSON.stringify({result: safeRemote(e, false, p), exceptionDetails: excDetails(e, 'Uncaught (in promise)')})); });
    return undefined;
  }
  return packResult(v, p);
}
function safeRemote(v, byValue, p) { try { return remote(v, byValue, p.generatePreview, p.objectGroup); } catch (e) { return {type: 'object', description: String(v)}; } }
function packResult(v, p) {
  try { return JSON.stringify({result: remote(v, !!p.returnByValue, !!p.generatePreview, p.objectGroup)}); }
  catch (e) { return JSON.stringify({result: {type: 'undefined'}, exceptionDetails: excDetails(new Error(e.message === 'Object reference chain is too long' ? 'Object reference chain is too long' : "Object couldn't be returned by value (" + e.message + ')'))}); }
}
const BINDINGS = new Set();

/* ================= DOM domain ids ================= */
const NODE_IDS = new Map(), ID_NODES = new Map();
let NID = 1;
function nid(n) { let i = NODE_IDS.get(n); if (!i) { i = NID++; NODE_IDS.set(n, i); ID_NODES.set(i, n); } return i; }
function byNodeId(p) {
  if (p.objectId) return lookup(p.objectId);
  const i = p.nodeId || p.backendNodeId;
  const n = ID_NODES.get(i);
  if (!n) throw new Error('Could not find node with given id');
  return n;
}
function domNode(n, depth) {
  const o = {nodeId: nid(n), backendNodeId: nid(n), nodeType: n.nodeType, nodeName: n.nodeName, localName: n.localName || '', nodeValue: n.nodeType === 3 || n.nodeType === 8 ? n._d : ''};
  if (n._p) o.parentId = nid(n._p);
  if (n.nodeType === 1) { o.attributes = n._a ? n._a.slice() : []; }
  if (n.nodeType === 9) { o.documentURL = n._url; o.baseURL = n._url; o.xmlVersion = ''; o.compatibilityMode = 'NoQuirksMode'; }
  if (n.nodeType === 10) { o.publicId = ''; o.systemId = ''; }
  if (n._f !== undefined) {
    let k = 0; for (let c = n._f; c; c = c._n) k++;
    o.childNodeCount = k;
    if (depth !== 0 && n._f) { o.children = []; for (let c = n._f; c; c = c._n) o.children.push(domNode(c, depth < 0 ? -1 : depth - 1)); }
  }
  if (n._shadow) o.shadowRoots = [Object.assign(domNode(n._shadow, depth), {shadowRootType: n._shadow.mode})];
  if (n._tpl) o.templateContent = domNode(n._tpl, depth);
  return o;
}
function quad(r) { return [r.left, r.top, r.right, r.top, r.right, r.bottom, r.left, r.bottom]; }

/* ================= CDP dispatcher ================= */
const unsupported = m => { throw new Error("'" + m + "' wasn't found (slimium-native)"); };
G.__ne_cdp = function (method, paramsJson, token) {
  const p = JSON.parse(paramsJson || '{}');
  switch (method) {
    case 'Runtime.evaluate': {
      if (p.contextId && p.contextId !== EXEC()) throw new Error('Cannot find context with specified id');
      return finishEval(() => (0, eval)(String(p.expression)), p, token);
    }
    case 'Runtime.callFunctionOn': {
      const self = p.objectId ? lookup(p.objectId) : undefined;
      const args = (p.arguments || []).map(callArg);
      return finishEval(() => { const f = (0, eval)('(' + p.functionDeclaration + ')'); if (typeof f !== 'function') throw new TypeError('Given expression does not evaluate to a function'); return f.apply(self, args); }, p, token);
    }
    case 'Runtime.awaitPromise': return finishEval(() => lookup(p.promiseObjectId), Object.assign({}, p, {awaitPromise: true}), token);
    case 'Runtime.getProperties': {
      const o = lookup(p.objectId);
      const result = [];
      const names = p.ownProperties === false ? (() => { const s = new Set(); for (let x = o; x; x = Object.getPrototypeOf(x)) for (const k of Object.getOwnPropertyNames(x)) s.add(k); return [...s]; })() : Object.getOwnPropertyNames(o);
      for (const k of names.slice(0, 2000)) {
        let d; try { d = Object.getOwnPropertyDescriptor(o, k); } catch (e) { continue; }
        const r = {name: k, configurable: !d || d.configurable, enumerable: !d || d.enumerable, isOwn: !!d};
        if (d && d.get) { r.get = remote(d.get, false); if (d.set) r.set = remote(d.set, false); }
        else { let v; try { v = o[k]; } catch (e) { v = undefined; } r.value = remote(v, false, !!p.generatePreview); r.writable = !d || !!d.writable; }
        if (p.accessorPropertiesOnly && !(d && d.get)) continue;
        result.push(r);
      }
      return JSON.stringify({result, internalProperties: []});
    }
    case 'Runtime.releaseObject': OBJS.delete(p.objectId); return '{}';
    case 'Runtime.releaseObjectGroup': { const g = GROUPS.get(p.objectGroup); if (g) for (const id of g) OBJS.delete(id); GROUPS.delete(p.objectGroup); return '{}'; }
    case 'Runtime.discardConsoleEntries': return '{}';
    case 'Runtime.__replayConsole': G.__ne_consoleReplay(); return '{}';
    case 'Runtime.globalLexicalScopeNames': return JSON.stringify({names: []});
    case 'Runtime.compileScript': { try { new Function(p.expression); return JSON.stringify(p.persistScript ? {scriptId: String(OID++)} : {}); } catch (e) { return JSON.stringify({exceptionDetails: excDetails(e)}); } }
    case 'Runtime.addBinding': {
      const name = p.name;
      BINDINGS.add(name);
      G[name] = function (payload) { NE.emit('Runtime', 'Runtime.bindingCalled', JSON.stringify({name, payload: String(payload), executionContextId: EXEC()})); };
      return '{}';
    }
    case 'Runtime.removeBinding': BINDINGS.delete(p.name); delete G[p.name]; return '{}';
    case 'Runtime.getIsolateId': return JSON.stringify({id: 'ne-' + NE.pageInfo().id});
    case 'Page.getLayoutMetrics': {
      const h = Math.max(LAYOUT.height(), VH);
      const vp = {pageX: SX, pageY: SY, clientWidth: VW, clientHeight: VH};
      const vv = {offsetX: 0, offsetY: 0, pageX: SX, pageY: SY, clientWidth: VW, clientHeight: VH, scale: 1, zoom: 1};
      const cs = {x: 0, y: 0, width: VW, height: h};
      return JSON.stringify({layoutViewport: vp, visualViewport: vv, contentSize: cs, cssLayoutViewport: vp, cssVisualViewport: vv, cssContentSize: cs});
    }
    case 'Page.handleJavaScriptDialog': G.__ne_dialogPolicy({accept: !!p.accept, promptText: p.promptText}); return '{}';
    case 'Page.setDocumentContent': { const doc = DOC; while (doc._f) C.remove(doc._f); const b = C.makeBuilder(doc, doc); NE.parseHTML(String(p.html || ''), null, b); C.bumpMV(); return '{}'; }
    case 'Page.getAppManifest': return JSON.stringify({url: '', errors: [], data: ''});
    case 'Page.getInstallabilityErrors': return JSON.stringify({installabilityErrors: []});
    case 'Page.createIsolatedWorld': return JSON.stringify({executionContextId: EXEC()});
    case 'Input.dispatchMouseEvent': mouse(p); return '{}';
    case 'Input.dispatchKeyEvent': key(p); return '{}';
    case 'Input.insertText': insertText(String(p.text || '')); return '{}';
    case 'Input.imeSetComposition': return '{}';
    case 'Input.dispatchTouchEvent': touch(p); return '{}';
    case 'Input.emulateTouchFromMouseEvent': mouse(Object.assign({}, p, {type: p.type === 'mouseWheel' ? 'mouseWheel' : p.type})); return '{}';
    case 'Input.setIgnoreInputEvents': case 'Input.setInterceptDrags': return '{}';
    case 'Input.synthesizeTapGesture': { const x = p.x, y = p.y; mouse({type: 'mouseMoved', x, y}); mouse({type: 'mousePressed', x, y, button: 'left', buttons: 1, clickCount: 1}); mouse({type: 'mouseReleased', x, y, button: 'left', clickCount: 1}); return '{}'; }
    case 'Input.synthesizeScrollGesture': G.scrollBy(-(p.xDistance || 0), -(p.yDistance || 0)); return '{}';
    case 'DOM.getDocument': return JSON.stringify({root: domNode(DOC, p.depth === undefined ? 1 : p.depth)});
    case 'DOM.getFlattenedDocument': return JSON.stringify({nodes: [...DOC.querySelectorAll('*')].map(n => domNode(n, 0))});
    case 'DOM.requestChildNodes': return '{}';
    case 'DOM.querySelector': { const r = byNodeId(p).querySelector(p.selector); return JSON.stringify({nodeId: r ? nid(r) : 0}); }
    case 'DOM.querySelectorAll': return JSON.stringify({nodeIds: [...byNodeId(p).querySelectorAll(p.selector)].map(nid)});
    case 'DOM.getOuterHTML': { const n = byNodeId(p); return JSON.stringify({outerHTML: n.nodeType === 9 ? C.serialize(n) : n.outerHTML !== undefined ? n.outerHTML : C.serialize(n)}); }
    case 'DOM.setOuterHTML': { byNodeId(p).outerHTML = p.outerHTML; return '{}'; }
    case 'DOM.resolveNode': return JSON.stringify({object: remote(byNodeId(p), false, false, p.objectGroup)});
    case 'DOM.describeNode': return JSON.stringify({node: domNode(byNodeId(p), p.depth === undefined ? 0 : p.depth)});
    case 'DOM.requestNode': return JSON.stringify({nodeId: nid(lookup(p.objectId))});
    case 'DOM.pushNodesByBackendIdsToFrontend': return JSON.stringify({nodeIds: p.backendNodeIds});
    case 'DOM.getBoxModel': { const n = byNodeId(p); const r = n.getBoundingClientRect(); if (!r.width && !r.height) throw new Error('Could not compute box model.'); const q = quad(r); return JSON.stringify({model: {content: q, padding: q, border: q, margin: q, width: r.width, height: r.height}}); }
    case 'DOM.getContentQuads': { const n = byNodeId(p); const r = n.getBoundingClientRect(); return JSON.stringify({quads: r.width || r.height ? [quad(r)] : []}); }
    case 'DOM.scrollIntoViewIfNeeded': byNodeId(p).scrollIntoViewIfNeeded(); return '{}';
    case 'DOM.focus': doFocus(byNodeId(p)); return '{}';
    case 'DOM.setAttributeValue': byNodeId(p).setAttribute(p.name, p.value); return '{}';
    case 'DOM.setAttributesAsText': { const n = byNodeId(p); const f = C.parseFragment('<x ' + p.text + '>', DOC.body); const x = f.firstChild; if (x && x._a) for (let i = 0; i < x._a.length; i += 2) n.setAttribute(x._a[i], x._a[i + 1]); return '{}'; }
    case 'DOM.removeAttribute': byNodeId(p).removeAttribute(p.name); return '{}';
    case 'DOM.removeNode': byNodeId(p).remove(); return '{}';
    case 'DOM.setNodeValue': byNodeId(p).nodeValue = p.value; return '{}';
    case 'DOM.getAttributes': { const n = byNodeId(p); return JSON.stringify({attributes: n._a ? n._a.slice() : []}); }
    case 'DOM.getNodeForLocation': { const n = LAYOUT.hit(p.x, p.y); if (!n) throw new Error('No node found at given location'); return JSON.stringify({backendNodeId: nid(n), nodeId: nid(n), frameId: NE.pageInfo().id}); }
    case 'DOM.getFrameOwner': throw new Error('Frame with the given id does not belong to the target.');
    case 'DOM.performSearch': { const r = [...DOC.querySelectorAll('*')].filter(n => { try { return n.matches(p.query); } catch (e) { return n.outerHTML.includes(p.query); } }); G.__ne_search = r; return JSON.stringify({searchId: '1', resultCount: r.length}); }
    case 'DOM.getSearchResults': return JSON.stringify({nodeIds: (G.__ne_search || []).slice(p.fromIndex, p.toIndex).map(nid)});
    case 'DOM.discardSearchResults': G.__ne_search = null; return '{}';
    case 'DOM.markUndoableState': case 'DOM.undo': case 'DOM.redo': case 'DOM.highlightNode': case 'DOM.hideHighlight': return '{}';
    case 'DOMStorage.getDOMStorageItems': { const s = p.storageId && p.storageId.isLocalStorage === false ? G.sessionStorage : G.localStorage; const e = []; for (let i = 0; i < s.length; i++) { const k = s.key(i); e.push([k, s.getItem(k)]); } return JSON.stringify({entries: e}); }
    case 'DOMStorage.setDOMStorageItem': { const s = p.storageId && p.storageId.isLocalStorage === false ? G.sessionStorage : G.localStorage; s.setItem(p.key, p.value); return '{}'; }
    case 'DOMStorage.removeDOMStorageItem': { const s = p.storageId && p.storageId.isLocalStorage === false ? G.sessionStorage : G.localStorage; s.removeItem(p.key); return '{}'; }
    case 'DOMStorage.clear': { const s = p.storageId && p.storageId.isLocalStorage === false ? G.sessionStorage : G.localStorage; s.clear(); return '{}'; }
    case 'Accessibility.getFullAXTree': case 'Accessibility.getPartialAXTree': {
      const nodes = [];
      for (const n of DOC.querySelectorAll('*')) { if (!LAYOUT.rendered(n)) continue; const role = n.getAttribute('role') || ({a: 'link', button: 'button', input: 'textbox', select: 'combobox', textarea: 'textbox', h1: 'heading', h2: 'heading', h3: 'heading', img: 'img', li: 'listitem', ul: 'list', ol: 'list', form: 'form', nav: 'navigation', main: 'main', table: 'table'}[n._ln] || 'generic'); nodes.push({nodeId: String(nid(n)), ignored: false, role: {type: 'role', value: role}, name: {type: 'computedString', value: (n.getAttribute('aria-label') || (n._ln === 'img' ? n.getAttribute('alt') : n.textContent) || '').trim().slice(0, 200)}, backendDOMNodeId: nid(n), childIds: []}); }
      return JSON.stringify({nodes});
    }
    case 'Emulation.setDeviceMetricsOverride': case 'Emulation.clearDeviceMetricsOverride': {
      const pi = NE.pageInfo();
      const changed = pi.vw !== VW || pi.vh !== VH;
      VW = pi.vw; VH = pi.vh; DPR = pi.dpr;
      if (changed) { mediaChanged(); setTimeout(() => fire(G, 'resize'), 0); }
      return '{}';
    }
    case 'Emulation.setUserAgentOverride': case 'Network.setUserAgentOverride': G.__ne_uaOverride = p.userAgent || null; if (p.acceptLanguage) G.__ne_setLang(p.acceptLanguage.split(',')[0]); return '{}';
    case 'Emulation.setGeolocationOverride': G.__ne_geo = p.latitude !== undefined ? {latitude: p.latitude, longitude: p.longitude, accuracy: p.accuracy || 1, altitude: null, altitudeAccuracy: null, heading: null, speed: null} : null; return '{}';
    case 'Emulation.clearGeolocationOverride': G.__ne_geo = null; return '{}';
    case 'Emulation.setEmulatedMedia': for (const f of p.features || []) { if (f.name === 'prefers-color-scheme') MEDIA.colorScheme = f.value || 'light'; if (f.name === 'prefers-reduced-motion') MEDIA.reducedMotion = f.value === 'reduce'; } mediaChanged(); return '{}';
    case 'Emulation.setLocaleOverride': if (p.locale) G.__ne_setLang(p.locale); return '{}';
    case 'Network.__online': G.__ne_offline = !!p.offline; setTimeout(() => fire(G, p.offline ? 'offline' : 'online'), 0); return '{}';
    default:
      if (method.startsWith('Emulation.')) return '{}';
      return unsupported(method);
  }
};
})();

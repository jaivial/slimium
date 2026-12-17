/* slimium-native dom.js, part 2: Document, HTML element classes, forms. */
'use strict';
(function () {
const G = globalThis;
const C = G.__ne_core;
const setTimeout = (f, ms, ...a) => C.timeout(f, ms, ...a);
const Promise = G.Promise;
const {hide, Node, Element, Text, Comment, DocumentFragment, DocumentType, HTMLCollection, NodeList, mkList, mixin, parentOps, insert, remove, next, fire, dispatch, defineOn, ONEVENTS, HTML_NS, SVG_NS, DOMEx, styleProxy, CSSStyleDeclaration, DOMTokenList} = C;

/* ---------- Document ---------- */
class Document extends Node {
  constructor() {
    super();
    hide(this, '_f', null); hide(this, '_l', null); hide(this, '_ver', 0); hide(this, '_doc', this);
    hide(this, '_ids', null); hide(this, '_idsv', 0); hide(this, '_active', null); hide(this, '_rs', 'complete');
    hide(this, '_url', 'about:blank'); hide(this, '_ct', 'text/html'); hide(this, '_cs', null); hide(this, '_title', null);
  }
  get nodeType() { return 9; } get nodeName() { return '#document'; }
  get documentElement() { let c = this._f; while (c && c.nodeType !== 1) c = c._n; return c || null; }
  get head() { const h = this.documentElement; if (!h) return null; for (let c = h._f; c; c = c._n) if (c._ln === 'head') return c; return null; }
  get body() { const h = this.documentElement; if (!h) return null; for (let c = h._f; c; c = c._n) if (c._ln === 'body' || c._ln === 'frameset') return c; return null; }
  set body(b) { const h = this.documentElement; const o = this.body; if (o) h.replaceChild(b, o); else h.appendChild(b); }
  get doctype() { for (let c = this._f; c; c = c._n) if (c.nodeType === 10) return c; return null; }
  get URL() { return this._url; } get documentURI() { return this._url; }
  get baseURI() { const b = this.querySelector('base[href]'); return b ? new URL(b.getAttribute('href'), this._url).href : this._url; }
  get contentType() { return this._ct; }
  get characterSet() { return 'UTF-8'; } get charset() { return 'UTF-8'; } get inputEncoding() { return 'UTF-8'; }
  get compatMode() { return this.doctype ? 'CSS1Compat' : 'BackCompat'; }
  get readyState() { return this._rs; }
  get visibilityState() { return 'visible'; } get hidden() { return false; }
  get webkitVisibilityState() { return 'visible'; } get webkitHidden() { return false; }
  get fullscreenElement() { return null; } get fullscreenEnabled() { return false; } get pointerLockElement() { return null; } get pictureInPictureElement() { return null; }
  get defaultView() { return this === G.document ? G : null; }
  get ownerDocument() { return null; }
  get location() { return this === G.document ? G.location : null; } set location(v) { G.location.href = v; }
  get domain() { try { return new URL(this._url).hostname; } catch (e) { return ''; } } set domain(v) {}
  get referrer() { return this._ref || ''; }
  get lastModified() { const d = new Date(); const p = n => String(n).padStart(2, '0'); return p(d.getMonth() + 1) + '/' + p(d.getDate()) + '/' + d.getFullYear() + ' ' + p(d.getHours()) + ':' + p(d.getMinutes()) + ':' + p(d.getSeconds()); }
  get cookie() { return this === G.document ? C.NE.cookie(this._url) : ''; }
  set cookie(v) { if (this === G.document) C.NE.setCookie(this._url, String(v)); }
  get title() {
    const d = this.documentElement;
    if (d && d._ns === SVG_NS) { for (let c = d._f; c; c = c._n) if (c._ln === 'title') return c.textContent; return ''; }
    const t = this.querySelector('title');
    return t ? t.textContent.replace(/[ \t\n\f\r]+/g, ' ').trim() : '';
  }
  set title(v) {
    let t = this.querySelector('title');
    if (!t) { const h = this.head; if (!h) return; t = this.createElement('title'); h.appendChild(t); }
    t.textContent = v;
  }
  get dir() { const d = this.documentElement; return d ? d.getAttribute('dir') || '' : ''; } set dir(v) { const d = this.documentElement; if (d) d.setAttribute('dir', v); }
  get activeElement() { const a = this._active; return a && a.isConnected ? a : this.body || this.documentElement; }
  hasFocus() { return true; }
  get designMode() { return 'off'; } set designMode(v) {}
  get currentScript() { return this._cs; }
  get scrollingElement() { return this.documentElement; }
  get forms() { return mkList(HTMLCollection, this.querySelectorAll('form')); }
  get images() { return mkList(HTMLCollection, this.querySelectorAll('img')); }
  get links() { return mkList(HTMLCollection, this.querySelectorAll('a[href],area[href]')); }
  get scripts() { return mkList(HTMLCollection, this.querySelectorAll('script')); }
  get anchors() { return mkList(HTMLCollection, this.querySelectorAll('a[name]')); }
  get embeds() { return mkList(HTMLCollection, this.querySelectorAll('embed')); }
  get plugins() { return this.embeds; }
  get all() { return mkList(HTMLCollection, this.querySelectorAll('*')); }
  get styleSheets() { return G.__ne_css ? G.__ne_css.sheets(this) : []; }
  get adoptedStyleSheets() { return []; } set adoptedStyleSheets(v) {}
  get fonts() { return FONTS; }
  get implementation() { return IMPL; }
  get timeline() { return {currentTime: G.performance.now()}; }
  getElementById(id) {
    id = String(id);
    if (!this._ids || this._idsv !== C.MV) {
      const m = new Map();
      for (let n = this._f; n; n = next(n, this)) if (n.nodeType === 1 && n._a) { const v = n.getAttribute('id'); if (v && !m.has(v)) m.set(v, n); }
      this._ids = m; this._idsv = C.MV;
    }
    return this._ids.get(id) || null;
  }
  getElementsByName(n) { const a = []; for (let e = this._f; e; e = next(e, this)) if (e.nodeType === 1 && e.getAttribute('name') === String(n)) a.push(e); return mkList(NodeList, a); }
  createElement(tag, opt) {
    tag = String(tag);
    if (!/^[A-Za-z][^\s\/>\x00]*$/.test(tag)) throw DOMEx("Failed to execute 'createElement' on 'Document': The tag name provided ('" + tag + "') is not a valid name.", 'InvalidCharacterError');
    return this.createElementNS(HTML_NS, this._ct === 'text/html' ? tag.toLowerCase() : tag, opt);
  }
  createElementNS(ns, tag, opt) {
    tag = String(tag);
    const ln = tag.includes(':') ? tag.slice(tag.indexOf(':') + 1) : tag;
    ns = ns === null || ns === undefined || ns === '' ? null : String(ns);
    const prev = C.CUR_DOC; C.setCurDoc(this);
    let e;
    try {
      const def = ns === HTML_NS && G.__ne_ce ? G.__ne_ce(ln, opt) : null;
      if (def) { e = def; }
      else {
        const K = ns === HTML_NS ? (HTML_CLASSES[ln] || (ln.includes('-') ? HTMLElement : HTMLUnknownElement)) : ns === SVG_NS ? (ln === 'svg' ? SVGSVGElement : SVGElement) : Element;
        e = new K();
        e._ln = ln;
      }
      e._ns = ns;
      if (ln === 'template' && ns === HTML_NS) hide(e, '_tpl', this.createDocumentFragment());
    } finally { C.setCurDoc(prev); }
    return e;
  }
  createTextNode(d) { const prev = C.CUR_DOC; C.setCurDoc(this); const t = new Text(d); C.setCurDoc(prev); return t; }
  createComment(d) { const prev = C.CUR_DOC; C.setCurDoc(this); const t = new Comment(d); C.setCurDoc(prev); return t; }
  createCDATASection(d) { const t = this.createTextNode(d); return t; }
  createProcessingInstruction(t, d) { const p = new G.ProcessingInstruction(); p.target = t; p._d = d; p._doc = this; return p; }
  createDocumentFragment() { const prev = C.CUR_DOC; C.setCurDoc(this); const f = new DocumentFragment(); C.setCurDoc(prev); return f; }
  createAttribute(n) { const a = new C.Attr(null, String(n).toLowerCase()); return a; }
  createAttributeNS(ns, n) { return new C.Attr(null, String(n), ns); }
  createEvent(t) {
    t = String(t).toLowerCase();
    const K = /^(mouseevents?|mouseevent)$/.test(t) ? G.MouseEvent : /^keyboardevents?$/.test(t) ? G.KeyboardEvent : /^customevent$/.test(t) ? G.CustomEvent : /^uievents?$/.test(t) ? G.UIEvent : /^focusevent$/.test(t) ? G.FocusEvent : G.Event;
    const e = new K(''); return e;
  }
  createRange() { return new G.Range(this); }
  createTreeWalker(root, what, filter) { return new TreeWalker(root, what, filter); }
  createNodeIterator(root, what, filter) { return new NodeIterator(root, what, filter); }
  importNode(n, deep) { const c = n.cloneNode(!!deep); C.insert(this.createDocumentFragment(), c, null); remove(c); return c; }
  adoptNode(n) { if (n._p) remove(n); n._doc = this; return n; }
  getSelection() { return G.getSelection(); }
  elementFromPoint(x, y) { return G.__ne_layout.hit(x, y); }
  elementsFromPoint(x, y) { const e = this.elementFromPoint(x, y); const a = []; for (let n = e; n && n.nodeType === 1; n = n._p) a.push(n); return a; }
  caretRangeFromPoint() { return null; } caretPositionFromPoint() { return null; }
  execCommand(cmd, ui, val) { return G.__ne_input ? G.__ne_input.execCommand(String(cmd), val) : false; }
  queryCommandSupported() { return true; } queryCommandEnabled() { return true; } queryCommandState() { return false; } queryCommandValue() { return ''; }
  open() { while (this._f) remove(this._f); this._writing = true; return this; }
  close() { if (this._writing) { this._writing = false; } }
  write(...s) { G.__ne_boot_api.docWrite(this, s.join('')); }
  writeln(...s) { this.write(s.join('') + '\n'); }
  exitFullscreen() { return Promise.resolve(); } exitPointerLock() {}
  hasStorageAccess() { return Promise.resolve(true); } requestStorageAccess() { return Promise.resolve(); }
  startViewTransition(cb) { const p = Promise.resolve().then(() => cb && cb()); return {finished: p, ready: p, updateCallbackDone: p, skipTransition() {}}; }
  _clone() { return this.implementation.createHTMLDocument(''); }
  get firstElementChild() { return this.documentElement; }
}
mixin(Document, parentOps);
defineOn(Document.prototype, ONEVENTS.concat(['DOMContentLoaded', 'visibilitychange', 'readystatechange', 'pointerlockchange', 'fullscreenchange']));
class HTMLDocument extends Document {}
class XMLDocument extends Document {}
G.Document = Document; G.HTMLDocument = HTMLDocument; G.XMLDocument = XMLDocument;

const FONTS = {ready: Promise.resolve(), status: 'loaded', check() { return true; }, load() { return Promise.resolve([]); }, add() {}, delete() {}, clear() {}, forEach() {}, addEventListener() {}, removeEventListener() {}, size: 0, onloadingdone: null, [Symbol.iterator]: function* () {}};
const IMPL = {
  createHTMLDocument(title) {
    const d = new HTMLDocument();
    d._url = 'about:blank';
    const prev = C.CUR_DOC; C.setCurDoc(d);
    d.appendChild(new DocumentType('html'));
    const h = d.createElement('html'); d.appendChild(h);
    const hd = d.createElement('head'); h.appendChild(hd);
    if (title !== undefined) { const t = d.createElement('title'); t.textContent = title; hd.appendChild(t); }
    h.appendChild(d.createElement('body'));
    C.setCurDoc(prev);
    return d;
  },
  createDocument(ns, qn) { const d = new XMLDocument(); d._ct = 'application/xml'; if (qn) d.appendChild(d.createElementNS(ns, qn)); return d; },
  createDocumentType(n) { return new DocumentType(n); },
  hasFeature() { return true; },
};

/* TreeWalker / NodeIterator */
const NodeFilter = {FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3, SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_ATTRIBUTE: 2, SHOW_TEXT: 4, SHOW_CDATA_SECTION: 8, SHOW_PROCESSING_INSTRUCTION: 64, SHOW_COMMENT: 128, SHOW_DOCUMENT: 256, SHOW_DOCUMENT_TYPE: 512, SHOW_DOCUMENT_FRAGMENT: 1024};
G.NodeFilter = NodeFilter;
function acceptNode(w, n) {
  if (!((1 << (n.nodeType - 1)) & w.whatToShow)) return 3;
  const f = w.filter;
  if (!f) return 1;
  const r = typeof f === 'function' ? f(n) : f.acceptNode(n);
  return r === undefined ? 1 : r;
}
class TreeWalker {
  constructor(root, what, filter) { this.root = root; this.whatToShow = what === undefined ? 0xFFFFFFFF : what >>> 0; this.filter = filter || null; this.currentNode = root; }
  parentNode() { let n = this.currentNode; while (n && n !== this.root) { n = n._p; if (n && acceptNode(this, n) === 1) return (this.currentNode = n); } return null; }
  firstChild() { return this._kid(true); } lastChild() { return this._kid(false); }
  _kid(first) {
    let n = first ? this.currentNode._f : this.currentNode._l;
    while (n) {
      const r = acceptNode(this, n);
      if (r === 1) return (this.currentNode = n);
      if (r === 3 && (first ? n._f : n._l)) { n = first ? n._f : n._l; continue; }
      while (n) { const s = first ? n._n : n._v; if (s) { n = s; break; } const p = n._p; if (!p || p === this.root || p === this.currentNode) return null; n = p; }
    }
    return null;
  }
  nextSibling() { return this._sib(true); } previousSibling() { return this._sib(false); }
  _sib(fwd) {
    let n = this.currentNode;
    if (n === this.root) return null;
    for (;;) {
      let s = fwd ? n._n : n._v;
      while (s) {
        const r = acceptNode(this, s);
        if (r === 1) return (this.currentNode = s);
        const k = fwd ? s._f : s._l;
        if (r === 3 && k) { s = k; continue; }
        s = fwd ? s._n : s._v;
      }
      n = n._p;
      if (!n || n === this.root || acceptNode(this, n) === 1) return null;
    }
  }
  nextNode() {
    let n = this.currentNode;
    for (;;) {
      let r = 1;
      while (r !== 2 && n._f) { n = n._f; r = acceptNode(this, n); if (r === 1) return (this.currentNode = n); }
      let s = null;
      for (let t = n; t && t !== this.root; t = t._p) { if (t._n) { s = t._n; break; } }
      if (!s) return null;
      n = s;
      r = acceptNode(this, n);
      if (r === 1) return (this.currentNode = n);
      if (r === 2) { /* skip subtree */ let t = n; let s2 = null; for (; t && t !== this.root; t = t._p) if (t._n) { s2 = t._n; break; } if (!s2) return null; n = s2; r = acceptNode(this, n); if (r === 1) return (this.currentNode = n); }
    }
  }
  previousNode() {
    let n = this.currentNode;
    while (n !== this.root) {
      let s = n._v;
      while (s) {
        let r = acceptNode(this, s);
        while (r !== 2 && s._l) { s = s._l; r = acceptNode(this, s); }
        if (r === 1) return (this.currentNode = s);
        n = s; s = n._v;
      }
      if (n === this.root || !n._p) return null;
      n = n._p;
      if (acceptNode(this, n) === 1) return (this.currentNode = n);
    }
    return null;
  }
}
class NodeIterator {
  constructor(root, what, filter) { this.root = root; this.whatToShow = what === undefined ? 0xFFFFFFFF : what >>> 0; this.filter = filter || null; this.referenceNode = root; this._before = true; }
  nextNode() {
    let n = this.referenceNode, before = this._before;
    for (;;) {
      if (!before) { n = next(n, this.root); if (!n) return null; }
      before = false;
      if (acceptNode(this, n) === 1) { this.referenceNode = n; this._before = false; return n; }
    }
  }
  previousNode() {
    let n = this.referenceNode, before = this._before;
    for (;;) {
      if (before) {
        if (n === this.root) return null;
        if (n._v) { n = n._v; while (n._l) n = n._l; } else n = n._p;
      }
      before = true;
      if (acceptNode(this, n) === 1) { this.referenceNode = n; this._before = true; return n; }
    }
  }
  detach() {}
}
G.TreeWalker = TreeWalker; G.NodeIterator = NodeIterator;

/* ---------- reflected attributes ---------- */
function reflect(K, props) {
  for (const p in props) {
    const [attr, kind, dflt] = props[p];
    let d;
    if (kind === 'b') d = {get() { return this.hasAttribute(attr); }, set(v) { if (v) this.setAttribute(attr, ''); else this.removeAttribute(attr); }};
    else if (kind === 'n') d = {get() { const v = parseInt(this.getAttribute(attr), 10); return isNaN(v) ? (dflt === undefined ? 0 : dflt) : v; }, set(v) { this.setAttribute(attr, String(v | 0)); }};
    else if (kind === 'u') d = {get() { const v = this.getAttribute(attr); if (v === null) return ''; try { return new URL(v, this._doc.baseURI).href; } catch (e) { return v; } }, set(v) { this.setAttribute(attr, v); }};
    else if (kind === 'e') d = {get() { const v = (this.getAttribute(attr) || '').toLowerCase(); return dflt.includes(v) ? v : dflt[0]; }, set(v) { this.setAttribute(attr, v); }};
    else d = {get() { const v = this.getAttribute(attr); return v === null ? (dflt === undefined ? '' : dflt) : v; }, set(v) { this.setAttribute(attr, v); }};
    d.configurable = true; d.enumerable = true;
    Object.defineProperty(K.prototype, p, d);
  }
}

/* ---------- HTMLElement ---------- */
class DOMStringMap {}
G.DOMStringMap = DOMStringMap;
class HTMLElement extends Element {
  get style() { if (!this._style) hide(this, '_style', new Proxy(new CSSStyleDeclaration(this), styleProxy)); return this._style; }
  set style(v) { this.setAttribute('style', v); }
  get dataset() {
    if (this._ds) return this._ds;
    const el = this;
    const dk = k => 'data-' + k.replace(/[A-Z]/g, c => '-' + c.toLowerCase());
    const p = new Proxy(Object.create(DOMStringMap.prototype), {
      get(t, k) { if (typeof k !== 'string') return undefined; const v = el.getAttribute(dk(k)); return v === null ? undefined : v; },
      set(t, k, v) { el.setAttribute(dk(k), v); return true; },
      deleteProperty(t, k) { el.removeAttribute(dk(k)); return true; },
      has(t, k) { return typeof k === 'string' && el.hasAttribute(dk(k)); },
      ownKeys() { return el.getAttributeNames().filter(n => n.startsWith('data-')).map(n => n.slice(5).replace(/-([a-z])/g, (m, c) => c.toUpperCase())); },
      getOwnPropertyDescriptor(t, k) { const v = el.getAttribute(dk(k)); return v === null ? undefined : {value: v, enumerable: true, configurable: true, writable: true}; },
    });
    hide(this, '_ds', p);
    return p;
  }
  get hidden() { return this.hasAttribute('hidden'); } set hidden(v) { if (v) this.setAttribute('hidden', v === 'until-found' ? 'until-found' : ''); else this.removeAttribute('hidden'); }
  get tabIndex() { const v = parseInt(this.getAttribute('tabindex'), 10); return isNaN(v) ? (C.FOCUSABLE(this) && !this.hasAttribute('tabindex') ? 0 : -1) : v; } set tabIndex(v) { this.setAttribute('tabindex', String(v | 0)); }
  get isContentEditable() { for (let n = this; n && n.nodeType === 1; n = n._p) { const v = n.getAttribute('contenteditable'); if (v !== null) return v !== 'false'; } return false; }
  get contentEditable() { const v = this.getAttribute('contenteditable'); return v === null ? 'inherit' : v === '' ? 'true' : v; } set contentEditable(v) { if (v === 'inherit') this.removeAttribute('contenteditable'); else this.setAttribute('contenteditable', v); }
  focus(o) { G.__ne_input.focus(this, o); }
  blur() { G.__ne_input.blur(this); }
  click() { if (C.isDisabled(this)) return; G.__ne_input.synthClick(this); }
  get accessKeyLabel() { return ''; }
  get labels() { return G.__ne_forms.labels(this); }
  get inert() { return this.hasAttribute('inert'); } set inert(v) { this.toggleAttribute('inert', !!v); }
  get popover() { return this.getAttribute('popover'); } set popover(v) { this.setAttribute('popover', v); }
  showPopover() { this._popOpen = true; } hidePopover() { this._popOpen = false; } togglePopover() { this._popOpen = !this._popOpen; return this._popOpen; }
  attachInternals() { return {setFormValue() {}, setValidity() {}, checkValidity() { return true; }, reportValidity() { return true; }, states: new Set(), form: null, labels: []}; }
}
reflect(HTMLElement, {title: ['title'], lang: ['lang'], dir: ['dir'], accessKey: ['accesskey'], draggable: ['draggable', 's', false], spellcheck: ['spellcheck', 's', true], translate: ['translate', 's', true], autofocus: ['autofocus', 'b'], nonce: ['nonce'], enterKeyHint: ['enterkeyhint'], inputMode: ['inputmode'], autocapitalize: ['autocapitalize']});
defineOn(HTMLElement.prototype, ONEVENTS);
class HTMLUnknownElement extends HTMLElement {}
G.HTMLElement = HTMLElement; G.HTMLUnknownElement = HTMLUnknownElement;

class SVGElement extends Element {
  get style() { if (!this._style) hide(this, '_style', new Proxy(new CSSStyleDeclaration(this), styleProxy)); return this._style; }
  get dataset() { return Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'dataset').get.call(this); }
  get ownerSVGElement() { for (let n = this._p; n; n = n._p) if (n._ln === 'svg') return n; return null; }
  get viewportElement() { return this.ownerSVGElement; }
  get className() { const v = this.getAttribute('class') || ''; return {baseVal: v, animVal: v, toString() { return v; }}; }
  set className(v) { this.setAttribute('class', v); }
  focus() { G.__ne_input.focus(this); } blur() { G.__ne_input.blur(this); }
  getBBox() { const r = this.getBoundingClientRect(); return {x: r.x, y: r.y, width: r.width, height: r.height}; }
  getCTM() { return null; } getScreenCTM() { return null; }
  get tabIndex() { return -1; }
}
defineOn(SVGElement.prototype, ONEVENTS);
class SVGGraphicsElement extends SVGElement {}
class SVGSVGElement extends SVGGraphicsElement { createSVGPoint() { return {x: 0, y: 0, matrixTransform() { return this; }}; } createSVGMatrix() { return {a: 1, b: 0, c: 0, d: 1, e: 0, f: 0}; } suspendRedraw() { return 0; } unsuspendRedraw() {} forceRedraw() {} }
G.SVGElement = SVGElement; G.SVGGraphicsElement = SVGGraphicsElement; G.SVGSVGElement = SVGSVGElement;
for (const n of ['SVGPathElement', 'SVGGElement', 'SVGCircleElement', 'SVGRectElement', 'SVGUseElement', 'SVGTextElement', 'SVGImageElement', 'SVGLineElement', 'SVGPolygonElement', 'SVGEllipseElement']) G[n] = class extends SVGGraphicsElement {};

const HTML_CLASSES = {};
function H(name, tags, body, refl) {
  const K = body || class extends HTMLElement {};
  Object.defineProperty(K, 'name', {value: name});
  if (refl) reflect(K, refl);
  for (const t of tags) HTML_CLASSES[t] = K;
  G[name] = K;
  return K;
}

/* ---------- forms ---------- */
const TEXTY = new Set(['text', 'search', 'url', 'tel', 'email', 'password', 'number', 'date', 'datetime-local', 'month', 'week', 'time', 'color', 'range', '']);
function formOwner(el) {
  const f = el.getAttribute('form');
  if (f !== null) { const e = el._doc.getElementById(f); return e && e._ln === 'form' ? e : null; }
  for (let n = el._p; n; n = n._p) if (n._ln === 'form') return n;
  return null;
}
function validity(el) {
  const v = el.value, t = el.type;
  const s = {valueMissing: false, typeMismatch: false, patternMismatch: false, tooLong: false, tooShort: false, rangeUnderflow: false, rangeOverflow: false, stepMismatch: false, badInput: false, customError: !!el._custom};
  if (el.hasAttribute('required') && !el.disabled) {
    if (t === 'checkbox' || t === 'radio') s.valueMissing = t === 'checkbox' ? !el.checked : !(el.name && formRadios(el).some(r => r.checked)) && !el.checked;
    else s.valueMissing = v === '';
  }
  if (v !== '' && t === 'email' && !/^[^\s@]+@[^\s@]+$/.test(v)) s.typeMismatch = true;
  if (v !== '' && t === 'url') { try { new URL(v); } catch (e) { s.typeMismatch = true; } }
  const pat = el.getAttribute('pattern');
  if (v !== '' && pat) { try { if (!new RegExp('^(?:' + pat + ')$', 'v').test(v)) s.patternMismatch = true; } catch (e) { try { if (!new RegExp('^(?:' + pat + ')$').test(v)) s.patternMismatch = true; } catch (e2) {} } }
  const ml = parseInt(el.getAttribute('maxlength'), 10), mn = parseInt(el.getAttribute('minlength'), 10);
  if (!isNaN(mn) && v !== '' && v.length < mn && el._dirty) s.tooShort = true;
  if (!isNaN(ml) && v.length > ml && el._dirty) s.tooLong = true;
  if (t === 'number' && v !== '') { const n = +v; const mi = el.getAttribute('min'), ma = el.getAttribute('max'); if (isNaN(n)) s.badInput = true; if (mi !== null && n < +mi) s.rangeUnderflow = true; if (ma !== null && n > +ma) s.rangeOverflow = true; }
  s.valid = !Object.keys(s).some(k => s[k]);
  return s;
}
function formRadios(el) {
  const f = formOwner(el), n = el.name;
  if (!n) return [el];
  const root = f || el._doc;
  return [...root.querySelectorAll('input[type=radio]')].filter(r => r.name === n && formOwner(r) === f);
}
const formCtl = {
  get form() { return formOwner(this); },
  get validity() { return validity(this); },
  get validationMessage() { const v = validity(this); return v.valid ? '' : this._custom || (v.valueMissing ? 'Please fill out this field.' : v.typeMismatch ? 'Please enter a valid value.' : 'Please match the requested format.'); },
  get willValidate() { return !this.disabled && this.type !== 'hidden' && this._ln !== 'button' || this.type === 'submit'; },
  checkValidity() { const ok = validity(this).valid; if (!ok) fire(this, 'invalid', {cancelable: true}); return ok; },
  reportValidity() { return this.checkValidity(); },
  setCustomValidity(m) { this._custom = String(m || ''); },
  get labels() { return G.__ne_forms.labels(this); },
};
const InputK = H('HTMLInputElement', ['input'], class extends HTMLElement {
  get type() { const t = (this.getAttribute('type') || 'text').toLowerCase(); return ['hidden', 'text', 'search', 'tel', 'url', 'email', 'password', 'date', 'month', 'week', 'time', 'datetime-local', 'number', 'range', 'color', 'checkbox', 'radio', 'file', 'submit', 'image', 'reset', 'button'].includes(t) ? t : 'text'; }
  set type(v) { this.setAttribute('type', v); }
  get value() {
    const t = this.type;
    if (t === 'checkbox' || t === 'radio') return this.hasAttribute('value') ? this.getAttribute('value') : 'on';
    if (t === 'file') return this._files && this._files.length ? 'C:\\fakepath\\' + this._files[0].name : '';
    if (this._dirty) return this._val;
    const v = this.getAttribute('value') || '';
    return TEXTY.has(t) && t !== 'password' ? v.replace(/[\r\n]/g, '') : v;
  }
  set value(v) {
    v = v === null ? '' : String(v);
    const t = this.type;
    if (t === 'checkbox' || t === 'radio' || t === 'submit' || t === 'button' || t === 'reset' || t === 'hidden' || t === 'image') { this.setAttribute('value', v); return; }
    if (t === 'file') { if (v === '') this._files = []; return; }
    this._val = v; this._dirty = true; this._sel = [v.length, v.length]; C.bumpMV();
  }
  get defaultValue() { return this.getAttribute('value') || ''; } set defaultValue(v) { this.setAttribute('value', v); }
  get valueAsNumber() { const n = parseFloat(this.value); return isNaN(n) ? NaN : n; } set valueAsNumber(n) { this.value = String(n); }
  get valueAsDate() { const d = new Date(this.value); return isNaN(d) ? null : d; } set valueAsDate(d) { this.value = d ? d.toISOString().slice(0, 10) : ''; }
  get checked() { return this._chk !== undefined ? this._chk : this.hasAttribute('checked'); }
  set checked(v) {
    v = !!v; this._chk = v; C.bumpMV();
    if (v && this.type === 'radio') for (const r of formRadios(this)) if (r !== this) r._chk = false;
  }
  get defaultChecked() { return this.hasAttribute('checked'); } set defaultChecked(v) { this.toggleAttribute('checked', !!v); }
  get indeterminate() { return !!this._ind; } set indeterminate(v) { this._ind = !!v; }
  get files() { return this.type === 'file' ? G.__ne_mkFileList(this._files || []) : null; } set files(v) { this._files = v ? [...v] : []; }
  get selectionStart() { return TEXTY.has(this.type) ? (this._sel ? this._sel[0] : this.value.length) : null; }
  set selectionStart(v) { this._sel = [v, Math.max(v, this.selectionEnd)]; }
  get selectionEnd() { return TEXTY.has(this.type) ? (this._sel ? this._sel[1] : this.value.length) : null; }
  set selectionEnd(v) { this._sel = [Math.min(this.selectionStart, v), v]; }
  get selectionDirection() { return 'none'; } set selectionDirection(v) {}
  setSelectionRange(a, b) { const l = this.value.length; a = Math.min(Math.max(0, a | 0), l); b = Math.min(Math.max(a, b === undefined ? a : b | 0), l); this._sel = [a, b]; }
  setRangeText(r, a, b) { const v = this.value; a = a === undefined ? this.selectionStart : a; b = b === undefined ? this.selectionEnd : b; this.value = v.slice(0, a) + r + v.slice(b); this._sel = [a, a + r.length]; }
  select() { this._sel = [0, this.value.length]; fire(this, 'select', {bubbles: true}); }
  stepUp(n) { this.value = String((+this.value || 0) + (n || 1) * (+this.getAttribute('step') || 1)); }
  stepDown(n) { this.stepUp(-(n || 1)); }
  showPicker() {}
  get list() { const id = this.getAttribute('list'); return id ? this._doc.getElementById(id) : null; }
  _clone() { const e = super._clone(); return e; }
}, {name: ['name'], placeholder: ['placeholder'], disabled: ['disabled', 'b'], required: ['required', 'b'], readOnly: ['readonly', 'b'], multiple: ['multiple', 'b'], autocomplete: ['autocomplete'],
  min: ['min'], max: ['max'], step: ['step'], pattern: ['pattern'], maxLength: ['maxlength', 'n', -1], minLength: ['minlength', 'n', -1], size: ['size', 'n', 20], accept: ['accept'], alt: ['alt'], src: ['src', 'u'],
  formAction: ['formaction', 'u'], formMethod: ['formmethod'], formNoValidate: ['formnovalidate', 'b'], formTarget: ['formtarget'], dirName: ['dirname'], width: ['width', 'n'], height: ['height', 'n']});
mixin(InputK, formCtl);
const TextAreaK = H('HTMLTextAreaElement', ['textarea'], class extends HTMLElement {
  get type() { return 'textarea'; }
  get value() { return this._dirty ? this._val : this.textContent; }
  set value(v) { this._val = v === null ? '' : String(v); this._dirty = true; this._sel = [this._val.length, this._val.length]; C.bumpMV(); }
  get defaultValue() { return this.textContent; } set defaultValue(v) { this.textContent = v; }
  get textLength() { return this.value.length; }
  get selectionStart() { return this._sel ? this._sel[0] : this.value.length; } set selectionStart(v) { this._sel = [v, Math.max(v, this.selectionEnd)]; }
  get selectionEnd() { return this._sel ? this._sel[1] : this.value.length; } set selectionEnd(v) { this._sel = [Math.min(this.selectionStart, v), v]; }
  get selectionDirection() { return 'none'; }
  setSelectionRange(a, b) { const l = this.value.length; a = Math.min(Math.max(0, a | 0), l); b = Math.min(Math.max(a, b === undefined ? a : b | 0), l); this._sel = [a, b]; }
  setRangeText(r, a, b) { const v = this.value; a = a === undefined ? this.selectionStart : a; b = b === undefined ? this.selectionEnd : b; this.value = v.slice(0, a) + r + v.slice(b); }
  select() { this._sel = [0, this.value.length]; }
}, {name: ['name'], placeholder: ['placeholder'], disabled: ['disabled', 'b'], required: ['required', 'b'], readOnly: ['readonly', 'b'], rows: ['rows', 'n', 2], cols: ['cols', 'n', 20], maxLength: ['maxlength', 'n', -1], minLength: ['minlength', 'n', -1], wrap: ['wrap'], autocomplete: ['autocomplete']});
mixin(TextAreaK, formCtl);
const OptionK = H('HTMLOptionElement', ['option'], class extends HTMLElement {
  get value() { const v = this.getAttribute('value'); return v === null ? this.text : v; } set value(v) { this.setAttribute('value', v); }
  get text() { return this.textContent.replace(/[ \t\n\f\r]+/g, ' ').trim(); } set text(v) { this.textContent = v; }
  get label() { const v = this.getAttribute('label'); return v === null ? this.text : v; } set label(v) { this.setAttribute('label', v); }
  get selected() { if (this._seld !== undefined) return this._seld; const s = this._select(); if (!s || s.multiple) return this.hasAttribute('selected'); return s._selectedOpt() === this; }
  set selected(v) { const s = this._select(); if (v && s && !s.multiple) for (const o of s.options) o._seld = false; this._seld = !!v; C.bumpMV(); }
  get defaultSelected() { return this.hasAttribute('selected'); } set defaultSelected(v) { this.toggleAttribute('selected', !!v); }
  get index() { const s = this._select(); return s ? [...s.options].indexOf(this) : 0; }
  get form() { const s = this._select(); return s ? s.form : null; }
  _select() { for (let n = this._p; n; n = n._p) if (n._ln === 'select') return n; else if (n._ln !== 'optgroup') return null; return null; }
}, {disabled: ['disabled', 'b']});
G.Option = function Option(text, value, ds, sel) { const o = G.document.createElement('option'); if (text !== undefined) o.text = text; if (value !== undefined) o.value = value; if (ds) o.defaultSelected = true; if (sel) o.selected = true; return o; };
G.Option.prototype = OptionK.prototype;
const SelectK = H('HTMLSelectElement', ['select'], class extends HTMLElement {
  get type() { return this.multiple ? 'select-multiple' : 'select-one'; }
  get options() { const a = this.querySelectorAll('option'); const l = mkList(HTMLCollection, a); l.add = (o, b) => this.add(o, b); l.remove = i => this.remove(i); Object.defineProperty(l, 'selectedIndex', {get: () => this.selectedIndex, set: v => { this.selectedIndex = v; }}); return l; }
  get length() { return this.options.length; } set length(n) { const o = this.options; for (let i = o.length - 1; i >= n; i--) o[i].remove(); }
  _selectedOpt() {
    const o = this.querySelectorAll('option');
    let pick = null;
    for (const x of o) if (x._seld === true) pick = x;
    if (pick) return pick;
    let anySet = false; for (const x of o) if (x._seld !== undefined) anySet = true;
    if (!anySet) for (const x of o) if (x.hasAttribute('selected')) pick = x;
    if (pick) return pick;
    if (this.multiple) return null;
    for (const x of o) if (!x.disabled) return x;
    return null;
  }
  get selectedIndex() { const s = this._selectedOpt(); return s ? [...this.querySelectorAll('option')].indexOf(s) : -1; }
  set selectedIndex(i) { const o = this.querySelectorAll('option'); for (let k = 0; k < o.length; k++) o[k]._seld = k === i; C.bumpMV(); }
  get selectedOptions() { return mkList(HTMLCollection, this.multiple ? [...this.querySelectorAll('option')].filter(o => o.selected) : (this._selectedOpt() ? [this._selectedOpt()] : [])); }
  get value() { const s = this._selectedOpt(); return s ? s.value : ''; }
  set value(v) { v = String(v); let hit = false; for (const o of this.querySelectorAll('option')) { const m = !hit && o.value === v; o._seld = m; if (m) hit = true; } C.bumpMV(); }
  item(i) { return this.options[i] || null; }
  namedItem(n) { return this.options.namedItem(n); }
  add(o, before) { if (typeof before === 'number') before = this.options[before]; this.insertBefore(o, before || null); }
  remove(i) { if (i === undefined) { Element.prototype.remove.call(this); return; } const o = this.options[i]; if (o) o.remove(); }
  showPicker() {}
}, {name: ['name'], disabled: ['disabled', 'b'], required: ['required', 'b'], multiple: ['multiple', 'b'], size: ['size', 'n', 0], autocomplete: ['autocomplete']});
mixin(SelectK, formCtl);
H('HTMLOptGroupElement', ['optgroup'], null, {disabled: ['disabled', 'b'], label: ['label']});
const ButtonK = H('HTMLButtonElement', ['button'], class extends HTMLElement {
  get type() { const t = (this.getAttribute('type') || '').toLowerCase(); return t === 'button' || t === 'reset' ? t : 'submit'; } set type(v) { this.setAttribute('type', v); }
}, {name: ['name'], value: ['value'], disabled: ['disabled', 'b'], formAction: ['formaction', 'u'], formMethod: ['formmethod'], formNoValidate: ['formnovalidate', 'b'], formTarget: ['formtarget'], popoverTargetAction: ['popovertargetaction'], command: ['command'], commandForElement: ['commandfor']});
mixin(ButtonK, formCtl);
H('HTMLFieldSetElement', ['fieldset'], class extends HTMLElement { get elements() { return mkList(HTMLCollection, this.querySelectorAll('input,select,textarea,button,fieldset,output,object')); } get type() { return 'fieldset'; } get form() { return formOwner(this); } }, {disabled: ['disabled', 'b'], name: ['name']});
H('HTMLOutputElement', ['output'], class extends HTMLElement { get value() { return this.textContent; } set value(v) { this.textContent = v; } get form() { return formOwner(this); } }, {name: ['name']});
H('HTMLLegendElement', ['legend']);
H('HTMLDataListElement', ['datalist'], class extends HTMLElement { get options() { return mkList(HTMLCollection, this.querySelectorAll('option')); } });
H('HTMLProgressElement', ['progress'], null, {value: ['value', 'n'], max: ['max', 'n', 1]});
H('HTMLMeterElement', ['meter'], null, {value: ['value', 'n'], min: ['min', 'n'], max: ['max', 'n', 1]});
const LabelK = H('HTMLLabelElement', ['label'], class extends HTMLElement {
  get control() { const f = this.getAttribute('for'); if (f !== null) { const e = this._doc.getElementById(f); return e && /^(input|select|textarea|button|meter|output|progress)$/.test(e._ln) ? e : null; } return this.querySelector('input:not([type=hidden]),select,textarea,button,meter,output,progress'); }
  get form() { const c = this.control; return c ? c.form : null; }
}, {htmlFor: ['for']});
const FormK = H('HTMLFormElement', ['form'], class extends HTMLElement {
  get elements() { const all = [...this._doc.querySelectorAll('input,select,textarea,button,fieldset,output,object')].filter(e => formOwner(e) === this); const l = mkList(HTMLCollection, all); for (const e of all) { const n = e.getAttribute('name') || e.id; if (n && !(n in l)) l[n] = e; } return l; }
  get length() { return this.elements.length; }
  get action() { const a = this.getAttribute('action'); return new URL(a === null || a === '' ? this._doc._url : a, this._doc.baseURI).href; } set action(v) { this.setAttribute('action', v); }
  get method() { const m = (this.getAttribute('method') || '').toLowerCase(); return m === 'post' || m === 'dialog' ? m : 'get'; } set method(v) { this.setAttribute('method', v); }
  get enctype() { const e = (this.getAttribute('enctype') || '').toLowerCase(); return e === 'multipart/form-data' || e === 'text/plain' ? e : 'application/x-www-form-urlencoded'; } set enctype(v) { this.setAttribute('enctype', v); }
  get encoding() { return this.enctype; }
  submit() { G.__ne_forms.submit(this, null, false); }
  requestSubmit(s) { G.__ne_forms.submit(this, s || null, true); }
  reset() { if (!fire(this, 'reset', {bubbles: true, cancelable: true})) return; for (const e of this.elements) { delete e._dirty; delete e._val; delete e._chk; if (e._ln === 'select') for (const o of e.options) delete o._seld; } C.bumpMV(); }
  checkValidity() { let ok = true; for (const e of this.elements) if (e.checkValidity && e.willValidate && !e.checkValidity()) ok = false; return ok; }
  reportValidity() { return this.checkValidity(); }
}, {name: ['name'], target: ['target'], noValidate: ['novalidate', 'b'], acceptCharset: ['accept-charset'], autocomplete: ['autocomplete'], rel: ['rel']});
const formProxyNames = (f) => f;
G.__ne_forms_base = {formOwner, formRadios, validity, TEXTY, formProxyNames};

/* ---------- other elements ---------- */
const hyperlink = {
  get href() { const v = this.getAttribute('href'); if (v === null) return ''; try { return new URL(v, this._doc.baseURI).href; } catch (e) { return v; } },
  set href(v) { this.setAttribute('href', v); },
  toString() { return this.href; },
};
for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin', 'username', 'password'])
  hyperlink.__lookupGetter__ ? 0 : 0;
function urlPart(K) {
  for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin', 'username', 'password'])
    Object.defineProperty(K.prototype, k, {get() { try { return new URL(this.href)[k]; } catch (e) { return ''; } }, set(v) { try { const u = new URL(this.href); u[k] = v; this.href = u.href; } catch (e) {} }, configurable: true});
}
const AK = H('HTMLAnchorElement', ['a'], class extends HTMLElement { get text() { return this.textContent; } set text(v) { this.textContent = v; } get relList() { return new DOMTokenList(this, 'rel'); } },
  {target: ['target'], download: ['download'], rel: ['rel'], hreflang: ['hreflang'], type: ['type'], referrerPolicy: ['referrerpolicy'], ping: ['ping'], name: ['name']});
mixin(AK, hyperlink); urlPart(AK);
const AreaK = H('HTMLAreaElement', ['area'], null, {target: ['target'], download: ['download'], rel: ['rel'], alt: ['alt'], coords: ['coords'], shape: ['shape']});
mixin(AreaK, hyperlink); urlPart(AreaK);
H('HTMLScriptElement', ['script'], class extends HTMLElement {
  get text() { let s = ''; for (let c = this._f; c; c = c._n) if (c.nodeType === 3) s += c._d; return s; } set text(v) { this.textContent = v; }
  get async() { return this._forceAsync !== undefined && !this.hasAttribute('async') ? this._forceAsync : this.hasAttribute('async'); }
  set async(v) { this._forceAsync = undefined; this.toggleAttribute('async', !!v); if (!v) this._forceAsync = false; }
  static supports(t) { return t === 'classic' || t === 'module'; }
}, {src: ['src', 'u'], type: ['type'], defer: ['defer', 'b'], noModule: ['nomodule', 'b'], crossOrigin: ['crossorigin', 's', null], integrity: ['integrity'], charset: ['charset'], referrerPolicy: ['referrerpolicy'], fetchPriority: ['fetchpriority'], event: ['event'], htmlFor: ['for']});
H('HTMLLinkElement', ['link'], class extends HTMLElement { get relList() { return new DOMTokenList(this, 'rel'); } get sheet() { return G.__ne_css ? G.__ne_css.sheetOf(this) : null; } },
  {href: ['href', 'u'], rel: ['rel'], as: ['as'], type: ['type'], media: ['media'], crossOrigin: ['crossorigin', 's', null], integrity: ['integrity'], hreflang: ['hreflang'], sizes: ['sizes'], disabled: ['disabled', 'b'], fetchPriority: ['fetchpriority'], referrerPolicy: ['referrerpolicy'], imageSrcset: ['imagesrcset']});
H('HTMLStyleElement', ['style'], class extends HTMLElement { get sheet() { return G.__ne_css ? G.__ne_css.sheetOf(this) : null; } }, {media: ['media'], type: ['type'], disabled: ['disabled', 'b']});
H('HTMLMetaElement', ['meta'], null, {name: ['name'], content: ['content'], httpEquiv: ['http-equiv'], charset: ['charset'], media: ['media']});
H('HTMLTitleElement', ['title'], class extends HTMLElement { get text() { return this.textContent; } set text(v) { this.textContent = v; } });
H('HTMLBaseElement', ['base'], null, {href: ['href', 'u'], target: ['target']});
H('HTMLHeadElement', ['head']); H('HTMLHtmlElement', ['html'], null, {version: ['version']});
H('HTMLBodyElement', ['body']);
defineOn(G.HTMLBodyElement.prototype, ['load', 'unload', 'beforeunload', 'hashchange', 'popstate', 'message', 'online', 'offline', 'pagehide', 'pageshow', 'storage']);
H('HTMLDivElement', ['div'], null, {align: ['align']}); H('HTMLSpanElement', ['span']); H('HTMLParagraphElement', ['p']);
H('HTMLHeadingElement', ['h1', 'h2', 'h3', 'h4', 'h5', 'h6']); H('HTMLBRElement', ['br']); H('HTMLHRElement', ['hr']);
H('HTMLPreElement', ['pre', 'listing', 'xmp']); H('HTMLQuoteElement', ['blockquote', 'q'], null, {cite: ['cite', 'u']});
H('HTMLUListElement', ['ul']); H('HTMLOListElement', ['ol'], null, {start: ['start', 'n', 1], reversed: ['reversed', 'b'], type: ['type']}); H('HTMLLIElement', ['li'], null, {value: ['value', 'n']});
H('HTMLDListElement', ['dl']); H('HTMLMenuElement', ['menu']);
H('HTMLModElement', ['ins', 'del'], null, {cite: ['cite', 'u'], dateTime: ['datetime']}); H('HTMLTimeElement', ['time'], null, {dateTime: ['datetime']});
H('HTMLDataElement', ['data'], null, {value: ['value']});
H('HTMLTableElement', ['table'], class extends HTMLElement {
  get rows() { return mkList(HTMLCollection, this.querySelectorAll(':scope > tr, :scope > tbody > tr, :scope > thead > tr, :scope > tfoot > tr')); }
  get tBodies() { return mkList(HTMLCollection, this.querySelectorAll(':scope > tbody')); }
  get tHead() { return this.querySelector(':scope > thead'); } get tFoot() { return this.querySelector(':scope > tfoot'); } get caption() { return this.querySelector(':scope > caption'); }
  insertRow(i) { let b = this.tBodies[0]; if (!b) { b = this._doc.createElement('tbody'); this.appendChild(b); } return b.insertRow(i); }
  deleteRow(i) { const r = this.rows[i < 0 ? this.rows.length - 1 : i]; if (r) r.remove(); }
  createTBody() { const b = this._doc.createElement('tbody'); this.appendChild(b); return b; }
  createTHead() { let h = this.tHead; if (!h) { h = this._doc.createElement('thead'); this.prepend(h); } return h; }
});
const sectionRows = {get rows() { return mkList(HTMLCollection, this.querySelectorAll(':scope > tr')); }, insertRow(i) { const r = this._doc.createElement('tr'); const rows = this.rows; this.insertBefore(r, i === undefined || i < 0 || i >= rows.length ? null : rows[i]); return r; }, deleteRow(i) { const r = this.rows[i]; if (r) r.remove(); }};
mixin(H('HTMLTableSectionElement', ['tbody', 'thead', 'tfoot']), sectionRows);
H('HTMLTableRowElement', ['tr'], class extends HTMLElement {
  get cells() { return mkList(HTMLCollection, this.querySelectorAll(':scope > td, :scope > th')); }
  get rowIndex() { let t = this._p; while (t && t._ln !== 'table') t = t._p; return t ? [...t.rows].indexOf(this) : -1; }
  get sectionRowIndex() { return this._p ? [...this._p.querySelectorAll(':scope > tr')].indexOf(this) : -1; }
  insertCell(i) { const c = this._doc.createElement('td'); const cs = this.cells; this.insertBefore(c, i === undefined || i < 0 || i >= cs.length ? null : cs[i]); return c; }
  deleteCell(i) { const c = this.cells[i]; if (c) c.remove(); }
});
H('HTMLTableCellElement', ['td', 'th'], class extends HTMLElement { get cellIndex() { return this._p ? [...this._p.cells].indexOf(this) : -1; } }, {colSpan: ['colspan', 'n', 1], rowSpan: ['rowspan', 'n', 1], headers: ['headers'], scope: ['scope'], abbr: ['abbr']});
H('HTMLTableCaptionElement', ['caption']); H('HTMLTableColElement', ['col', 'colgroup'], null, {span: ['span', 'n', 1]});
const media = class extends HTMLElement {
  get paused() { return this._paused !== false; } get ended() { return false; } get readyState() { return 0; } get networkState() { return 0; }
  get currentTime() { return this._ct || 0; } set currentTime(v) { this._ct = +v; } get duration() { return NaN; } get buffered() { return {length: 0, start() { return 0; }, end() { return 0; }}; }
  get volume() { return this._vol === undefined ? 1 : this._vol; } set volume(v) { this._vol = +v; } get muted() { return !!this._mut; } set muted(v) { this._mut = !!v; }
  get playbackRate() { return 1; } set playbackRate(v) {} get error() { return null; } get seeking() { return false; } get videoWidth() { return 0; } get videoHeight() { return 0; }
  get srcObject() { return this._so || null; } set srcObject(v) { this._so = v; } get currentSrc() { return this.src; }
  play() { this._paused = false; return Promise.reject(DOMEx('slimium-native has no media pipeline', 'NotSupportedError')); } pause() { this._paused = true; } load() {}
  canPlayType() { return ''; } addTextTrack() { return {}; } get textTracks() { return []; } fastSeek() {} setSinkId() { return Promise.resolve(); }
};
H('HTMLMediaElement', [], media, {src: ['src', 'u'], autoplay: ['autoplay', 'b'], loop: ['loop', 'b'], controls: ['controls', 'b'], preload: ['preload'], crossOrigin: ['crossorigin', 's', null], playsInline: ['playsinline', 'b'], poster: ['poster', 'u']});
H('HTMLVideoElement', ['video'], class extends G.HTMLMediaElement { getVideoPlaybackQuality() { return {}; } requestVideoFrameCallback() { return 0; } }, {width: ['width', 'n'], height: ['height', 'n']});
H('HTMLAudioElement', ['audio'], class extends G.HTMLMediaElement {});
G.Audio = function Audio(src) { const a = G.document.createElement('audio'); if (src !== undefined) a.src = src; return a; };
H('HTMLSourceElement', ['source'], null, {src: ['src', 'u'], type: ['type'], srcset: ['srcset'], media: ['media'], sizes: ['sizes']});
H('HTMLTrackElement', ['track'], null, {src: ['src', 'u'], kind: ['kind'], label: ['label'], srclang: ['srclang'], default: ['default', 'b']});
const ImgK = H('HTMLImageElement', ['img'], class extends HTMLElement {
  get complete() { return this._complete !== false; }
  get naturalWidth() { return this._nw || 0; } get naturalHeight() { return this._nh || 0; }
  get width() { const v = parseInt(this.getAttribute('width'), 10); return isNaN(v) ? this.naturalWidth : v; } set width(v) { this.setAttribute('width', String(v | 0)); }
  get height() { const v = parseInt(this.getAttribute('height'), 10); return isNaN(v) ? this.naturalHeight : v; } set height(v) { this.setAttribute('height', String(v | 0)); }
  get currentSrc() { return this.src; }
  decode() { return Promise.resolve(); }
  get x() { return this.getBoundingClientRect().left; } get y() { return this.getBoundingClientRect().top; }
}, {src: ['src', 'u'], alt: ['alt'], srcset: ['srcset'], sizes: ['sizes'], crossOrigin: ['crossorigin', 's', null], useMap: ['usemap'], isMap: ['ismap', 'b'], referrerPolicy: ['referrerpolicy'], decoding: ['decoding'], loading: ['loading'], fetchPriority: ['fetchpriority']});
G.Image = function Image(w, h) { const i = G.document.createElement('img'); if (w !== undefined) i.width = w; if (h !== undefined) i.height = h; return i; };
G.Image.prototype = ImgK.prototype;
H('HTMLPictureElement', ['picture']);
H('HTMLCanvasElement', ['canvas'], class extends HTMLElement {
  get width() { const v = parseInt(this.getAttribute('width'), 10); return isNaN(v) ? 300 : v; } set width(v) { this.setAttribute('width', String(v | 0)); }
  get height() { const v = parseInt(this.getAttribute('height'), 10); return isNaN(v) ? 150 : v; } set height(v) { this.setAttribute('height', String(v | 0)); }
  getContext(t) { return t === '2d' ? G.__ne_canvas2d(this) : null; }
  toDataURL() { return 'data:,'; } toBlob(cb) { setTimeout(() => cb(null), 0); }
  captureStream() { return null; } transferControlToOffscreen() { throw DOMEx('not supported', 'NotSupportedError'); }
});
H('HTMLIFrameElement', ['iframe'], class extends HTMLElement {
  get contentWindow() { return null; } get contentDocument() { return null; }
  getSVGDocument() { return null; }
}, {src: ['src', 'u'], srcdoc: ['srcdoc'], name: ['name'], allow: ['allow'], allowFullscreen: ['allowfullscreen', 'b'], width: ['width'], height: ['height'], loading: ['loading'], referrerPolicy: ['referrerpolicy'], sandbox: ['sandbox']});
H('HTMLFrameElement', ['frame']); H('HTMLFrameSetElement', ['frameset']);
H('HTMLEmbedElement', ['embed'], null, {src: ['src', 'u'], type: ['type'], width: ['width'], height: ['height']});
H('HTMLObjectElement', ['object'], class extends HTMLElement { get contentDocument() { return null; } get form() { return formOwner(this); } }, {data: ['data', 'u'], type: ['type'], name: ['name'], width: ['width'], height: ['height']});
H('HTMLParamElement', ['param'], null, {name: ['name'], value: ['value']});
H('HTMLMapElement', ['map'], class extends HTMLElement { get areas() { return mkList(HTMLCollection, this.querySelectorAll('area')); } }, {name: ['name']});
H('HTMLTemplateElement', ['template'], class extends HTMLElement { get content() { return this._tpl; } get shadowRootMode() { return this.getAttribute('shadowrootmode') || ''; } });
H('HTMLSlotElement', ['slot'], class extends HTMLElement { assignedNodes() { return []; } assignedElements() { return []; } assign() {} }, {name: ['name']});
H('HTMLDetailsElement', ['details'], null, {open: ['open', 'b'], name: ['name']});
H('HTMLDialogElement', ['dialog'], class extends HTMLElement {
  show() { this.setAttribute('open', ''); } showModal() { this.setAttribute('open', ''); this._modal = true; }
  close(rv) { if (!this.hasAttribute('open')) return; if (rv !== undefined) this.returnValue = String(rv); this.removeAttribute('open'); fire(this, 'close'); }
  requestClose(rv) { if (fire(this, 'cancel', {cancelable: true})) this.close(rv); }
}, {open: ['open', 'b']});
G.HTMLDialogElement.prototype.returnValue = '';
for (const t of ['article', 'section', 'nav', 'aside', 'header', 'footer', 'main', 'address', 'figure', 'figcaption', 'hgroup', 'summary', 'search', 'b', 'i', 'u', 's', 'em', 'strong', 'small', 'mark', 'abbr', 'cite', 'code', 'dfn', 'kbd', 'samp', 'var', 'sub', 'sup', 'bdi', 'bdo', 'ruby', 'rt', 'rp', 'wbr', 'noscript', 'center', 'tt', 'big', 'strike', 'nobr', 'acronym', 'dt', 'dd', 'plaintext'])
  if (!HTML_CLASSES[t]) HTML_CLASSES[t] = HTMLElement;
G.__ne_html = {Document, HTMLDocument, HTML_CLASSES, HTMLElement, IMPL, reflect, formOwner, TEXTY};
})();

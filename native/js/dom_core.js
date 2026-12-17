/* slimium-native dom.js, part 1: core (events, nodes, elements, selectors, serialization).
 * Runs once per document context on QuickJS; host functions live on __ne (see ne_page.c).
 * Compiled into the binary as bytecode. No layout, no paint: geometry is a deterministic
 * row model so that clicks by coordinates still reach the right element. */
'use strict';
(function () {
const G = globalThis;
const NE = G.__ne;
/* engine-internal timers: page code may replace window.setTimeout (FB/Meta bundles do) */
const setTimeout = (f, ms, ...a) => G.__ne_core.timeout(f, ms, ...a);
delete G.__ne;
const hide = (o, k, v) => Object.defineProperty(o, k, {value: v, writable: true, configurable: true, enumerable: false});
const def = (o, k, get, set) => Object.defineProperty(o, k, {get, set, configurable: true, enumerable: true});
let MV = 1;                    /* global DOM mutation version */
let STYLEV = 1;                /* style sheet version */
const HTML_NS = 'http://www.w3.org/1999/xhtml', SVG_NS = 'http://www.w3.org/2000/svg', MATH_NS = 'http://www.w3.org/1998/Math/MathML';
function DOMEx(msg, name) { const e = new Error(msg); e.name = name || 'Error'; Object.setPrototypeOf(e, DOMException.prototype); return e; }
class DOMException extends Error {
  constructor(message, name) { super(message === undefined ? '' : String(message)); this.name = name === undefined ? 'Error' : String(name); }
  get code() { return {IndexSizeError: 1, HierarchyRequestError: 3, WrongDocumentError: 4, InvalidCharacterError: 5, NotFoundError: 8, NotSupportedError: 9, InvalidStateError: 11, SyntaxError: 12, InvalidModificationError: 13, NamespaceError: 14, InvalidAccessError: 15, TypeMismatchError: 17, SecurityError: 18, NetworkError: 19, AbortError: 20, URLMismatchError: 21, QuotaExceededError: 22, TimeoutError: 23, InvalidNodeTypeError: 24, DataCloneError: 25}[this.name] || 0; }
}
G.DOMException = DOMException;

/* ================= events ================= */
const LIS = Symbol('listeners');
class Event {
  constructor(type, init) {
    if (arguments.length < 1) throw new TypeError("Failed to construct 'Event': 1 argument required");
    init = init || {};
    hide(this, '_t', String(type)); hide(this, '_b', !!init.bubbles); hide(this, '_c', !!init.cancelable); hide(this, '_comp', !!init.composed);
    hide(this, '_dp', false); hide(this, '_stop', false); hide(this, '_stopi', false); hide(this, '_tg', null); hide(this, '_ct', null);
    hide(this, '_ph', 0); hide(this, '_ts', NE.now() - TIME0); hide(this, '_trusted', false); hide(this, '_path', null);
  }
  get type() { return this._t; } get bubbles() { return this._b; } get cancelable() { return this._c; } get composed() { return this._comp; }
  get target() { return this._tg; } get srcElement() { return this._tg; } get currentTarget() { return this._ct; } get eventPhase() { return this._ph; }
  get defaultPrevented() { return this._dp; } get timeStamp() { return this._ts; } get isTrusted() { return this._trusted; }
  get returnValue() { return !this._dp; } set returnValue(v) { if (!v) this.preventDefault(); }
  get cancelBubble() { return this._stop; } set cancelBubble(v) { if (v) this._stop = true; }
  preventDefault() { if (this._c && !this._passive) this._dp = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = true; this._stopi = true; }
  composedPath() { return this._path ? this._path.slice() : []; }
  initEvent(type, b, c) { this._t = String(type); this._b = !!b; this._c = !!c; }
}
Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;
const evInit = (keys) => function (init) { init = init || {}; for (const k in keys) hide(this, k, init[k] !== undefined ? init[k] : keys[k]); };
function mkEvent(name, base, keys, extra) {
  const set = evInit(keys);
  const C = class extends base { constructor(type, init) { super(type, init); set.call(this, init); } };
  Object.defineProperty(C, 'name', {value: name});
  for (const k in keys) if (!Object.getOwnPropertyDescriptor(base.prototype, k)) Object.defineProperty(C.prototype, k, {get() { return this['_' + k] !== undefined ? this['_' + k] : this[k]; }, configurable: true});
  if (extra) Object.assign(C.prototype, extra);
  G[name] = C;
  return C;
}
class CustomEvent extends Event { constructor(t, i) { super(t, i); hide(this, 'detail', i && i.detail !== undefined ? i.detail : null); } initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); this.detail = d; } }
G.Event = Event; G.CustomEvent = CustomEvent;
const UIEvent = mkEvent('UIEvent', Event, {view: null, detail: 0, which: 0});
const MouseEvent = mkEvent('MouseEvent', UIEvent, {screenX: 0, screenY: 0, clientX: 0, clientY: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, button: 0, buttons: 0, relatedTarget: null, movementX: 0, movementY: 0},
  {getModifierState(k) { return k === 'Control' ? this.ctrlKey : k === 'Shift' ? this.shiftKey : k === 'Alt' ? this.altKey : k === 'Meta' ? this.metaKey : false; }});
for (const k of ['pageX', 'x', 'offsetX', 'layerX']) Object.defineProperty(MouseEvent.prototype, k, {get() { return this.clientX + (k === 'pageX' ? G.scrollX : 0); }});
for (const k of ['pageY', 'y', 'offsetY', 'layerY']) Object.defineProperty(MouseEvent.prototype, k, {get() { return this.clientY + (k === 'pageY' ? G.scrollY : 0); }});
mkEvent('PointerEvent', MouseEvent, {pointerId: 1, width: 1, height: 1, pressure: 0, pointerType: 'mouse', isPrimary: true, tiltX: 0, tiltY: 0}, {getCoalescedEvents() { return []; }, getPredictedEvents() { return []; }});
mkEvent('WheelEvent', MouseEvent, {deltaX: 0, deltaY: 0, deltaZ: 0, deltaMode: 0});
mkEvent('DragEvent', MouseEvent, {dataTransfer: null});
mkEvent('KeyboardEvent', UIEvent, {key: '', code: '', location: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, repeat: false, isComposing: false, charCode: 0, keyCode: 0},
  {getModifierState(k) { return k === 'Control' ? this.ctrlKey : k === 'Shift' ? this.shiftKey : k === 'Alt' ? this.altKey : k === 'Meta' ? this.metaKey : false; }});
mkEvent('FocusEvent', UIEvent, {relatedTarget: null});
mkEvent('InputEvent', UIEvent, {data: null, inputType: '', isComposing: false, dataTransfer: null}, {getTargetRanges() { return []; }});
mkEvent('CompositionEvent', UIEvent, {data: ''});
mkEvent('TouchEvent', UIEvent, {touches: [], targetTouches: [], changedTouches: [], ctrlKey: false, shiftKey: false, altKey: false, metaKey: false});
mkEvent('ErrorEvent', Event, {message: '', filename: '', lineno: 0, colno: 0, error: null});
mkEvent('MessageEvent', Event, {data: null, origin: '', lastEventId: '', source: null, ports: []});
mkEvent('CloseEvent', Event, {wasClean: false, code: 0, reason: ''});
mkEvent('ProgressEvent', Event, {lengthComputable: false, loaded: 0, total: 0});
mkEvent('PopStateEvent', Event, {state: null});
mkEvent('HashChangeEvent', Event, {oldURL: '', newURL: ''});
mkEvent('PageTransitionEvent', Event, {persisted: false});
mkEvent('SubmitEvent', Event, {submitter: null});
mkEvent('StorageEvent', Event, {key: null, oldValue: null, newValue: null, url: '', storageArea: null});
mkEvent('PromiseRejectionEvent', Event, {promise: null, reason: undefined});
mkEvent('AnimationEvent', Event, {animationName: '', elapsedTime: 0, pseudoElement: ''});
mkEvent('TransitionEvent', Event, {propertyName: '', elapsedTime: 0, pseudoElement: ''});
mkEvent('ClipboardEvent', Event, {clipboardData: null});
mkEvent('SecurityPolicyViolationEvent', Event, {blockedURI: '', violatedDirective: ''});
mkEvent('MediaQueryListEvent', Event, {media: '', matches: false});

class EventTarget {
  constructor() { hide(this, LIS, null); }
  addEventListener(type, fn, opt) {
    if (this == null) return G.addEventListener(type, fn, opt);   /* bare addEventListener(...) in strict code */
    if (!fn) return;
    const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
    const once = !!(opt && typeof opt === 'object' && opt.once), passive = !!(opt && typeof opt === 'object' && opt.passive);
    let m = this[LIS]; if (!m) { m = new Map(); hide(this, LIS, m); }
    let a = m.get(type); if (!a) { a = []; m.set(type, a); }
    for (const l of a) if (l.fn === fn && l.capture === capture) return;
    const rec = {fn, capture, once, passive, removed: false};
    a.push(rec);
    const sig = opt && typeof opt === 'object' && opt.signal;
    if (sig) { if (sig.aborted) { a.pop(); return; } sig.addEventListener('abort', () => this.removeEventListener(type, fn, capture)); }
  }
  removeEventListener(type, fn, opt) {
    if (this == null) return G.removeEventListener(type, fn, opt);
    const m = this[LIS]; if (!m) return;
    const a = m.get(type); if (!a) return;
    const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
    for (let i = 0; i < a.length; i++) if (a[i].fn === fn && a[i].capture === capture) { a[i].removed = true; a.splice(i, 1); return; }
  }
  dispatchEvent(ev) {
    if (this == null) return G.dispatchEvent(ev);
    if (!(ev instanceof Event)) throw new TypeError("Failed to execute 'dispatchEvent': parameter 1 is not of type 'Event'.");
    return dispatch(this, ev);
  }
}
G.EventTarget = EventTarget;

function parentForEvent(n, ev) {
  if (n instanceof ShadowRoot) return ev._comp ? n.host : null;
  if (n._p) return n._p;
  if (n.nodeType === 9) return G;
  return null;
}
function inlineHandler(node, type) {
  let on = node._on;
  if (on && on[type] !== undefined) return on[type];
  let tgt = node;
  if (node === G && G.document && G.document.body && BODY_FWD.has(type)) tgt = G.document.body;
  const code = tgt.nodeType === 1 && tgt._a ? tgt.getAttribute('on' + type) : null;
  if (code === null) return null;
  const f = compileHandler(tgt, code, 'on' + type);
  if (!on) { on = {}; hide(node, '_on', on); }
  on[type] = f;
  return f;
}
const BODY_FWD = new Set(['load', 'unload', 'beforeunload', 'hashchange', 'popstate', 'message', 'online', 'offline', 'pagehide', 'pageshow', 'storage', 'resize']);
function invoke(node, ev, capturePhase) {
  const m = node[LIS];
  let handlers = m && m.get(ev._t);
  const attr = (node._on && node._on[ev._t]) || ((node._a || node === G) && ONTYPES.has(ev._t) ? inlineHandler(node, ev._t) : null);
  if (!handlers && !attr) return;
  ev._ct = node;
  if (handlers) {
    handlers = handlers.slice();
    for (const l of handlers) {
      if (l.removed) continue;
      if (capturePhase === 1 && !l.capture) continue;
      if (capturePhase === 3 && l.capture) continue;
      if (l.once) node.removeEventListener(ev._t, l.fn, l.capture);
      ev._passive = l.passive;
      callListener(node, l.fn, ev);
      ev._passive = false;
      if (ev._stopi) return;
    }
  }
  if (attr && capturePhase !== 1) {
    const r = callListener(node, attr, ev);
    if (ev._t === 'error' && r === true) ev.preventDefault();
    else if (r === false && ev._t !== 'mouseover' && ev._t !== 'error') ev.preventDefault();
  }
}
function callListener(node, fn, ev) {
  try {
    if (typeof fn === 'function') return fn.call(node, ev);
    if (fn && typeof fn.handleEvent === 'function') return fn.handleEvent(ev);
  } catch (e) { reportError(e); }
}
function dispatch(target, ev, trusted) {
  ev._tg = target; ev._dp = false; ev._stop = false; ev._stopi = false;
  if (trusted) ev._trusted = true;
  const path = [];
  for (let n = target; n; n = parentForEvent(n, ev)) path.push(n);
  ev._path = path;
  for (let i = path.length - 1; i > 0 && !ev._stop; i--) { ev._ph = 1; invoke(path[i], ev, 1); }
  if (!ev._stop) { ev._ph = 2; invoke(target, ev, 2); }
  if (ev._b) for (let i = 1; i < path.length && !ev._stop; i++) { ev._ph = 3; invoke(path[i], ev, 3); }
  ev._ph = 0; ev._ct = null;
  return !ev._dp;
}
function fire(target, type, init, Cls) {
  const ev = new (Cls || Event)(type, init || {});
  return dispatch(target, ev, true);
}
/* on<event> properties */
const ONEVENTS = ['abort', 'blur', 'cancel', 'change', 'click', 'close', 'contextmenu', 'dblclick', 'error', 'focus', 'focusin', 'focusout', 'input', 'invalid', 'keydown', 'keypress', 'keyup', 'load', 'loadend', 'loadstart', 'mousedown', 'mouseenter', 'mouseleave', 'mousemove', 'mouseout', 'mouseover', 'mouseup', 'pointerdown', 'pointerup', 'pointermove', 'pointerover', 'pointerout', 'pointerenter', 'pointerleave', 'pointercancel', 'reset', 'resize', 'scroll', 'select', 'submit', 'toggle', 'wheel', 'touchstart', 'touchend', 'touchmove', 'touchcancel', 'animationend', 'transitionend', 'beforeinput', 'paste', 'copy', 'cut', 'drag', 'drop', 'dragstart', 'dragend', 'dragover', 'progress', 'readystatechange', 'visibilitychange', 'selectionchange', 'securitypolicyviolation'];
const ONTYPES = new Set();
const WINEVENTS = ['load', 'unload', 'beforeunload', 'hashchange', 'popstate', 'message', 'messageerror', 'online', 'offline', 'pagehide', 'pageshow', 'storage', 'unhandledrejection', 'rejectionhandled', 'resize', 'error', 'focus', 'blur', 'languagechange', 'orientationchange', 'DOMContentLoaded'];
function defineOn(proto, names) {
  for (const n of names) ONTYPES.add(n);
  for (const n of names) Object.defineProperty(proto, 'on' + n, {
    get() { return (this._on && this._on[n]) || ((this._a || this === G) ? inlineHandler(this, n) : null) || null; },
    set(f) { if (!this._on) hide(this, '_on', {}); this._on[n] = typeof f === 'function' ? f : null; },
    configurable: true, enumerable: true});
}

/* ================= nodes ================= */
class NodeList extends Array {
  item(i) { return this[i] === undefined ? null : this[i]; }
  static get [Symbol.species]() { return Array; }
}
class HTMLCollection extends Array {
  item(i) { return this[i] === undefined ? null : this[i]; }
  namedItem(n) { for (const e of this) if (e.id === n || e.getAttribute('name') === n) return e; return null; }
  static get [Symbol.species]() { return Array; }
}
G.NodeList = NodeList; G.HTMLCollection = HTMLCollection;
const mkList = (C, a) => { const l = new C(); for (let i = 0; i < a.length; i++) l.push(a[i]); return l; };

let MO_LIST = [];   /* active MutationObservers */
class Node extends EventTarget {
  constructor() { super(); hide(this, '_p', null); hide(this, '_n', null); hide(this, '_v', null); hide(this, '_doc', CUR_DOC); }
  get parentNode() { return this._p; }
  get parentElement() { return this._p && this._p.nodeType === 1 ? this._p : null; }
  get nextSibling() { return this._n; }
  get previousSibling() { return this._v; }
  get firstChild() { return this._f || null; }
  get lastChild() { return this._l || null; }
  get ownerDocument() { return this.nodeType === 9 ? null : this._doc; }
  get childNodes() {
    if (this._cn && this._cnv === this._ver) return this._cn;
    const l = new NodeList();
    for (let c = this._f; c; c = c._n) l.push(c);
    hide(this, '_cn', l); hide(this, '_cnv', this._ver);
    return l;
  }
  hasChildNodes() { return !!this._f; }
  get isConnected() { let n = this; while (n) { if (n.nodeType === 9) return true; n = n._p || (n instanceof ShadowRoot ? n.host : null); } return false; }
  getRootNode(o) { let n = this; for (;;) { if (n._p) n = n._p; else if (o && o.composed && n instanceof ShadowRoot) n = n.host; else return n; } }
  get nodeValue() { return null; } set nodeValue(v) { }
  get textContent() {
    let s = '';
    for (let n = this._f; n; n = next(n, this)) if (n.nodeType === 3 || n.nodeType === 4) s += n._d;
    return s;
  }
  set textContent(v) {
    while (this._f) this.removeChild(this._f);
    v = v == null ? '' : String(v);
    if (v) this.appendChild(this._doc.createTextNode(v));
  }
  get baseURI() { return DOC_URL(); }
  appendChild(c) { return insert(this, c, null); }
  insertBefore(c, ref) { if (ref && ref._p !== this) throw DOMEx("Failed to execute 'insertBefore' on 'Node': The node before which the new node is to be inserted is not a child of this node.", 'NotFoundError'); return insert(this, c, ref || null); }
  removeChild(c) { if (!c || c._p !== this) throw DOMEx("Failed to execute 'removeChild' on 'Node': The node to be removed is not a child of this node.", 'NotFoundError'); remove(c); return c; }
  replaceChild(n, o) { if (o._p !== this) throw DOMEx("The node to be replaced is not a child of this node.", 'NotFoundError'); if (n === o) return o; const ref = o._n === n ? n._n : o._n; remove(o); insert(this, n, ref); return o; }
  contains(o) { for (let n = o; n; n = n._p) if (n === this) return true; return false; }
  cloneNode(deep) {
    const c = this._clone();
    if (deep) for (let k = this._f; k; k = k._n) c.appendChild(k.cloneNode(true));
    return c;
  }
  isSameNode(o) { return this === o; }
  isEqualNode(o) { return !!o && o.nodeType === this.nodeType && (this.nodeType === 1 ? o.outerHTML === this.outerHTML : o.textContent === this.textContent); }
  compareDocumentPosition(o) {
    if (o === this) return 0;
    if (this.contains(o)) return 20; if (o.contains(this)) return 10;
    const a = ancestors(this), b = ancestors(o);
    if (a[0] !== b[0]) return 33;
    let i = 0; while (a[i] === b[i]) i++;
    const p = a[i - 1];
    for (let c = p._f; c; c = c._n) { if (c === a[i]) return 4; if (c === b[i]) return 2; }
    return 0;
  }
  normalize() {
    for (let c = this._f; c;) {
      const n = c._n;
      if (c.nodeType === 3) { if (!c._d) remove(c); else while (c._n && c._n.nodeType === 3) { c._d += c._n._d; remove(c._n); } }
      else if (c.nodeType === 1) c.normalize();
      c = c._n === n ? n : c._n;
    }
  }
  lookupNamespaceURI() { return null; } lookupPrefix() { return null; } isDefaultNamespace(n) { return n === HTML_NS; }
}
Object.assign(Node, {ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, CDATA_SECTION_NODE: 4, PROCESSING_INSTRUCTION_NODE: 7, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_TYPE_NODE: 10, DOCUMENT_FRAGMENT_NODE: 11,
  DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4, DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16, DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC: 32});
for (const k of Object.keys(Node)) if (/^[A-Z_]+$/.test(k)) Node.prototype[k] = Node[k];
G.Node = Node;
function ancestors(n) { const a = []; for (; n; n = n._p) a.unshift(n); return a; }
/* pre-order successor within root */
function next(n, root) {
  if (n._f) return n._f;
  while (n && n !== root) { if (n._n) return n._n; n = n._p; }
  return null;
}
function nextSkip(n, root) { while (n && n !== root) { if (n._n) return n._n; n = n._p; } return null; }

function checkInsert(parent, c) {
  if (!(c instanceof Node)) throw new TypeError("Failed to execute 'appendChild' on 'Node': parameter 1 is not of type 'Node'.");
  if (c.contains(parent)) throw DOMEx("Failed to execute 'appendChild' on 'Node': The new child element contains the parent.", 'HierarchyRequestError');
  if (parent.nodeType !== 1 && parent.nodeType !== 9 && parent.nodeType !== 11) throw DOMEx('This node type does not support this method.', 'HierarchyRequestError');
}
function insert(parent, c, ref) {
  checkInsert(parent, c);
  if (c.nodeType === 11) {
    const kids = [];
    for (let k = c._f; k; k = k._n) kids.push(k);
    for (const k of kids) { remove(k, true); link(parent, k, ref); }
    if (kids.length) { c._ver = (c._ver | 0) + 1; mutated(parent, kids, [], ref ? ref._v : parent._l, ref); for (const k of kids) connectedHook(k); }
    return c;
  }
  if (ref === c) ref = c._n;
  if (c._p) remove(c);
  link(parent, c, ref);
  mutated(parent, [c], [], c._v, c._n);
  connectedHook(c);
  return c;
}
function link(parent, c, ref) {
  c._p = parent;
  if (ref) { c._n = ref; c._v = ref._v; if (ref._v) ref._v._n = c; else parent._f = c; ref._v = c; }
  else { c._v = parent._l || null; c._n = null; if (parent._l) parent._l._n = c; else parent._f = c; parent._l = c; }
  parent._ver = (parent._ver | 0) + 1;
  const d = parent.nodeType === 9 ? parent : parent._doc;
  if (d && c._doc !== d) adopt(c, d);
  MV++;
}
function adopt(n, d) { n._doc = d; for (let k = n._f; k; k = k._n) adopt(k, d); if (n._tpl) adopt(n._tpl, d); }
function remove(c, quiet) {
  const p = c._p; if (!p) return;
  const prev = c._v, nx = c._n;
  if (prev) prev._n = nx; else p._f = nx;
  if (nx) nx._v = prev; else p._l = prev;
  c._p = c._n = c._v = null;
  p._ver = (p._ver | 0) + 1;
  MV++;
  if (!quiet) mutated(p, [], [c], prev, nx);
  disconnectedHook(c, p);
}
function mutated(target, added, removed, prev, nx) {
  if (!MO_LIST.length) return;
  queueRecord(target, {type: 'childList', target, addedNodes: mkList(NodeList, added), removedNodes: mkList(NodeList, removed), previousSibling: prev || null, nextSibling: nx || null, attributeName: null, attributeNamespace: null, oldValue: null});
}

class CharacterData extends Node {
  get data() { return this._d; } set data(v) { const o = this._d; this._d = v == null ? '' : String(v); MV++; queueRecord(this, {type: 'characterData', target: this, oldValue: o, addedNodes: new NodeList(), removedNodes: new NodeList(), previousSibling: null, nextSibling: null, attributeName: null, attributeNamespace: null}); }
  get nodeValue() { return this._d; } set nodeValue(v) { this.data = v; }
  get textContent() { return this._d; } set textContent(v) { this.data = v; }
  get length() { return this._d.length; }
  appendData(s) { this.data = this._d + s; }
  insertData(o, s) { this.data = this._d.slice(0, o) + s + this._d.slice(o); }
  deleteData(o, n) { this.data = this._d.slice(0, o) + this._d.slice(o + n); }
  replaceData(o, n, s) { this.data = this._d.slice(0, o) + s + this._d.slice(o + n); }
  substringData(o, n) { return this._d.substr(o, n); }
  get nextElementSibling() { let n = this._n; while (n && n.nodeType !== 1) n = n._n; return n; }
  get previousElementSibling() { let n = this._v; while (n && n.nodeType !== 1) n = n._v; return n; }
  remove() { if (this._p) remove(this); }
  before(...a) { childOps.before.call(this, ...a); } after(...a) { childOps.after.call(this, ...a); } replaceWith(...a) { childOps.replaceWith.call(this, ...a); }
}
class Text extends CharacterData {
  constructor(d) { super(); hide(this, '_d', d === undefined ? '' : String(d)); }
  get nodeType() { return 3; } get nodeName() { return '#text'; }
  get wholeText() { return this._d; }
  splitText(o) { const t = new Text(this._d.slice(o)); this.data = this._d.slice(0, o); if (this._p) insert(this._p, t, this._n); return t; }
  _clone() { return new Text(this._d); }
  get assignedSlot() { return null; }
}
class CDATASection extends Text { get nodeType() { return 4; } get nodeName() { return '#cdata-section'; } }
class Comment extends CharacterData {
  constructor(d) { super(); hide(this, '_d', d === undefined ? '' : String(d)); }
  get nodeType() { return 8; } get nodeName() { return '#comment'; }
  _clone() { return new Comment(this._d); }
}
class ProcessingInstruction extends CharacterData { get nodeType() { return 7; } get nodeName() { return this.target; } _clone() { const p = new ProcessingInstruction(); p.target = this.target; p._d = this._d; return p; } }
class DocumentType extends Node {
  constructor(name) { super(); hide(this, '_name', name || 'html'); }
  get nodeType() { return 10; } get nodeName() { return this._name; } get name() { return this._name; }
  get publicId() { return ''; } get systemId() { return ''; }
  _clone() { return new DocumentType(this._name); }
  remove() { if (this._p) remove(this); }
}
Object.assign(G, {CharacterData, Text, Comment, CDATASection, ProcessingInstruction, DocumentType});

/* ParentNode / ChildNode mixins */
function toNodes(args, doc) {
  if (args.length === 1 && args[0] instanceof Node) return args[0];
  const f = doc.createDocumentFragment();
  for (const a of args) f.appendChild(a instanceof Node ? a : doc.createTextNode(String(a)));
  return f;
}
const childOps = {
  before(...a) { const p = this._p; if (p) insert(p, toNodes(a, this._doc), this); },
  after(...a) { const p = this._p; if (p) insert(p, toNodes(a, this._doc), this._n); },
  replaceWith(...a) { const p = this._p; if (!p) return; const n = toNodes(a, this._doc); const nx = this._n; remove(this); insert(p, n, nx); },
};
const parentOps = {
  append(...a) { insert(this, toNodes(a, this._doc || this), null); },
  prepend(...a) { insert(this, toNodes(a, this._doc || this), this._f || null); },
  replaceChildren(...a) { while (this._f) remove(this._f); if (a.length) insert(this, toNodes(a, this._doc || this), null); },
  get children() { const l = new HTMLCollection(); for (let c = this._f; c; c = c._n) if (c.nodeType === 1) l.push(c); return l; },
  get childElementCount() { let k = 0; for (let c = this._f; c; c = c._n) if (c.nodeType === 1) k++; return k; },
  get firstElementChild() { let c = this._f; while (c && c.nodeType !== 1) c = c._n; return c || null; },
  get lastElementChild() { let c = this._l; while (c && c.nodeType !== 1) c = c._v; return c || null; },
  querySelector(s) { return qsa(this, s, true); },
  querySelectorAll(s) { return mkList(NodeList, qsa(this, s, false)); },
  getElementsByTagName(t) { return mkList(HTMLCollection, byTag(this, t)); },
  getElementsByTagNameNS(ns, t) { return mkList(HTMLCollection, byTag(this, t)); },
  getElementsByClassName(c) { return mkList(HTMLCollection, byClass(this, c)); },
};
function mixin(C, o) { for (const k of Object.getOwnPropertyNames(o)) Object.defineProperty(C.prototype, k, Object.getOwnPropertyDescriptor(o, k)); }
function byTag(root, t) {
  const a = []; t = String(t);
  const any = t === '*', lt = t.toLowerCase();
  for (let n = root._f && next(root, root); n; n = next(n, root)) if (n.nodeType === 1 && (any || n._ln === lt || n._ln === t)) a.push(n);
  return a;
}
function byClass(root, c) {
  const want = String(c).split(/\s+/).filter(Boolean); const a = [];
  if (!want.length) return a;
  for (let n = root._f && next(root, root); n; n = next(n, root)) if (n.nodeType === 1) { const cl = n._cls(); if (want.every(w => cl.includes(w))) a.push(n); }
  return a;
}

/* ================= attributes ================= */
class Attr extends Node {
  constructor(el, name, ns) { super(); hide(this, '_el', el); hide(this, '_an', name); hide(this, '_ns', ns || null); hide(this, '_val', ''); }
  get nodeType() { return 2; } get nodeName() { return this._an; } get name() { return this._an; } get localName() { const i = this._an.indexOf(':'); return i < 0 ? this._an : this._an.slice(i + 1); }
  get namespaceURI() { return this._ns; } get prefix() { const i = this._an.indexOf(':'); return i < 0 ? null : this._an.slice(0, i); }
  get value() { return this._el ? (this._el.getAttribute(this._an) || '') : this._val; } set value(v) { if (this._el) this._el.setAttribute(this._an, v); else this._val = String(v); }
  get nodeValue() { return this.value; } set nodeValue(v) { this.value = v; } get textContent() { return this.value; } set textContent(v) { this.value = v; }
  get ownerElement() { return this._el; } get specified() { return true; }
  _clone() { const a = new Attr(null, this._an, this._ns); a._val = this.value; return a; }
}
G.Attr = Attr;
class NamedNodeMap {
  constructor(el) { hide(this, '_el', el); }
  get length() { return this._el._a ? this._el._a.length / 2 : 0; }
  item(i) { const a = this._el._a; return a && i < a.length / 2 ? new Attr(this._el, a[2 * i]) : null; }
  getNamedItem(n) { return this._el.hasAttribute(n) ? new Attr(this._el, this._el._an(n)) : null; }
  getNamedItemNS(ns, n) { return this.getNamedItem(n); }
  setNamedItem(a) { this._el.setAttribute(a.name, a.value); return null; }
  removeNamedItem(n) { const a = this.getNamedItem(n); this._el.removeAttribute(n); return a; }
  *[Symbol.iterator]() { for (let i = 0; i < this.length; i++) yield this.item(i); }
}
const attrProxy = {get(t, k) { if (typeof k === 'string' && /^\d+$/.test(k)) return t.item(+k); if (k in t) { const v = t[k]; return typeof v === 'function' ? v.bind(t) : v; } return typeof k === 'string' && t._el.hasAttribute(k) ? t.getNamedItem(k) : undefined; },
  has(t, k) { return typeof k === 'string' && /^\d+$/.test(k) ? +k < t.length : k in t; }, ownKeys(t) { const r = []; for (let i = 0; i < t.length; i++) r.push(String(i)); return r; },
  getOwnPropertyDescriptor(t, k) { if (typeof k === 'string' && /^\d+$/.test(k) && +k < t.length) return {value: t.item(+k), enumerable: true, configurable: true}; return undefined; }};
G.NamedNodeMap = NamedNodeMap;

class DOMTokenList {
  constructor(el, attr) { hide(this, '_el', el); hide(this, '_at', attr); }
  _get() { const v = this._el.getAttribute(this._at); return v ? v.split(/[ \t\n\f\r]+/).filter(Boolean) : []; }
  _set(a) { this._el.setAttribute(this._at, a.join(' ')); }
  get length() { return this._get().length; }
  get value() { return this._el.getAttribute(this._at) || ''; } set value(v) { this._el.setAttribute(this._at, v); }
  item(i) { const a = this._get(); return i < a.length ? a[i] : null; }
  contains(t) { return this._get().includes(String(t)); }
  add(...t) { const a = this._get(); let ch = false; for (let x of t) { x = String(x); if (!x || /\s/.test(x)) throw DOMEx('The token provided contains HTML space characters, which are not valid in tokens.', x ? 'InvalidCharacterError' : 'SyntaxError'); if (!a.includes(x)) { a.push(x); ch = true; } } if (ch || !this._el.hasAttribute(this._at)) this._set(a); }
  remove(...t) { const a = this._get(); const b = a.filter(x => !t.map(String).includes(x)); if (b.length !== a.length || this._el.hasAttribute(this._at)) { if (b.length !== a.length) this._set(b); } }
  toggle(t, force) { t = String(t); const has = this.contains(t); if (force === undefined ? has : !force) { if (has) this.remove(t); return false; } if (!has) this.add(t); return true; }
  replace(o, n) { const a = this._get(); const i = a.indexOf(String(o)); if (i < 0) return false; a[i] = String(n); this._set([...new Set(a)]); return true; }
  supports() { return true; }
  toString() { return this.value; }
  forEach(f, t) { this._get().forEach((v, i) => f.call(t, v, i, this)); }
  entries() { return this._get().entries(); } keys() { return this._get().keys(); } values() { return this._get().values(); }
  [Symbol.iterator]() { return this._get()[Symbol.iterator](); }
}
G.DOMTokenList = DOMTokenList;

/* ================= CSSStyleDeclaration (inline) ================= */
const camel = s => s.replace(/-([a-z])/g, (m, c) => c.toUpperCase());
const kebab = s => s.startsWith('--') ? s : s.replace(/^(webkit|moz|ms)(?=[A-Z])/, '-$1').replace(/[A-Z]/g, c => '-' + c.toLowerCase());
function parseDecls(text) {
  const out = new Map(); if (!text) return out;
  let i = 0, start = 0, depth = 0, q = '';
  const push = (s) => { const c = s.indexOf(':'); if (c < 0) return; let k = s.slice(0, c).trim(); let v = s.slice(c + 1).trim(); if (!k) return; if (!k.startsWith('--')) k = k.toLowerCase(); let imp = false; const m = /!\s*important\s*$/i.exec(v); if (m) { v = v.slice(0, m.index).trim(); imp = true; } out.set(k, imp ? [v, 1] : v); };
  for (; i < text.length; i++) {
    const ch = text[i];
    if (q) { if (ch === q) q = ''; else if (ch === '\\') i++; continue; }
    if (ch === '"' || ch === "'") q = ch; else if (ch === '(') depth++; else if (ch === ')') depth--;
    else if (ch === ';' && depth <= 0) { push(text.slice(start, i)); start = i + 1; }
  }
  push(text.slice(start));
  return out;
}
class CSSStyleDeclaration {
  constructor(el) { hide(this, '_el', el); hide(this, '_m', null); hide(this, '_src', null); }
  _map() { const s = this._el ? (this._el.getAttribute('style') || '') : (this._txt || ''); if (this._src !== s) { this._m = parseDecls(s); this._src = s; } return this._m; }
  _write(m) { const t = [...m].map(([k, v]) => k + ': ' + (Array.isArray(v) ? v[0] + ' !important' : v) + ';').join(' '); this._src = t; this._m = m; if (this._el) { this._el._styleWrite = true; this._el.setAttribute('style', t); this._el._styleWrite = false; } else this._txt = t; }
  getPropertyValue(k) { const v = this._map().get(String(k).startsWith('--') ? String(k) : String(k).toLowerCase()); return v === undefined ? '' : Array.isArray(v) ? v[0] : v; }
  getPropertyPriority(k) { const v = this._map().get(String(k).toLowerCase()); return Array.isArray(v) ? 'important' : ''; }
  setProperty(k, v, pr) { k = String(k); if (!k.startsWith('--')) k = k.toLowerCase(); const m = new Map(this._map()); if (v === null || v === undefined || v === '') m.delete(k); else m.set(k, pr === 'important' ? [String(v), 1] : String(v)); this._write(m); }
  removeProperty(k) { k = String(k).toLowerCase(); const m = new Map(this._map()); const o = this.getPropertyValue(k); m.delete(k); this._write(m); return o; }
  get cssText() { return this._el ? (this._el.getAttribute('style') || '') : (this._txt || ''); } set cssText(v) { this._write(parseDecls(String(v))); }
  get length() { return this._map().size; }
  item(i) { return [...this._map().keys()][i] || ''; }
  get cssFloat() { return this.getPropertyValue('float'); } set cssFloat(v) { this.setProperty('float', v); }
  *[Symbol.iterator]() { yield* this._map().keys(); }
}
const styleProxy = {
  get(t, k) { if (typeof k !== 'string' || k in t) { const v = t[k]; return typeof v === 'function' ? v.bind(t) : v; } if (/^\d+$/.test(k)) return t.item(+k); return t.getPropertyValue(kebab(k)); },
  set(t, k, v) { if (typeof k !== 'string' || k in t) { t[k] = v; return true; } t.setProperty(kebab(k), v); return true; },
  has(t, k) { return true; },
};
G.CSSStyleDeclaration = CSSStyleDeclaration;

/* ================= elements ================= */
const VOID = new Set(['area', 'base', 'br', 'col', 'embed', 'hr', 'img', 'input', 'link', 'meta', 'param', 'source', 'track', 'wbr', 'keygen']);
const RAWTEXT = new Set(['script', 'style', 'xmp', 'iframe', 'noembed', 'noframes', 'noscript', 'plaintext']);
let CUR_DOC = null;
class Element extends Node {
  constructor() {
    super();
    hide(this, '_ln', null); hide(this, '_ns', HTML_NS); hide(this, '_a', null); hide(this, '_f', null); hide(this, '_l', null); hide(this, '_ver', 0);
    const nt = new.target;
    if (nt && CE_BY_CLASS && CE_BY_CLASS.has(nt)) { this._ln = CE_BY_CLASS.get(nt); }
  }
  get nodeType() { return 1; }
  get localName() { return this._ln; }
  get tagName() { return this._ns === HTML_NS ? this._ln.toUpperCase() : this._ln; }
  get nodeName() { return this.tagName; }
  get namespaceURI() { return this._ns; }
  get prefix() { return null; }
  _an(n) { n = String(n); return this._ns === HTML_NS ? n.toLowerCase() : n; }
  _ai(n) { const a = this._a; if (!a) return -1; for (let i = 0; i < a.length; i += 2) if (a[i] === n) return i; return -1; }
  getAttribute(n) { const i = this._ai(this._an(n)); return i < 0 ? null : this._a[i + 1]; }
  getAttributeNS(ns, n) { return this.getAttribute(n); }
  hasAttribute(n) { return this._ai(this._an(n)) >= 0; }
  hasAttributeNS(ns, n) { return this.hasAttribute(n); }
  hasAttributes() { return !!(this._a && this._a.length); }
  getAttributeNames() { const r = []; if (this._a) for (let i = 0; i < this._a.length; i += 2) r.push(this._a[i]); return r; }
  setAttribute(n, v) {
    n = this._an(n);
    if (!/^[^\s"'>\/=\x00-\x1f]+$/.test(n)) throw DOMEx("Failed to execute 'setAttribute' on 'Element': '" + n + "' is not a valid attribute name.", 'InvalidCharacterError');
    v = String(v);
    if (!this._a) this._a = [];
    const i = this._ai(n);
    const old = i < 0 ? null : this._a[i + 1];
    if (i < 0) this._a.push(n, v); else { if (old === v && n !== 'src') return; this._a[i + 1] = v; }
    MV++;
    if (n === 'style' || n === 'class' || n === 'id' || n === 'hidden') STYLEV_EL++;
    if (n === 'id' && this._doc) this._doc._ids = null;
    if (MO_LIST.length) queueRecord(this, {type: 'attributes', target: this, attributeName: n, attributeNamespace: null, oldValue: old, addedNodes: new NodeList(), removedNodes: new NodeList(), previousSibling: null, nextSibling: null});
    this._attrChanged(n, old, v);
  }
  setAttributeNS(ns, n, v) { this.setAttribute(n, v); }
  removeAttribute(n) {
    n = this._an(n);
    const i = this._ai(n); if (i < 0) return;
    const old = this._a[i + 1];
    this._a.splice(i, 2);
    MV++;
    if (n === 'style' || n === 'class' || n === 'id' || n === 'hidden') STYLEV_EL++;
    if (n === 'id' && this._doc) this._doc._ids = null;
    if (MO_LIST.length) queueRecord(this, {type: 'attributes', target: this, attributeName: n, attributeNamespace: null, oldValue: old, addedNodes: new NodeList(), removedNodes: new NodeList(), previousSibling: null, nextSibling: null});
    this._attrChanged(n, old, null);
  }
  removeAttributeNS(ns, n) { this.removeAttribute(n); }
  toggleAttribute(n, f) { const h = this.hasAttribute(n); if (f === undefined ? h : !f) { if (h) this.removeAttribute(n); return false; } if (!h) this.setAttribute(n, ''); return true; }
  getAttributeNode(n) { return this.hasAttribute(n) ? new Attr(this, this._an(n)) : null; }
  setAttributeNode(a) { this.setAttribute(a.name, a.value); return null; }
  removeAttributeNode(a) { this.removeAttribute(a.name); return a; }
  _attrChanged(n, o, v) {
    if (n.startsWith('on') && ONTYPES.has(n.slice(2))) { if (!this._on) hide(this, '_on', {}); this._on[n.slice(2)] = v == null ? null : compileHandler(this, v, n); }
    const ce = this._ce; if (ce && ce.observed && ce.observed.includes(n) && typeof this.attributeChangedCallback === 'function') { try { this.attributeChangedCallback(n, o, v); } catch (e) { reportError(e); } }
  }
  get attributes() { return new Proxy(new NamedNodeMap(this), attrProxy); }
  get id() { return this.getAttribute('id') || ''; } set id(v) { this.setAttribute('id', v); }
  get className() { return this.getAttribute('class') || ''; } set className(v) { this.setAttribute('class', v); }
  _cls() { const v = this.getAttribute('class'); return v ? v.split(/[ \t\n\f\r]+/).filter(Boolean) : []; }
  get classList() { return this._clist || (hide(this, '_clist', new DOMTokenList(this, 'class')), this._clist); }
  set classList(v) { this.setAttribute('class', v); }
  get slot() { return this.getAttribute('slot') || ''; } set slot(v) { this.setAttribute('slot', v); }
  get innerHTML() { return serializeChildren(this._tpl || this); }
  set innerHTML(v) {
    const t = this._tpl || this;
    while (t._f) remove(t._f);
    const f = parseFragment(v == null ? '' : String(v), this);
    insert(t, f, null);
  }
  get outerHTML() { return serialize(this); }
  set outerHTML(v) { const p = this._p; if (!p) return; const f = parseFragment(String(v), p.nodeType === 1 ? p : this._doc.body); insert(p, f, this); remove(this); }
  insertAdjacentHTML(pos, html) {
    pos = String(pos).toLowerCase();
    const ctx = pos === 'beforebegin' || pos === 'afterend' ? this._p : this;
    const f = parseFragment(String(html), ctx && ctx.nodeType === 1 ? ctx : this);
    insertAdjacent(this, pos, f);
  }
  insertAdjacentElement(pos, el) { return insertAdjacent(this, String(pos).toLowerCase(), el); }
  insertAdjacentText(pos, t) { insertAdjacent(this, String(pos).toLowerCase(), this._doc.createTextNode(t)); }
  matches(s) { return matchSel(parseSel(s), this, null); }
  webkitMatchesSelector(s) { return this.matches(s); }
  closest(s) { const sel = parseSel(s); for (let n = this; n && n.nodeType === 1; n = n._p) if (matchSel(sel, n, null)) return n; return null; }
  get nextElementSibling() { let n = this._n; while (n && n.nodeType !== 1) n = n._n; return n; }
  get previousElementSibling() { let n = this._v; while (n && n.nodeType !== 1) n = n._v; return n; }
  remove() { if (this._p) remove(this); }
  before(...a) { childOps.before.call(this, ...a); } after(...a) { childOps.after.call(this, ...a); } replaceWith(...a) { childOps.replaceWith.call(this, ...a); }
  _clone() {
    const e = this._doc.createElementNS(this._ns, this._ln);
    if (this._a) e._a = this._a.slice();
    if (this._ln === 'input' || this._ln === 'textarea' || this._ln === 'select') { if (this._dirty) { e._val = this._val; e._dirty = true; } if (this._chk !== undefined) e._chk = this._chk; }
    if (this._tpl) for (let k = this._tpl._f; k; k = k._n) e._tpl.appendChild(k.cloneNode(true));
    return e;
  }
  attachShadow(o) { if (this._shadow) throw DOMEx('Shadow root cannot be created on a host which already hosts a shadow tree.', 'NotSupportedError'); const s = new ShadowRoot(this, o && o.mode); hide(this, '_shadow', s); return s; }
  get shadowRoot() { return this._shadow && this._shadow.mode === 'open' ? this._shadow : null; }
  get assignedSlot() { return null; }
  getBoundingClientRect() { return rectOf(this); }
  getClientRects() { const r = rectOf(this); return r.width || r.height ? [r] : []; }
  checkVisibility() { return isRendered(this); }
  scrollIntoView(o) { scrollTo_(this, o); }
  scrollIntoViewIfNeeded() { const r = rectOf(this); if (r.top < 0 || r.bottom > G.innerHeight) scrollTo_(this, {block: 'center'}); }
  scroll() {} scrollTo() {} scrollBy() {}
  get scrollTop() { return this._st || 0; } set scrollTop(v) { this._st = +v || 0; }
  get scrollLeft() { return this._sl || 0; } set scrollLeft(v) { this._sl = +v || 0; }
  get scrollWidth() { return rectOf(this).width; } get scrollHeight() { return rectOf(this).height; }
  get clientWidth() { return rectOf(this).width; } get clientHeight() { return rectOf(this).height; }
  get clientTop() { return 0; } get clientLeft() { return 0; }
  get offsetWidth() { return rectOf(this).width; } get offsetHeight() { return rectOf(this).height; }
  get offsetTop() { return rectOf(this).top + G.scrollY; } get offsetLeft() { return rectOf(this).left; }
  get offsetParent() { return isRendered(this) ? (this._doc.body === this ? null : this._doc.body) : null; }
  animate() { return {finished: Promise.resolve(), cancel() {}, play() {}, pause() {}, finish() {}, onfinish: null, addEventListener() {}}; }
  getAnimations() { return []; }
  requestFullscreen() { return Promise.reject(DOMEx('Fullscreen is not supported', 'NotSupportedError')); }
  requestPointerLock() {} releasePointerCapture() {} setPointerCapture() {} hasPointerCapture() { return false; }
  get part() { return new DOMTokenList(this, 'part'); }
  get innerText() { return innerText(this); }
  set innerText(v) { this.textContent = v; }
  get outerText() { return innerText(this); }
  get ariaLabel() { return this.getAttribute('aria-label'); } set ariaLabel(v) { this.setAttribute('aria-label', v); }
  get role() { return this.getAttribute('role'); } set role(v) { this.setAttribute('role', v); }
}
mixin(Element, parentOps);
G.Element = Element;
let CE_BY_CLASS = null;
let STYLEV_EL = 1;
function insertAdjacent(el, pos, node) {
  if (pos === 'beforebegin') { if (!el._p) return null; insert(el._p, node, el); }
  else if (pos === 'afterbegin') insert(el, node, el._f);
  else if (pos === 'beforeend') insert(el, node, null);
  else if (pos === 'afterend') { if (!el._p) return null; insert(el._p, node, el._n); }
  else throw DOMEx("The value provided ('" + pos + "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.", 'SyntaxError');
  return node;
}
function compileHandler(el, code, name) {
  try {
    const f = new Function('event', 'with(this.ownerDocument||{}){with(this.form||{}){with(this){' + code + '\n}}}');
    return function (ev) { return f.call(this, ev); };
  } catch (e) { reportError(e); return null; }
}

class DocumentFragment extends Node {
  constructor() { super(); hide(this, '_f', null); hide(this, '_l', null); hide(this, '_ver', 0); }
  get nodeType() { return 11; } get nodeName() { return '#document-fragment'; }
  getElementById(id) { for (let n = this._f; n; n = next(n, this)) if (n.nodeType === 1 && n.getAttribute('id') === id) return n; return null; }
  _clone() { return this._doc.createDocumentFragment(); }
}
mixin(DocumentFragment, parentOps);
class ShadowRoot extends DocumentFragment {
  constructor(host, mode) { super(); hide(this, 'host', host); hide(this, 'mode', mode || 'open'); hide(this, '_doc', host._doc); }
  get innerHTML() { return serializeChildren(this); } set innerHTML(v) { while (this._f) remove(this._f); insert(this, parseFragment(String(v), this.host), null); }
  get activeElement() { const a = this._doc.activeElement; return a && this.contains(a) ? a : null; }
  get delegatesFocus() { return false; }
  get adoptedStyleSheets() { return []; } set adoptedStyleSheets(v) {}
}
G.DocumentFragment = DocumentFragment; G.ShadowRoot = ShadowRoot;

/* ================= selectors ================= */
const SEL_CACHE = new Map();
function selErr(s) { return DOMEx("Failed to execute 'querySelectorAll' on 'Document': '" + s + "' is not a valid selector.", 'SyntaxError'); }
function parseSel(src) {
  src = String(src);
  let c = SEL_CACHE.get(src);
  if (c) return c;
  let i = 0;
  const s = src;
  const ws = () => { while (i < s.length && /\s/.test(s[i])) i++; };
  const ident = () => {
    let r = '';
    while (i < s.length) {
      const ch = s[i];
      if (/[\w\-\u00a0-\uffff]/.test(ch)) { r += ch; i++; }
      else if (ch === '\\') { i++; const m = /^[0-9a-fA-F]{1,6}\s?/.exec(s.slice(i)); if (m) { r += String.fromCodePoint(parseInt(m[0], 16)); i += m[0].length; } else { r += s[i]; i++; } }
      else break;
    }
    return r;
  };
  const str = () => { const q = s[i++]; let r = ''; while (i < s.length && s[i] !== q) { if (s[i] === '\\') { i++; } r += s[i++]; } i++; return r; };
  function compound() {
    const c = {tag: null, id: null, cls: [], attrs: [], pseudo: []};
    let any = false;
    if (s[i] === '*') { i++; any = true; }
    else if (/[\w\-\\\u00a0-\uffff]/.test(s[i] || '')) { c.tag = ident().toLowerCase(); any = true; }
    for (;;) {
      const ch = s[i];
      if (ch === '#') { i++; c.id = ident(); any = true; }
      else if (ch === '.') { i++; c.cls.push(ident()); any = true; }
      else if (ch === '[') {
        i++; ws();
        let name = ident(); if (s[i] === '|') { i++; name = ident(); }
        ws();
        let op = null, val = null, flag = '';
        if (s[i] && s[i] !== ']') {
          if (s[i] === '=') { op = '='; i++; } else { op = s[i] + s[i + 1]; i += 2; }
          ws();
          val = s[i] === '"' || s[i] === "'" ? str() : ident();
          ws();
          if (/[iIsS]/.test(s[i] || '') && s[i + 1] !== undefined) { flag = s[i].toLowerCase(); i++; ws(); }
        }
        if (s[i] !== ']') throw selErr(src);
        i++;
        c.attrs.push({name: name.toLowerCase(), op, val, flag});
        any = true;
      } else if (ch === ':') {
        i++;
        let el = false; if (s[i] === ':') { i++; el = true; }
        const name = ident().toLowerCase();
        let arg = null;
        if (s[i] === '(') {
          i++; let depth = 1, st = i;
          while (i < s.length && depth) { if (s[i] === '(') depth++; else if (s[i] === ')') depth--; else if (s[i] === '"' || s[i] === "'") { const q = s[i]; i++; while (i < s.length && s[i] !== q) i++; } i++; }
          arg = s.slice(st, i - 1).trim();
        }
        c.pseudo.push(pseudo(name, arg, el));
        any = true;
      } else break;
    }
    if (!any) throw selErr(src);
    return c;
  }
  function complex() {
    const parts = [];   /* [compound, combinator-to-previous] right side last */
    ws();
    if (/^[>+~]/.test(s[i] || '')) { parts.push({scope: true}); }
    let comb = null;
    while (i < s.length && s[i] !== ',') {
      if (/[>+~]/.test(s[i])) { comb = s[i]; i++; ws(); continue; }
      if (parts.length && comb === null && parts[parts.length - 1].scope !== true) comb = ' ';
      const cpd = compound();
      cpd.comb = parts.length ? (comb || ' ') : null;
      parts.push(cpd);
      comb = null;
      const before = i; ws(); if (i > before && i < s.length && !/[>+~,]/.test(s[i])) comb = ' ';
    }
    if (!parts.length || (parts.length === 1 && parts[0].scope)) throw selErr(src);
    return parts;
  }
  const list = [];
  for (;;) { list.push(complex()); if (s[i] === ',') { i++; continue; } break; }
  for (const cx of list) {
    let spec = 0;
    for (const p of cx) if (!p.scope) spec += (p.id ? 10000 : 0) + (p.cls.length + p.attrs.length + p.pseudo.filter(x => !x.el).length) * 100 + (p.tag ? 1 : 0);
    cx.spec = spec;
  }
  if (SEL_CACHE.size > 2000) SEL_CACHE.clear();
  SEL_CACHE.set(src, list);
  return list;
}
function nth(arg) {
  arg = arg.replace(/\s+/g, '').toLowerCase();
  if (arg === 'odd') return [2, 1]; if (arg === 'even') return [2, 0];
  const m = /^([+-]?\d*)n([+-]\d+)?$/.exec(arg);
  if (m) return [m[1] === '' || m[1] === '+' ? 1 : m[1] === '-' ? -1 : +m[1], m[2] ? +m[2] : 0];
  return [0, +arg];
}
const nthOk = (ab, k) => ab[0] === 0 ? k === ab[1] : (k - ab[1]) / ab[0] >= 0 && (k - ab[1]) % ab[0] === 0;
function pseudo(name, arg, el) {
  const P = {name, arg, el};
  switch (name) {
    case 'not': case 'is': case 'where': case 'matches': case '-webkit-any': P.sub = parseSel(arg); break;
    case 'has': P.sub = parseSel(arg.replace(/^\s*([>+~])/, ':scope $1')); break;
    case 'nth-child': case 'nth-last-child': {
      const m = /^(.*?)\s+of\s+(.*)$/i.exec(arg);
      P.ab = nth(m ? m[1] : arg); if (m) P.sub = parseSel(m[2]); break;
    }
    case 'nth-of-type': case 'nth-last-of-type': P.ab = nth(arg); break;
  }
  return P;
}
const FOCUSABLE = el => {
  if (el.nodeType !== 1 || el.hasAttribute('disabled')) return false;
  const t = el._ln;
  if (t === 'input') return (el.getAttribute('type') || '').toLowerCase() !== 'hidden';
  if (t === 'button' || t === 'select' || t === 'textarea' || t === 'iframe' || t === 'summary') return true;
  if (t === 'a' || t === 'area') return el.hasAttribute('href') || el.hasAttribute('tabindex');
  return el.hasAttribute('tabindex') || el.isContentEditable;
};
function matchPseudo(p, e, scope) {
  switch (p.name) {
    case 'not': return !p.sub.some(cx => matchComplex(cx, e, scope));
    case 'is': case 'where': case 'matches': case '-webkit-any': return p.sub.some(cx => matchComplex(cx, e, scope));
    case 'has': {
      for (let n = e._f && next(e, e); n; n = next(n, e)) if (n.nodeType === 1 && p.sub.some(cx => matchComplex(cx, n, e))) return true;
      if (/^\s*[+~]/.test(p.arg)) for (let n = e._n; n; n = n._n) if (n.nodeType === 1 && p.sub.some(cx => matchComplex(cx, n, e))) return true;
      return false;
    }
    case 'scope': return scope ? e === scope : e === e._doc.documentElement;
    case 'root': return e._p && e._p.nodeType === 9;
    case 'first-child': { let n = e._v; while (n && n.nodeType !== 1) n = n._v; return !n; }
    case 'last-child': { let n = e._n; while (n && n.nodeType !== 1) n = n._n; return !n; }
    case 'only-child': return matchPseudo({name: 'first-child'}, e) && matchPseudo({name: 'last-child'}, e);
    case 'first-of-type': { for (let n = e._v; n; n = n._v) if (n.nodeType === 1 && n._ln === e._ln) return false; return true; }
    case 'last-of-type': { for (let n = e._n; n; n = n._n) if (n.nodeType === 1 && n._ln === e._ln) return false; return true; }
    case 'only-of-type': return matchPseudo({name: 'first-of-type'}, e) && matchPseudo({name: 'last-of-type'}, e);
    case 'nth-child': { let k = 1; for (let n = e._v; n; n = n._v) if (n.nodeType === 1 && (!p.sub || p.sub.some(cx => matchComplex(cx, n, scope)))) k++; return (!p.sub || p.sub.some(cx => matchComplex(cx, e, scope))) && nthOk(p.ab, k); }
    case 'nth-last-child': { let k = 1; for (let n = e._n; n; n = n._n) if (n.nodeType === 1 && (!p.sub || p.sub.some(cx => matchComplex(cx, n, scope)))) k++; return (!p.sub || p.sub.some(cx => matchComplex(cx, e, scope))) && nthOk(p.ab, k); }
    case 'nth-of-type': { let k = 1; for (let n = e._v; n; n = n._v) if (n.nodeType === 1 && n._ln === e._ln) k++; return nthOk(p.ab, k); }
    case 'nth-last-of-type': { let k = 1; for (let n = e._n; n; n = n._n) if (n.nodeType === 1 && n._ln === e._ln) k++; return nthOk(p.ab, k); }
    case 'empty': for (let n = e._f; n; n = n._n) if (n.nodeType === 1 || ((n.nodeType === 3) && n._d)) return false; return true;
    case 'checked': return (e._ln === 'input' && (e.type === 'checkbox' || e.type === 'radio') && e.checked) || (e._ln === 'option' && e.selected);
    case 'disabled': return isDisabled(e);
    case 'enabled': return /^(input|button|select|textarea|option|optgroup|fieldset)$/.test(e._ln) && !isDisabled(e);
    case 'focus': return e._doc.activeElement === e;
    case 'focus-visible': return e._doc.activeElement === e;
    case 'focus-within': { const a = e._doc.activeElement; return !!a && e.contains(a); }
    case 'hover': return HOVER.includes(e);
    case 'active': return ACTIVE === e;
    case 'link': case 'any-link': return (e._ln === 'a' || e._ln === 'area') && e.hasAttribute('href');
    case 'visited': return false;
    case 'target': { const h = G.location.hash.slice(1); return !!h && e.id === h; }
    case 'required': return e.hasAttribute('required');
    case 'optional': return /^(input|select|textarea)$/.test(e._ln) && !e.hasAttribute('required');
    case 'read-only': return !(/^(input|textarea)$/.test(e._ln) && !e.hasAttribute('readonly') && !isDisabled(e)) && !e.isContentEditable;
    case 'read-write': return (/^(input|textarea)$/.test(e._ln) && !e.hasAttribute('readonly') && !isDisabled(e)) || e.isContentEditable;
    case 'placeholder-shown': return /^(input|textarea)$/.test(e._ln) && e.hasAttribute('placeholder') && !e.value;
    case 'defined': return !e._ln.includes('-') || !!CE_REG.get(e._ln);
    case 'valid': return !e.checkValidity || e.checkValidity();
    case 'invalid': return !!e.checkValidity && !e.checkValidity();
    case 'indeterminate': return !!e.indeterminate;
    case 'default': return e._ln === 'option' ? e.hasAttribute('selected') : e.hasAttribute('checked');
    case 'lang': { for (let n = e; n && n.nodeType === 1; n = n._p) { const l = n.getAttribute('lang'); if (l !== null) return l.toLowerCase().startsWith(String(p.arg).toLowerCase()); } return false; }
    case 'dir': return String(p.arg) === 'ltr';
    case 'host': return false;
    case 'modal': case 'fullscreen': case 'picture-in-picture': case 'autofill': case 'playing': case 'paused': return false;
    case 'open': return e.hasAttribute('open');
    case 'before': case 'after': case 'first-line': case 'first-letter': case 'placeholder': case 'selection': case 'marker': case 'backdrop': case 'file-selector-button': return p.el ? false : false;
    default:
      if (p.name.startsWith('-webkit-') || p.name.startsWith('-moz-')) return false;
      throw selErr(':' + p.name);
  }
}
function isDisabled(e) {
  if (!/^(input|button|select|textarea|option|optgroup|fieldset)$/.test(e._ln)) return false;
  if (e.hasAttribute('disabled')) return true;
  for (let n = e._p; n && n.nodeType === 1; n = n._p) if (n._ln === 'fieldset' && n.hasAttribute('disabled')) return true;
  return false;
}
let HOVER = [], ACTIVE = null;
function matchCompound(c, e, scope) {
  if (c.scope) return e === scope;
  if (c.tag && c.tag !== e._ln && c.tag !== String(e._ln).toLowerCase()) return false;
  if (c.id !== null && e.getAttribute('id') !== c.id) return false;
  if (c.cls.length) { const cl = e._cls(); for (const x of c.cls) if (!cl.includes(x)) return false; }
  for (const a of c.attrs) {
    let v = e.getAttribute(a.name);
    if (v === null) return false;
    if (!a.op) continue;
    let w = a.val;
    if (a.flag === 'i' || (a.name === 'type' && e._ns === HTML_NS)) { v = v.toLowerCase(); w = w.toLowerCase(); }
    switch (a.op) {
      case '=': if (v !== w) return false; break;
      case '~=': if (!v.split(/\s+/).includes(w)) return false; break;
      case '|=': if (v !== w && !v.startsWith(w + '-')) return false; break;
      case '^=': if (!w || !v.startsWith(w)) return false; break;
      case '$=': if (!w || !v.endsWith(w)) return false; break;
      case '*=': if (!w || !v.includes(w)) return false; break;
      default: return false;
    }
  }
  for (const p of c.pseudo) if (!matchPseudo(p, e, scope)) return false;
  return true;
}
function matchComplex(cx, e, scope) {
  let k = cx.length - 1;
  if (!matchCompound(cx[k], e, scope)) return false;
  return matchFrom(cx, k, e, scope);
}
function matchFrom(cx, k, e, scope) {
  if (k === 0) return true;
  const comb = cx[k].comb, prev = cx[k - 1];
  if (comb === '>') { const p = e._p; return !!p && (prev.scope ? p === scope : p.nodeType === 1 && matchCompound(prev, p, scope) && matchFrom(cx, k - 1, p, scope)); }
  if (comb === ' ') { for (let p = e._p; p && p.nodeType === 1; p = p._p) { if (prev.scope ? p === scope : matchCompound(prev, p, scope) && matchFrom(cx, k - 1, p, scope)) return true; } return prev.scope && e._p === scope; }
  if (comb === '+') { let p = e._v; while (p && p.nodeType !== 1) p = p._v; return !!p && (prev.scope ? p === scope : matchCompound(prev, p, scope) && matchFrom(cx, k - 1, p, scope)); }
  if (comb === '~') { for (let p = e._v; p; p = p._v) if (p.nodeType === 1 && (prev.scope ? p === scope : matchCompound(prev, p, scope) && matchFrom(cx, k - 1, p, scope))) return true; return false; }
  return false;
}
function matchSel(list, e, scope) { for (const cx of list) if (matchComplex(cx, e, scope)) return true; return false; }
function qsa(root, s, one) {
  const list = parseSel(s);
  const scope = root.nodeType === 1 ? root : null;
  /* fast path: a single #id */
  if (list.length === 1 && list[0].length === 1) {
    const c = list[0][0];
    if (c.id !== null && !c.tag && !c.cls.length && !c.attrs.length && !c.pseudo.length) {
      const d = root.nodeType === 9 ? root : null;
      if (d) { const e = d.getElementById(c.id); return one ? e : e ? [e] : []; }
    }
  }
  const out = [];
  for (let n = root._f && next(root, root); n; n = next(n, root)) {
    if (n.nodeType !== 1) continue;
    if (matchSel(list, n, scope)) { if (one) return n; out.push(n); }
    if (n._tpl) { /* template contents are not part of the tree */ }
  }
  return one ? null : out;
}
G.__ne_parseSel = parseSel;

/* ================= serialization ================= */
const escText = s => s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/\u00a0/g, '&nbsp;');
const escAttr = s => s.replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/\u00a0/g, '&nbsp;');
function serialize(n) {
  switch (n.nodeType) {
    case 1: {
      let s = '<' + n._ln;
      if (n._a) for (let i = 0; i < n._a.length; i += 2) s += ' ' + n._a[i] + '="' + escAttr(n._a[i + 1]) + '"';
      s += '>';
      if (n._ns === HTML_NS && VOID.has(n._ln)) return s;
      return s + serializeChildren(n._tpl || n) + '</' + n._ln + '>';
    }
    case 3: { const p = n._p; return p && p.nodeType === 1 && RAWTEXT.has(p._ln) && p._ns === HTML_NS ? n._d : escText(n._d); }
    case 4: return '<![CDATA[' + n._d + ']]>';
    case 8: return '<!--' + n._d + '-->';
    case 7: return '<?' + n.target + ' ' + n._d + '>';
    case 10: return '<!DOCTYPE ' + n._name + '>';
    case 9: case 11: return serializeChildren(n);
  }
  return '';
}
function serializeChildren(n) { let s = ''; for (let c = n._f; c; c = c._n) s += serialize(c); return s; }

/* ================= parsing into the DOM ================= */
function makeBuilder(doc, root) {
  const stack = [root];
  let cur = root;
  const scripts = [];
  return {
    scripts,
    o(tag, attrs, ns) {
      const e = doc.createElementNS(ns === 1 ? SVG_NS : ns === 2 ? MATH_NS : HTML_NS, tag);
      if (attrs.length) e._a = attrs;
      if (tag === 'script' && ns === 0) { e._parser = true; scripts.push(e); }
      linkFast(cur, e);
      stack.push(e);
      cur = tag === 'template' && ns === 0 ? e._tpl : e;
    },
    c() { stack.pop(); const t = stack[stack.length - 1]; cur = t._tpl || t; if (stack.length === 1) cur = root; },
    t(s) { const l = cur._l; if (l && l.nodeType === 3) l._d += s; else linkFast(cur, new Text(s)); },
    m(s) { linkFast(cur, new Comment(s)); },
    d(n) { if (root.nodeType === 9) linkFast(root, new DocumentType(n)); },
  };
}
function linkFast(p, c) {
  c._p = p; c._doc = p.nodeType === 9 ? p : p._doc; c._v = p._l || null;
  if (p._l) p._l._n = c; else p._f = c;
  p._l = c; p._ver = (p._ver | 0) + 1;
}
function parseFragment(html, ctx) {
  const doc = ctx && ctx._doc ? ctx._doc : CUR_DOC;
  const f = doc.createDocumentFragment();
  const b = makeBuilder(doc, f);
  const ln = ctx && ctx._ln ? ctx._ln : 'body';
  NE.parseHTML(html, ln === 'html' ? 'body' : ln, b);
  for (const s of b.scripts) { s._started = true; s._parser = false; }
  MV++;
  return f;
}

/* ================= exports for part 2 ================= */
G.__ne_core = {NE, hide, def, Event, CustomEvent, EventTarget, Node, Element, Text, Comment, DocumentType, DocumentFragment, ShadowRoot, NodeList, HTMLCollection, Attr, CSSStyleDeclaration, styleProxy, DOMTokenList,
  dispatch, fire, defineOn, ONEVENTS, WINEVENTS, insert, remove, next, nextSkip, mkList, mixin, parentOps, parseSel, matchSel, qsa, serialize, serializeChildren, makeBuilder, parseFragment, linkFast,
  HTML_NS, SVG_NS, MATH_NS, VOID, RAWTEXT, FOCUSABLE, isDisabled, DOMEx, parseDecls, kebab, camel,
  get MV() { return MV; }, bumpMV() { MV++; }, get STYLEV_EL() { return STYLEV_EL; }, bumpStyle() { STYLEV_EL++; },
  setCurDoc(d) { CUR_DOC = d; }, get CUR_DOC() { return CUR_DOC; },
  setHover(a) { HOVER = a; }, setActive(a) { ACTIVE = a; }, setCE(m) { CE_BY_CLASS = m; },
  hooks: {}};
function connectedHook(n) { const h = G.__ne_core.hooks.connected; if (h) h(n); }
function disconnectedHook(n, p) { const h = G.__ne_core.hooks.disconnected; if (h) h(n, p); }
function queueRecord(t, r) { const h = G.__ne_core.hooks.record; if (h) h(t, r); }
function reportError(e) { const h = G.__ne_core.hooks.error; if (h) h(e); }
function rectOf(e) { return G.__ne_core.hooks.rect(e); }
function isRendered(e) { return G.__ne_core.hooks.rendered(e); }
function scrollTo_(e, o) { G.__ne_core.hooks.scrollInto(e, o); }
function innerText(e) { return G.__ne_core.hooks.innerText(e); }
function DOC_URL() { return G.__ne_core.hooks.docURL(); }
let TIME0 = 0;
G.__ne_core.setTime0 = t => { TIME0 = t; };
let CE_REG = new Map();
G.__ne_core.CE_REG = CE_REG;
})();

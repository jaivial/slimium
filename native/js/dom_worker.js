/* slimium-native dom.js, worker part: the dedicated worker global scope. A worker context runs
 * dom_core + dom_web + dom_intl + dom_idb + this file (no document, no layout, no page CDP), on the
 * same runtime and event loop as its page. The host (ne_page.c) creates the context, then calls
 * __ne_workerBoot and __ne_workerInbox; the worker reaches its parent with NE.workerToParent. */
'use strict';
(function () {
const G = globalThis;
const C = G.__ne_core;
const NE = C.NE;
const W = G.__ne_web;
const {hide, fire, dispatch, DOMEx, EventTarget} = C;
const setTimeout = (f, ms, ...a) => C.timeout(f, ms, ...a);

function WorkerGlobalScope() { throw new TypeError('Illegal constructor'); }
WorkerGlobalScope.prototype = Object.create(EventTarget.prototype, {constructor: {value: WorkerGlobalScope, writable: true, configurable: true}});
function DedicatedWorkerGlobalScope() { throw new TypeError('Illegal constructor'); }
DedicatedWorkerGlobalScope.prototype = Object.create(WorkerGlobalScope.prototype, {constructor: {value: DedicatedWorkerGlobalScope, writable: true, configurable: true}});
Object.defineProperty(DedicatedWorkerGlobalScope.prototype, Symbol.toStringTag, {value: 'DedicatedWorkerGlobalScope', configurable: true});
try { Object.setPrototypeOf(G, DedicatedWorkerGlobalScope.prototype); } catch (e) { for (const k of ['addEventListener', 'removeEventListener', 'dispatchEvent']) G[k] = EventTarget.prototype[k]; }
Object.assign(G, {WorkerGlobalScope, DedicatedWorkerGlobalScope});
Object.defineProperty(G, 'self', {get() { return G; }, set(v) { Object.defineProperty(G, 'self', {value: v, writable: true, configurable: true, enumerable: true}); }, configurable: true, enumerable: true});
/* what a worker does not have (Chrome's DedicatedWorkerGlobalScope) */
for (const k of ['localStorage', 'sessionStorage', 'history', 'alert', 'confirm', 'prompt', 'print', 'customElements', 'getComputedStyle', 'matchMedia',
  'getSelection', 'open', 'opener', 'frameElement', 'external', 'visualViewport', 'speechSynthesis', 'screen', 'DOMParser', 'XMLSerializer', 'Range',
  'StaticRange', 'AbstractRange', 'Selection', 'MutationObserver', 'WebKitMutationObserver', 'MutationRecord', 'ResizeObserver', 'IntersectionObserver',
  'scrollTo', 'scroll', 'scrollBy', 'moveTo', 'moveBy', 'resizeTo', 'resizeBy', 'focus', 'blur', 'stop', 'find', 'captureEvents', 'releaseEvents', 'status',
  'closed', 'length', 'CSS', 'CSSStyleSheet', 'CSSRule', 'StyleSheet', 'MediaList', 'StyleSheetList', 'Node', 'Element', 'Text', 'Comment', 'Document',
  'DocumentType', 'DocumentFragment', 'ShadowRoot', 'NodeList', 'HTMLCollection', 'Attr', 'CharacterData', 'ProcessingInstruction', 'CDATASection',
  'CSSStyleDeclaration', 'DOMTokenList', 'NamedNodeMap', 'Image', 'Audio', 'Option', 'CustomElementRegistry', 'ElementInternals', 'XPathResult',
  'webkitRequestAnimationFrame', 'Notification', 'SharedWorker', 'chrome', 'webkitURL', 'innerWidth', 'innerHeight', 'outerWidth', 'outerHeight',
  'devicePixelRatio', 'scrollX', 'scrollY', 'pageXOffset', 'pageYOffset', 'MouseEvent', 'KeyboardEvent', 'PointerEvent', 'FocusEvent', 'InputEvent',
  'WheelEvent', 'TouchEvent', 'UIEvent', 'CompositionEvent', 'DragEvent', 'ClipboardEvent', 'SubmitEvent', 'AnimationEvent', 'TransitionEvent', 'Path2D',
  'createImageBitmap', 'AudioContext', 'webkitAudioContext', 'DOMMatrix', 'DOMMatrixReadOnly', 'WebKitCSSMatrix', 'DOMRect', 'DOMRectReadOnly', 'DOMRectList',
  'DOMPoint', 'DOMPointReadOnly', 'DOMImplementation', 'DOMStringList', 'FontFace', 'Storage', 'History', 'Location', 'Screen', 'FileList'])
  try { delete G[k]; } catch (e) {}
for (const k of Object.getOwnPropertyNames(G)) if (/^(HTML|SVG|MathML)\w*Element$|^on(load|unload|beforeunload|hashchange|popstate|pagehide|pageshow|storage|resize|focus|blur|DOMContentLoaded|orientationchange|click|key\w+|mouse\w+|pointer\w+|touch\w+|scroll\w*|input|change|submit)$/.test(k)) try { delete G[k]; } catch (e) {}

let ID = 0, NAME = '', STARTED = false, CLOSED = false;
const PENDING = [];
const DEBUG = !!NE.pageInfo().debug;
const fileOf = e => { const m = e && e.stack && /\((https?:[^)]*?):(\d+):(\d+)\)/.exec(e.stack); return m ? {filename: m[1], lineno: +m[2], colno: +m[3]} : {filename: W.DOC_URL, lineno: 0, colno: 0}; };
/* uncaught errors: the global's error event first (dom_web reportError), then the Worker object */
G.__ne_emitException = (e, text) => {
  const msg = (text || 'Uncaught') + ' ' + (e && e.name ? e.name + ': ' + e.message : String(e));
  if (DEBUG) NE.log(msg + (e && e.stack ? '\n' + e.stack : ''));
  if (text && text.includes('in promise')) return;
  NE.workerToParent('error', Object.assign({message: msg}, fileOf(e)), null);
};
G.postMessage = function (d, t) {
  if (CLOSED) return;
  NE.workerToParent('message', d, W.transferList(t));
};
G.close = () => { if (CLOSED) return; CLOSED = true; NE.workerClose(-1); };
G.importScripts = function (...urls) {
  for (const u of urls) {
    let abs;
    try { abs = new URL(String(u), W.DOC_URL).href; } catch (e) { throw DOMEx("Failed to execute 'importScripts' on 'WorkerGlobalScope': The URL '" + u + "' is invalid.", 'SyntaxError'); }
    let r;
    try { r = NE.fetchSync('GET', abs, '', null); } catch (e) { r = null; }
    if (!r || r[0] < 200 || r[0] > 299) throw DOMEx("Failed to execute 'importScripts' on 'WorkerGlobalScope': The script at '" + abs + "' failed to load.", 'NetworkError');
    if (DEBUG) NE.log('importScripts ' + abs + ' (' + r[4].byteLength + ' bytes)');
    NE.evalScript(NE.utf8Decode(r[4]), r[2] || abs, false);
  }
};
G.__ne_workerBoot = function (id, url, name, type, init) {
  ID = id; NAME = name;
  G.__ne_setURL(url);
  G.name = name;
  for (const s of init || []) { if (!s) continue; try { NE.evalScript(s, 'init-script', false); } catch (e) { if (DEBUG) NE.log('worker init script: ' + e); } }
  return true;
};
function deliver(data, ports) { fire(G, 'message', {data, ports}, G.MessageEvent); }
function start() {
  STARTED = true;
  for (const [d, p] of PENDING.splice(0)) deliver(d, p);
}
/* called by the host (synchronously, from the poster's call) */
G.__ne_workerInbox = function (kind, d, ports) {
  if (CLOSED) return;
  if (kind === 'message') {
    const seen = new Map(), ps = [];
    for (const p of ports || []) { const a = W.adoptPort(p); seen.set(p, a); ps.push(a); }
    const data = W.clone(d, seen);
    setTimeout(() => { if (CLOSED) return; if (STARTED) deliver(data, ps); else PENDING.push([data, ps]); }, 0);
  } else if (kind === 'run') {
    const url = typeof ports === 'string' && ports ? ports : W.DOC_URL;
    if (url !== W.DOC_URL) G.__ne_setURL(url);
    const module = NE.pageInfo().workerType === 'module';
    setTimeout(() => {
      let r;
      try { r = NE.evalScript(d, url, module); } catch (e) { W.reportError(e); start(); return; }
      if (module && r && typeof r.then === 'function') r.then(start, e => { W.reportError(e); start(); });
      else start();
    }, 0);
  }
};
})();

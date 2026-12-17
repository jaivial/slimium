// Semantics of lazily compiled functions: run eager (js_lazy_min -1) and lazy (0); the
// printed output must be identical. Every function here is long enough to be lazy at 0.
"use strict-not"; // (not a directive: sloppy script)
var out = [];
function p() { print(Array.prototype.join.call(arguments, ' ')); }

// hoisting: called before its declaration, and redeclared/rebound later
p('hoist', hoisted(2));
function hoisted(x) { return x * 21; }
var rebind = function () { return 'first'; };
function callsRebind() { return rebind(); }
rebind = function () { return 'second'; };
p('rebind', callsRebind());

// a declaration referring to its own (outer, reassignable) binding
function selfRef() { return typeof selfRef; }
var keep = selfRef; selfRef = 5; p('selfRef', keep());
// named function expression: self binding is local and read-only
var nfe = function inner(n) { inner = 1; return n ? inner(n - 1) + 1 : typeof inner; };
p('nfe', nfe(3));

// closures over var/let/const, loop bindings, block scopes, TDZ
function makeCounter() {
    let count = 0; const step = 2; var log = [];
    return { inc: function () { count += step; log.push(count); return count; },
             get: () => count, log: () => log.join(',') };
}
var c = makeCounter(); c.inc(); c.inc(); p('counter', c.get(), c.log());
var fns = [];
for (let i = 0; i < 3; i++) fns.push(function () { return i * 10 + (function () { return i; })(); });
p('loop', fns.map(function (f) { return f(); }).join(','));
function tdz() {
    function early() { return later; }
    try { early(); } catch (e) { p('tdz', e.constructor.name); }
    let later = 7;
    return early();
}
p('tdz2', tdz());
function constAssign() { const k = 1; function set() { k = 2; } try { set(); } catch (e) { return e.constructor.name; } }
p('const', constAssign());

// deep nesting: grandchildren capture through lazy parents
function outer(a) {
    var b = a + 1;
    function mid(c) {
        let d = c * 2;
        return function leaf(e) { return [a, b, c, d, e, typeof outer].join(':'); };
    }
    return mid(b);
}
p('nest', outer(1)(9));

// arguments: own object, mapped in sloppy mode, arrows see the parent's
function args(x) { arguments[0] = 'changed'; var arrow = () => arguments.length + ':' + x; return arrow(); }
p('args', args(1, 2, 3));
function strictArgs(x) { 'use strict'; arguments[0] = 9; return x + ':' + (function () { return typeof this; })(); }
p('strict', strictArgs(1));
function sloppyThis() { return (function () { return this === globalThis; })(); }
p('sloppyThis', sloppyThis());

// this / new.target in arrows; constructors; prototype
function Ctor(v) {
    this.v = v;
    this.get = () => this.v + (new.target === Ctor ? ':new' : ':call');
}
p('ctor', new Ctor(4).get(), typeof Ctor.prototype, Ctor.prototype.constructor === Ctor, Ctor.length, Ctor.name);
var o = { v: 3, m() { return [1, 2].map(x => x * this.v).join(); }, get g() { return this.v * 100; }, set g(x) { this.v = x; } };
p('method', o.m(), o.g); o.g = 5; p('setter', o.g, typeof o.m.prototype, 'prototype' in o.m);

// default params, destructuring, rest, length
function defaults(a, b = a + 1, { c = 3, d } = {}, ...rest) { return [a, b, c, d, rest.length].join(); }
p('defaults', defaults(1), defaults(1, 5, { d: 4 }, 7, 8), defaults.length);
function paramScope(x = () => y, y = 2) { var y = 3; return x() + ':' + y; }
p('paramScope', paramScope());

// generators, async, async generators
function* gen(n) { for (let i = 0; i < n; i++) yield i * i; return 'done'; }
p('gen', [...gen(4)].join(), typeof gen.prototype, Object.getPrototypeOf(gen).constructor.name);
async function asyncFn(x) { var y = await Promise.resolve(x); return y + (await (async () => 1)()); }
asyncFn(41).then(function (v) { p('async', v); });
async function* agen() { yield 1; yield await Promise.resolve(2); }
(async function () { var r = []; for await (var v of agen()) r.push(v); p('agen', r.join()); })();

// classes: methods, statics, getters, private fields/methods, super, fields with arrows
class A {
    #secret = 11;
    static count = 0;
    constructor(n) { this.n = n; A.count++; }
    #priv() { return this.#secret + this.n; }
    reveal() { return this.#priv(); }
    get twice() { return this.n * 2; }
    static make(n) { return new this(n); }
    describe() { return 'A' + this.n; }
}
class B extends A {
    field = () => this.describe();
    constructor(n) { super(n + 1); }
    describe() { return 'B(' + super.describe() + ')'; }
    static make(n) { return super.make(n * 10); }
}
var bb = B.make(1);
p('class', bb.reveal(), bb.twice, bb.describe(), bb.field(), A.count, B.name, typeof B.prototype.describe);
var objSuper = { __proto__: { hi() { return 'proto-hi'; } }, hi() { return 'own+' + super.hi(); } };
p('objSuper', objSuper.hi());

// toString keeps the exact text
function shown(a, b) { /* comment */ return a + b; }
p('toString', shown.toString());
p('toStringArrow', ((x) => { return x; }).toString(), o.m.toString().slice(0, 4));

// error stacks: line and column inside lazily compiled code
function thrower() {
    var x = 1;
    null.boom;
}
function caller1() { return thrower(); }
try { caller1(); } catch (e) { p('stack', e.message, e.stack.split('\n').slice(0, 3).join(' | ')); }

// eval and with keep working next to lazy functions
function withEval(a) { var b = 2; return eval('a + b') + (function () { return eval('a * b'); })(); }
p('eval', withEval(5));
function withScope() { var o2 = { k: 'with' }; with (o2) { return (function () { return k; })(); } }
p('with', withScope());
function indirect() { return (0, eval)('typeof withScope'); }
p('indirect', indirect());

// functions created many times from one stub, called in any order
var makers = [];
function makeAdder(n) { return function adder(x) { return x + n; }; }
for (var i = 0; i < 5; i++) makers.push(makeAdder(i));
p('adders', makers[4](1), makers[0](1), makers[2](1));
$gc();
p('adders-after-gc', makers[3](1), makeAdder(7)(1));

// labelled loops, switch, try/finally inside a lazy body
function control(n) {
    var r = [];
    outer: for (var i = 0; i < n; i++) {
        switch (i % 3) { case 0: r.push('z'); break; case 1: continue outer; default: r.push('t'); }
        try { if (i === 4) break outer; } finally { r.push(i); }
    }
    return r.join('');
}
p('control', control(9));

// getter/setter defined with defineProperty, call/apply/bind, Function.length/name
var bound = function (a, b, c) { return [this.t, a, b, c].join(); }.bind({ t: 'T' }, 1);
p('bind', bound(2, 3), bound.length, bound.name);
p('apply', Math.max.apply(null, [1, 5, 3]), (function () { return arguments.length; }).call(null, 1, 2));

// new Function and a second script with its own source
var nf = new Function('a', 'b', 'return function inner2() { return a * b; }');
p('newFunction', nf(6, 7)());
$eval('function fromEval2(q) { return [q, typeof hoisted, (function () { return q * 2; })()].join(); } var fe2 = fromEval2(4);');
p('script2', fe2, fromEval2(5));

// recursion and mutual recursion
function isEven(n) { return n === 0 ? true : isOdd(n - 1); }
function isOdd(n) { return n === 0 ? false : isEven(n - 1); }
p('mutual', isEven(10), isOdd(7));
var fib = function f(n) { return n < 2 ? n : f(n - 1) + f(n - 2); };
p('fib', fib(15));

// webpack-like module table with arrows and function factories
var modules = {
    1: function (module, exports, require) { exports.v = require(2).w + 1; },
    2: (module, exports) => { exports.w = 41; },
};
var cache = {};
function req(id) { if (cache[id]) return cache[id].exports; var m = cache[id] = { exports: {} }; modules[id](m, m.exports, req); return m.exports; }
p('webpack', req(1).v);

// IIFE patterns
var iife = (function () { var hidden = 'iife'; return function () { return hidden; }; })();
var bang = !function () { out.push('bang'); }();
p('iife', iife(), bang, out.join());

// sloppy-mode function declarations in blocks (annex B)
function annexB() { { function blockFn() { return 'block'; } } return typeof blockFn === 'function' ? blockFn() : 'none'; }
p('annexB', annexB());

// tagged templates and template literals inside lazy code
function tag(s, ...v) { return s.raw.join('|') + v.join(); }
function useTag(x) { return tag`a${x}b${x + 1}c` + `<${x}>`; }
p('tag', useTag(1));

// regex literals right after the function text
function reAfter() { return 1; }
/x/.test('x') && p('regexAfter', reAfter());

// strict function inside sloppy, sloppy name checks
function strictInner() { 'use strict'; return (function () { return this; })() === undefined; }
p('strictInner', strictInner());

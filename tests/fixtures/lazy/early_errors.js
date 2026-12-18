// syntax errors inside never-called functions are still reported when the script loads,
// and runtime errors inside lazily compiled code carry the right position
var bad = [
    'function ok() { return 1; } function never() { return 1 +; }',
    'var f = () => { let a; let a; };',
    'function g() { "use strict"; with (x) {} }',
    'class K { m() { super(); } }',
    'function h() { return function () { yield 1; }; } function* gg() { function inner() { yield = 3; return yield; } }',
    'function tooLate() { break; }',
];
bad.forEach(function (src, i) {
    try { $eval(src); print('compiled', i); } catch (e) { print('error', i, e.constructor.name, e.message); }
});
$eval('function laterThrow(a) {\n  var b = a.c.d;\n  return b;\n}');
try { laterThrow({}); } catch (e) { print(e.message, e.stack.split('\n')[0]); }
// long function: toString obeys FN_SOURCE in both modes
function longFunction() {
    var a = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa';
    var b = 'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb';
    var c = 'ccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc';
    return a + b + c;
}
print(longFunction.toString().length > 200 ? 'long-source' : longFunction.toString());
print(longFunction().length);
print(longFunction.toString().length > 200 ? 'long-source' : longFunction.toString());

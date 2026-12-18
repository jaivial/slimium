// module code: strict, module-scope bindings, import.meta, export default anonymous
export default function () { return 'default:' + typeof this + ':' + counter; }
export function named(x) { counter += x; return counter + ':' + (() => typeof import.meta)(); }
let counter = 1;
const K = 'k';
export class C { m() { return K + named(1); } static s() { return function () { return counter; }; } }
import * as self from './module.js';
print('module', self.default(), named(2), new C().m(), C.s()(), typeof self.named);
async function later() { await null; return 'tla:' + counter; }
print(await later());

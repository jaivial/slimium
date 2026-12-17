/* slimium-native dom.js, tail: hide engine internals from enumeration. */
'use strict';
for (const k of Object.keys(globalThis)) if (k.startsWith('__ne')) Object.defineProperty(globalThis, k, {enumerable: false});

importScripts('lib.js', 'lib2.js');
let missing = 'no error';
try { importScripts('nope.js'); } catch (e) { missing = e.name; }
postMessage(libValue + ' ' + missing);

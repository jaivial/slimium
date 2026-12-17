import {twice} from './helper.mjs';
self.addEventListener('message', async e => {
  const m = await import('./helper.mjs');
  postMessage('module ' + twice(e.data) + ' ' + m.twice(1) + ' ' + (import.meta.url.endsWith('/mod.js')));
});

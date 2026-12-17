const t0 = performance.now(); let ticks = 0;
const iv = setInterval(() => { if (++ticks === 3) { clearInterval(iv); setTimeout(() => postMessage('ticks ' + ticks + ' ' + (performance.now() - t0 >= 50)), 20); } }, 15);

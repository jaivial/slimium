const bc = new BroadcastChannel('fixture');
bc.onmessage = e => bc.postMessage('worker got ' + e.data);
postMessage('bc ready');

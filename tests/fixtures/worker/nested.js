const w = new Worker('echo.js', {name: 'inner'});
w.onmessage = e => postMessage('nested ' + e.data.echo + ' ' + e.data.facts.name);
w.postMessage('hi');

// opens the database the page created, reads the page's record, writes one of its own
const req = indexedDB.open('shared', 1);
req.onsuccess = () => {
  const db = req.result;
  const tx = db.transaction('kv', 'readwrite');
  const st = tx.objectStore('kv');
  const g = st.get('fromPage');
  g.onsuccess = () => {
    const v = g.result;
    st.put({when: new Date(5), bytes: new Uint8Array([7, 8]), tag: 'worker'}, 'fromWorker');
    tx.oncomplete = () => postMessage('worker read ' + JSON.stringify(v && v.n) + ' ' + (v && v.bytes instanceof Uint8Array) + ' ' + (v && v.when instanceof Date));
  };
};
req.onerror = () => postMessage('open failed ' + req.error);

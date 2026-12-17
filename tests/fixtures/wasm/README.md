# WebAssembly test fixtures (tests/native_wasm.sh)

* `server.py` serves this directory and assembles the small modules byte by byte (each with its
  WAT equivalent in a comment); `python3 server.py DIR --dump` writes them to DIR as `.wasm`.
* `tests.js` is the API suite. It runs unchanged in the page and under node, which is how the
  expectations were checked against V8:

  ```sh
  python3 tests/fixtures/wasm/server.py 8682 &
  node tests/fixtures/wasm/tests.js http://127.0.0.1:8682     # every line must be "ok ..."
  ```

* `numeric.c` -> `numeric.wasm`: integer/float edge cases, trapping and saturating conversions,
  sign extension, br_table, indirect calls, recursion, bulk memory, memory.grow, and a JS import
  that re-enters wasm 30 levels deep. Built offline with clang 23 and wasm-ld:

  ```sh
  clang --target=wasm32 -O2 -nostdlib -ffreestanding -mbulk-memory -mnontrapping-fptoint -msign-ext \
    -mmultivalue -Wl,--no-entry -Wl,--export-dynamic -Wl,--allow-undefined -Wl,-z,stack-size=65536 \
    -o numeric.wasm numeric.c
  ```

  `numeric.expected.json` holds the checksums node (V8) returned for that exact binary; rebuild
  both together if `numeric.c` changes.

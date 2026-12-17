#!/usr/bin/env python3
"""Fixture server for tests/native_wasm.sh (stdlib only).

  python3 tests/fixtures/wasm/server.py PORT

Serves this directory (numeric.wasm as application/wasm, tests.js, numeric.expected.json) plus
small hand-assembled modules at /mods/<name>.wasm (built below, byte by byte), a blank page at
/ and the same module as application/octet-stream at /mods/<name>.bin (MIME check). Each module
below is listed with its WAT equivalent in a comment.
"""
import json, mimetypes, os, sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
I32, I64, F32, F64, FUNCREF = 0x7f, 0x7e, 0x7d, 0x7c, 0x70


def leb(n):
    out = bytearray()
    while True:
        b = n & 0x7f
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def sleb(n):
    out = bytearray()
    while True:
        b = n & 0x7f
        n >>= 7
        if (n == 0 and not b & 0x40) or (n == -1 and b & 0x40):
            out.append(b)
            return bytes(out)
        out.append(b | 0x80)


def vec(items):
    return leb(len(items)) + b"".join(items)


def name(s):
    b = s.encode()
    return leb(len(b)) + b


def sec(i, payload):
    return bytes([i]) + leb(len(payload)) + payload


def module(types=(), imports=(), funcs=(), tables=(), mems=(), globs=(), exports=(), start=None, elems=(), datacount=None, datas=()):
    """types: [(params, results)]; imports: [(mod, name, kind, desc_bytes)]; funcs: [(typeidx, locals, body)];
    exports: [(name, kind, idx)]; body bytes end without the final 0x0b (added here)."""
    m = b"\0asm\1\0\0\0"
    if types:
        m += sec(1, vec([b"\x60" + vec([bytes([p]) for p in ps]) + vec([bytes([r]) for r in rs]) for ps, rs in types]))
    if imports:
        m += sec(2, vec([name(a) + name(b) + bytes([k]) + d for a, b, k, d in imports]))
    if funcs:
        m += sec(3, vec([leb(t) for t, _, _ in funcs]))
    if tables:
        m += sec(4, vec(list(tables)))
    if mems:
        m += sec(5, vec(list(mems)))
    if globs:
        m += sec(6, vec(list(globs)))
    if exports:
        m += sec(7, vec([name(n) + bytes([k]) + leb(i) for n, k, i in exports]))
    if start is not None:
        m += sec(8, leb(start))
    if elems:
        m += sec(9, vec(list(elems)))
    if datacount is not None:
        m += sec(12, leb(datacount))
    if funcs:
        bodies = []
        for _, locs, body in funcs:
            b = vec([leb(n) + bytes([t]) for n, t in locs]) + body + b"\x0b"
            bodies.append(leb(len(b)) + b)
        m += sec(10, vec(bodies))
    if datas:
        m += sec(11, vec(list(datas)))
    return m


def i32c(v):
    return b"\x41" + sleb(v)


def lget(i):
    return b"\x20" + leb(i)


def limits(mn, mx=None):
    return (b"\x00" + leb(mn)) if mx is None else (b"\x01" + leb(mn) + leb(mx))


FUNC, TABLE, MEM, GLOBAL = 0, 1, 2, 3
MODS = {
    # (func (export "add") (param i32 i32) (result i32) local.get 0 local.get 1 i32.add)
    "add": module(types=[([I32, I32], [I32])], funcs=[(0, [], lget(0) + lget(1) + b"\x6a")], exports=[("add", FUNC, 0)]),
    # i64/f32/f64 identity + i64.add + multi-value (result i32 i64)
    "values": module(
        types=[([I64], [I64]), ([F32], [F32]), ([F64], [F64]), ([I64, I64], [I64]), ([], [I32, I64])],
        funcs=[(0, [], lget(0)), (1, [], lget(0)), (2, [], lget(0)), (3, [], lget(0) + lget(1) + b"\x7c"),
               (4, [], i32c(7) + b"\x42" + sleb(-1))],
        exports=[("i64", FUNC, 0), ("f32", FUNC, 1), ("f64", FUNC, 2), ("add64", FUNC, 3), ("multi", FUNC, 4)]),
    # (import "env" "f" (func (param i32 i32) (result i32))) (func (export "call") (param i32) (result i32) local.get 0 i32.const 10 call 0)
    "imports": module(
        types=[([I32, I32], [I32]), ([I32], [I32])],
        imports=[("env", "f", FUNC, leb(0))],
        funcs=[(1, [], lget(0) + i32c(10) + b"\x10\x00")],
        exports=[("call", FUNC, 1)]),
    # (import "env" "started" (func)) (start 1) (func 1 call 0)
    "start": module(types=[([], [])], imports=[("env", "started", FUNC, leb(0))], funcs=[(0, [], b"\x10\x00")], start=1),
    # (memory (export "mem") 1 3) (data (i32.const 16) "hello") load/store/grow/size
    "memory": module(
        types=[([I32], [I32]), ([I32, I32], []), ([], [I32])],
        mems=[limits(1, 3)],
        funcs=[(0, [], lget(0) + b"\x28\x02\x00"), (1, [], lget(0) + lget(1) + b"\x36\x02\x00"), (0, [], lget(0) + b"\x40\x00"), (2, [], b"\x3f\x00")],
        exports=[("mem", MEM, 0), ("load", FUNC, 0), ("store", FUNC, 1), ("grow", FUNC, 2), ("size", FUNC, 3)],
        datas=[b"\x00" + i32c(16) + b"\x0b" + name("hello")]),
    # (import "env" "mem" (memory 1)) (func (export "load8") (param i32) (result i32) local.get 0 i32.load8_u)
    "memimport": module(types=[([I32], [I32])], imports=[("env", "mem", MEM, limits(1))],
                        funcs=[(0, [], lget(0) + b"\x2d\x00\x00")], exports=[("load8", FUNC, 0)]),
    # traps: unreachable, div_s, out-of-bounds load, call_indirect of a null slot, unbounded recursion, endless loop
    "traps": module(
        types=[([], []), ([I32, I32], [I32]), ([I32], [I32]), ([], [I32])],
        tables=[bytes([FUNCREF]) + limits(1)],
        mems=[limits(1)],
        funcs=[(0, [], b"\x00"), (1, [], lget(0) + lget(1) + b"\x6d"), (2, [], lget(0) + b"\x28\x02\x00"),
               (3, [], i32c(0) + b"\x11\x03\x00"), (0, [], b"\x10\x04"), (0, [], b"\x03\x40\x0c\x00\x0b"),
               (3, [], i32c(42))],
        exports=[("unreachable", FUNC, 0), ("div", FUNC, 1), ("load", FUNC, 2), ("nullcall", FUNC, 3), ("recurse", FUNC, 4),
                 ("spin", FUNC, 5), ("ok", FUNC, 6)]),
    # (table (export "tbl") 2 funcref) (elem (i32.const 0) $seven $eight) (func (export "callt") (param i32) (result i32) local.get 0 call_indirect (type 0))
    "table": module(
        types=[([], [I32]), ([I32], [I32])],
        tables=[bytes([FUNCREF]) + limits(2, 10)],
        funcs=[(0, [], i32c(7)), (0, [], i32c(8)), (1, [], lget(0) + b"\x11\x00\x00")],
        exports=[("tbl", TABLE, 0), ("seven", FUNC, 0), ("eight", FUNC, 1), ("callt", FUNC, 2)],
        elems=[b"\x00" + i32c(0) + b"\x0b" + vec([leb(0), leb(1)])]),
    # globals: imported immutable i32 "g", imported mutable i32 Global "mg", defined immutable i64 export
    "globals": module(
        types=[([], [I32]), ([], [])],
        imports=[("env", "g", GLOBAL, bytes([I32, 0])), ("env", "mg", GLOBAL, bytes([I32, 1]))],
        globs=[bytes([I64, 0]) + b"\x42" + sleb(-5) + b"\x0b"],
        funcs=[(0, [], b"\x23\x00"), (1, [], b"\x23\x01" + i32c(1) + b"\x6a\x24\x01")],
        exports=[("getg", FUNC, 0), ("inc", FUNC, 1), ("g64", GLOBAL, 2)]),
    # bulk memory: passive data "abcdef", memory.init / data.drop / memory.fill / memory.copy
    "bulk": module(
        types=[([I32, I32, I32], []), ([], [])],
        mems=[limits(1)],
        funcs=[(0, [], lget(0) + lget(1) + lget(2) + b"\xfc\x08\x00\x00"), (1, [], b"\xfc\x09\x00"),
               (0, [], lget(0) + lget(1) + lget(2) + b"\xfc\x0b\x00"), (0, [], lget(0) + lget(1) + lget(2) + b"\xfc\x0a\x00\x00")],
        exports=[("mem", MEM, 0), ("init", FUNC, 0), ("drop", FUNC, 1), ("fill", FUNC, 2), ("copy", FUNC, 3)],
        datacount=1,
        datas=[b"\x01" + name("abcdef")]),
    # wasm -> wasm import: (import "env" "add" (func (param i32 i32) (result i32))) twice(a,b) = add(add(a,b),b)
    "reexport": module(
        types=[([I32, I32], [I32])],
        imports=[("env", "add", FUNC, leb(0))],
        funcs=[(0, [], lget(0) + lget(1) + b"\x10\x00" + lget(1) + b"\x10\x00")],
        exports=[("twice", FUNC, 1)]),
    # invalid: i32.add over an i64 operand
    "typeerror": module(types=[([], [I32])], funcs=[(0, [], i32c(1) + b"\x42\x01\x6a")]),
    # 256 pages (16 MiB) of linear memory, only one page touched by a data segment
    "bigmem": module(types=[([], [I32])], mems=[limits(256, 32768)], funcs=[(0, [], b"\x3f\x00")],
                     exports=[("pages", FUNC, 0), ("mem", MEM, 0)], datas=[b"\x00" + i32c(65536 * 100) + b"\x0b" + name("x" * 64)]),
}


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        p = self.path.split("?")[0]
        if p in ("/", "/index.html"):
            return self.send(200, b"<!doctype html><title>wasm fixture</title><p>wasm fixture</p>", "text/html; charset=utf-8")
        if p.startswith("/mods/"):
            n, ext = os.path.splitext(p[6:])
            if n in MODS and ext in (".wasm", ".bin"):
                return self.send(200, MODS[n], "application/wasm" if ext == ".wasm" else "application/octet-stream")
            return self.send(404, b"not found", "text/plain")
        f = os.path.normpath(os.path.join(HERE, p.lstrip("/")))
        if f.startswith(HERE) and os.path.isfile(f):
            with open(f, "rb") as fh:
                return self.send(200, fh.read(), mimetypes.guess_type(f)[0] or "application/octet-stream")
        self.send(404, b"not found", "text/plain")


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[2] == "--dump":   # write the modules to a directory (for node cross-checks)
        os.makedirs(sys.argv[1], exist_ok=True)
        for k, v in MODS.items():
            open(os.path.join(sys.argv[1], k + ".wasm"), "wb").write(v)
        sys.exit(0)
    ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()

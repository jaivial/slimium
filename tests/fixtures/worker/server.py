#!/usr/bin/env python3
"""Fixture server for tests/native_worker.sh (stdlib only): serves this directory.

  python3 tests/fixtures/worker/server.py PORT
"""
import os, sys
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer


class H(SimpleHTTPRequestHandler):
    extensions_map = {**SimpleHTTPRequestHandler.extensions_map, '.js': 'text/javascript', '.mjs': 'text/javascript'}

    def log_message(self, *a):
        pass


ThreadingHTTPServer(('127.0.0.1', int(sys.argv[1])), partial(H, directory=os.path.dirname(os.path.abspath(__file__)))).serve_forever()

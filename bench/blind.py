#!/usr/bin/env python3
"""Measure slimium --no-webgl and --blind against the default profile.

Every run uses a fresh state dir and browser profile, the headless shell, no
governor during load (--no-gov), one settle period, and then one `gov --once`
pass.  Reports the median isolated footprint (iso = anon + shmem + union of
resident file pages, docs/BENCHMARKS.md) and PSS in MiB over the process tree.

    python3 bench/blind.py [--runs N] [--settle S] [URL ...]

Default URL: the local JS-heavy fixture bench/www/spa.html.  For the real-site
check used in docs/RENDER.md use https://web.whatsapp.com/login/.
"""
import argparse
import json
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = str(ROOT / "slimium")
MODES = [
    ("default", []),
    ("--no-webgl", ["--no-webgl"]),
    ("--blind", ["--blind"]),
    ("max --blind", ["--profile", "max", "--blind"]),
]


def run(bin_path, url, flags, port, settle):
    state = tempfile.mkdtemp(prefix="slim-blind-")
    env = dict(os.environ, SLIM_STATE_DIR=os.path.join(state, "state"))
    os.makedirs(env["SLIM_STATE_DIR"], mode=0o700)
    ses = "blindbench%d" % os.getpid()
    base = [bin_path, "--session", ses, "--json"]

    def slim(*args, timeout=90):
        return subprocess.run(base + list(args), env=env, text=True,
                              capture_output=True, timeout=timeout)

    try:
        r = slim("start", "--engine", "headless", "--no-gov", "--port", str(port),
                 "--user-data-dir", os.path.join(state, "ud"), *flags)
        if r.returncode != 0:
            raise RuntimeError("start failed: " + (r.stderr or r.stdout).strip()[:300])
        st = json.loads(r.stdout.strip().splitlines()[-1])
        r = slim("nav", url, "--wait", "load", timeout=120)
        if r.returncode != 0:
            raise RuntimeError("nav failed: " + r.stderr.strip()[:300])
        time.sleep(settle)
        ev = slim("eval", '({title:document.title, ready:document.readyState, '
                          'text:document.body?document.body.innerText.length:0, '
                          'gl:(()=>{try{const c=document.createElement("canvas");'
                          'return !!(c.getContext("webgl2")||c.getContext("webgl"))}'
                          'catch(e){return "err"}})()})')
        evj = json.loads(ev.stdout.strip().splitlines()[-1]).get("value", {})
        mem = json.loads(slim("mem", "--json").stdout.strip().splitlines()[-1])
        slim("gov", "--once", timeout=120)
        time.sleep(1)
        mem2 = json.loads(slim("mem", "--json").stdout.strip().splitlines()[-1])
        return {
            "idle": {"iso": mem["iso_kb"] / 1024, "pss": mem["pss_kb"] / 1024},
            "gov": {"iso": mem2["iso_kb"] / 1024, "pss": mem2["pss_kb"] / 1024},
            "procs": mem2["procs"], "eval": evj, "pid": st["pid"],
        }
    finally:
        slim("stop", timeout=30)
        shutil.rmtree(state, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bin", default=BIN)
    ap.add_argument("--runs", type=int, default=2)
    ap.add_argument("--settle", type=float, default=4)
    ap.add_argument("--port", type=int, default=9575)
    ap.add_argument("--json", action="store_true", help="print one JSON object per run")
    ap.add_argument("urls", nargs="*")
    a = ap.parse_args()
    urls = a.urls or [(ROOT / "bench/www/spa.html").as_uri()]
    port = a.port
    for url in urls:
        results = {name: [] for name, _ in MODES}
        for i in range(a.runs):
            for name, flags in MODES:
                try:
                    r = run(a.bin, url, flags, port, a.settle)
                except Exception as e:  # report and keep going
                    print(f"{url} {name}: {e}", file=sys.stderr)
                    continue
                results[name].append(r)
                if a.json:
                    print(json.dumps({"url": url, "mode": name, "run": i, **r}))
                port += 1
                if port > 9590:
                    port = a.port
        if a.json:
            continue
        print(f"\n{url}  ({len(results[MODES[0][0]])} runs, settle {a.settle}s, median MiB)")
        print(f"{'mode':<12} {'gl':<4} {'text':>7} {'idle iso':>9} {'idle pss':>9} "
              f"{'gov iso':>8} {'gov pss':>8} {'procs':>5}")
        base = None
        for name, _ in MODES:
            rs = results[name]
            if not rs:
                continue
            med = statistics.median(r["gov"]["iso"] for r in rs)
            if base is None:
                base = med
            e = rs[0]["eval"]
            print(f"{name:<12} {str(e.get('gl')):<4} {str(e.get('text')):>7} "
                  f"{statistics.median(r['idle']['iso'] for r in rs):9.1f} "
                  f"{statistics.median(r['idle']['pss'] for r in rs):9.1f} "
                  f"{med:8.1f} {statistics.median(r['gov']['pss'] for r in rs):8.1f} "
                  f"{rs[0]['procs']:5d}   {'(-%.0f%%)' % ((1 - med / base) * 100) if base and med < base else ''}")


if __name__ == "__main__":
    main()

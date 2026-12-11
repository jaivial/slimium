#!/usr/bin/env bash
# ABAB comparison of the cu-slim suite across slimium builds. Cleans only its own leftovers.
set -u
cd /home/jaime/slimium-wt/perf-unify

clean_mine() {
  local p home
  for p in $(pgrep -f 'cu-slim-bin' 2>/dev/null); do
    home=$(tr '\0' '\n' < "/proc/$p/environ" 2>/dev/null | grep '^CU_SLIM_HOME=/tmp/cu-slim-test' || true)
    [ -n "$home" ] || continue
    echo "  cleaning my leftover test daemon $p ($home)"
    for c in $(pgrep -P "$p" 2>/dev/null); do kill -KILL "$c" 2>/dev/null || true; done
    kill -TERM "$p" 2>/dev/null || true
  done
  sleep 0.6
  for p in $(pgrep -f 'cu-slim-bin' 2>/dev/null); do
    home=$(tr '\0' '\n' < "/proc/$p/environ" 2>/dev/null | grep '^CU_SLIM_HOME=/tmp/cu-slim-test' || true)
    [ -n "$home" ] || continue
    kill -KILL "$p" 2>/dev/null || true
  done
  rm -rf /tmp/cu-slim-test.* 2>/dev/null || true
  # browsers of those test daemons (CDP 9392)
  for p in $(pgrep -f 'remote-debugging-port=9392' 2>/dev/null); do
    echo "  killing leftover test browser $p"
    kill -KILL "$p" 2>/dev/null || true
  done
  sleep 0.4
}

one() { # label browser [env...]
  local label=$1 browser=$2; shift 2
  clean_mine
  echo "=== $label ==="
  env "$@" PARALLEL=${PARALLEL:-6} SLIMIUM_CHROME="$browser" bash tests/cu/run.sh >/tmp/cu-ab.out 2>&1
  local rc=$?
  echo "  exit=$rc ok=$(grep -c '^ok' /tmp/cu-ab.out) fail=$(grep -c '^FAIL' /tmp/cu-ab.out)"
  grep -E '^(FAIL|# [0-9]+ passed|# browser tree)' /tmp/cu-ab.out | sed 's/^/  /'
  [ "$rc" = 0 ] || true
}

OLD=/home/jaime/slimium/slimium-chrome
NEW=$PWD/slimium-chrome

for round in 1 2; do
  echo "########## round $round ##########"
  one "OLD slimium 0.3.2 (installed)" "$OLD" SLIM_UNUSED=1
  one "NEW lean (headless-shell)"    "$NEW" SLIM_UNUSED=1
  one "NEW full chromium"            "$NEW" SLIM_ENGINE_MODE=full
done
clean_mine
echo "done"

#!/usr/bin/env bash
# Measure a 12-tab cu-slim flow on a given browser wrapper, isolated from every other daemon.
#   tests/cu/ram-cu.sh BROWSER [ENV=V ...]      prints one line: iso/anon/shmem/fileU/pss/rss/procs
set -u
cd "$(dirname "$0")" || exit 2
source ./lib.sh
BROWSER=$1; shift
FIX_PORT=${FIX_PORT:-8899}
HTTP_PORT=${HTTP_PORT:-8898}
CDP_PORT=${CDP_PORT:-9398}
H=$(mktemp -d /tmp/cu-ram.XXXXXX)
export CU_SLIM_HOME=$H
MEMSTAT=$(cd ../.. && pwd)/build/bench/slim-memstat
cleanup() {
  local b=${INST_BROWSER_R:-}
  stop_instance R
  [ -n "$b" ] && kill -KILL "$b" 2>/dev/null
  stop_fixtures
  rm -rf "${H:?}"
}
trap cleanup EXIT
start_fixtures "$FIX_PORT" || exit 1
for kv in "$@"; do export "$kv"; done
start_instance R "$H" "$HTTP_PORT" "$CDP_PORT" "$BROWSER" || exit 1
B=$INST_BROWSER_R
BROWSER=$BROWSER
PAGES=(form.html links.html long.html iframe.html shadow.html upload.html)
first=1
for i in 1 2; do
  for u in "${PAGES[@]}"; do
    if [ $first = 1 ]; then
      "$CU_SLIM" navigate "http://127.0.0.1:$FIX_PORT/$u" >/dev/null 2>&1; first=0
    else
      "$CU_SLIM" --new-tab navigate "http://127.0.0.1:$FIX_PORT/$u" >/dev/null 2>&1
    fi
    "$CU_SLIM" snapshot >/dev/null 2>&1
  done
done
sleep 3
BROWSE=${INST_BROWSER_R:-}
show() {
  "$MEMSTAT" --json --crashpad "$B" 2>/dev/null | python3 -c '
import json,sys
d=json.load(sys.stdin)
print("iso=%.1fMB anon=%.1fMB shm=%.1fMB fileU=%.1fMB pss=%.1fMB rss=%.1fMB procs=%d" % (
    d["iso_kb"]/1024,d["anon_kb"]/1024,d["shmem_kb"]/1024,d["file_union_kb"]/1024,
    d["pss_kb"]/1024,d["rss_kb"]/1024,d["procs"]))' 2>/dev/null || echo "(browser $B gone)"
}
echo -n "before-gov: "; show
# One governor pass, as the detached governor does once the browser goes quiet.
SLIM=$(cd ../.. && pwd)/slimium
if [ -x "$SLIM" ]; then
  SLIM_STATE_DIR=$H/slim-state "$SLIM" --session cu-attach attach --port "$CDP_PORT" >/dev/null 2>&1
  SLIM_STATE_DIR=$H/slim-state "$SLIM" --session cu-attach gov --once >/dev/null 2>&1
  SLIM_STATE_DIR=$H/slim-state "$SLIM" --session cu-attach stop >/dev/null 2>&1
  sleep 1
  echo -n "after-gov:  "; show
  echo -n "after-gov+: "; sleep 2; show
fi

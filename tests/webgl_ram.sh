#!/usr/bin/env bash
# Keep both GL contexts alive through window changes and a memory-pressure pass.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
export SLIM_SESSION=gl$$ SLIM_STATE_DIR=$tmp/state SLIM_PROFILE=balanced
unset SLIM_AGENT SLIM_KEEP_BG_FLAGS SLIMIUM_PINNED_ORIGINS
s() { ./slimium "$@"; }
cleanup() { s stop >/dev/null 2>&1 || true; rm -rf "$tmp"; }
trap cleanup EXIT
s start --engine headless --port "${SLIM_GL_TEST_PORT:-9559}" --user-data-dir "$tmp/udd" --window 1280x720 --no-gov >/dev/null
first=$(s --json tabs | jq -r '.tabs[0].id')
s --tab "$first" nav "$PWD/tests/fixtures/render.html" >/dev/null
state() {
    s cdp Browser.getWindowForTarget "{\"targetId\":\"$1\"}" --target browser |
        jq -er .bounds.windowState
}
check() { if [[ $1 != "$2" ]]; then echo "expected $2, got $1" >&2; exit 1; fi; }
check "$(s --tab "$first" eval 'window.gl2=document.createElement("canvas").getContext("webgl2",{preserveDrawingBuffer:true});!!gl2 && !!g')" true
probe='[g,gl2].every((ctx,i)=>{
  if(ctx.isContextLost())return false;
  ctx.clearColor(1,1,i,1);ctx.clear(ctx.COLOR_BUFFER_BIT);
  const p=new Uint8Array(4);ctx.readPixels(0,0,1,1,ctx.RGBA,ctx.UNSIGNED_BYTE,p);
  return ctx.getError()===ctx.NO_ERROR && p.join()==="255,255,"+(255*i)+",255";
}) && document.visibilityState==="visible"'
check "$(s --tab "$first" eval "$probe")" true
s --tab "$first" shot "$tmp/before.png" >/dev/null
second=$(s --json open "$PWD/bench/www/fid/webgl.html" | jq -r .id)
check "$(state "$first")" minimized
check "$(state "$second")" normal
s gov --once >/dev/null
s --tab "$first" shot "$tmp/scoped.png" >/dev/null
cmp "$tmp/before.png" "$tmp/scoped.png"
check "$(state "$first")" minimized
s switch "$first" >/dev/null
check "$(state "$second")" minimized
check "$(s eval "$probe")" true
s shot "$tmp/after.png" >/dev/null
cmp "$tmp/before.png" "$tmp/after.png"
check "$(s --tab "$second" eval 'document.visibilityState==="visible" && !gl.isContextLost()')" true
check "$(state "$second")" minimized
SLIMIUM_PINNED_ORIGINS=render.html s switch "$second" >/dev/null
check "$(state "$first")" normal
SLIM_KEEP_BG_FLAGS=1 s switch "$first" >/dev/null
check "$(state "$second")" normal
s open about:blank --background >/dev/null
check "$(state "$first")" normal
echo 'PASS WebGL 1/2 contexts, pixels, background windows and exclusions'

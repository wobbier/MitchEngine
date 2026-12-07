#!/usr/bin/env bash
# Web spike (ME-437, WEB-S2): builds the pinned bgfx and its examples for WebAssembly and
# serves them on localhost, so the WebGL2 backend can be tried in a real browser. The first
# example (00-helloworld) is replaced by helloworld.cpp from this folder, which prints bgfx's
# capability table and the browser's WebGL2 limits and extensions under the canvas.
#
# This is not an engine build: nothing of MitchEngine is compiled here. It goes away when the
# real web target exists (ME-435).
#
# Usage: Tools/WebSpike/Run.sh [--build-only] [--port N]
# Everything is built in <engine>/.tmp/web-spike; the submodules are not touched.
set -euo pipefail
here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
engine="$(cd -- "$here/../.." && pwd -P)"
work="$engine/.tmp/web-spike"
port=8765
build_only=0
inner=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-only) build_only=1 ;;
        --port) port="$2"; shift ;;
        --inner) inner=1 ;;
        *) echo "Run.sh: unknown argument $1" >&2; exit 2 ;;
    esac
    shift
done

if [[ $inner -eq 0 ]]; then
    if ! command -v emcc >/dev/null 2>&1; then
        command -v nix >/dev/null 2>&1 || { echo "Run.sh: needs Emscripten (emcc) on PATH, or Nix to fetch it" >&2; exit 1; }
        args=(--inner --port "$port")
        [[ $build_only -eq 1 ]] && args+=(--build-only)
        # Not pinned: the toolchain version is chosen in WEB-28.
        exec nix shell nixpkgs#emscripten nixpkgs#gnumake nixpkgs#rsync nixpkgs#python3 -c bash "$here/Run.sh" "${args[@]}"
    fi
fi

mkdir -p "$work"
for module in bgfx bx bimg; do
    [[ -d "$engine/ThirdParty/$module/src" ]] || { echo "Run.sh: ThirdParty/$module is empty; run git submodule update --init" >&2; exit 1; }
    rsync -a --delete --exclude .git --exclude .build "$engine/ThirdParty/$module" "$work/"
done
cp "$here/helloworld.cpp" "$work/bgfx/examples/00-helloworld/helloworld.cpp"

# bgfx's makefiles call $(EMSCRIPTEN)/emcc; the Nix store's cache is read-only.
EMSCRIPTEN="$(dirname -- "$(readlink -f -- "$(command -v emcc)")")"
export EMSCRIPTEN
export EM_CACHE="$work/emcache"

# bx ships a prebuilt genie. NixOS can't start it directly, so go through the loader there.
# (genie --version exits non-zero, so look at what it prints.)
genie=("$work/bx/tools/bin/linux/genie")
runs_genie() { [[ "$("$@" --version 2>/dev/null || true)" == GENie* ]]; }
if ! runs_genie "${genie[@]}"; then
    loader="$(ldd "$(command -v env)" | awk '/ld-linux/ { print $1; exit }')"
    genie=("$loader" --library-path "$(dirname -- "$loader")" "${genie[0]}")
    runs_genie "${genie[@]}" || { echo "Run.sh: can't run bx's prebuilt genie" >&2; exit 1; }
fi

cd "$work/bgfx"
"${genie[@]}" --gcc=wasm --with-combined-examples gmake >/dev/null
make -R -C .build/projects/gmake-wasm config=release -j"${MITCH_BUILD_JOBS:-$(nproc)}"
cp "$here/index.html" .build/wasm/bin/index.html

[[ $build_only -eq 1 ]] && exit 0
cd .build/wasm/bin
if python3 -c "import socket,sys; s=socket.socket(); sys.exit(0 if s.connect_ex(('127.0.0.1', $port)) == 0 else 1)"; then
    # A server from an earlier run is still up; it serves this same folder.
    echo "Web spike ready: http://localhost:$port/ (already being served)"
    exit 0
fi
echo "Web spike ready: http://localhost:$port/"
exec python3 -m http.server "$port" --bind 127.0.0.1

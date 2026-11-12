#!/usr/bin/env bash
# Starts the Havana editor you built, from anywhere: a plain terminal, a file manager or a
# desktop entry. A Linux dev build only finds its libraries (Wayland, X11, Vulkan, ...) inside
# the SDK environment, so this enters it first (ME-306).
#
#   Engine/Tools/Havana.sh                      # the game around the engine, or the Project Hub
#   Tools/Havana.sh --project ~/Projects/MyGame # any project, from an engine checkout
#
# Runs the newest of .build/Editor_Release/Havana and .build/Editor_Debug/Havana
# (HAVANA_CONFIG=Debug or Release to choose). Every argument goes to Havana. Linux only.
set -euo pipefail
here="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
engine_root="$(dirname -- "$here")"

# The checkout the editor was built in: the game around the working directory, else the game
# around the engine, else the engine checkout itself (as DevShell.sh).
root=""
candidate="$PWD"
while [[ "$candidate" != / ]]; do
    if [[ -f "$candidate/Game.sharpmake.cs" ]]; then
        root="$candidate"
        break
    fi
    candidate="$(dirname -- "$candidate")"
done
if [[ -z "$root" && -f "$engine_root/../Game.sharpmake.cs" ]]; then
    root="$(cd -- "$engine_root/.." && pwd -P)"
fi
if [[ -z "$root" ]]; then
    root="$engine_root"
fi

fail() {
    echo "Havana.sh: $1" >&2
    # Started from a file manager there's no terminal to read that in.
    if [[ ! -t 2 ]] && command -v notify-send >/dev/null; then
        notify-send "Havana" "$1" || true
    fi
    exit "${2:-1}"
}

havana=""
if [[ -n "${HAVANA_CONFIG:-}" ]]; then
    havana="$root/.build/Editor_${HAVANA_CONFIG}/Havana"
    [[ -x "$havana" ]] || fail "no $havana (build it: Tools/BuildProject.sh Havana editor_${HAVANA_CONFIG,,})" 3
else
    for built in "$root/.build/Editor_Release/Havana" "$root/.build/Editor_Debug/Havana"; do
        if [[ -x "$built" && ( -z "$havana" || "$built" -nt "$havana" ) ]]; then
            havana="$built"
        fi
    done
    [[ -n "$havana" ]] || fail "no Havana under $root/.build (build it: Tools/BuildProject.sh Havana editor_debug)" 3
fi
command -v nix >/dev/null || fail "install Nix to use the engine's Linux development environment" 127

# Havana finds its assets from the checkout's root.
cd -- "$root"
exec "$here/NixEnv.sh" --project "$root" "$havana" "$@"

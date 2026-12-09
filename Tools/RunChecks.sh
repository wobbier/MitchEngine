#!/usr/bin/env bash
# Everything that guards the engine, in one go (Linux, from the project root, inside the dev shell):
#   1. builds the editor, the game and the unit tests (debug);
#   2. runs the unit tests, then again with --no-threads, plus two showcases in the game with
#      --no-threads (the "No threads" step); then builds the Lean flavor's Player and unit tests,
#      runs those tests and compares Samples/StaticScene in the Lean Player (the "Lean build" step);
#      then compares it again on OpenGL with a "Compute": false profile (the "OpenGL, no compute" step);
#      then cooks it for the web and compares the Lean Player on that pak with every web constraint
#      it can run natively (the "Web cook, Lean Player" step; Look_PS1 too in a game checkout);
#   3. runs every editor regression script (Tools/RunEditorFlows.py);
#   4. compares the showcase scenes with their reference screenshots (Tools/ScreenshotRegression.py);
#   5. cooks three showcases (Havana --cook: Lighting, Playground and RenderTexture's camera feeds)
#      and compares the game on the cooked tree and its pak;
#   6. builds them as a shippable Retail game (Havana --build-game) and compares that, run from
#      outside the repo without a .NET install;
#   7. opens the C#-only sample project (Samples/ScriptOnly), copied out of the repo, in the editor
#      and runs it in the Player, both on this checkout's engine with no C++ build, then ships it
#      with Build Game (the Retail Player) and compares that, run from outside the repo the same way;
#   8. starts the editor outside any project, so it opens the Project Hub, which creates a project
#      from the Empty template and opens it in the editor (Tests/Hub/HubFlows.edscript).
#   9. creates a project from every template (Havana --new-project) outside the repo, plays it in
#      the editor (Tests/Templates/<Id>/<Id>Flows.edscript), ships it with Build Game and compares
#      a frame of the shipped build with Tests/Templates/<Id>/Reference.
#  10. runs the headless server build and a client against it over UDP on localhost
#      (Tools/RunNetSmoke.py on Assets/Scenes/Tests/NetTest.lvl).
#  11. runs the CPU vs GPU particle parity scene (Tools/GpuParticlesCompare.py), with compute on
#      and under a "Compute": false profile.
# GUI runs go through Tools/Headless.sh (a private virtual display with software Vulkan), so nothing
# opens on your desktop and nothing plays through your speakers.
#
#   Engine/Tools/RunChecks.sh                  # all of it
#   Engine/Tools/RunChecks.sh --skip-build     # use the current binaries
#   Engine/Tools/RunChecks.sh --only Nav       # just the matching editor flows (still tests + screenshots)
# Exits non-zero if anything failed.
set -u
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
build=1
only=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --skip-build) build=0 ;;
        --only) only="$2"; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done

mkdir -p .tmp
failed=()
step() { echo; echo "== $1"; }

if [[ $build -eq 1 ]]; then
    step "Build"
    for target in "Havana config=editor_debug" "Game_EntryPoint config=game_linux_debug" "Game_EntryPoint config=server_linux_debug" "Player config=game_linux_debug" "MitchEngine_Tests config=game_linux_debug"; do
        # shellcheck disable=SC2086
        if ! make -f MitchGame.make $target -j"$(nproc)" > ".tmp/RunChecks.build.log" 2>&1; then
            grep -E "error" ".tmp/RunChecks.build.log" | head -20
            failed+=("build: $target")
        fi
    done
    if [[ ${#failed[@]} -gt 0 ]]; then
        echo "Build failed: ${failed[*]}"
        exit 1
    fi
fi

step "Unit tests"
if ! ./.build/Game_linux_Debug/MitchEngine_Tests > .tmp/RunChecks.tests.log 2>&1; then
    grep -E "ERROR|FAILED|Status" .tmp/RunChecks.tests.log | head -30
    failed+=("unit tests")
else
    tail -3 .tmp/RunChecks.tests.log | head -2
fi

# No threads (ME-447..ME-450, the WebAssembly epic's single-threaded base): the whole unit-test
# suite again with --no-threads (it fails if an engine thread starts: ME_PROFILE_THREAD reports it),
# then two showcases in the game with --no-threads against their references, with no
# "No threads: thread ... started" error in their logs.
step "No threads"
if ! ./.build/Game_linux_Debug/MitchEngine_Tests --no-threads > .tmp/RunChecks.nothreads.log 2>&1 \
        || ! grep -q "engine threads started 0" .tmp/RunChecks.nothreads.log; then
    grep -E "ERROR|FAILED|Status|no-threads" .tmp/RunChecks.nothreads.log | head -30
    failed+=("no threads: unit tests")
else
    grep -E "\[no-threads\]|Status" .tmp/RunChecks.nothreads.log | head -3
fi
no_thread_scenes=()
for scene in Assets/Scenes/Showcase/Playground.lvl Assets/Scenes/Showcase/Look_PS1.lvl; do
    [[ -f $scene && -f Assets/Scenes/Showcase/Reference/$(basename "${scene%.lvl}").png ]] && no_thread_scenes+=("$scene")
done
if [[ ${#no_thread_scenes[@]} -gt 0 ]]; then
    rm -rf .tmp/ScreenshotRegression/NoThreads
    if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --reference Assets/Scenes/Showcase/Reference \
            --wrapper "$here/Headless.sh" --out .tmp/ScreenshotRegression/NoThreads --game-args=--no-threads "${no_thread_scenes[@]}"; then
        failed+=("no threads: screenshots")
    elif grep -l "No threads: thread" .tmp/ScreenshotRegression/NoThreads/*.log > /dev/null 2>&1; then
        grep -h "No threads: thread" .tmp/ScreenshotRegression/NoThreads/*.log | sort -u | head -10
        failed+=("no threads: a thread started")
    fi
fi

# Lean build (WEB-7, ME-446): the Lean flavor (Retail without scripting, audio, sockets, HTTP, child
# processes or ImGui: the native twin of the browser build) builds its Player and unit tests, the
# tests pass, and the engine's scriptless sample (Samples/StaticScene, WEB-3) matches its reference
# in the Lean Player, also with --no-threads and with --callback-loop. The Lean Player has no shaderc,
# so the engine shaders whose binaries are missing or older than their source are compiled first
# (Tools/BuildShaders.sh --changed; shaderc runs without NIX_CC). The Debug Player captures the sample
# first: the reference was taken with it. In a game checkout that has them, the scriptless showcases
# Look_PS1 and Physics2D get the same Debug-then-Lean pair against the game's references. Each run
# gets a fresh copy of the sample in .tmp/StaticScene (a run writes .tmp/ and logs into its project).
# Runs from an engine checkout and from a game's root alike.
step "Lean build"
lean_solution="$(bash "$here/SolutionName.sh")"
lean_built=1
if [[ $build -eq 1 ]]; then
    for target in Player MitchEngine_Tests; do
        if ! make -f "$lean_solution.make" $target config=game_linux_lean -j"$(nproc)" > ".tmp/RunChecks.lean-build.log" 2>&1; then
            grep -E "error" ".tmp/RunChecks.lean-build.log" | head -20
            failed+=("lean build: $target")
            lean_built=0
        fi
    done
fi
if [[ $lean_built == 1 ]]; then
    if ! ./.build/Game_linux_Lean/MitchEngine_Tests > .tmp/RunChecks.lean-tests.log 2>&1; then
        grep -E "ERROR|FAILED|Status" .tmp/RunChecks.lean-tests.log | head -30
        failed+=("lean unit tests")
    else
        tail -3 .tmp/RunChecks.lean-tests.log | head -2
    fi
    if ! env -u NIX_CC bash "$here/BuildShaders.sh" --changed > .tmp/RunChecks.lean-shaders.log 2>&1; then
        grep -A5 "FAILED" .tmp/RunChecks.lean-shaders.log | head -20
        failed+=("lean build: shaders")
    fi
    static_sample="$here/../Samples/StaticScene"
    static_reference="$here/../Tests/Samples/StaticScene/Reference"
    # name : player : extra arguments
    for run in "Debug:.build/Game_linux_Debug/Player:" "Lean:.build/Game_linux_Lean/Player:" \
               "LeanNoThreads:.build/Game_linux_Lean/Player:--no-threads" "LeanCallbackLoop:.build/Game_linux_Lean/Player:--callback-loop"; do
        IFS=: read -r name player run_args <<< "$run"
        rm -rf .tmp/StaticScene && cp -a "$static_sample" .tmp/StaticScene
        out=".tmp/ScreenshotRegression/StaticScene$name"
        rm -rf "$out"
        echo "StaticScene, $name:"
        if ! python3 "$here/ScreenshotRegression.py" --game "$player" --reference "$static_reference" --wrapper "$here/Headless.sh" \
                --out "$out" --cwd .tmp/StaticScene --frames 120 --game-args="$run_args" Assets/Scenes/Main.lvl; then
            failed+=("lean build: StaticScene ($name)")
        elif grep -q "No threads: thread" "$out/Main.log"; then
            grep -h "No threads: thread" "$out/Main.log" | sort -u | head -10
            failed+=("lean build: StaticScene ($name): a thread started")
        fi
    done
    rm -rf .tmp/StaticScene
    lean_showcases=()
    for scene in Assets/Scenes/Showcase/Look_PS1.lvl Assets/Scenes/Showcase/Physics2D.lvl; do
        [[ -f $scene && -f Assets/Scenes/Showcase/Reference/$(basename "${scene%.lvl}").png ]] && lean_showcases+=("$scene")
    done
    if [[ ${#lean_showcases[@]} -gt 0 ]]; then
        for player in Debug Lean; do
            if ! python3 "$here/ScreenshotRegression.py" --game ".build/Game_linux_$player/Player" --reference Assets/Scenes/Showcase/Reference \
                    --wrapper "$here/Headless.sh" --out ".tmp/ScreenshotRegression/LeanShowcases$player" "${lean_showcases[@]}"; then
                failed+=("lean build: showcases ($player Player)")
            fi
        done
    fi
fi

# OpenGL, no compute (WEB-20, ME-459): the browser build draws through bgfx's GL backend (WebGL2)
# and has no compute shaders, so this is its renderer path on the desktop: --renderer gl (Mesa's
# llvmpipe under Headless.sh) with the "Web" hardware profile enforced (WEB-21, ME-460: compute
# off, WebGL2's texture size and the Xbox 360's budgets). The engine's
# scriptless sample runs in the Debug Player (which also exports any missing GLSL shader binaries)
# and then in the Lean Player with --no-threads, against the same reference as the Vulkan runs; in
# a game checkout that has them, Look_PS1, Physics2D and Lighting run in the Debug Player against
# the game's references. Each log must show OpenGL, the enforced profile, the compute cap off, and
# no "compute dispatches ... although the caps turn compute off" error (HardwareBudget's check).
step "OpenGL, no compute"
gl_profile="Web"
gl_args="--renderer gl --hardware-profile '$gl_profile' --enforce-profile"
gl_logs_ok() {
    local log bad=0
    for log in "$@"; do
        if ! grep -q "GPU: .*(OpenGL" "$log" || ! grep -qF "Hardware profile: $gl_profile (enforced)" "$log" \
                || ! grep -qF "Hardware caps: compute off" "$log"; then
            echo "FAIL  $log: not an OpenGL run with the $gl_profile profile enforced and compute off"
            bad=1
        elif grep -q "compute dispatches in a frame although the caps turn compute off" "$log"; then
            grep -h "compute dispatches in a frame" "$log" | head -1
            bad=1
        fi
    done
    return $bad
}
gl_sample="$here/../Samples/StaticScene"
gl_reference="$here/../Tests/Samples/StaticScene/Reference"
gl_runs=( "Debug:.build/Game_linux_Debug/Player:" )
[[ ${lean_built:-0} == 1 ]] && gl_runs+=( "LeanNoThreads:.build/Game_linux_Lean/Player:--no-threads" )
for run in "${gl_runs[@]}"; do
    IFS=: read -r name player run_args <<< "$run"
    rm -rf .tmp/StaticScene && cp -a "$gl_sample" .tmp/StaticScene
    out=".tmp/ScreenshotRegression/OpenGLStaticScene$name"
    rm -rf "$out"
    echo "StaticScene, OpenGL, $name:"
    if ! python3 "$here/ScreenshotRegression.py" --game "$player" --reference "$gl_reference" --wrapper "$here/Headless.sh" \
            --out "$out" --cwd .tmp/StaticScene --frames 120 --game-args="$gl_args $run_args" Assets/Scenes/Main.lvl; then
        failed+=("opengl: StaticScene ($name)")
    elif ! gl_logs_ok "$out/Main.log"; then
        failed+=("opengl: StaticScene ($name): compute")
    fi
done
rm -rf .tmp/StaticScene
gl_showcases=()
for scene in Assets/Scenes/Showcase/Look_PS1.lvl Assets/Scenes/Showcase/Physics2D.lvl Assets/Scenes/Showcase/Lighting.lvl; do
    [[ -f $scene && -f Assets/Scenes/Showcase/Reference/$(basename "${scene%.lvl}").png ]] && gl_showcases+=("$scene")
done
if [[ ${#gl_showcases[@]} -gt 0 ]]; then
    out=".tmp/ScreenshotRegression/OpenGLShowcases"
    rm -rf "$out"
    if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Player --reference Assets/Scenes/Showcase/Reference \
            --wrapper "$here/Headless.sh" --out "$out" --game-args="$gl_args" "${gl_showcases[@]}"; then
        failed+=("opengl: showcases")
    elif ! gl_logs_ok "$out"/*.log; then
        failed+=("opengl: showcases: compute")
    fi
fi

# Web cook, Lean Player (WEB-27, ME-466: the exit step of the WebAssembly epic's M0, every native
# web constraint at once): a web cook (Havana --cook --platform web: GLSL ES 3.00 stages, no compute
# stage, WebGL2 texture formats) is served from its pak to the Lean Player (no scripting, audio,
# sockets, HTTP, processes or ImGui; assbin-only Assimp) on OpenGL with the Web profile enforced,
# --no-threads and --callback-loop. Not native: a desktop GL context loads GLSL (.glsl.bin), not
# the cook's ESSL (.essl.bin), so the run's folder holds the GLSL twins of the shipped stages and
# nothing else, beside the mounted pak; Tools/CheckWebCookReads.py then fails on any read the cook
# didn't ship and on any GLSL stage without its .essl.bin. ESSL itself, WebGL2's limits and the
# browser are for M1. StaticScene always; Look_PS1 in a game checkout that has it and its reference.
step "Web cook, Lean Player"
web_runs=( "StaticScene:$here/../Samples/StaticScene:Assets/Scenes/Main.lvl:$here/../Tests/Samples/StaticScene/Reference:120" )
if [[ -f Assets/Scenes/Showcase/Look_PS1.lvl && -f Assets/Scenes/Showcase/Reference/Look_PS1.png ]]; then
    web_runs+=( "Look_PS1:.:Assets/Scenes/Showcase/Look_PS1.lvl:Assets/Scenes/Showcase/Reference:480" )
else
    echo "Look_PS1: skipped (not a game checkout with Assets/Scenes/Showcase/Look_PS1.lvl and its reference)"
fi
if [[ ${lean_built:-0} != 1 ]]; then
    failed+=("web cook: no Lean Player")
else
    echo "On: a web cook served from its pak (ESSL stages, no compute stage, web textures), the Lean Player, OpenGL, the Web profile enforced (compute off), --no-threads, --callback-loop"
    echo "Not on: the ESSL binaries themselves (GLSL twins stand in), WebGL2's own limits, Emscripten, a browser"
    for run in "${web_runs[@]}"; do
        IFS=: read -r name project scene reference frames <<< "$run"
        dir="$PWD/.tmp/WebCook/$name"
        rm -rf "$dir" && mkdir -p "$dir/run"
        project_args=()
        if [[ $project != . ]]; then
            cp -a "$project" "$dir/project"
            project_args=(--project "$dir/project")
            project="$dir/project"
        fi
        echo "$name:"
        if ! "$here/Headless.sh" ./.build/Editor_Debug/Havana "${project_args[@]}" --cook --platform web --scene "$scene" --out "$dir/cook" --pak "$dir/Web.mpak" \
                --game "$PWD/.build/Game_linux_Debug/Player" > "$dir/cook.log" 2>&1; then
            grep -E "Cook|Error" "$dir/cook.log" | tail -10
            failed+=("web cook: $name: cook")
            continue
        fi
        grep -E "Cook finished" "$dir/cook.log"
        twins_ok=1
        while IFS= read -r -d '' web_binary; do
            twin="${web_binary#"$dir/cook/"}"
            twin="${twin%.essl.bin}.glsl.bin"
            source_binary=""
            for root in "$project" "$here/.."; do
                [[ -f "$root/$twin" ]] && { source_binary="$root/$twin"; break; }
            done
            if [[ -z $source_binary ]]; then
                echo "FAIL  no GLSL binary for $twin"
                twins_ok=0
                continue
            fi
            mkdir -p "$(dirname "$dir/run/$twin")" && cp "$source_binary" "$dir/run/$twin"
        done < <(find "$dir/cook" -name '*.essl.bin' -print0)
        if [[ $twins_ok != 1 ]]; then
            failed+=("web cook: $name: GLSL twins")
            continue
        fi
        out=".tmp/ScreenshotRegression/WebCook$name"
        rm -rf "$out"
        if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Lean/Player --reference "$reference" --wrapper "$here/Headless.sh" \
                --out "$out" --cwd "$dir/run" --frames "$frames" \
                --game-args="--pak '$dir/Web.mpak' $gl_args --no-threads --callback-loop --record-deps '$dir/reads.json'" "$scene"; then
            failed+=("web cook: $name")
            continue
        fi
        log="$out/$(basename "${scene%.lvl}").log"
        if ! gl_logs_ok "$log"; then
            failed+=("web cook: $name: compute")
        elif ! grep -qF "Cooked build (web)" "$log" || ! grep -qF "Threads: main 1 only" "$log" || ! grep -qF "AppHost: the host drives the frames" "$log"; then
            echo "FAIL  $log: not a web cook run with no threads through the callback loop"
            failed+=("web cook: $name: constraints")
        elif grep -E "No threads: thread|Failed to load resource|Shader binary is missing" "$log" | head -5 | grep .; then
            failed+=("web cook: $name: errors")
        elif ! python3 "$here/CheckWebCookReads.py" --cook "$dir/cook" --reads "$dir/reads.json"; then
            failed+=("web cook: $name: reads")
        fi
    done
fi

step "Runtime I/O lint"
if ! python3 "$here/LintRuntimeIO.py"; then
    failed+=("runtime io lint")
fi

step "Platform branch lint"
# WEB-15: platform #if chains in the listed files name their platforms and end in #error.
if ! python3 "$here/LintPlatformBranches.py"; then
    failed+=("platform branch lint")
fi

step "Source generator tests"
if ! { dotnet build Engine/Modules/ScriptCore/Generators.Tests/MitchEngine.Generators.Tests.csproj --artifacts-path .tmp/DotNet/GeneratorTests -v quiet --nologo \
        && dotnet test .tmp/DotNet/GeneratorTests/bin/MitchEngine.Generators.Tests/debug/MitchEngine.Generators.Tests.dll --nologo; } > .tmp/RunChecks.generators.log 2>&1; then
    tail -20 .tmp/RunChecks.generators.log
    failed+=("generator tests")
else
    grep -E "Passed!|Failed!" .tmp/RunChecks.generators.log | tail -1
fi

step "Script API docs"
# CS-10: ScriptCore's XML doc comments are well formed, no file gains undocumented public members
# (Tools/ScriptDocsBaseline.json only goes down) and Docs/API/ScriptCore.md matches them.
if ! python3 "$here/CheckScriptDocs.py" > .tmp/RunChecks.scriptdocs.log 2>&1; then
    tail -20 .tmp/RunChecks.scriptdocs.log
    failed+=("script API docs")
else
    tail -1 .tmp/RunChecks.scriptdocs.log
fi

step "Editor flows"
# 1500s covers the longest flow (LaunchNight) on a cold 2-core CI runner.
if ! python3 "$here/RunEditorFlows.py" --editor .build/Editor_Debug/Havana --wrapper "$here/Headless.sh" --only "$only" --timeout 1500; then
    failed+=("editor flows")
fi

if [[ -d Assets/Scenes/Showcase/Reference ]]; then
    step "Screenshot regression"
    if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --reference Assets/Scenes/Showcase/Reference --wrapper "$here/Headless.sh" Assets/Scenes/Showcase/*.lvl; then
        failed+=("screenshot regression")
    fi
fi

# Pixel-perfect cameras (LOOK-S6): a panning pixel-perfect camera's consecutive frames are each
# identical or an exact whole-texel shift (no sub-pixel shimmer).
if [[ -f Assets/Scenes/Tests/PixelPerfectTest.lvl ]]; then
    step "Pixel-perfect camera"
    if ! python3 "$here/PixelShimmerCheck.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --wrapper "$here/Headless.sh" --scene Assets/Scenes/Tests/PixelPerfectTest.lvl --texel 4; then
        failed+=("pixel-perfect camera")
    fi
fi

# The cooker (SHIP-2): cook three showcases (each recorded through the game first), then run the
# game on the cooked tree and, from an empty directory, on its pak alone. All must still match
# the references: nothing the scenes need may be left behind with the sources (RenderTexture's
# .rendertexture assets ship as data, its monitors are checked region by region).
cook_scenes=(Assets/Scenes/Showcase/Lighting.lvl Assets/Scenes/Showcase/Playground.lvl Assets/Scenes/Showcase/RenderTexture.lvl)
cook_scene_args=()
cook_scenes_present=1
for scene in "${cook_scenes[@]}"; do
    [[ -f $scene ]] || cook_scenes_present=0
    cook_scene_args+=(--scene "$scene")
done
if [[ $cook_scenes_present == 1 && -d Assets/Scenes/Showcase/Reference ]]; then
    step "Cooked build"
    if ! "$here/Headless.sh" ./.build/Editor_Debug/Havana --cook "${cook_scene_args[@]}" --out .tmp/Cook --pak .tmp/Cook.mpak \
            --game .build/Game_linux_Debug/Game_EntryPoint_x64 > .tmp/RunChecks.cook.log 2>&1; then
        grep -E "Cook|Error" .tmp/RunChecks.cook.log | tail -20
        failed+=("cook")
    else
        grep -E "Cook finished" .tmp/RunChecks.cook.log
        if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --reference Assets/Scenes/Showcase/Reference --wrapper "$here/Headless.sh" \
                --out .tmp/ScreenshotRegression/Cooked --cwd .tmp/Cook "${cook_scenes[@]}"; then
            failed+=("cooked tree screenshots")
        fi
        rm -rf .tmp/CookEmpty && mkdir -p .tmp/CookEmpty
        if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --reference Assets/Scenes/Showcase/Reference --wrapper "$here/Headless.sh" \
                --out .tmp/ScreenshotRegression/CookedPak --cwd .tmp/CookEmpty --game-args "--pak $PWD/.tmp/Cook.mpak" "${cook_scenes[@]}"; then
            failed+=("cooked pak screenshots")
        fi
    fi
fi

# Build Game (SHIP-3): a Retail build of the same showcases, copied out of the repo and started from
# an empty directory with no DOTNET_ROOT and none of the repo's library paths. It must run its
# scripts on the app-local .NET and still match the references. The project's main menu ships too:
# its scripts draw ImGui debug windows, which Retail (no ImGui) must survive.
smoke_scene=Assets/Main.lvl
if [[ $cook_scenes_present == 1 && -f $smoke_scene && -d Assets/Scenes/Showcase/Reference ]]; then
    step "Build Game"
    if ! "$here/Headless.sh" ./.build/Editor_Debug/Havana --build-game "${cook_scene_args[@]}" --scene "$smoke_scene" --out .tmp/BuildGame/Checks \
            --game .build/Game_linux_Debug/Game_EntryPoint_x64 > .tmp/RunChecks.buildgame.log 2>&1; then
        grep -E "Build Game|Error" .tmp/RunChecks.buildgame.log | tail -20
        failed+=("build game")
    else
        grep -E "Build Game finished" .tmp/RunChecks.buildgame.log
        shipped="$(mktemp -d)"
        cp -a .tmp/BuildGame/Checks "$shipped/Game" && mkdir -p "$shipped/Empty"
        launcher="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["Launcher"])' "$shipped/Game/BuildInfo.json")"
        system_libs="$(tr ':' '\n' <<< "${LD_LIBRARY_PATH:-}" | grep -vF "$PWD" | paste -sd: -)"
        rm -rf .tmp/ScreenshotRegression/Shipped
        if ! env -u DOTNET_ROOT LD_LIBRARY_PATH="$system_libs" python3 "$here/ScreenshotRegression.py" --game "$shipped/Game/$launcher" \
                --reference Assets/Scenes/Showcase/Reference --wrapper "$here/Headless.sh" --out .tmp/ScreenshotRegression/Shipped --cwd "$shipped/Empty" "${cook_scenes[@]}"; then
            failed+=("shipped build screenshots")
        elif grep -L "Scripts: .NET runtime from the app-local install" .tmp/ScreenshotRegression/Shipped/*.log | grep -q .; then
            echo "The shipped build didn't run its scripts on the app-local .NET (see .tmp/ScreenshotRegression/Shipped)"
            failed+=("shipped build runtime")
        fi
        smoke_log="$PWD/.tmp/RunChecks.shipped-menu.log"
        if ! ( cd "$shipped/Empty" && env -u DOTNET_ROOT LD_LIBRARY_PATH="$system_libs" "$here/Headless.sh" "$shipped/Game/$launcher" \
                --scene "$smoke_scene" --frames 60 --no-audio --exit > "$smoke_log" 2>&1 ); then
            echo "The shipped build failed on $smoke_scene (see $smoke_log)"
            failed+=("shipped build menu")
        else
            echo "ok    $smoke_scene runs in the shipped build"
        fi
        rm -rf "$shipped"
    fi
fi

# A C#-only project (SHIP-4): the engine's sample, copied out of the repo beside a second copy.
# Neither has C++ or an Engine/ of its own; the editor and the Player run them on this checkout's
# engine and build their scripts into the project. The editor flow plays the scripts and asks
# File > Open Project for the sibling; the Player's capture must match the sample's reference, and
# so must the Retail Player that Build Game ships.
sample="$here/../Samples/ScriptOnly"
sample_checks="$here/../Tests/Samples/ScriptOnly"
if [[ -d $sample && -d $sample_checks/Reference ]]; then
    step "C#-only project"
    projects="$(mktemp -d)"
    cp -a "$sample" "$projects/ScriptOnly" && cp -a "$sample" "$projects/Other"
    if ! "$here/Headless.sh" ./.build/Editor_Debug/Havana --project "$projects/ScriptOnly" --editor-exec "$sample_checks/ScriptOnlyFlows.edscript" \
            > .tmp/RunChecks.scriptonly.log 2>&1 || ! grep -q "\[editor-exec\] PASSED" .tmp/RunChecks.scriptonly.log; then
        grep -E "editor-exec|Error" .tmp/RunChecks.scriptonly.log | tail -20
        failed+=("C#-only project in the editor")
    elif [[ ! -f $projects/ScriptOnly/.tmp/Scripts/Havana-Debug/Game.Script.dll ]]; then
        echo "The editor didn't build the project's scripts into the project (see .tmp/RunChecks.scriptonly.log)"
        failed+=("C#-only project scripts")
    else
        echo "ok    ScriptOnlyFlows (editor)"
    fi
    # The runs are byte-identical, and the scene without its script differs by about 1.4%, so the
    # limit is tight and the log must show the script assembly loaded.
    if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Player --reference "$sample_checks/Reference" --wrapper "$here/Headless.sh" \
            --out .tmp/ScreenshotRegression/ScriptOnly --cwd "$projects/ScriptOnly" --max-changed 0.002 Assets/Scenes/Main.lvl; then
        failed+=("C#-only project in the Player")
    elif ! grep -q "Loaded 1 type(s) from Game.Script.dll" .tmp/ScreenshotRegression/ScriptOnly/Main.log; then
        echo "The Player didn't load the project's scripts (see .tmp/ScreenshotRegression/ScriptOnly/Main.log)"
        failed+=("C#-only project scripts in the Player")
    fi
    # Build Game (ME-266) ships the Player: a Retail build of the copy, moved out beside it and
    # captured from an empty directory with no DOTNET_ROOT and none of the repo's library paths.
    if ! "$here/Headless.sh" ./.build/Editor_Debug/Havana --project "$projects/ScriptOnly" --build-game --out "$projects/Built" \
            > .tmp/RunChecks.scriptonly-build.log 2>&1; then
        grep -E "Build Game|Error" .tmp/RunChecks.scriptonly-build.log | tail -20
        failed+=("C#-only project build game")
    else
        grep -E "Build Game finished" .tmp/RunChecks.scriptonly-build.log
        mv "$projects/Built" "$projects/Game" && mkdir -p "$projects/Empty"
        launcher="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["Launcher"])' "$projects/Game/BuildInfo.json")"
        system_libs="$(tr ':' '\n' <<< "${LD_LIBRARY_PATH:-}" | grep -vF "$PWD" | paste -sd: -)"
        rm -rf .tmp/ScreenshotRegression/ScriptOnlyShipped
        if ! env -u DOTNET_ROOT LD_LIBRARY_PATH="$system_libs" python3 "$here/ScreenshotRegression.py" --game "$projects/Game/$launcher" \
                --reference "$sample_checks/Reference" --wrapper "$here/Headless.sh" --out .tmp/ScreenshotRegression/ScriptOnlyShipped \
                --cwd "$projects/Empty" --max-changed 0.002 Assets/Scenes/Main.lvl; then
            failed+=("C#-only project shipped build")
        elif ! grep -q "Scripts: .NET runtime from the app-local install" .tmp/ScreenshotRegression/ScriptOnlyShipped/Main.log \
                || ! grep -q "Loaded 1 type(s) from Game.Script.dll" .tmp/ScreenshotRegression/ScriptOnlyShipped/Main.log; then
            echo "The shipped C#-only build didn't run its scripts on the app-local .NET (see .tmp/ScreenshotRegression/ScriptOnlyShipped/Main.log)"
            failed+=("C#-only project shipped runtime")
        fi
        # The dedicated server (ME-308): a Server profile of the same copy ships the headless Player. Its
        # launcher hosts with no arguments; the shipped client joins it (RunNetSmoke, no capture to compare:
        # the sample's spinner turns with wall time), both from the empty directory, on the app-local .NET.
        if ! "$here/Headless.sh" ./.build/Editor_Debug/Havana --project "$projects/ScriptOnly" --build-game --dedicated-server --out "$projects/BuiltServer" \
                > .tmp/RunChecks.scriptonly-server.log 2>&1; then
            grep -E "Build Game|Error" .tmp/RunChecks.scriptonly-server.log | tail -20
            failed+=("C#-only project build game (server)")
        else
            grep -E "Build Game finished" .tmp/RunChecks.scriptonly-server.log
            mv "$projects/BuiltServer" "$projects/Server"
            server_launcher="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["Launcher"])' "$projects/Server/BuildInfo.json")"
            rm -rf .tmp/NetSmoke/ScriptOnlyShipped
            if ! ( cd "$projects/Empty" && env -u DOTNET_ROOT LD_LIBRARY_PATH="$system_libs" python3 "$here/RunNetSmoke.py" \
                    --server-game "$projects/Server/$server_launcher" --client-game "$projects/Game/$launcher" --wrapper "$here/Headless.sh" \
                    --scene Assets/Scenes/Main.lvl --reference "" --frames 300 --out "$PWD/.tmp/NetSmoke/ScriptOnlyShipped" ); then
                failed+=("C#-only project shipped server")
            elif ! grep -q "Content: mounting" "$projects/Empty/.tmp/NetSmoke/ScriptOnlyShipped/server.log" \
                    || ! grep -q "Scripts: .NET runtime from the app-local install" "$projects/Empty/.tmp/NetSmoke/ScriptOnlyShipped/server.log" \
                    || ! grep -q "Loaded 1 type(s) from Game.Script.dll" "$projects/Empty/.tmp/NetSmoke/ScriptOnlyShipped/server.log"; then
                echo "The shipped server didn't run from its pak on the app-local .NET (see .tmp/NetSmoke/ScriptOnlyShipped/server.log)"
                failed+=("C#-only project shipped server runtime")
            fi
        fi
    fi
    rm -rf "$projects"
fi

# The Project Hub (SHIP-5): the editor started in an empty folder (no project) opens the Hub. The
# flow creates NewGame from the Empty template there; the editor the Hub starts opens it and runs
# the rest of the flow. The Hub's recent list must name it, and the editor must have built its scripts.
hub_checks="$here/../Tests/Hub"
if [[ -f $hub_checks/HubFlows.edscript ]]; then
    step "Project Hub"
    hub_dir="$(mktemp -d)"
    editor="$PWD/.build/Editor_Debug/Havana"
    cp -a "$sample" "$hub_dir/Other"
    if ! ( cd "$hub_dir" && "$here/Headless.sh" "$editor" --editor-exec "$hub_checks/HubFlows.edscript" ) \
            > .tmp/RunChecks.hub.log 2>&1 || ! grep -q "\[editor-exec\] PASSED" .tmp/RunChecks.hub.log; then
        grep -E "editor-exec|Project Hub|Error" .tmp/RunChecks.hub.log | tail -20
        failed+=("Project Hub")
    elif ! grep -q "\"Root\": \"$hub_dir/NewGame\"" "$hub_dir/.tmp/Hub/RecentProjects.json" 2>/dev/null; then
        echo "The Hub's recent list doesn't name the new project (see .tmp/RunChecks.hub.log)"
        failed+=("Project Hub recent list")
    elif [[ ! -f $hub_dir/NewGame/.tmp/Scripts/Havana-Debug/Game.Script.dll ]]; then
        echo "The editor didn't build the new project's scripts (see .tmp/RunChecks.hub.log)"
        failed+=("Project Hub new project scripts")
    else
        echo "ok    HubFlows (Hub, then the editor on the new project)"
    fi
    rm -rf "$hub_dir"
fi

# The MCP server (NEXT-1): a client's handshake, tool list and each tool once (headless editor runs).
mcp_test="$here/HavanaMCP/test_havana_mcp.py"
if [[ -f $mcp_test ]]; then
    step "MCP server"
    if python3 "$mcp_test" > .tmp/RunChecks.mcp.log 2>&1; then
        echo "ok    Havana MCP server ($(grep -c '^ok' .tmp/RunChecks.mcp.log) checks)"
    else
        tail -15 .tmp/RunChecks.mcp.log
        failed+=("MCP server")
    fi
fi

# Editor layouts (ED-2): named workspaces and Reset Layout, in a fresh project made from the Empty
# template (its shipped imgui.cfg is the default layout, so the user's own layout can't vary it).
layout_flow="$here/../Tests/Editor/LayoutFlows.edscript"
if [[ -f $layout_flow ]]; then
    step "Editor layouts"
    layout_dir="$(mktemp -d)"
    editor="$PWD/.build/Editor_Debug/Havana"
    if ! "$here/Headless.sh" "$editor" --new-project Empty --name LayoutProbe --in "$layout_dir" > .tmp/RunChecks.layout.log 2>&1 \
            || ! "$here/Headless.sh" "$editor" --project "$layout_dir/LayoutProbe" --editor-exec "$layout_flow" >> .tmp/RunChecks.layout.log 2>&1 \
            || ! grep -q "\[editor-exec\] PASSED" .tmp/RunChecks.layout.log; then
        grep -E "editor-exec|Assertion|Error" .tmp/RunChecks.layout.log | tail -20
        failed+=("Editor layouts")
    else
        echo "ok    LayoutFlows (a fresh Empty project)"
    fi
    rm -rf "$layout_dir"
fi

# Script unit fields (ME-341): C# fields with [Unit], [LogRange] and [Widget] draw as the unit
# fields C++ numbers get, in a fresh project made from the Empty template (the flow writes its
# own script and the editor builds it).
script_units_flow="$here/../Tests/Editor/UX16ScriptUnits.edscript"
if [[ -f $script_units_flow ]]; then
    step "Script unit fields"
    script_units_dir="$(mktemp -d)"
    editor="$PWD/.build/Editor_Debug/Havana"
    if ! "$here/Headless.sh" "$editor" --new-project Empty --name ScriptUnits --in "$script_units_dir" > .tmp/RunChecks.scriptunits.log 2>&1 \
            || ! "$here/Headless.sh" "$editor" --project "$script_units_dir/ScriptUnits" --editor-exec "$script_units_flow" >> .tmp/RunChecks.scriptunits.log 2>&1 \
            || ! grep -q "\[editor-exec\] PASSED" .tmp/RunChecks.scriptunits.log; then
        grep -E "editor-exec|error CS|Assertion|Error" .tmp/RunChecks.scriptunits.log | tail -20
        failed+=("Script unit fields")
    else
        echo "ok    UX16ScriptUnits (a fresh Empty project)"
    fi
    rm -rf "$script_units_dir"
fi

# Templates (SHIP-6): every engine template with checks under Tests/Templates/<Id>/ becomes a new
# project outside the repo, as File > New Project would make it. Its flow plays it in the editor
# (held keys move the player); Build Game ships it on the Retail Player, and a frame of that build,
# run from an empty directory without DOTNET_ROOT, must match the template's reference. The runs are
# byte-identical, so the limit is tight, and the log must show the scripts loaded on the app-local .NET.
template_checks="$here/../Tests/Templates"
if [[ -d $template_checks ]]; then
    step "Templates"
    templates_dir="$(mktemp -d)"
    editor="$PWD/.build/Editor_Debug/Havana"
    system_libs="$(tr ':' '\n' <<< "${LD_LIBRARY_PATH:-}" | grep -vF "$PWD" | paste -sd: -)"
    mkdir -p "$templates_dir/Empty"
    for checks in "$template_checks"/*/; do
        id="$(basename "$checks")"
        project="$templates_dir/New$id"
        log=".tmp/RunChecks.template-$id.log"
        if ! ( cd "$templates_dir" && "$here/Headless.sh" "$editor" --new-project "$id" --name "New$id" ) > "$log" 2>&1; then
            tail -5 "$log"
            failed+=("template $id: new project")
            continue
        fi
        if ! "$here/Headless.sh" "$editor" --project "$project" --editor-exec "$checks/${id}Flows.edscript" >> "$log" 2>&1 \
                || ! grep -q "\[editor-exec\] PASSED" "$log"; then
            grep -E "editor-exec|Error" "$log" | tail -20
            failed+=("template $id: editor")
            continue
        fi
        echo "ok    ${id}Flows (new project in the editor)"
        if ! "$here/Headless.sh" "$editor" --project "$project" --build-game --out "$templates_dir/Built$id" >> "$log" 2>&1; then
            grep -E "Build Game|Error" "$log" | tail -20
            failed+=("template $id: build game")
            continue
        fi
        launcher="$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["Launcher"])' "$templates_dir/Built$id/BuildInfo.json")"
        out=".tmp/ScreenshotRegression/Template$id"
        rm -rf "$out"
        if ! env -u DOTNET_ROOT LD_LIBRARY_PATH="$system_libs" python3 "$here/ScreenshotRegression.py" --game "$templates_dir/Built$id/$launcher" \
                --reference "$checks/Reference" --wrapper "$here/Headless.sh" --out "$out" --cwd "$templates_dir/Empty" --max-changed 0.002 Assets/Scenes/Main.lvl; then
            failed+=("template $id: shipped build")
        elif ! grep -q "Scripts: .NET runtime from the app-local install" "$out/Main.log" \
                || ! grep -q "Loaded [0-9]* type(s) from Game.Script.dll" "$out/Main.log"; then
            echo "The shipped $id build didn't load its scripts on the app-local .NET (see $out/Main.log)"
            failed+=("template $id: shipped runtime")
        fi
    done
    rm -rf "$templates_dir"
fi

# Tutorials (DOC-2): each Docs/Tutorials page's game, made from its template with the page's code
# (every file must still appear on the page verbatim), plays its [GameTest]s in the editor.
if [[ -d $here/../Tests/Tutorials ]]; then
    step "Tutorials"
    if ! python3 "$here/RunTutorialChecks.py" --editor .build/Editor_Debug/Havana; then
        failed+=("tutorials")
    fi
fi

# Networking (NET-5): the dedicated server build (no window, bgfx Noop) hosts NetTest.lvl on a free
# UDP port, a client joins it for 900 frames and leaves, and both report: connected, nobody timed
# out, snapshots at the tick rate, a clean goodbye, then the client's capture against its reference.
# NET-6: NetProbe.cs (the off-camera pawn) proves the C# side: an RPC each way, a replicated field,
# and a networked Dash predicted with 0 corrections; NET-15: the dash fires a shot along the aim the
# owner sends (Net.SetAim, 26.565 degrees off to the target) that the server judges with
# Net.LagCompensatedRaycast at the owner's view, and the owner predicts it.
if [[ -f Assets/Scenes/Tests/NetTest.lvl ]]; then
    step "Networking smoke"
    server=.build/Server_linux_Debug/Game_EntryPoint_x64
    if [[ ! -x $server ]]; then
        echo "No server build at $server (make -f MitchGame.make Game_EntryPoint config=server_linux_debug)"
        failed+=("networking smoke (no server build)")
    elif ! python3 "$here/RunNetSmoke.py" --server-game "$server" --client-game .build/Game_linux_Debug/Game_EntryPoint_x64 \
            --wrapper "$here/Headless.sh" --scene Assets/Scenes/Tests/NetTest.lvl --reference Assets/Scenes/Tests/Reference \
            --expect-server "NetProbe: ServerRpc ok" --expect-client "NetProbe: ClientRpc ok" \
            --expect-client "NetProbe: Replicated ok" --expect-client "NetProbe: dash: 0 corrections" \
            --expect-server "NetProbe: server dash fx #1" --expect-client "NetProbe: dash fx once" \
            --expect-server "NetProbe: lag-compensated hit (aim yaw 26.565" --expect-client "NetProbe: predicted hit (aim yaw 26.565" --expect-client "predict impacts True"; then
        failed+=("networking smoke")
    elif ! python3 "$here/RunNetSmoke.py" --server-game "$server" --client-game .build/Game_linux_Debug/Game_EntryPoint_x64 \
            --wrapper "$here/Headless.sh" --scene Assets/Scenes/Tests/NetTest.lvl --reference Assets/Scenes/Tests/Reference \
            --out .tmp/NetSmokeObserver --observer --frames 1500 \
            --expect-client "NetProbe: dash fx once" --expect-observer "NetProbe: observer dash fx once"; then
        # ME-291: a second client that owns nothing sees the dash's predicted event once too.
        failed+=("networking smoke (observer)")
    fi
fi

# GPU particles (ME-377): the same additive emitters simulated on the CPU (left) and by the compute
# shader (right), four cases (Assets/Scenes/Tests/GpuParticlesCompare.lvl, cases in
# Tools/GpuParticlesCompare.py). Compute on: the log must show the compute dispatch and the halves'
# coverage and mean colour must agree. Under a profile with "Compute": false: no dispatch, and the
# halves must agree again (the fallback). Both runs are lavapipe, which does run compute.
if [[ -f "$here/../Assets/Scenes/Tests/GpuParticlesCompare.lvl" ]]; then
    step "GPU particles (CPU vs GPU)"
    if ! python3 "$here/GpuParticlesCompare.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --wrapper "$here/Headless.sh"; then
        failed+=("GPU particle parity")
    fi
fi

# Crash UX (PLAY-9): --crash-test crashes a game run (a report under its --user-dir), and the next
# launch reports it once (then it's acknowledged: a third launch is quiet).
step "Crash reports"
rm -rf .tmp/CrashCheck
crash_game=( "$here/Headless.sh" .build/Game_linux_Debug/Game_EntryPoint_x64 --scene Assets/Scenes/Tests/HierarchyTest.lvl --user-dir .tmp/CrashCheck --no-audio )
"${crash_game[@]}" --crash-test --frames 30 > .tmp/RunChecks.crash1.log 2>&1
"${crash_game[@]}" --frames 10 --exit > .tmp/RunChecks.crash2.log 2>&1
"${crash_game[@]}" --frames 10 --exit > .tmp/RunChecks.crash3.log 2>&1
if ls .tmp/CrashCheck/Crashes/crash_*.txt > /dev/null 2>&1 && grep -q "Crash: the previous session crashed" .tmp/RunChecks.crash2.log \
        && ! grep -q "Crash: the previous session crashed" .tmp/RunChecks.crash3.log; then
    echo "ok    Crash reports (written, reported on the next launch once)"
else
    echo "FAIL  Crash reports: see .tmp/RunChecks.crash{1,2,3}.log"
    failed+=("crash reports")
fi

# Test scenes with a committed reference (UITest and friends) regress the same way.
# (A plain glob test: the devshell's bash is built without compgen.)
test_references=(Assets/Scenes/Tests/Reference/*.png)
if [[ -e "${test_references[0]}" ]]; then
    step "Test-scene screenshots"
    test_scenes=()
    for reference in Assets/Scenes/Tests/Reference/*.png; do
        scene="Assets/Scenes/Tests/$(basename "${reference%.png}").lvl"
        [[ -f $scene ]] && test_scenes+=("$scene")
    done
    if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --reference Assets/Scenes/Tests/Reference --wrapper "$here/Headless.sh" "${test_scenes[@]}"; then
        failed+=("test screenshots")
    fi
fi

# Mods (MOD-1): Tests/Mods/BlueCrates replaces the crate sprite as a VFS layer, loaded through
# --mod-dir; Physics2D captured with it must match its own reference (blue crates).
if [[ -f "$here/../Tests/Mods/Reference/Physics2D.png" && -f Assets/Scenes/Showcase/Physics2D.lvl ]]; then
    step "Mods"
    if ! python3 "$here/ScreenshotRegression.py" --game .build/Game_linux_Debug/Game_EntryPoint_x64 --reference "$here/../Tests/Mods/Reference" \
            --wrapper "$here/Headless.sh" --game-args "--mod-dir $here/../Tests/Mods" Assets/Scenes/Showcase/Physics2D.lvl; then
        failed+=("mods (texture override)")
    fi
fi

# Mod scripts (MOD-2): Tests/Mods/ExampleMod ships ExampleMod.dll with a Spinner of its own; in
# ModScriptTest.lvl it runs next to the game's Spinner (named "ExampleMod.Spinner" vs "Spinner").
if [[ -f "$here/../Tests/Mods/ExampleMod/ExampleMod.csproj" && -f Assets/Scenes/Tests/ModScriptTest.lvl ]]; then
    step "Mod scripts"
    if ! dotnet build "$here/../Tests/Mods/ExampleMod/ExampleMod.csproj" -v quiet --nologo > .tmp/RunChecks.modscripts.log 2>&1 \
            || ! "$here/Headless.sh" .build/Game_linux_Debug/Game_EntryPoint_x64 --scene Assets/Scenes/Tests/ModScriptTest.lvl \
                --mod-dir "$here/../Tests/Mods" --frames 150 --exit --no-audio >> .tmp/RunChecks.modscripts.log 2>&1 \
            || ! grep -q "ExampleMod.Spinner: the game's Spinner turns its entity too" .tmp/RunChecks.modscripts.log; then
        grep -E "Mods:|Scripts: mod|ExampleMod|error" .tmp/RunChecks.modscripts.log | tail -10
        failed+=("mod scripts")
    else
        echo "ok    ModScriptTest (a mod's Spinner next to the game's)"
    fi
fi

echo
if [[ ${#failed[@]} -gt 0 ]]; then
    echo "FAILED: ${failed[*]}"
    exit 1
fi
echo "All checks passed."

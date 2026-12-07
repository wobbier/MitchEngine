# Linux development environment

The engine SDK owns `nix/flake.nix`, its lock, and the shared shell definition.
The game selects an engine revision and can optionally add dependencies in its
own `devshell.nix`. New games need no Nix files or engine-repository changes.
The current Linux SDK and its prebuilt libraries target x86_64.

## The engine checkout on its own

A MitchEngine clone builds the editor, the Player and the tests without any game
around it ([Projects: the engine's own solution](Projects.md#the-engines-own-solution)).
Run `./GenerateSolution.sh` from the clone's root, which enters the SDK environment
by itself, then open the folder in VS Code. Its `.vscode/` builds through
`Tools/BuildProject.sh` like a game's: F5 on "Havana: Project Hub" builds and
debugs the editor, "Havana: open a project" and "Player: run a project" ask for a
project folder, and "Unit tests" runs `MitchEngine_Tests` from the clone's root.
From a shell:

```bash
./GenerateSolution.sh
Tools/BuildProject.sh Havana editor_debug
Tools/NixEnv.sh ./.build/Editor_Debug/Havana                     # the Project Hub
Tools/NixEnv.sh ./.build/Editor_Debug/Havana --project ~/Projects/MyGame
```

With no game around the clone, `DevShell.sh` and `NixEnv.sh` use the clone itself
as their root, and `BuildProject.sh` builds `MitchEngine.make`.

## Starting the editor you built

A Linux dev build of Havana or the Player only finds its libraries (Wayland, X11, the
Vulkan loader, ...) inside the SDK environment. Started directly from a plain terminal or
a file manager it stops before `main` with
`error while loading shared libraries: libwayland-egl.so.1`. `Tools/Havana.sh` is the
one-step launcher: it enters the environment and runs the newest of
`.build/Editor_Release/Havana` and `.build/Editor_Debug/Havana` (`HAVANA_CONFIG=Debug`
or `Release` to choose), from any working directory, and hands its arguments to Havana.

```bash
Tools/Havana.sh                                # engine checkout: the Project Hub
Tools/Havana.sh --project ~/Projects/MyGame    # any project
Engine/Tools/Havana.sh                         # a game checkout: that game's editor
```

It picks the checkout like `DevShell.sh`: the game around the working directory, else the
game around the engine, else the engine clone. A desktop entry or a file manager can point
at the script (`Exec=/path/to/Tools/Havana.sh`); with no terminal, a missing build or a
missing Nix is reported through `notify-send` when it's installed. For anything else,
`Tools/NixEnv.sh <command>` runs any built binary the same way. Shipped builds don't need
any of this: Build Game bundles the libraries and a launcher ([Building](Building.md)).

## VS Code and command line

Install Nix and VS Code's C/C++ extension (`ms-vscode.cpptools`), initialize the
engine's submodules, and open the game folder. The project template includes
Linux F5 configurations for Havana and the game. Their prelaunch task uses
`Tools/BuildProject.sh`, which enters the SDK environment, generates third-party
headers if missing, regenerates the project, and builds the selected target.
The debugger uses `Tools/NixGdb.sh` and the same environment. VS Code can start
from the desktop; it does not need to inherit a development terminal.

From a game root:

```bash
Engine/Tools/DevShell.sh
Engine/Tools/BuildProject.sh Havana editor_debug
Engine/Tools/BuildProject.sh Game_EntryPoint game_linux_release
Engine/Tools/NixEnv.sh ./.build/Editor_Debug/Havana
```

The same solution builds the `Player` target, the game runtime with no game module that runs
C#-only projects (`Havana --project <folder>` and `Player --project <folder>` open any project;
see [Projects](Projects.md)).

`BuildProject.sh` takes a target, configuration, and optional extra make
arguments. It reads the generated solution name from `Project/Game.meproj`
(`Tools/SolutionName.sh`; `MitchEngine` in an engine checkout).
`MITCH_BUILD_JOBS` overrides the default `nproc` job count.
`Tools/GenerateProject.sh` generates without building; `--compile-commands`
retains the bear-based editor build used to generate `compile_commands.json`.
Project launchers under `Project/` delegate to this implementation.

`DevShell.sh --command COMMAND ...` and `NixEnv.sh COMMAND ...` execute a command
without changing its working directory. Pass `--project /path/to/game` before
the command to select a game explicitly. This also supports an SDK installed
outside the game repository:

```bash
/opt/MitchEngine/Tools/DevShell.sh --project "$PWD"
/opt/MitchEngine/Tools/NixEnv.sh --project "$PWD" make -f MyGame.make
```

The environment launchers support a separate SDK installation. The C++ project
templates still expect an `Engine/` directory; C#-only projects don't (they run on
the engine checkout's own builds). The SDK's Nix support files can ship
with a binary SDK and do not require access to its C++ source repository.

### Build speed: mold and ccache

The shell links with **mold** (`LDFLAGS=-fuse-ld=mold`, which the generated makefiles
append to) and compiles through **ccache**: `.tmp/ccache-bin` holds `gcc`/`g++`/`cc`/`c++`
links to ccache and goes first in `PATH`, because the makefiles name the compiler directly.
`CCACHE_BASEDIR` is the project root (so cache hits survive moving the checkout), the
sloppiness settings let the precompiled-header builds cache too, and the cache lives in
ccache's default directory (`~/.cache/ccache`, 20 GB unless `CCACHE_MAXSIZE` says
otherwise). Set `MITCH_NO_CCACHE=1` before entering the shell to compile without it.

Measured on a 32-core machine (2026-10-24, editor Debug): relinking Havana takes 0.75 s
instead of 4.4 s; a clean build of every editor module takes 44 s with an empty cache and
4.6 s with a warm one, so regenerating projects or switching branches no longer costs a
full rebuild. A precompiled header for Havana was tried and dropped: at `-O0` most of a
file's compile time is code generation, and the header made clean builds slower.

## Private project extensions

Create `devshell.nix` in the **game's** repository only when extra dependencies
are needed. It receives the SDK's pinned `pkgs` and returns optional additions:

```nix
{ pkgs }:
{
  packages = [ pkgs.nodejs_26 ];
  buildInputs = [ pkgs.alsa-lib ];
  runtimeLibraries = [ pkgs.alsa-lib ];
  env = { MY_GAME_SETTING = "enabled"; };
  shellHook = ''
    export MY_GAME_ASSETS="$MITCH_PROJECT_ROOT/Assets"
  '';
}
```

Supported additions are `packages`, `nativeBuildInputs`, `buildInputs`,
`runtimeLibraries`, `env`, and `shellHook`. Runtime libraries extend
`LD_LIBRARY_PATH`; Nix's `makeLibraryPath` does not collect transitive libraries.
The engine runs its hook first and the project's hook second. Required SDK
variables such as `DOTNET_LINUX_NATIVE_DIR` are initialized by the SDK.

No configuration file means the default engine environment. Extensions stay
with private games; there is no registry of game profiles in the engine. The
launcher imports the local configuration using `--impure`; the package set
remains pinned by the engine's lock. A project that fetches additional external
dependencies should pin those sources in its own extension.

## Ownership and maintenance

`Tools/DevShell.sh` resolves the SDK and project paths at runtime. Local FMOD
libraries come from the live SDK, rather than an archived copy of the engine or
game. The command wrapper explicitly runs `shellHook` after `nix print-dev-env`
and suppresses hook stdout so GDB's MI protocol stays clean. Failed environment
evaluation aborts before any build or debugger starts. Commands keep their exit
status and receive arguments without shell re-parsing.

The base environment preserves the C++/.NET, SDL, X11/Wayland and graphics loader
dependencies (no GTK: the old standalone HUB that needed it is now Havana's Project Hub). It also provides Python, bear, patchelf, Git,
Xvfb, and the matching Mesa lavapipe ICD for engine tools. Host GPU driver
compatibility still needs testing when updating the lock; naming
`nixos-unstable` does not automatically update a locked package revision.

Update the SDK's dependencies in the engine repository:

```bash
nix flake update --flake path:./nix
nix flake check --no-build path:./nix
```

New-project setup and Linux CI use the same SDK launchers. Game repositories
and the project template no longer carry copied flakes or locks. Bare
`nix develop` in a game root is replaced by `Engine/Tools/DevShell.sh`.

## GitHub Actions

The workflows belong to `wobbier/MitchEngine`; pushing a game repository does
not run the engine submodule's workflows. Pushes and PRs targeting `master`,
`motivation`, or `overhaul` run the platform builds. CI checks out the event's
engine repository and commit before creating an `EmptyProject` from its template.
Setup preserves this checkout, including detached commits and fork revisions.

The Linux workflow's **Unit tests** job checks the generated script API
(`Tools/GenerateScriptAPI.py --check`), then builds and runs `MitchEngine_Tests` in that
`EmptyProject`, with ccache restored between runs. Tests that need a game's content
(MitchGame's example scenes) skip themselves when it isn't there. The editor flows and
the screenshot regression need a game's scenes, so they run in the game repository:
MitchGame's `.github/workflows/Checks.yml` runs `Tools/RunChecks.sh` on a fresh shallow
checkout and keeps the logs, flow logs and captures as an artifact.

For a manual build, open the engine repository's Actions tab, select a platform,
and choose **Run workflow**, then select `overhaul` in the branch dropdown.
The Linux workflow on `master` is a manual launcher for the reusable Linux
workflow on `overhaul`. Its `engine_ref` field defaults to `overhaul` and also
accepts a tag or commit. Direct Linux runs on `overhaul` use the selected branch's
event commit unless an `engine_ref` override is supplied. Windows and macOS use
the same portable Sharpmake bundle as Linux.

Submodule pins must be available from the URLs in `.gitmodules` before an engine
commit is pushed. Engine-specific ImGui changes are published
on the `mitchengine` branch of the `wobbier` fork. bgfx stays pinned to its
published upstream commit; `ThirdParty/Patches/bgfx-vulkan-program-samplers.patch`
preserves the Vulkan fix and is applied by `GenerateSolutions.sh --build-bgfx`.
To reproduce CI's dependency checkout from a fresh clone, run
`git submodule update --init --depth=1` inside the engine repository.

Integration checks for the launcher and private extensions:

```bash
python3 -m unittest discover -s Engine/Tests/Tools
```

## Web spike: bgfx in a browser

`Tools/WebSpike/Run.sh` builds the pinned bgfx and its examples for WebAssembly with
Emscripten and serves them at `http://localhost:8765/`. No engine code is compiled; it shows
bgfx's WebGL2 backend on this machine's browser and GPU. The first example prints bgfx's
texture-format capabilities and the browser's WebGL2 limits and extensions under the canvas
(`Tools/WebSpike/helloworld.cpp` replaces bgfx's `00-helloworld`). The build happens in a copy
under `.tmp/web-spike/`, so the submodules stay clean. Emscripten comes from `emcc` on `PATH`,
else from `nix shell nixpkgs#emscripten`, which is not pinned by the SDK flake.

In VS Code, "Web spike: bgfx example in Chrome (WebGL2)" runs the script as the background
task `web-spike-serve` and opens the page in Chrome with the JavaScript debugger attached.
The server keeps running after the debug session ends; stop it from the Terminal panel.

```bash
Tools/WebSpike/Run.sh               # build, then serve on port 8765
Tools/WebSpike/Run.sh --build-only
Tools/WebSpike/Run.sh --port 9000
```

# Projects

A **project** is a folder: `Assets/` plus `Project/Game.meproj`. A C++ game (MitchGame, Drumsmith,
`Tools/ProjectTemplate`) also carries the engine as its `Engine/` submodule and builds its own
editor and game. A **C#-only project** carries neither: any built editor opens it, the generic
**Player** runs it, and both compile its scripts with `dotnet build`. Nothing in it is C++. This is
the SHIP-4 step of the shipping track; the **Project Hub** that lists, creates and opens projects is
SHIP-5.

Code: `Source/Engine/Project.h` / `.cpp` (finding the project and its engine), the VFS `Engine/`
mount (`Modules/Dementia/Source/VFS/VFS.cpp`, `Docs/VFS.md`), `ScriptEngine::GetAssemblyDirectory`
(`Source/Scripting/ScriptEngine.cpp`), the Player (`Modules/Player/`) and File > Open Project
(`Modules/Havana/Source/Widgets/OpenProjectWidget.cpp`, `EditorApp::RequestOpenProject`).
The Hub is `Modules/Havana/Source/Hub/ProjectHub.cpp` over `Source/Tools/Projects/ProjectLibrary.h`
(recent list, templates, creating a project), and the templates live in `Templates/`.
The samples are `Samples/ScriptOnly/` and `Samples/StaticScene/` (scriptless, for the Lean build).
Proof: `Tests/Source/ProjectTests.cpp` and the "C#-only project" and "Lean build" steps of
`Tools/RunChecks.sh` (`Tests/Samples/<Sample>/`).

## What's in a project

| Path | What it is |
|---|---|
| `Project/Game.meproj` | JSON, `{"ProjectName": "..."}`: marks the folder as a project and names it (and the C++ solution) |
| `Assets/` | Scenes, scripts, content. `Assets/Config/ProjectSettings.json` holds the product identity and `Product.StartupScene` |
| `Project/Game.Script.csproj` | The C# scripts: every `.cs` under `Assets/`, against the engine's `ScriptCore` (see below) |
| `Engine/`, `Game.sharpmake.cs`, `Game/Source/`, `Game_EntryPoint/` | Only in C++ projects: the engine submodule and the game module |
| `.tmp/` | Everything derived or per user (script builds, caches, editor layout and prefs); ignore it |

Sharpmake generation (`Engine.sharpmake.cs`, `BaseGameSolution`) creates `Project/Game.meproj`, or
updates its `ProjectName` when the solution is renamed, and leaves every other key alone.
`Tools/BuildProject.sh` and `Tools/GenerateProject.sh` read the solution name from it.

## Opening one

```bash
# The editor, on any project (a folder, or its Project/Game.meproj)
./.build/Editor_Debug/Havana --project Engine/Samples/ScriptOnly

# The Player: boots Product.StartupScene, like a game build (--scene overrides it)
./.build/Game_linux_Debug/Player --project Engine/Samples/ScriptOnly
```

Started anywhere that isn't a project (and without `--project`), Havana opens the
[Project Hub](#the-project-hub) instead. `--hub` opens it from inside a project too.

`--project` changes into the project before anything resolves a path
(`Project::InitFromCommandLine`, first thing in `ME_APPLICATION_MAIN` and in Havana's `main`), so
every mode works on it, `--cook` and `--build-game` included. Without `--project` the project is
the working directory, as it always was. A folder that isn't a project fails with a message and
exit code 1 (2 for Havana).

When the editor has no last scene for a project (its first open) or that scene is gone, it opens
`Product.StartupScene`.

**File > Open Project...** opens a folder browser that starts beside the open project and lists
project folders first. **Open** (or a double-click on a project) reopens the editor on it,
`Havana --project <folder>`, after the unsaved-changes prompt. Switching always starts a fresh
editor process, so nothing of the old project (assets, scripts, caches) carries over. Unattended
runs only log the command they would run (`Open Project: would reopen the editor with ...`); the
`open-project <folder>` edscript command drives it.

## The Project Hub

What Havana shows when it starts outside a project or with `--hub`, and what **File > Project Hub**
returns to (after the unsaved-changes prompt). It is a small window of its own (the `Tool` app
framework in `Modules/Tool/`: an ImGui window and a renderer without assets, no engine or world),
in the editor's theme:

- **Recent Projects**: every project the editor has opened, newest first. Double-click or **Open**
  to open one. **Remove from List** forgets one without touching its folder, and a project whose
  folder is gone shows as *missing*. **Open Other...** browses to any project folder.
- **New Project**: pick a template, a name (letters, digits, `-` and `_`; it is also the folder's
  name) and a location (it defaults beside the latest project, else the home folder), then
  **Create**.

Picking a project closes the Hub and starts `Havana --project <root>` with the rest of the command
line, the same fresh-process switch File > Open Project makes.

The recent list is per user: `RecentProjects.json` in the OS preference folder (`SDL_GetPrefPath`
`MitchEngine/Havana`, so `~/.local/share/MitchEngine/Havana/` on Linux). The editor adds its project
on every interactive start. Unattended runs never touch it: they use `.tmp/Hub/RecentProjects.json`
under the working directory, and `--recent-projects <file>` names another file.

### Templates

`Templates/<Id>/` is a project folder plus a `Template.json`:

```json
{ "Name": "Empty", "Description": "A camera, a sun and a floor. ...", "Order": 0 }
```

Creating a project copies the folder, leaving behind `Template.json` and anything derived (`.tmp/`,
`.build/`, `Builds/`, `bin/`, `obj/`), then names the copy: `Game.meproj`'s `ProjectName`,
`ProjectSettings.json`'s `Product.Name` and `Engine.cfg`'s window `Title`. It never writes into a
folder that exists and isn't empty, and leaves nothing behind when it fails.

The engine ships four (SHIP-6), all C#-only projects with `Project/Game.Script.csproj` (scripts
build as soon as a `.cs` lands under `Assets/`), an input map (`Assets/Config/Input.inputactions`:
Move, Look, Jump, Sprint, Fire, Aim, Interact and Pause for gamepad and keyboard/mouse, plus a Menu
context) and a default editor layout (`Assets/Config/imgui.cfg`: Hierarchy left, the views in the
middle over Log and Resource Monitor, Properties right):

| Template | Startup scene | Scripts |
| --- | --- | --- |
| **Empty** | A camera, a sun and a floor | `PauseMenu.cs` (every template): Pause (Escape / Start) toggles the engine's stock options menu on the hidden `Options` entity and pauses the game |
| **First-Person** (`FirstPerson`) | A CharacterController body with the camera at eye height, on the blockout course | `FirstPersonController.cs`: mouse/stick look (captured; Pause frees the cursor, Fire takes it back), walk, sprint, jump |
| **Third-Person** (`ThirdPerson`) | A capsule hero with a visor on the course | `ThirdPersonController.cs` (camera-relative movement, turns to face it), `ThirdPersonCamera.cs` (orbit, eases after the hero, pulls in at walls); the camera's `OccluderFade` dithers away the fence behind the start when it hides the hero |
| **Top-Down** (`TopDown`) | The same hero under a high camera | `TopDownController.cs` (screen-relative movement), `TopDownCamera.cs` (fixed angle, eases after the target) |
| **2D Platformer** (`Platformer2D`) | A sprite hero on a tilemap level (ground with a pit, brick platforms, stairs, coins), side-on orthographic camera | `PlatformerController.cs` (a `CharacterController2D`: run, sprint, jump with coyote time and a jump buffer, sprite facing, Idle/Walk flipbooks), `PlatformerCamera.cs` (look-ahead, vertical slack, eased follow) |

The blockout course is 40 × 40 m inside walls: a 1 m ledge and a 2 m platform to jump up, stairs,
a ramp, pillars and a stack of physics crates, on the engine's 1 m prototype grid
(`Assets/Textures/Prototype/Grid.png`, served from the engine, tinted per material).

Each template is a whole project, so `Havana --project Engine/Templates/<Id>` opens one to edit it
(its `.tmp/` is ignored). The files every template shares (the scripts project, `.gitignore`, the
input map, the layout and `PauseMenu.cs`) are copies of Empty's; a unit test keeps them identical.

From a shell (or CI), `Havana --new-project <template> --name <Name> [--in <folder>]` creates
`<folder>/<Name>` (default: the working directory) the same way without opening a window, and prints
its root.

### Scripted runs

With `--editor-exec <script>` the Hub runs the script's `hub-*` lines (and `wait N`) itself:
`hub-create Template | folder`, `hub-open folder`, `hub-add folder` / `hub-remove folder`,
`hub-assert-template Name`, `hub-assert-recent folder | 1/0` and `hub-screenshot path`. Once a
`hub-create` or `hub-open` picks a project, the Hub runs the editor on it with the same script (the
editor skips `hub-*` lines), passes its output through and returns its exit code. A script whose
editor lines come before any project fails in the Hub. See `Docs/Editor-Havana.md` for the commands.

## The engine's own solution

A MitchEngine checkout builds on its own: Havana, the Player and the unit tests, with no game
module. That is the way in for C#-only projects. Clone the engine with its submodules, run the
generate script for your platform from its root, and open what it makes:

| Platform | Run | Opens |
|---|---|---|
| Windows | `GenerateSolution.bat` | `MitchEngine.sln` in Visual Studio: pick `Editor_Debug`, press F5 |
| macOS | `GenerateSolution.command` | `MitchEngine.xcworkspace` in Xcode (no C# scripting on macOS yet: [Scripting-DotNet.md](Scripting-DotNet.md)) |
| Linux | `GenerateSolution.sh` (enters the Nix dev shell itself) | `MitchEngine.make`; or open the folder in VS Code and press F5 (`.vscode/`) |

```bash
git clone --recurse-submodules https://github.com/wobbier/MitchEngine
cd MitchEngine && ./GenerateSolution.sh
make -f MitchEngine.make Havana config=editor_debug -j$(nproc)   # or Tools/BuildProject.sh Havana editor_debug
./.build/Editor_Debug/Havana                                     # the Project Hub
```

The first run of a generate script also configures the third-party headers
(`ThirdParty/GenerateSolutions.*`) when they're missing. The solution is `EngineSolution` in
`Engine.sharpmake.cs`: the engine modules, Havana and `MitchEngine_Tests` in the editor
configurations, the Player and the tests in the game and server ones (no UWP: that ships from a
game's own entry point). Havana is the solution's startup project (Sharpmake's Visual Studio
generator allows one), so in the game configurations pick the Player before F5. Havana links no game module there (`ME_GAME_MODULE` is off, so
`EditorApp.cpp` skips the game's `ComponentRegistry.h`, the one editor file that includes it). Builds land in the checkout's
`.build/<config>/`, and their engine is the checkout itself ([Which engine](#which-engine)).
On Windows, the engine's solution finds the newest .NET 8 host pack (`<dotnet>/packs/Microsoft.NETCore.App.Host.win-x64`)
and FMOD's default install on its own (a game's `Game.sharpmake.cs` still names its own); the
feature report generation prints says what it found.

**Running and debugging.** Havana with no arguments opens the [Project Hub](#the-project-hub),
where you create or pick a project. To go straight to one, give the debugger
`--project <folder>`: Visual Studio's Debugging > Command Arguments, or the VS Code configuration
"Havana: open a project", which asks for the folder. The working directory doesn't matter, since
`--project` changes into the project first, and you don't run anything from the project's folder.
The VS Code build tasks pass `--project ${workspaceFolder}` to `Tools/BuildProject.sh`, so even an
engine that is a game's `Engine/` submodule, opened as a folder of its own, builds the engine's
solution.
The Player takes the same argument; its Visual Studio arguments start as
`--project Samples/ScriptOnly`. Each project's scripts build into its own `.tmp/Scripts/`, so
nothing is written into the engine checkout.

A game checkout (C++ game code, the engine as its `Engine/` submodule) still generates its own
solution from `Project/GenerateSolution.*` and its `Game.sharpmake.cs`, unchanged. Sharpmake
compiles the engine's files together with the game's, and `Engine.sharpmake.cs` looks the game's
types up by name (`Globals.GameProjectType` and friends): when they exist it generates the game's
solution, otherwise the engine's. `Globals.EngineDir` is `<root>/Engine` in a game and the root
itself in the engine. The Linux launchers do the same: `Tools/DevShell.sh` uses the engine
checkout as its root when no game surrounds it, and `Tools/SolutionName.sh` names the solution
(the game's `Project/Game.meproj`, or `MitchEngine`).

## Which engine

`Project::InitFromCommandLine` picks the engine (`Project::SelectEngine`) and hands both roots to
`VFS::SetDefaultRoots`. An engine folder holds the engine-only `Assets/Config/HardwareProfiles.json`
(`Project::IsEngineDirectory`).

1. If the folder has a `Project/Game.meproj`, the **running executable's engine**
   (`Project::FindExecutableEngine`): the nearest `Engine/` at or above the executable's folder, so
   `<checkout>/.build/Editor_Debug/Havana` uses `<checkout>/Engine`. An engine checkout's own
   builds ([The engine's own solution](#the-engines-own-solution)) find the checkout itself. A C++
   project's own builds find its `Engine/` submodule this way.
2. Otherwise (no `.meproj`, or no engine above the executable), `<project>/Engine`.

A shared editor or Player from another checkout keeps its own engine even when the project has an
`Engine/` of its own (ME-490): the executable's code, shaders, `ScriptCore` and data formats are one
version, and a submodule at another commit lacks the newer shaders and holds binaries built for
older code. The log says so: `Project: its own Engine/ isn't used; this executable runs the engine
it was built from (<engine>)` (`Project::IgnoresEmbeddedEngine`). To run a game on its own
submodule's engine, use that game's own builds. Such a run builds the project's scripts against
its own engine and writes `.tmp/MitchEngine.props` (see [Scripts](#scripts)); the project's own
builds remove it again.

Folders without a `.meproj` (a cooked tree, a shipped build, an empty directory with `--pak`)
never take the first rule, so they never pick up engine files from wherever the executable sits.
An engine checkout's own root (its unit tests, a debugger's default working directory) is its own
engine.

With the engine outside the project, the VFS mounts it at the `Engine/` folder prefix as well as
under the overlay (`Docs/VFS.md`), so `Engine/...` paths (shaders, tools, engine assets) resolve
exactly as they do through a project's own `Engine/`. The few places that walk folders on disk
resolve them through `Path` first: the asset database scan, the asset watcher, the asset browser's
**Engine Assets** tree (its paths still read `Engine/Assets/...`). The log says which engine
started: `Project: <root> (engine: <engine>)`.

An executable built outside a project that has C++ game code (`Project::HasGameModule`) warns at
startup: that project's components and cores live in its own builds.

## Scripts

A project's own builds (`<project>/.build/<config>/`) keep the script assemblies next to the
executable. A **shared** executable, another checkout's editor or the Player, builds a project's
scripts into `<project>/.tmp/Scripts/<Executable>-<Debug|Release>/` instead
(`ScriptEngine::GetAssemblyDirectory`). That's one folder per executable, so the editor and the
Player can run the same project at once. The folder's `Engine.stamp` names the engine it was built
against, and opening the project with another engine rebuilds it.

The script project finds `ScriptCore` through the MSBuild property `MitchEngineDir`, which defaults
to the project's `Engine/`. The engine always passes its own (`-p:MitchEngineDir=<engine>/`), and
when that isn't the project's `Engine/` it also writes `.tmp/MitchEngine.props`, which the script
project imports, so IDEs opening `Game.Script.csproj` resolve it too. A build on the project's own
`Engine/` removes that file (`ScriptEngine::WriteEngineProps`), so one left by another checkout's
editor or Player doesn't keep pointing IDE builds at that checkout. The sample's
`Project/Game.Script.csproj` is the template for a C#-only project's. Details in
`Docs/Scripting-DotNet.md`.

## The Player

`Modules/Player/` is the engine with no game module: `PlayerGame` (`Modules/Player/Source/main.cpp`) opens an
empty scene and the engine boots the startup scene. Every game solution builds it beside
`Game_EntryPoint` (`make -f <Solution>.make Player config=game_linux_debug`, output
`.build/Game_<platform>_<Config>/Player`); UWP solutions don't. It takes the game's command line
(`--scene`, `--frames`, `--screenshot`, `--pak`, ...), and its debug and release builds compile the
project's scripts as the editor does.

**Build Game** ships a C#-only project on the Player: it compiles the Retail Player in the
editor's checkout and packages it as the product's executable, with the scripts, the pak and an
app-local .NET beside it (`Docs/Building.md`). The Retail Player loads the scripts from beside
itself, like any shipped game.

## The samples

`Samples/ScriptOnly/` is the smallest C#-only project: one scene (`Samples/ScriptOnly/Assets/Scenes/Main.lvl`,
also its startup scene), one script (`Samples/ScriptOnly/Assets/Scripts/Spinner.cs`), its `Engine.cfg`, settings and the two
project files. Copy the folder anywhere to start a project.

`Samples/StaticScene/` (WEB-3) is the engine's own scriptless smoke scene, the reference for the
Lean build (`config=game_linux_lean`, `Docs/Build-System.md`) and the no-threads mode
(`Docs/Jobs-and-Events.md`). One static scene (`Assets/Scenes/Main.lvl`, its startup scene): the
engine's primitive meshes (a ground plane, a cube, a sphere, a pillar), a shadowed directional
light and a point light, and one generated texture, `Assets/Textures/Tiles.png`. The project has
only `Project/Game.meproj`, no script project: it needs no C# scripts, audio, sockets, HTTP or UI,
and nothing in it is cooked. The texture is named as a runtime image
(`Assets/Textures/Tiles.png#image-512`, `Docs/Resources-and-Assets.md`), which every build decodes
from the `.png`, so a build without tools or child processes (no `texturec`) shows it too. Its
reference is `Tests/Samples/StaticScene/Reference/Main.png`, taken with the Debug Player at 120
frames of 1/60 s (`Tools/ScreenshotRegression.py --frames 120`); the Lean Player matches it, also
with `--no-threads` and `--callback-loop`.

## Proof

- `Tests/Source/ProjectTests.cpp`: project roots from folders and `.meproj` paths, finding the
  executable's engine, an engine outside the project serving every `Engine/...` spelling (Raw and
  overlay lookups, enumeration, recorded spellings, writes), and no `Engine/` mount for a
  project's own engine.
- `Tests/Source/ProjectLibraryTests.cpp`: project names, template discovery and order, creating a
  project (what's copied and left behind, naming, refusing occupied folders), the recent list (order,
  reload, cap), and the engine's templates (all four listed, each a complete C#-only project whose
  shared files match Empty's).
- RunChecks' **Project Hub** step starts the editor in an empty folder, so it opens the Hub, and runs
  `Tests/Hub/HubFlows.edscript`: the Empty template is listed, a project leaves the recent list,
  NewGame is created from Empty, and the editor the Hub starts opens NewGame on its startup scene
  (and would return to the Hub). The step then checks the recent list names NewGame and its scripts built.
- RunChecks' **C#-only project** step copies the sample out of the repo beside a second copy. In
  the editor, `Tests/Samples/ScriptOnly/ScriptOnlyFlows.edscript` checks the startup scene opened,
  plays the script (the cube spins and bobs), and asks File > Open Project for the sibling. The
  step then checks the editor built the scripts into the copy, and the Player's capture of
  `Main.lvl` must match `Tests/Samples/ScriptOnly/Reference/Main.png` (byte-identical run to run).
  Last, it ships the copy with Build Game and the shipped Retail Player, run from outside the repo
  without a .NET install, must match the same reference.
- RunChecks' **Lean build** step builds the Lean Player and unit tests, runs the tests, and copies
  `Samples/StaticScene` to `.tmp/StaticScene` for each of four captures of `Main.lvl`: the Debug
  Player, then the Lean Player plain, with `--no-threads` and with `--callback-loop`. Each must
  match `Tests/Samples/StaticScene/Reference/Main.png` within the tool's default tolerance, and the
  logs must not report a thread started in the no-threads mode. The Lean Player has no shaderc, so
  the step first compiles the engine shaders whose binaries are missing or stale
  (`Tools/BuildShaders.sh --changed`). In a game checkout with the scriptless showcases `Look_PS1` and `Physics2D` and their
  references, the step also captures those with the Debug and the Lean Player.
- RunChecks' **OpenGL, no compute** step (ME-459, the browser build's renderer path on the desktop)
  captures `Samples/StaticScene` again with `--renderer gl` (Mesa's llvmpipe under `Headless.sh`)
  and a `"Compute": false` hardware profile enforced: the Debug Player first (it exports the GLSL
  shader binaries the Lean Player can't compile), then the Lean Player with `--no-threads`. Both must
  match the same reference as the Vulkan captures (measured: 0.02% of pixels past the tolerance,
  mean difference 0.16%), and each log must show OpenGL, the enforced profile, `Hardware caps:
  compute off` and no compute-dispatch error from `HardwareBudget` (`Docs/Hardware-Profiles.md`). In
  a game checkout with `Look_PS1`, `Physics2D` and `Lighting` and their references, the Debug Player
  captures those the same way.
- RunChecks' **Web cook, Lean Player** step (ME-466, the exit step of the WebAssembly epic's M0)
  cooks `Samples/StaticScene` for the web (`Havana --cook --platform web --pak`) and runs the Lean
  Player on that pak with `--renderer gl --hardware-profile Web --enforce-profile --no-threads
  --callback-loop`, GLSL twins standing in for the cook's ESSL binaries; the capture must match the
  same reference and `Tools/CheckWebCookReads.py` must find every read in the cook. In a game
  checkout with `Look_PS1` and its reference, that scene too; from an engine checkout the step
  says it skipped it (`Docs/Cooking.md`, "A web cook on the desktop").
- RunChecks' **Templates** step creates a project from every template with checks under
  `Tests/Templates/<Id>/` (`Havana --new-project`, outside the repo) and runs its
  `<Id>Flows.edscript` in the editor: the startup scene opens, and in Play held keys
  (`input-hold Keyboard/W`) move the player through the template's own scripts. It then ships the
  project with Build Game, and a frame of the Retail build, run from an empty folder without a .NET
  install, must match `Tests/Templates/<Id>/Reference/Main.png` with the scripts loaded.

## Not yet

- The editor carries the game module of the checkout it was built in: a C#-only project opened in
  MitchGame's Havana lists MitchGame's components too. Prebuilt binaries (SHIP-7) would ship an
  editor without one.
- No 2D Platformer template until sprites exist (LOOK-S2, ME-270). The templates have no options
  menu (PLAY-3) or starter kit of gameplay scripts (GAME-7) yet, and the Hub offers no C++ game
  template.
- The Hub shows no project thumbnails, and it can't move, rename or delete a project.
- A C#-only project needs the engine's sources: its script project references
  `Modules/ScriptCore/ScriptCore.csproj`. A prebuilt engine would ship `ScriptCore.dll` to
  reference instead.
- Written portably (SDL's base path, `std::filesystem`), verified on Linux only.

## Related Docs

- `Docs/VFS.md`: the mount table, including the `Engine/` folder mount.
- `Docs/Scripting-DotNet.md`: script builds and the assembly directory.
- `Docs/Building.md`, `Docs/Cooking.md`: shipping a project.
- `Docs/Development-Environment.md`: building the editor and the Player.

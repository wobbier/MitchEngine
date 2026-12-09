# Architecture

MitchEngine is a C++20 game engine organized as a small set of static-library modules around an ECS runtime. A singleton `Engine` owns the window, renderer, job system, and `World`; games subclass `Game` and are wired in with the `ME_APPLICATION_MAIN` macro. This doc covers the module layout, the engine lifecycle (init → frame loop → shutdown), the split between engine-owned and scene-loaded cores, and the compile-time feature-flag system that gates everything else.

> Verified against engine commit 7e869c6e, 2026-10-09; engine-owned cores and physics against 8fdd99b1, 2026-10-09; animation against 07617c5f, 2026-10-09; audio against afce7083, 2026-10-09; scripting against 6a4b006f, 2026-10-09; navigation against 8d6769a5, 2026-10-10; `--frame-time` and screenshot regression against 8ef02b56, 2026-10-10; `Engine::Collisions` against d6a8e92a plus the per-entity callbacks change, 2026-10-16; resident terrain and render ordering against `73fbac9d` plus the resident terrain change, 2026-10-18; hardware budgets in the frame loop against 3f04199c plus the hardware profiles change, 2026-10-22; temporal volumetric fog under `--frame-time` against 94407e9d plus the concert lighting change, 2026-10-29; render texture scheduling and screenshot regions against 89e036be plus the render texture change, 2026-10-29; frame pacing and the render thread in the frame loop against f59c620d, 2026-11-30; platform flags and branches against 8f619e23 plus WEB-15, 2026-12-09.

## Overview

The engine proper lives in `Source/` and links against two foundational modules: **Dementia** (`Modules/Dementia/` — utilities: feature flags, logging, job systems, events, resource cache, file/path) and **Moonlight** (`Modules/Moonlight/` — the BGFX renderer). The **Havana** editor (`Modules/Havana/`) wraps the engine in an editor application; **ScriptCore** (`Modules/ScriptCore/`) is the C# half of the scripting system; **ImGUI** (`Modules/ImGUI/`) and **Tool** (`Modules/Tool/`) support editor/tool builds. Third-party code lives in `ThirdParty/`; prebuilt tool binaries (e.g. `shaderc`) in `Tools/`.

Everything runs on one main thread except explicitly parallelized work dispatched through `Jobs::JobSystem` (see `Docs/Jobs-and-Events.md`). The loop runs a **fixed-timestep simulation** (`FixedUpdate`, 60 Hz by default) inside a variable-rate frame (`Update`/`LateUpdate`/render), with time scale, pause and single-step support.

## Units

One world unit is one metre throughout transforms, rendering, camera clipping, lighting, particles, physics, navigation, audio and animation. Speeds use metres per second and accelerations metres per second squared; mass is kilograms, time is seconds, component angles are degrees, and transform scale is dimensionless. Screen coordinates and UI sizes remain pixels. Model imports convert declared source units to metres by default; files without units are assumed to be authored in metres (see [Resources and Assets](Resources-and-Assets.md)).

## Key Files

| Path | Role |
|------|------|
| `Source/Engine/Engine.h` / `Source/Engine/Engine.cpp` | The `Engine` singleton: init, frame loop, scene loading, subsystem ownership |
| `Source/Game.h` | Abstract `Game` interface + `ME_APPLICATION_MAIN` entry-point macros (UWP and desktop variants) |
| `Source/Engine/World.h` / `Source/Engine/World.cpp` | ECS world — entities, cores, `Simulate()` (details in `Docs/ECS.md`) |
| `Source/Engine/Clock.h` | Frame clock (float seconds; `Update()` computes delta) |
| `Modules/Dementia/Source/Dementia.h` | Feature-flag definitions (`USING`, `IN_USE`, `USE_IF`) |
| `Source/Config/EngineConfig.h` | Project config (`Assets\Config\Engine.cfg`) plus per-user window placement and open scene (`.tmp/Engine.user.cfg`) |
| `Source/Engine/Input.h` | Input state (two instances in editor builds — game + editor) |

## How It Works

### Module dependency graph

```mermaid
flowchart TD
    subgraph ThirdParty
        BGFX[bgfx / bimg / bx]
        SDL2[SDL2]
        Box[Box3D / Box2D]
        FMOD[FMOD]
        RML[RmlUi / FreeType]
        Assimp[Assimp]
    end
    Dementia["Dementia<br/>(flags, jobs, events, resources, log)"]
    Moonlight["Moonlight<br/>(BGFX renderer)"]
    EngineSrc["MitchEngine (Source/)<br/>(ECS, cores, components, scripting C++)"]
    ImGuiMod["ImGUI module"]
    Havana["Havana (editor)"]
    ScriptCore["ScriptCore (C#)"]
    GameProj["Game project<br/>(e.g. Drumsmith)"]

    Moonlight --> Dementia
    Moonlight --> BGFX
    EngineSrc --> Dementia
    EngineSrc --> Moonlight
    EngineSrc --> SDL2
    EngineSrc --> Box
    EngineSrc -.optional.-> FMOD
    EngineSrc --> RML
    EngineSrc -.optional.-> Assimp
    Havana --> EngineSrc
    Havana --> ImGuiMod
    EngineSrc -.ME_SCRIPTING.-> ScriptCore
    GameProj --> EngineSrc
    GameProj -.editor builds.-> Havana
```

The dotted edges are compile-time optional — each is gated by a feature flag that the build system only defines when the corresponding `ThirdParty/` directory exists (see `Docs/Build-System.md`).

### Application bootstrap

Games implement the pure-virtual `Game` interface (`Source/Game.h`): `OnInitialize`, `OnStart`, `OnUpdate(const UpdateContext&)`, `OnEnd`, `PreRender`, `PostRender`. `ME_APPLICATION_MAIN(className)` generates `main()`, makes the game on the heap and hands it to `AppHost::Run` (`Source/Engine/AppHost.h`, WEB-13), which calls `GetEngine().Init` then `GetEngine().Run()` and destroys the game once the run is over (`Game` has a virtual destructor for that). There are **two variants** of the macro: the UWP one wraps everything in `WinMain` + `SDL_WinRTRunApp` + `Windows::Foundation::Initialize`; the desktop one is a plain `main`. The Havana editor is itself a `Game` subclass (`EditorApp`); its own `main` (`Modules/Havana/Source/main.cpp`) calls `Init` and `Run` directly.

**A host-driven loop (WEB-13).** Nothing the run needs lives on `main`'s stack, so a host that calls frames from its own callback (a browser's frame callback) can let `main` return while the game runs on. `AppHost::Start` inits the engine, turns on `Engine::SetHostPacesFrames` and calls `Engine::BeginRun`; the host then calls `AppHost::Frame` once per frame (one `Engine::Tick`) until it returns false, when `Engine::EndRun` has run and the game is destroyed (`AppHost::GetExitCode` has the exit code). With the host pacing, `Tick` never sleeps: no `FramePacer::Wait` and no frame-rate limiter (`Engine::LimitFrameRate`); the pacer still plans and reports its delay. Native builds run the engine's own loop unless given `--callback-loop`, which runs them the host-driven way with a plain loop standing in for the host, `Start` having returned before the first `Frame`.

### `Engine::Init` sequence

1. `CLog` set up — log file `Engine.txt`, verbosity `Info`.
2. **Editor-only config bootstrap quirk**: if running from the engine directory, `Assets\Config\Engine.cfg` is copied into the game project's config path if missing (directory creation is Win64-only).
3. `EngineConfig` loads window title/size/position from `Assets\Config\Engine.cfg` (note the hardcoded backslash-relative path handed to `Path`).
4. `SDLWindow` is created on **all** platforms — including UWP (the old dedicated `UWPWindow` is gone). The window gets a `ResizeFunc` lambda that forwards resizes to the renderer, config, and a `WindowResizedEvent` (`RmlUiCore` follows the main camera's output size each update).
5. `BGFXRenderer::Create` — on Linux the SDL display pointer and window type (X11/Wayland) are passed through.
6. ImGui SDL2 backend init, chosen per platform: D3D (Win64), Metal (macOS), Vulkan (Linux).
7. `World` is created, then the **engine-owned cores** are `new`ed: `CameraCore`, `SceneCore`, `RenderCore`, `ParticleCore`, `TerrainCore`, `PhysicsCore`, `Physics2DCore`, `AnimationCore`, `NavigationCore`, `AudioCore`, `RmlUiCore`, and in scripting builds `ScriptCore` (held as raw public members `Cameras`, `SceneNodes`, `ModelRenderer`, `Particles`, `Terrains`, `Physics`, `Physics2D`, `Animation`, `Navigation`, `AudioThread`, `RmlUi`, `Scripts`). .NET starts on a worker thread at the top of `Engine::Init` (`ScriptEngine::StartInitAsync`, which also rebuilds stale scripts in tools builds), overlapping window and renderer creation; constructing `ScriptCore` waits for it (`ScriptEngine::Init`, `Docs/Scripting-DotNet.md`). Next to the physics cores the engine also creates `Collisions`, a `CollisionRouter` (not a core) that turns `CollisionEvent`s into per-entity C++ callbacks (`Docs/Physics.md`).
8. A gizmo-draw callback is registered on the renderer that iterates every core's `OnDrawGuizmo`.
9. `Engine::InitGame` adds those cores to the world via `World::AddCore<T>` and calls `Game::OnInitialize()`.
10. `ResizeFunc` is fired once manually, and `SystemRegistry` registers `Engine`, the renderer, and the `Jobs::JobSystem` so they are reachable through `UpdateContext`.

### Engine-owned vs scene-loaded cores

This is a load-bearing architectural split:

- **Engine-owned cores** (`CameraCore`, `SceneCore`, `RenderCore`, `ParticleCore`, `TerrainCore`, `PhysicsCore`, `Physics2DCore`, `AnimationCore`, `NavigationCore`, `AudioCore`, `RmlUiCore`, `ScriptCore`) are created in `Engine::Init`, held as raw pointers on `Engine`, and updated **explicitly by name** in the frame loop. The two physics cores step inside the fixed-step loop and write interpolated poses right after it (`Docs/Physics.md`). `AnimationCore` runs after gameplay, then `AudioCore` (so sources on animated bones are heard where they're drawn), before render preparation (`Docs/Animation.md`, `Docs/Audio.md`). `NavigationCore` runs after gameplay and before animation, so agents move with this frame's destinations (`Docs/Navigation.md`). `ScriptCore` runs `OnFixedUpdate` in each fixed step before physics steps, `OnUpdate` right after the scene-loaded cores and `OnLateUpdate` right after their `LateUpdate` (`Docs/Scripting-DotNet.md`).
- **Scene-loaded cores** (`SelfDestructor` and any game-defined cores) are *not* created by the engine. They are instantiated by name from the `"Cores"` array of a `.lvl` scene file (see `Docs/Serialization-and-Scenes.md`) and live in `World::m_loadedCores`, updated via `World::FixedUpdateLoadedCores` / `UpdateLoadedCores` / `LateUpdateLoadedCores`.

**Where game code runs.** The order of the engine's own stages is fixed, because each one feeds the next. Game code picks its stage:

| Stage | Game cores | Scripts | Runs after | Use it for |
|-------|-----------|---------|------------|------------|
| Fixed step | `FixedUpdate` | `OnFixedUpdate` | the previous step | forces, deterministic gameplay (before physics steps) |
| Update | `Update` | `OnUpdate` | physics interpolation | gameplay, input, setting animation parameters and nav destinations |
| Late update | `LateUpdate` | `OnLateUpdate` | navigation and animation | follow cameras, IK targets, props on bones, anything that reads this frame's poses |

Everything moved by the late update still makes this frame: audio, particles and render preparation run after it. Within a stage, cores run by `Priority` and then name, unless `RunsAfter` / `RunsBefore` constraints say otherwise (`Docs/ECS.md`). Scripts run by `[ExecutionOrder]` and then start order (`Docs/Scripting-DotNet.md`).

Consequences: core update order is partly hardcoded (engine cores) and partly priority-ordered (loaded cores, `BaseCore::GetPriority`). A scene that still lists an engine-owned core in `"Cores"` (old scenes name `PhysicsCore` or `ScriptCore`) gets the existing instance back from `World::AddCoreByName`.

### The frame loop (`Engine::Run`)

`Engine::Run` is three calls (WEB-12): `BeginRun` (hot-reload watching in tools builds, `Game::OnStart`, the `--scene` or boot scene and splash, `--server` / `--connect`, heatmaps, the control channel, killcam settings, the clock reset and `QuitSignals::Install`), then `Tick` until it returns false, then `EndRun` (the net report, automation shutdown, the window mode and user state, `--record-deps`, unsaved player settings, waiting for save-game writes, `Engine::Shutdown`). `Tick` is one frame, the diagram below; it returns false where the loop used to break: the window closed and `Game::OnQuitRequested` agreed, automation finished, or the network launch ended the run (each after `StopGame`, the game's `OnEnd`). Every per-frame value is a local of `Tick` or an `Engine` member, so a host can call the three parts itself (`Source/Engine/AppHost.h`).

```mermaid
flowchart TD
    A0["FramePacer::Wait(): start just in time for the GPU"] --> A
    A["GameWindow->ParseMessageQueue()"] --> B{"ShouldClose() and Game::OnQuitRequested()?"}
    B -- yes --> Z["StopGame, Tick returns false, EndRun"]
    B -- no --> C["EventManager::FirePendingEvents()"]
    C --> C2["PollAssetChanges + ScriptEngine::PollReload (tools builds: hot reload), additive scenes that finished loading join the world"]
    C2 --> D["Clock: clamp delta to 250 ms, apply pause / time scale"]
    D --> E["Input::Update (+ EditorInput in editor)"]
    E --> F["ImGui NewFrame + Renderer::BeginFrame"]
    F --> G["World::Simulate() sync point"]
    G --> T["Terrains->Update(): resident data publication and transform validation"]
    T --> H["Fixed steps: FixedUpdateLoadedCores + Scripts->FixedUpdate + Game::OnFixedUpdate + physics step + Simulate, repeated while the accumulator holds a step"]
    H --> I["World::UpdateLoadedCores() + Scripts->Update() + Simulate"]
    I --> J["SceneNodes->Update()"]
    J --> K["Game::OnUpdate() + Simulate"]
    K --> N2["Navigation->Update(): bakes swap in, crowds step, agents move"]
    N2 --> L2["Animation->Update(): state machines, parallel pose sampling, Transform writes"]
    L2 --> LU["Late update: LateUpdateLoadedCores + Scripts->LateUpdate + Simulate"]
    LU --> L["AudioThread->Update(): listener, sources, buses, FMOD update"]
    L --> L3["Particles->Update()"]
    L3 --> N["UI->OnResize + UI->Update()"]
    N --> R["ResourceCache load finalization + pending model expansion"]
    R --> O["Engine late update: Cameras, SceneNodes, Audio, Renderer, UI"]
    O --> M["Terrains->Update + ModelRenderer->Update(): current camera culling, mesh jobs and skin palettes"]
    M --> P["Render: Game::PreRender, UI->Render, Renderer::Render, UI->PostRender, Game::PostRender"]
    P --> P2["DebugDraw::EndFrame, FrameStats::EndFrame"]
    P2 --> Q["Automation hooks, Input::PostUpdate, ResourceCache::Dump, frame-rate limiter"]
    Q --> A0
```

Timing details worth knowing:

- **Where the frame goes after `Renderer::Render`**: in game builds bgfx's backend runs on a render thread, so `bgfx::frame()` hands the frame over and the loop starts the next one while it is issued and presented (`Docs/Rendering-Pipeline.md`, Threads, frame latency and pacing). The editor, macOS and `--no-render-thread` runs issue it inside `bgfx::frame()`.
- **Frame pacing**: `FramePacer::Wait` sleeps at the very top of the frame, before the window's messages and input are read, when the GPU or the display is the limit; `FramePacer::Update` plans that sleep right after `Renderer::Render` from the renderer's statistics. The sleep is inside the frame's measured time. `Graphics.LowLatency` (`Docs/Player-Settings.md`) and `--frame-pacing off|handoff|full` choose its mode.
- **Delta**: the clock delta is clamped to `m_maxFrameDelta` (250 ms) so hitches don't produce a burst of catch-up steps. While paused the scaled delta is 0, except after `Engine::StepFrame`, which advances exactly one fixed step.
- **Fixed steps**: the accumulator gains the scaled delta and runs up to 8 steps of `Engine::GetFixedTimeStep()` (default 1/60 s); a larger backlog is dropped. `UpdateContext::GetInterpolationAlpha()` reports progress toward the next step for smoothing. Inside `FixedUpdate`, `GetDeltaTime()` returns the fixed delta.
- **Settings**: `FixedTimeStep` and `MaxFrameRate` in `Engine.cfg`, overridable with `--fixed-step` / `--max-fps`. `Engine::SetTimeScale`, `SetPaused`, `StepFrame` and `SetMaxFrameRate` are available at runtime.
- `TerrainCore` publishes resident terrain before physics synchronization and again before render preparation. Required terrain failures hold 3D physics stepping; other gameplay updates continue. Render commands are built after resource finalization and the cameras' late updates (`Docs/Terrain.md`).
- **Renderer start-up settings**: `RenderThread` (bool) and `MaxFrameLatency` (1 to 3, default 2) in `Engine.cfg`, overridable with `--render-thread` / `--no-render-thread` and `--max-frame-latency N`. Both are fixed for the run.
- `CameraCore` (`Cameras`) has **no early update** — its `Update` runs in the late-update block, after game logic.
- In non-editor builds, `EditorCamera.OutputSize` is refreshed from the window each frame inside the render block — the member named "EditorCamera" is used as the backbuffer camera descriptor in game builds too.
- **Shutdown of scripting**: `ScriptEngine::Shutdown` closes the .NET host in `Engine::Shutdown`, before static destructors run.
- Command-line automation (`--frames`, `--screenshot`, `--perf-report`, `--trace`, `--scene`, `--no-ui`, `--width`/`--height`) is handled by `Source/Engine/AutomationRunner.cpp`. `--frame-log X.csv` writes a line per measured frame: frame, GPU and backend milliseconds, draw calls, triangles, the pacer's columns (`Docs/Rendering-Pipeline.md`), and each bgfx view's CPU/GPU time (it turns `FrameStats::DetailedGpuTimings` on). Use it with `--trace` to find which frames of a run are slow and whether the GPU, the submit or neither grew. `--trace` starts at frame `--warmup`. `--frame-time S` makes every frame advance exactly S seconds of game time, whatever the frame really took, so a capture after N frames is repeatable. Two more things keep it repeatable:
  - **Time is held still** from the screenshot request until the renderer delivers it (`AutomationRunner::IsCaptureFrozen`), so GPU latency can't shift the captured frame.
  - **Background loads finish in request order** in deterministic runs (`ResourceCache::WaitForAsyncLoads`), so GPU objects and their handles come out the same every run.
  
  Scenes are then exact run to run on lavapipe, except that the volumetric fog showcase can differ by a few levels in rare runs (well inside the regression's tolerance). Temporal volumetric fog accumulates over a per-camera frame counter, not wall time, so a capture after N frames holds the same converged history every run; render texture cameras schedule their `UpdateInterval` in frames for the same reason. `Tools/ScreenshotRegression.py` builds on it: it captures scenes and compares them with reference PNGs (`--update` refreshes them). An optional `<scene>.regions.json` beside a reference gives regions of the frame (a screen showing a render texture) their own limit on changed pixels. `AutomationRunner::IsUnattendedRun()` (those flags, `--editor-exec` or `--transient`) suppresses writing the user's settings (`.tmp/Engine.user.cfg` window and scene state, editor preferences, ImGui layout) and makes audio silent (`--audio` overrides; `--no-audio` silences any run).
- **Quitting**: when the window asks to close, `Game::OnQuitRequested()` may veto (the editor does while there are unsaved changes or play mode is running). It then calls `IWindow::CancelClose()` and quits later with `Engine::Quit( true )`, which forces the close.
- **Frame statistics**: `ME_STAT_SCOPE( "Name" )` records named, nestable CPU scopes into `FrameStats` (`Modules/Dementia/Source/Profiling/FrameStats.h`). The engine scopes every phase above, and `World` scopes each scene-loaded core's update and fixed update. The renderer adds GPU, draw and memory statistics. The editor's stats overlay and Profiler window display them.
- **Hardware budgets**: right after `FrameStats::EndFrame`, `HardwareBudget::Update` measures the frame against the project's hardware profile (`Docs/Hardware-Profiles.md`). `HardwareBudget::Init` runs right after the renderer is created and applies the profile's feature caps when it's enforced. `--hardware-profile "Name"`, `--enforce-profile` and `--no-profile-enforcement` override the project's choice for one run, `--host-speed N` scales the measured frame times (NEXT-11); `--budget-hud` shows the budgets in game builds.

### Scene loading

`Engine` subscribes to `LoadSceneEvent` (and `WindowMovedEvent`) in its constructor. `Engine::LoadScene`:

1. `Cameras->Init()` — resets camera core state.
2. `CurrentScene->UnLoad()` + `delete CurrentScene` (raw pointer).
3. `World::Unload()` — destroys `DestroyOnLoad` entities/cores.
4. `SceneNodes->Init()`, then `new Scene(file)` + `Scene::Load(world)` (assert on failure unless it's a new empty scene).
5. `ScriptEngine::SetWorld` (scripting builds).
6. `GameWorld->AddCore<RmlUiCore>(*RmlUi)` — the UI core is **re-added after every scene load** (the unload removes it from the world's map).
7. `World::Simulate()`, then `SceneLoadedEvent` fires.
8. **Non-editor builds only**: a second `Simulate()` plus `World::Start()` — in the editor, Start happens when the user presses Play (see `Docs/Editor-Havana.md`).

`Engine::LoadSceneFromData( json, path )` runs the same sequence from already-parsed scene data (the scene's `FilePath` is set to `path`); the editor uses it to restore play-mode snapshots and autosaves.

### Shutdown

Window close → `StopGame()` (`Game::OnEnd()`) → loop break → `engineConfig.SaveUserState()` (skipped for automation runs) → `Engine::Shutdown`: the asset watcher stops, the World is stopped and destroyed (every component gets `OnDisable`/`OnDestroy`), audio and the .NET host shut down, the resource cache drops its references, and `BGFXRenderer::Destroy` releases the renderer's GPU objects and shuts bgfx down. Then the job workers are joined and the log is flushed. GPU objects released after that, from static caches or the game object as `main` returns, see `Moonlight::IsGpuAlive()` false and skip their bgfx calls (textures, meshes, framebuffers, programs). The `new`ed engine cores themselves are left to process exit.

### Feature flags (`Modules/Dementia/Source/Dementia.h`)

The current implementation is simple value macros — `IN_USE` = `1`, `NOT_IN_USE` = `0`, `USING(x)` = `(x)`, `USE_IF(x)` = `((x) ? 1 : 0)`. (Older docs describe a `(1 <flag> 1)` preprocessor-arithmetic trick; that scheme is gone.) The convention still stands: **always test with `#if USING( ME_FLAG )`**, never `#ifdef`, so composite `USE_IF` expressions keep working.

Flags are driven by `DEFINE_ME_*` preprocessor defines that Sharpmake sets per target (see `Docs/Build-System.md`):

| Flag | Meaning / derivation |
|------|----------------------|
| `ME_PLATFORM_WIN64` / `ME_PLATFORM_UWP` / `ME_PLATFORM_MACOS` / `ME_PLATFORM_LINUX` | Target platform |
| `ME_PLATFORM_WINDOWS` | `WIN64 \|\| UWP` |
| `ME_PLATFORM_WEB` | The browser build (WebAssembly through Emscripten, ME-435), from `DEFINE_ME_PLATFORM_WEB`. No configuration defines it yet, so every branch that hasn't named it stops at an `#error` |
| `ME_PLATFORM_POSIX` | `LINUX \|\| MACOS \|\| WEB`: a POSIX C library (unistd, pthreads, `clock_gettime`, `localtime_r`). Not signals, backtraces or `/proc`: code using those names its platforms |
| `ME_DEBUG` | From `_DEBUG` (not a `DEFINE_ME_*`) |
| `ME_RELEASE` / `ME_RETAIL` | Build config |
| `ME_PROFILE` | The Profile build (`DEFINE_ME_PROFILE`): Retail with profiling; `ME_RETAIL` is in use too |
| `ME_EDITOR` | Havana editor build |
| `ME_TOOLS` | Effectively always on when `DEFINE_ME_TOOLS` is defined (`USE_IF(EDITOR \|\| IN_USE)`), else only with editor |
| `ME_GAME_TOOLS` | `TOOLS && !EDITOR && !HEADLESS` — debug tooling in game builds |
| `ME_FMOD` | `DEFINE_ME_FMOD && !HEADLESS` |
| `ME_DOTNET` → `ME_SCRIPTING` | .NET scripting chain |
| `ME_THREADS` | Build capability, on unless the target lacks `HasThreads` (`DEFINE_ME_NO_THREADS`; no target today, `Docs/Build-System.md`). Off, `Jobs::IsNoThreads()` is always true (`Jobs/ThreadMode.h`), as on `ME_PLATFORM_WEB` |
| `ME_SOCKETS` / `ME_PROCESSES` | Build capabilities, on unless the target lacks `HasSockets` / `HasProcesses` (`DEFINE_ME_NO_SOCKETS` / `DEFINE_ME_NO_PROCESSES`; the Lean flavor, `Docs/Build-System.md`). `ME_SOCKETS` compiles the UDP transport (`Net/NetTransportFactory.h`); `ME_PROCESSES` lets `Utils/PlatformUtils` start child processes |
| `ME_RMLUI` | RmlUi game UI (`DEFINE_ME_RMLUI`, on for every platform; Ultralight and `ME_UI` were removed in UI-5) |
| `ME_OPTICK` | **Value-checked** (`#if DEFINE_ME_OPTICK`), unlike every other flag which is presence-checked — `DEFINE_ME_OPTICK` must be defined *to a value* |
| `ME_PROFILING` | `DEBUG \|\| RELEASE \|\| PROFILE` (not plain Retail) |
| `ME_IMGUI` | `(EDITOR \|\| TOOLS \|\| PROFILING) && !HEADLESS` |
| `ME_BASIC_PROFILER` | `IMGUI && PROFILING` |
| `ME_DEBUG_PANELS` | `IMGUI && !RETAIL`: the debug panels overlay (`Engine/DebugPanels.h`; F4 in game builds, View > Debug Panels in the editor). Not in the Profile build |
| `ME_HEADLESS` | No window/rendering: the dedicated Server build (`DEFINE_ME_HEADLESS`, `CommonTarget.Mode.Server`; NullWindow, bgfx Noop). Turns off `ME_IMGUI`, `ME_GAME_TOOLS` and `ME_FMOD` (see Networking.md) |
| `ME_ENABLE_RENDERDOC` | RenderDoc in-app API (`Moonlight/Source/Debug/RenderDocManager.h`): Windows when `DEFINE_ME_RENDERDOC`; Linux always outside Retail. Compiled in is not loaded: RenderDoc wraps every graphics call once it is in the process (a 2,500-draw Vulkan frame measured 8.8 ms hooked and 5.9 ms without), so it loads only when the run asks for it (`--renderdoc`, `--renderdoc-capture-frame N`, or `ME_RENDERDOC=1` / `ME_RENDERDOC_LIB` in the environment) or when launched from qrenderdoc; `--no-renderdoc` always keeps it out. F11 / Help > RenderDoc captures (F11 without it logs how to get it); `--renderdoc-capture-frame N` captures unattended; files go to `.tmp/Captures/RenderDoc/` |
| `ME_EDITOR_WIN64` / `ME_EDITOR_MACOS` | Editor + platform composites |

**Platform branches (WEB-15).** A platform `#if` chain names every platform it serves and ends in `#else` + `#error`, so a new platform (`ME_PLATFORM_WEB`) fails to compile where nobody decided what it does, instead of silently taking the branch written for Linux. No `!USING( ME_PLATFORM_* )` and no `#else` standing for one platform; a lone `#if USING( ME_PLATFORM_X ) ... #endif` (code that exists only there) is fine. `Tools/LintPlatformBranches.py` enforces it for the files in its `FILES` list (so far Dementia's `Path.cpp`, `Core/CrashHandler.cpp`, `Core/StackTrace.cpp`, `Jobs/*.cpp`, `Profiling/ThreadName.cpp`, `Profiling/ThreadCpuTime.h` and `Utils/PlatformUtils.cpp`; Moonlight's `Renderer.cpp`; and the engine's `Engine/Engine.cpp`, `Engine/ControlChannel.cpp`, `Engine/QuitSignals.cpp`, `Net/NetTransportFactory.cpp`, `Net/UdpTransport.cpp` and `Window/SDLWindow.cpp`, WEB-16 and WEB-18); `Tools/RunChecks.sh` and the Linux workflow's Unit tests job run it. Add a file to the list once its branches are explicit.

## Caveats & Fragility

- **Partial teardown.** `Engine::Shutdown` destroys the World, the jobs and the renderer (`BGFXRenderer::Destroy` shuts bgfx down), but leaves the window and the engine cores to process exit. `Engine::IsRunning()` is hardcoded to return `true`.
- **Two core-update paths.** Engine-owned cores are updated by explicit member calls in a hardcoded order; scene-loaded cores through `UpdateLoadedCores` in priority order. Adding an engine-level core means editing the frame loop by hand.
- **`RmlUiCore` is re-added on every scene load** in `Engine::LoadScene`; if you add another engine-owned core that must survive scene loads, it needs the same treatment (or `DestroyOnLoad = false`).
- **Non-editor scene load runs `Simulate()` twice** (once unconditionally, once in the non-editor block) — harmless today but easy to trip over when reasoning about `OnEntityAdded` timing.
- **The main camera is per world** (ME-297: `SingletonCamera`, read with `Camera::GetMain( world )`; `Engine::GetMainCamera` for the game world). It's consulted by the resize path and UI sizing every frame; a world without a main camera skips UI resize silently.
- **Window/UI resize flows through a lambda captured in `Engine::Init`** (`ResizeFunc`) — it fires a `WindowResizedEvent` *and* directly pokes the renderer, UI, and config; resize behavior is split between that lambda and event receivers.
- **`Assets\Config\Engine.cfg`** path is written with backslashes and relies on `Path` normalization; the editor-only first-run copy creates directories on Win64 only.

## Related Docs

- `Docs/ECS.md` — what `World::Simulate` actually does; core/component machinery
- `Docs/Jobs-and-Events.md` — `Jobs::JobSystem`, `EventManager`, threading rules
- `Docs/Rendering-Pipeline.md` — what happens inside `NewRenderer->Render`
- `Docs/Serialization-and-Scenes.md` — `.lvl` files, the `"Cores"` array, prefabs
- `Docs/Build-System.md` — how `DEFINE_ME_*` flags get set per target
- `Docs/State-of-the-Engine.md` — assessment and improvement priorities

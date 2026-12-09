# Platform, Window, Input, Config

The OS boundary: an `IWindow` abstraction implemented by `SDLWindow` (SDL2, on **every** platform including UWP), input as polled SDL state plus window-fired events, and a small JSON config system that persists window geometry and editor state. This is where per-platform branches concentrate.

> Verified against engine commit 047f57b8, 2026-07-10; user state saved while running against 8f619e23 plus WEB-14, 2026-12-09; input devices, controller events and SDL subsystem init against e0ca1f26, 2026-10-09 (actions and gamepads: `Docs/Input.md`).

## Overview

The window owns the message pump (`ParseMessageQueue`, first thing each frame — `Docs/Architecture.md`), translates SDL events into engine events, and reports resizes through a callback lambda installed by `Engine::Init`. Input is two-layered: `SDLWindow` *fires* `KeyPressEvent`/`MouseScrollEvent`, and `Input` instances *receive* them (as `EventReceiver`s) while also polling SDL keyboard/mouse state directly.

## Key Files

| Path | Role |
|------|------|
| `Source/Window/IWindow.h` | The window interface (size/position, fullscreen/maximize, exit, native ptr) |
| `Source/Window/SDLWindow.cpp` / `Source/Window/SDLWindow.h` | The implementation used everywhere; SDL event pump; native-handle extraction |
| `Source/Engine/Input.h` / `Source/Engine/Input.cpp` | Key/mouse state, `KeyState`, `KeyPressEvent`/`MouseScrollEvent` definitions; the per-frame device snapshot, actions and the gamepad API (`Docs/Input.md`) |
| `Source/Input/Gamepads.h` | SDL game controllers in four slots (hotplug, rumble) |
| `Source/Events/PlatformEvents.h` | `WindowResizedEvent`, `WindowMovedEvent` |
| `Modules/Dementia/Source/Config.h` | `ConfigFile` base: JSON `Root`, `GetValue`/`SetValue`, `OnSave`/`OnLoadConfig` |
| `Source/Config/EngineConfig.h` / `Source/Config/EngineConfig.cpp` | Window size/position/title + free-form values (`"Title"`, `"CurrentScene"`) |
| `Modules/Dementia/Source/Path.h`, `Modules/Dementia/Source/File.h` | Path normalization + file IO used by everything above |

## How It Works

### Window and the event pump

```mermaid
flowchart LR
    SDL["SDL_PollEvent loop<br/>(SDLWindow::ParseMessageQueue)"] --> Q["SDL_QUIT → CloseRequested<br/>(→ Engine::Run breaks, StopGame)"]
    SDL --> K["SDL_KEYDOWN/KEYUP →<br/>KeyPressEvent(scancode, Pressed/Held/Released).Fire()"]
    SDL --> W["SDL_MOUSEWHEEL → MouseScrollEvent.Fire()"]
    SDL --> G["SDL_CONTROLLERDEVICEADDED/REMOVED →<br/>Gamepads slots, GamepadConnectionEvent"]
    SDL --> WE["SDL_WINDOWEVENT → HandleWindowEvent"]
    WE --> RS["RESIZED/SIZE_CHANGED → ResizeCB(GetSize())"]
    WE --> MV["MOVED → WindowMovedEvent → Engine saves config position"]
    K --> I["Input instances (EventReceivers):<br/>game input + editor input"]
    W --> I
    RS --> R["Engine's ResizeFunc lambda:<br/>renderer, UI, config, WindowResizedEvent"]
```

- Key repeat maps to `KeyState::Held`; first press is `Pressed`; key-up is `Released`. Key codes are **SDL scancodes** (physical layout, not layout-mapped keysyms).
- On Linux the window extracts X11 vs Wayland handles via `SDL_SYSWM` and hands bgfx the display pointer + window type (`RendererCreationSettings` — `Docs/Rendering-Pipeline.md`).
- Window events fire **synchronously inside `ParseMessageQueue`**, i.e. before this frame's `Input::Update` and everything else.
- `Engine::Quit()` = `GameWindow->Exit()` → close request → normal shutdown path.
- `SDL_Init` starts every subsystem except the joystick, game-controller, haptic and sensor ones. Probing HID devices took about half a second, so those start after the first frame (`IWindow::InitDeferredSubsystems`, called once by `Engine::Run`); pads already plugged in then arrive as `SDL_CONTROLLERDEVICEADDED`, like hotplugged ones. Unattended runs (`AutomationRunner::IsUnattendedRun`) never start them, so automated runs never probe the machine's HID devices.
- **Window modes** (`WindowMode` in `Window/IWindow.h`): `Windowed`, `Borderless` (fullscreen at the desktop resolution) and `Fullscreen` (exclusive, at the display mode closest to a requested resolution), set with `IWindow::SetWindowMode` and read with `GetWindowMode` / `IsFullscreen`. `GetDisplayCount`, `GetDisplay` and `MoveToDisplay` pick the monitor, and `GetResolutions` lists a display's fullscreen sizes. Game builds apply the player's saved mode at startup (`Mode`, `FullscreenWidth`/`Height` and `Display` under `"Window"` in the per-user config); `--window-mode windowed|borderless|fullscreen` overrides it for one run without saving it; **Alt+Enter** toggles windowed and fullscreen; the mode and display are saved at exit. The saved `Width`/`Height` stay the windowed size, so leaving fullscreen restores it. Automated runs stay windowed unless given `--window-mode`. VSync is `BGFXRenderer::SetVSyncEnabled` and the frame cap `Engine::SetMaxFrameRate` (`--max-fps`).

### Input

`Input` is a plain class, not a singleton — the engine owns one for the game (`Engine::GetInput()`) and, in editor builds, a second for the editor (`GetEditorInput()`); **both receive the same fired events**, and each polls SDL state in its `Update()` (`SDL_GetKeyboardState`, `SDL_GetMouseState`, global mouse position for ImGui multi-viewport).

API surface: `IsKeyDown` / `WasKeyPressed` / `WasKeyReleased` (`KeyState` tracked per scancode), mouse buttons/position/scroll, gamepads and named actions (`GetAction`; see `Docs/Input.md`), and the flow-control trio `Pause()` / `Resume()` / `Stop()` — which is how the editor implements play/pause: pausing *game* input while editor input keeps running (`Docs/Editor-Havana.md`). `Update()`/`PostUpdate()` bracket the frame (PostUpdate clears per-frame pressed/released edges).

### Config

`ConfigFile` (Dementia) wraps a JSON file: `Load` parses into `Root`, `GetValue(key)`/`SetValue` for ad-hoc strings, `Save` calls your `OnSave(json&)` override then writes. `EngineConfig` persists `WindowSize`, `WindowPosition`, `WindowTitle`; other consumers stash free-form keys in the same file — notably the editor's `"CurrentScene"` (`Docs/Editor-Havana.md`) and the window `"Title"`.

Lifecycle: loaded in `Engine::Init` from the project's `Assets\Config\Engine.cfg`, then `LoadUserState` layers the per-user `.tmp/Engine.user.cfg` over it (the `"Window"` placement and `"CurrentScene"`). Only that user file is written: whenever the editor saves a scene and at clean exit (`SaveUserState`), and while the game runs once a change has settled (WEB-14: `Engine::SaveUserStateWhenSettled` checks twice a second and `EngineConfig::SaveUserStateIfSettled` writes when the state differs from what was loaded or last saved and held still since the previous check, so a resized window writes once and a killed process or closed browser tab keeps it; game builds compare the window's current mode and display, as the exit does unless `--window-mode` set them). Never in unattended runs, so running the editor or the game leaves `Engine.cfg` untouched. Project values are written on purpose with `SaveProjectValues` (Project Settings > Time). Window position updates flow in live via `WindowMovedEvent`. Editor builds bootstrap a game-local copy of the engine's default config on first run (directory creation Win64-only — `Docs/Architecture.md`).

## Caveats & Fragility

- **A crash loses config changes** — save happens only on clean exit; there's no periodic flush.
- **Scancode-based keys**: bindings are physical positions; non-QWERTY layouts get positional (usually desirable for games, surprising for text-like input). There's no text-input path besides ImGui's.
- **Both Input instances see everything** — gating is by `Pause`/`Stop` state per instance, not by routing; new tooling must remember to check the right instance (game vs editor) or keys will double-trigger.
- **Event-vs-poll duality**: key *events* fire during the pump; polled state updates later in `Input::Update`. Code mixing `Listen<KeyPressEvent>` with `IsKeyDown` in the same frame can see them disagree for one frame.
- **No high-DPI handling** — sizes are raw pixels; scale factors aren't queried anywhere.
- **Fullscreen needs a window manager on X11.** SDL asks the window manager to make the window fullscreen; a bare X server (the headless Xvfb used by automation) has none, so there the mode is requested but the window keeps its size (exclusive fullscreen times out and reverts).
- **UWP runs through `SDLWindow`** + `SDL_WinRTRunApp` (`Docs/Architecture.md`); the old dedicated `UWPWindow` was removed.
- **`GetKeyCodeName` does an uncached lookup** (in-code TODO "Cache this :/") — fine for tooling, don't call per-frame per-key.
- Resize behavior is split between the `ResizeFunc` lambda (renderer/UI/config pokes) and `WindowResizedEvent` receivers — two mechanisms for one concern; check both when debugging resize issues.

## Related Docs

- `Docs/Architecture.md` — where the pump, input updates, and config save sit in the lifecycle
- `Docs/Input.md` — actions, contexts, rebinding and gamepads
- `Docs/Jobs-and-Events.md` — the event system these window/input events ride on
- `Docs/Editor-Havana.md` — dual-input play/pause mechanics
- `Docs/Build-System.md` — per-platform SDL/bgfx wiring

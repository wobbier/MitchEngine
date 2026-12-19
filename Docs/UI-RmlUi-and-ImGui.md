# UI: RmlUi and ImGui

Two UI systems coexist. **RmlUi** renders the game's HTML/CSS UI (`UIDocument` components shown by `RmlUiCore`) into a texture the renderer composites over the main camera, in the editor's game view as well as in shipped builds. **ImGui** renders editor chrome, debug tools and profiling overlays. Ultralight, the previous HTML UI, was removed in UI-5: its SDK, `UICore`, `BasicUIView`, the JS bridge and the GTK dependency stack are gone (see "Migrating Ultralight pages" below).

> Verified against the UI-5 engine commit, 2026-10-25; text warm-up against fae5746c plus that change, 2026-11-30; debug panels against 8676cdcc plus that change, 2026-12-01; in-world surfaces (`UISurface`) against 56867181 plus that change, 2026-12-02; focus scopes (`nav-scope`) against 9c8af106 plus that change, 2026-12-12.

## Overview

- `ThirdParty/RmlUi` + `ThirdParty/freetype` build from source on every platform behind `ME_RMLUI` (`DEFINE_ME_RMLUI`, always on; `Docs/Build-System.md`).
- `RmlUiCore` is engine-owned (`Engine::RmlUi`), joins every world and is re-added after each scene load (`Docs/Architecture.md`). It runs one `Rml::Context` per world for the screen, plus one for each in-world surface whose page is shown (below).
- A `UIDocument` component names an `.rml` file, with `Visible` and `SortOrder` (applied as the document's `z-index`). Documents load lazily once the main camera has an output size.
- Files resolve through the VFS (game root over engine root, paks included). Time is fed simulated, so `--frame-time` captures are deterministic.
- ImGui is gated by `ME_IMGUI` (editor, tools or profiling builds). It lives in `Modules/ImGUI/`, with the render backend in Moonlight's `ImGuiRenderer`. `ImGuiRenderer.cpp` and the viewport hooks (`Source/Window/PlatformWindowHooks.cpp`) compile to nothing without `ME_IMGUI`, and a target without `CommonTarget.HasImGui` (the Lean build) does not link the ImGui library at all (`Docs/Build-System.md`).

## Key Files

| Path | Role |
|------|------|
| `Source/Cores/UI/RmlUiCore.h` / `.cpp` | Context, document lifecycle, input, hot reload, inline actions, script view models, text scale and language |
| `Source/Components/UI/UIDocument.h` / `.cpp` | The component: document path, visibility, sort order |
| `Source/Components/UI/UISurface.h` / `.cpp` | Shows the entity's document on its mesh: resolution, face, dp ratio, clear colour, input, material slots; the ray-to-pixel mapping |
| `Source/UI/Rml/RmlRenderInterface.*` | RmlUi on bgfx: compiled geometry, premultiplied alpha, scissor, transforms, stencil clip masks |
| `Source/UI/Rml/RmlInterfaces.*` | System (time, cursor, string table) and VFS file interfaces |
| `Source/UI/Rml/RmlInput.*` | Engine key codes to RmlUi key identifiers and characters |
| `Source/UI/Rml/RmlNavigation.*` | Focus scopes (`nav-scope`): linear Up/Down navigation, landing, the settle step; adjust mode (`nav-adjust`) |
| `Source/UI/Rml/RmlTextWarmup.h` | Builds the documents' glyph textures at load, not when text first shows (`RmlUiCore::WarmText`) |
| `Source/UI/Rml/RmlScriptModels.h` | The script view models' store: values, lists for `data-for`, queued data events with their arguments, binding into the context (`RmlUiCore::Model*` forward to it) |
| `Source/Scripting/Bindings/Systems/UIModel.bindings.cpp` + `Modules/ScriptCore/Source/Core/UI.cs` | `UI.Model(...)`, the C# view-model API |
| `Modules/Havana/Source/Editor/UIAutomation.cpp` | The `ui-click`, `ui-assert-text`, `ui-assert-focused`, `input-press`, `ui-set-text-scale`, `ui-set-language` edscript commands |
| `Assets/Shaders/UI/Rml.*` | Document shaders; `Assets/Shaders/UI.*` is the composite |

## How It Works

### Documents and the frame

```mermaid
flowchart LR
    D["UIDocument<br/>(.rml + .rcss)"] -->|"RmlUiCore::Update:<br/>load, input, models"| C["Rml::Context"]
    C -->|"Context::Render"| R["RmlRenderInterface<br/>(RenderView::RmlUi, UI band)"]
    R --> T["offscreen RGBA8 target<br/>(premultiplied)"]
    T -->|"camera.RmlTexture"| P["BGFXRenderer UIComposite<br/>premultiplied-alpha over"]
    P --> Screen
```

- `RmlUiCore::Update` (in the engine's UI stage) sizes the context to its world's main camera's `OutputSize` (`Camera::GetMain`, ME-297), applies hot reloads, binds view models, loads/shows documents, feeds input, then renders into its offscreen target in `RenderView::RmlUi`. That view is the first of the UI band (`UIFirst`/`UICount` in `RenderViews.h`), before every camera, so the `UIComposite` pass samples this frame's UI.
- The UI's render target is **multisampled** (`RmlUiCore::SetAntialiasing`, 4 samples by default; the `Graphics.UIAntialiasing` player setting and **Game UI MSAA** in the RenderCore inspector). RmlUi draws boxes, borders and clip masks as hard-edged polygons, so without it anything under a `transform` (a 1° `rotate()`, a perspective tilt) stair-steps; axis-aligned UI looks the same either way, and text is bilinear-filtered regardless. The colour attachment resolves into a single-sample texture for the composite and the stencil attachment matches its sample count. `EnsureRenderTarget` steps down to what the backend's formats support (`GetActiveAntialiasing`). UI drawn straight into a target passed by someone else (`BeginFrame` without a framebuffer) gets that target's samples.
- `RmlRenderInterface` compiles geometry into static buffers once and re-submits it. Per draw it sets the transform, scissor and texture. `border-radius` clipping uses stencil clip masks (inverse masks fall back to no clip). Layers, filters and shader decorators (`linear-gradient`, `box-shadow`, `filter`) aren't implemented yet; the vertex-colour `horizontal-gradient`/`vertical-gradient` decorators and `font-effect` (glow, shadow, outline) work.
- `--no-ui` disables the composite. The editor's "Composite Game UI" render setting toggles it too.

### In-world surfaces (`UISurface`)

A `UIDocument` on an entity that also has a `UISurface` shows on that entity's mesh instead of over the screen: a laptop's screen, a menu on a monitor, a sign.

- **Its own context and target.** While the document is `Visible`, `RmlUiCore` gives the surface an `Rml::Context` of `Resolution` pixels (dp ratio: the player's text scale times `DpRatio`) and an RGBA8 + stencil target with the screen UI's multisampling. It renders in its own view, `RenderView::RmlSurfaceFirst` onwards: 7 views, so at most 7 surfaces show at once, and an eighth waits (logged once) until one hides. The target is cleared to `ClearColor` (opaque), so pages whose backdrop is see-through still read.
- **On the material.** The target is wrapped in a non-owning `Moonlight::Texture` (`Texture::CreateExternal`) and put in the mesh material's Diffuse and/or Emissive slots (`ShowOnDiffuse`, `ShowOnEmissive`) with `Material::CoverTexture`. A covered slot draws the page while the material keeps saving, and puts back, the texture it covers, so a scene saved while a page is up still names its own image. Where the backend's targets start at the bottom (OpenGL), the page is drawn flipped (`RmlRenderInterface::BeginFrame`'s `InFlipVertical`) so it reads the right way up.
- **Lifetime.** Hiding the document closes it, uncovers the material, frees the target and removes the context: a hidden surface costs nothing and shows the mesh's own textures. A document is only ever loaded in the context it belongs to: adding or removing a `UISurface` in the editor moves it on the next update. `UISurface::IsShowing()` says whether the page is up.
- **Placement.** The page lies on one face of the mesh's local -1..1 box (`Face`, -Z by default), with the primitive Cube's face UVs, mapped through the material's `Tiling` and `Offset` as its texture is. A mesh whose face spans -1..1 and whose UVs follow the Cube's works the same. `UISurface::GetWorldRect` gives the face in world space (centre, outward normal, right, up, half extents) for framing a camera on it.
- **Input.** An `Interactive` surface takes the mouse: a ray from the main camera through the cursor (`Camera::ScreenToRay`) hits the face (`UISurface::RayToPixel`), the nearest hit wins, and the hit pixel goes to that context; anywhere else the screen's documents get the pointer. A button press goes to the context under the cursor and its release to the same one, so a drag that slides off still ends. Keys, synthesized text, `InjectUiKey`/`InjectUiNav` and the gamepad's navigation go to the latest-shown interactive surface while one is up (`GetInputContext`), otherwise to the screen. `WantsMouse()` is true over an interactive page too. Alt+Z leaves surfaces drawn (they are part of the scene) but takes their input away like the screen's.
- **View models.** The script models (`RmlUiCore::Model*`) bind into every context, the screen's and each surface's, so a controller drives a page on a surface exactly as on the screen. A changed value is dirtied in all of them. When a model or value first binds somewhere, only the documents in that context that use that model (`data-model` on the body or an element in it) reload; a page opening its own model doesn't rebuild the rest.
- **Not yet:** the target has no mips, so a page seen at a steep angle or far away aliases; pick a `Resolution` near the pixels the face covers when it's read. Only one face of one box; no curved screens.

### Profiling the UI (ME-318)

- **Always on:** `RmlUiCore::Update` zones and `FrameStats`-scopes its steps (`UI Hot Reload`, `UI Sync Models`, `UI Documents`, `UI Input`, `UI Context Update`, `UI Context Render`), and the render interface zones geometry compiles, texture loads and clip masks. Their cost is below measurement.
- **Model values:** `UI.Model(...).Set` (`ModelSetNumber` / `ModelSetString`) dirties a value only when it changes, so a script may set its whole HUD every frame. RmlUi then re-evaluates and lays out only what changed.
- **Inside RmlUi (opt-in):** generate with `ME_RMLUI_ZONES=1` in the environment and rebuild RmlUi to get its own zones for layout, style recomputes, geometry building and document loading (`ThirdParty/RmlUiProfiling/tracy/Tracy.hpp` keeps those and drops its ~1 us per-element zones). It's off by default: while on, RmlUi builds a path string for every element it updates or renders, which cost HeroShooter's HUD ~0.2-0.35 ms a frame in Debug with no capture running.

### Input, navigation, text scale, localization

- Mouse, wheel, keyboard and synthesized text input feed the context each update while a document is visible (`WantsMouse()` tells game input to yield). In the editor, mouse positions map from the window into the game view.
- The gamepad navigates: the dpad moves focus through the documents' `nav`/`tab-index` properties, South activates and East is Back. `input-press Gamepad/DPadDown` (or `Key/Tab`, `Key/Down`, `Back`, ...) and `ui-assert-focused` drive it from flows.
- **Navigation from any device** goes through `RmlUiCore::InjectUiNav( UiNavAction )` (`Up`, `Down`, `Left`, `Right`, `Accept`, `Back`): the gamepad uses it, and a game feeds its own devices (a MIDI kit, a dance mat) the same way. Nothing is injected while a "press a key" rebind owns the input or the UI is hidden (Alt+Z).
  - **A pad that is playing** (a guitar controller mid-song: its frets and strum bar are South, East and the dpad) must not walk the menu: `RmlUiCore::SetGamepadNavEnabled( false )` stops the gamepad's own navigation until it is set again. Held buttons stay tracked, so turning it back on fires nothing for a button already down. `InjectUiNav` still works.
  - **Back is a signal, not a key.** `RmlUiCore::WasUiBackPressed()` is true for one frame: for the rest of the frame a Back was injected in, and for the frame after the gamepad's East. Pages read it beside their own Escape key; RmlUi has no "back" of its own. A caller outside the cores' update (the editor's `input-press Back`) uses `RmlUiCore::QueueUiNav`, which applies the action at the start of the UI's next update: injected between the cores' updates and the UI's, a Back would be cleared before any core had read it. A Back that lets go of a grabbed value (adjust mode, below) does not raise it: it raises `RmlUiCore::WasUiBackConsumed()` instead, for the same frame span (East's, the frame after). A page that reads Escape itself checks `WasUiBackConsumed()` before closing: Escape lets go of a grabbed value too, and an Escape pressed this frame counts even if the page asks before the UI has read it. Like `WasUiBackPressed`, the flag set during the UI's update stays up for cores that run before the UI next frame, so a game reading the gamepad's East itself, before the UI, can see one stale "consumed".
  - **A first press lands the focus.** RmlUi ignores arrow keys while nothing is focused. An injected arrow or Accept with no usable focus (none, hidden, or left on a container after a `data-if` swapped the focused element out) focuses an element instead of moving: in the topmost shown document that has one, the first focusable element carrying an `autofocus` attribute, else the first in document order. `data-attrif-autofocus="..."` moves that landing spot with the view model.
  - **Text fields don't hold the focus.** A one-line text input takes Up and Down for its caret; injected Up and Down skip it and move the focus from the field by its `nav` property (give inputs `nav: auto`). Left and Right still move the caret, and a horizontal slider still takes them for its value.
  - Keys typed on the keyboard are not changed by any of this: they go to RmlUi as before, except unmodified arrows and Return in a document with a focus scope (below), which take the same path as injected navigation. Tab is always RmlUi's.
- Text scales through dp units (`SetTextScale`, the context's density-independent pixel ratio; `ui-set-text-scale`).
- `SetLanguage( "es" )` loads `Assets/UI/Strings/es.json` and reloads documents; exact-match keys translate through `TranslateString`. Extra glyph coverage loads from `Assets/Fonts/Fallback/`.
- **Fonts and weights.** The engine ships Inter in Regular and Bold (`Assets/Fonts/Inter-Regular.ttf`, the fallback face, and `Inter-Bold.ttf`), so `font-weight: bold` draws a real bold. RmlUi does not synthesise weights: a weight with no face for it falls back to the nearest one loaded, silently. Every `.ttf`/`.otf` directly in `Assets/Fonts` (engine or project) is loaded at start-up and named in RCSS by its family name; another weight of a family is one more file there.
- The UI's requested cursor applies through SDL. The RmlUi debugger toggles on **F7** outside retail.
- **Alt+Z** hides the whole UI for screenshots, in every build including Retail (`RmlUiCore::SetUIHidden` / `IsUIHidden`). Hidden documents and overlays keep updating (models, animations) but draw nothing and take no mouse, key or gamepad input; Alt+Z again or Escape shows them. The flag survives scene changes. The Escape that restores the UI also reaches the game (a controller reading `Input::WasKeyPressed` still acts on it).

### Focus scopes: linear navigation (`nav-scope`)

A menu driven by Up, Down, Accept and Back alone (a gamepad's dpad, or a game's own device through `InjectUiNav`) needs one list at a time, in a fixed order, that wraps and holds the focus. RmlUi's `nav: auto` is spatial: it never crosses into or out of a scroll container, does not wrap, and can't keep the focus inside a panel. A focus scope does those things. It is opt-in by markup; a document with no scope navigates exactly as before. The logic is `RmlNavigation` (`Source/UI/Rml/RmlNavigation.h`), which works on an `Rml::Context&`, so each in-world surface's context has its own scopes.

| Markup | Meaning |
|---|---|
| `nav-scope` on an element | Up/Down go to the previous/next visible, enabled focusable inside it (`tab-index: auto`, `focus: auto`, not `disabled`) in document order, wrapping, across scroll containers; the new focus is scrolled into view (`ScrollAlignment::Adaptive`). Left and Right never move the focus: they still reach the focused element, so a slider's value or a text caret takes them. |
| `nav-scope="nowrap"`, or a `nowrap` attribute beside `nav-scope` | Stops at the first and last instead of wrapping. |
| `data-attrif-nav-scope="expr"` | RmlUi's attribute-if view sets `nav-scope` while `expr` is true, so a region becomes the scope on demand (a list while no card is open, then the card). |
| `nav-order="position"` on the scope or a container inside it | That container's focusables go by their place on screen (top, then left; within half a pixel is one row), not document order: for windowed lists whose recycled slots are not in row order. |
| `autofocus` on a focusable in the scope | Where the focus lands (below). `data-attrif-autofocus` moves it with the model. |

- **The active scope** is the last visible `nav-scope` in document order of the topmost shown document (by z-index, which is a `UIDocument`'s sort order, then the later loaded) that has a scope or something to focus. A document with nothing focusable (a HUD) is passed over; one with focusables and no scope means no scope applies. A nested scope comes after its parent in document order, so it wins while it is visible.
- **The focus is held in it.** A press with the focus anywhere outside the active scope (or nowhere, or on something hidden) lands it in the scope and does nothing else, so a panel shown over a list is modal with no extra flag. Accept with the focus in the scope clicks it, as Return does.
- **Landing** goes to a visible `autofocus` element in the scope, else the scope's remembered child (the last one navigation focused in it, or found focused there while navigating), else the first. The memory is held per element: rows that `data-for` rebuilds, and a reloaded document, start afresh, so a dynamic list should mark its current row with a model-bound `autofocus`. A `data-if` card keeps its elements, so it reopens on the row it was left on unless one is marked `autofocus`.
- **The settle step.** After the contexts update, `RmlUiCore::Update` calls `RmlNavigation::Settle` on each: when a scope is active and the focus is not on a visible focusable inside it (a `data-if` swap hid the focused element, which RmlUi leaves focused, or a new scope appeared), and the last input to that context was navigation, the focus lands in the active scope at once, skipping text fields, so the next press moves instead of landing. The last input is kept per context, so navigating the screen's menu never settles an in-world surface's page. The mouse (moving more than 2 pixels, a button, the wheel) and Tab make the last input "other" in every context: then the step does nothing (it skips the document walk too), no focus handlers fire, and the next press lands as before. With the focus in the scope, the step only remembers it. A text field outside the scope that the pointer focused is the one exception to the hold: Left, Right and Return stay the field's own, the step does not take it away, and Up or Down leave it for the scope.
- **Where it runs.** `InjectUiKey` (and so `InjectUiNav` and the gamepad) gives unmodified arrows and Return to `RmlNavigation::HandleKey` first; the keyboard loop in `ProcessInput` does the same for unmodified arrows and Return, presses and repeats. With no active scope it returns false and the key goes on as before (the first-press landing, the text-field rule). Inside a scope the text-field rule is not needed: Up and Down move the focus off a text field directly. `FocusFirstElement` lands in the active scope when there is one.
- An open `select` dropdown does not get Up and Down inside a scope; the scope moves the focus instead.

**Adjust mode (`nav-adjust`)** makes a value changeable with Up, Down, Accept and Back alone. It works with or without a scope (inside one, only on an element in the active scope).

- `nav-adjust` on a focusable: Accept grabs it. While grabbed, Up changes its value by +1 and Down by -1, the focus stays put, and Accept or Back let go. Left (-1) and Right (+1) nudge it at any time, grabbed or not.
- A range input (`<input type="range">`) has its value stepped directly: by its `step`, clamped to `min` and `max`, then a `change` event as when dragged, so `data-value` follows. Any other element gets an `adjust` event with a `delta` parameter (+1 or -1): `data-event-adjust="bet(ev.delta)"` binds it to a view model.
- While grabbed the element has the `:adjusting` pseudo-class, for a stylesheet to show it.
- The grab ends when the element loses the focus or is hidden (the settle step checks). `InjectUiNav( Back )`, the gamepad's East and the Escape key let go of it and are taken: `WasUiBackPressed()` stays false, `WasUiBackConsumed()` is true (above). A "press a key" rebind still blocks all of it (`RmlSettings::HoldsInput`).

### Wiring documents to the game

Three levels, simplest first:

1. **Inline actions** need no code. Any element can carry one in an event attribute:

   | Attribute | Effect |
   |---|---|
   | `onclick="load-scene:Assets/Main.lvl"` | Queues a scene load (never mid-event) |
   | `onclick="play-sound:Assets/Sounds/Click.wav"` | A 2D one-shot on the UI bus |
   | `onclick="quit"` | Leaves the game (logged and ignored in the editor) |
   | `onclick="set-text:#target\|New text"` | Replaces an element's content |
   | `onclick="load-scene-async:Assets/Main.lvl"` | Loads the scene in the background under the loading screen (below) |
   | `onclick="hide-document"` | Hides this document's `UIDocument` (a menu's Back) |
   | `onclick="show-document:Options"` / `toggle-document:Options` | Shows / toggles the `UIDocument` on the entity with that name (C#: `UI.Show`, `UI.Hide`, `UI.Toggle`, `UI.IsVisible`) |
   | `onclick="setting:Graphics.Quality\|Low"`, `setting-step:Audio.Music\|0.1`, `setting-toggle:...` | Sets, steps or flips a player setting (`Docs/Player-Settings.md`) |
   | `setting-cycle:<key>\|a,b,c` | Steps a setting to the entry after its current value in the list, wrapping; the first when the current value isn't listed |
   | `onclick="rebind:Jump\|0"` (`\|0\|Up` for a composite part) | "Press a key": the next control actuated becomes the binding; Escape or Start cancels |
   | `onclick="reset-bindings"`, `reset-settings`, `window-mode:borderless`, `tab:page-audio` | Clear rebinds, reset every setting, switch the window mode (ignored in the editor), show one `.tab-page` and mark the clicked `.tab` |

   The main menu (`Assets/UI/Main.rml`) and the project template's `ExampleMenu.rml` are built from these.
2. **C# view models** carry state. A script owns a named model, and a document opts in with `data-model="name"`:

   ```csharp
   var hud = UI.Model("hud");          // creates (or finds) the model
   hud.Set("score", 0);                // {{ score }}, data-if="score > 10", data-class-x="flag"
   hud.On("increment");                // <button data-event-click="increment">
   for (string e; (e = hud.PollEvent()) != ""; )
       if (e == "increment") hud.Set("score", hud.GetNumber("score") + 1);

   hud.On("pick");                     // <button data-event-click="pick(2, 'fast')">
   while (hud.PollEvent(out UIEvent click))
       if (click.Name == "pick") Pick(click.Int(0), click.String(1));
   ```

   Event arguments (ME-312) are evaluated by RmlUi (literals, model values, `ev.` fields) and reach the script as a JSON array (`ModelLastEventArgs`, read by `UIEvent`): numbers, strings and bools keep their type (RmlUi evaluates numbers as doubles; a whole one goes out as an integer, so `pick(2)` reads `"2"`, not `"2.0"`), anything else arrives as its text. One registered event name serves every button.

   Values are numbers or strings (bools are 0/1) and live engine-side (`RmlUiCore::Model*`), so C# hot reloads keep the rendered state. Documents that loaded before their model reload once when it materializes (the `UI: rebound` log). Lists (ME-312) bind with `data-for`: `hud.List("players")` is a list of records whose fields are numbers or strings, `rows.Count = n` sizes it and `rows.Set(i, "name", value)` fills it (an index past the end grows it). A list holds at most `RmlScriptModels::kMaxListItems` (4096) items: a bigger count or index is a script bug (a NetId used as a row) and is refused with a warning naming the model and key:

   ```html
   <div data-for="row : players" data-class-local="row.local" data-event-click="pick(it_index)">
       {{ it_index + 1 }}. {{ row.name }} {{ row.kills }}
   </div>
   <p data-if="players.size == 0">Nobody yet</p>
   ```

   A field an item hasn't set reads as `""`. Only a change dirties the list, and then every row of it re-evaluates. A list key can't also be a plain value.
   Settings need no model either: `RmlSettings` (`Source/UI/Rml/RmlSettings.h`) keeps attributed elements current whenever the player settings or a rebind change. `data-setting-text="Audio.Music"` (with `data-format="percent|scale|onoff"`) shows a value, `data-setting-selected="Graphics.Quality|Low"` and `data-window-mode="borderless"` set the `selected` class, and with `data-focus-selected` on the element or its parent (a generated `data-options` list too) the selected one also gets `autofocus`, so a `nav-scope` opening on the list lands on the current choice, and `data-binding="Jump|0"` shows a binding's control. At load it fills `data-options="quality"` / `"languages"` with choice buttons and `data-controls` with a row per action of the game input. While a rebind waits (and on the frame it ends) the documents get no keys, buttons or gamepad navigation.
3. **C++** uses the same store (`GetEngine().RmlUi->ModelSetNumber(...)`, `ModelPollEvent(...)`), or `GetContext()` for raw RmlUi.

### The stock options menu

`Engine/Assets/UI/Options/Options.rml` (PLAY-3) is a complete options menu built only from the above: Graphics (quality presets, window mode), Audio (a −/+ step per bus), Controls (every binding of the game's action map, rebindable), Accessibility (text size, reduce motion, language) and Back / Reset all. Every button is in the focus chain, and showing the document focuses the Graphics tab (`autofocus`), so a gamepad drives all of it. A project replaces it by shipping its own `Assets/UI/Options/Options.rml`. The project templates carry it on a hidden `Options` entity with `PauseMenu.cs` (Pause toggles it and pauses the game), and MitchGame's main menu opens it with `show-document:Options`.

### Captions and accessibility (PLAY-7)

`Engine/Assets/UI/Captions/Captions.rml` is a stock caption strip: add a UIDocument with
`Assets/UI/Captions/Captions.rml` to a scene, and C# `Captions.Say(speaker, text)` (subtitles) and
`Captions.Sound("door creaks")` (closed captions, shown as `[door creaks]`) fill its `captions`
model: up to three lines, newest last, each for as long as it takes to read (or the seconds given,
real time). The player's `Accessibility.*` settings switch them off, drop speaker names, scale the
text and set the backdrop; the stock options menu's Accessibility page has a row for each, plus
**High contrast**, which puts the `high-contrast` class on every document's body
(`RmlUiCore::SetHighContrast`): style `body.high-contrast ...` in your own documents. The
`captions` console command (`captions say Guard | Halt!`, `captions sound`, `clear`, `refresh`)
drives it by hand. Data-expression variable names must avoid RmlUi's reserved words: a model
value named `size` can't be used in `data-style-*` (the strip uses `fontsize`).
`AccessibilityFlows.edscript` checks it (`ui-assert-visible`, `ui-assert-class`).

### Overlays, loading screens and splashes

`RmlUiCore::ShowOverlay( path, sortOrder )` / `HideOverlay` show documents that belong to the engine rather than an entity, so they stay up while the scene changes under them. `LoadingScreen` (`Source/Engine/LoadingScreen.h`, PLAY-5) uses them:

- **`LoadSceneAsync( scene, document )`** (C# `World.LoadSceneAsync`, the `load-scene-async:` action) loads the main scene in phases:
  1. **Reading:** the file is read and parsed on a worker while the current scene keeps running under the loading document.
  2. **Instantiating:** the new scene is built through `Engine::LoadSceneFromData`.
  3. **Settling:** the screen stays up until `ResourceCache::GetPendingLoadCount()` has been 0 for three frames (60 s at most).
- **`MinimumSeconds`** holds the screen longer. The bar fills across that time, never ahead of the real progress.
- **The "loading" data model** carries `progress` (0..1), `percent`, `width` ("42%", for `data-style-width`), `scene`, `phase` and `product`. A log line marks each quarter.
- **The stock documents** are `Engine/Assets/UI/Loading/Loading.rml` and `Splash.rml`. Project Settings `Product.LoadingDocument` picks another loading document.
- **`Product.Splash`** (`[{ "Document": ..., "Seconds": 2 }]`) plays over the boot scene in game builds. Unattended runs skip it unless they pass `--splash`.
- **Cooking:** the cooker ships the folders of those documents.
- **Proof:** `LoadingFlows.edscript` (the `load-scene-async` and `play-splash` commands; a capture mid-load).

### The UI designer (UI-6)

**Window > UI Designer** (`Modules/Havana/Source/Widgets/UIDesigner/`) edits a loaded document and the stylesheets it links:
- **Tree:** the document's element tree (`tag#id.class`). Click an element with an id to select it, or press **Pick** and click it in the Game view (the nearest ancestor with an id is selected). An orange outline marks the selection over the Game view.
- **Style tab:** the color, background, font size, size, margin, padding and alignment as fields. They are written to the element's **inline style** in the `.rml` or to the **stylesheet rule** `#id`: the last linked `.rcss` that has that rule, else a new rule at the end of the first one.
- **Computed tab:** the border box (position and size in UI pixels) and every property RmlUi resolved. Properties set on the element come first; inherited ones and defaults are dimmed. It has a filter box.
- **Bindings tab:** the element's `data-*` attributes, plus its data model's current values (Copy puts `{{ key }}` on the clipboard).
- **Palette tab:** adds a panel, heading, text, button, image, text field, slider or checkbox as the selection's last child, each with a fresh id. Delete removes the selected element.
- **Preview:** the Game view's display presets (Freeform, aspect ratios, 720p, 1080p, 1440p, **Steam Deck** 1280×800). The UI lays out at the preset's size, and the Game view letterboxes it.
- **Write-back:** `RmlSourceEdit` (`Source/UI/Rml/RmlSourceEdit.h`) edits the text surgically. Only the edited start tag, declaration or element's lines change, so whitespace, comments and attribute order survive and the files stay the source of truth.
- **Live preview:** unsaved text is served to RmlUi in place of the files (`RmlUiCore::SetSourceOverride`, through `RmlFileInterface`) and reloaded like a hot reload. Save writes the files and drops the overrides. Undo steps back through every edit, across files. Opening another document discards unsaved edits, and the log says so.
- **Flow commands:**
  - `designer-open <entity>`, `designer-select <selector>`, `designer-pick <x> <y>` (UI pixels)
  - `designer-set <property> | <value>` (inline), `designer-rule <selector> | <property>: <value>` (an empty value removes)
  - `designer-insert <div|h1|p|button|img|text|range|checkbox>`, `designer-delete`
  - `designer-preview <preset>`, `designer-save`, `designer-undo`
  - Assertions: `designer-assert-selected #id`, `designer-assert-computed <property> | <value>` (as RmlUi prints it: colors are `#rrggbb`), `designer-assert-preview <w>x<h>`, `assert-file-contains <path> | <text>` (`!=` negates; `project://<path>` reads a file under the project's root outside the VFS, e.g. `.tmp/PIE/Client1.log`)
- **Proof:** `UIDesignerFlows.edscript` (inline and rule edits, a Steam Deck preview, picking, a palette button added and deleted; both test files end as committed), with `RmlSourceEditTests.cpp` for the write-back.

### Engine-native elements (UI-8)

`Source/UI/Rml/RmlElements.cpp` registers these elements with RmlUi's factory:

| Element | Shows |
|---------|-------|
| `<sprite sheet="Assets/X.spritesheet" name="X_3"/>` | A sheet's sprite: its region of the sheet's image |
| `<sprite anim="Assets/X_Walk.spriteanim" fps="12"/>` | A flipbook (a `.spriteanim`), looping on the UI clock (simulated time, so captures repeat). `fps` overrides the file's rate |
| `<viewport src="Assets/Textures/RenderTexture/Feed.rendertexture"/>` | A render texture's live image, for minimaps and character previews; a camera renders into it (`Docs/Rendering-Pipeline.md`, Render textures) |
| `<input-glyph action="Jump" index="0"/>` | The action's binding as text, such as a key cap. It follows rebinds, and the text is data, not translated |
| `<scroll-view model="hud" top="list_top" height="list_height">` | A box that writes where it is scrolled to into a view model (Long lists, below) |

- **Sizing:** sprites and viewports size themselves from the region or the texture; CSS `width` and `height` override. Paths are project paths (`Assets/...`, `Engine/Assets/...`), not relative to the document.
- **Render textures:** `RmlRenderInterface::LoadTexture` maps a `.rendertexture` source to the render texture's own target. The asset owns that target, so RmlUi never destroys it, and it's read from the asset at draw time, so a resized or reloaded target keeps showing. The UI draws before the cameras, so a viewport shows the feed's previous frame.
- **Proof:** the UITest capture (`Assets/Scenes/Tests/Reference/UITest.png`) shows a viewport fed by a camera filming a spinning cube, the coin sprite, the hero's walk flipbook and the Jump key cap.
- **Not done:** device glyphs (Xbox / PlayStation / Deck icons; PLAY-8) and the ShaderGraph UI target. See the follow-up issue.

### Images decoded in the background, and long lists

> Added 2026-11-28 against engine commit c0a89290 plus this change. Measured on a game's 270-row song list (Profile build, headless): the page loaded in 0.02 s instead of 1.40 s, and `Rml::Context::Update` on a hovered row went from a median 12.4 ms to 1.6 ms. Arrow-key navigation through a windowed list has not been tried.

**Geometry that changes every frame.** RmlUi remakes an element's geometry whenever its look changes, and a document fading in (`opacity` on its body) remakes all of it every frame of the fade. `RmlRenderInterface::CompileGeometry` therefore only keeps a copy of the vertices. A geometry is drawn from bgfx's transient buffers until it has lasted `kGeometrySettleFrames` (8), and then gets static buffers of its own, at most `kGeometryPromotionsPerFrame` (6) a frame (`Promote`; `GetStaticGeometryCount`). When the frame's transient buffers are full it is promoted at once. Before this (2026-11-28) every compile created a vertex and an index buffer: a 0.35 s fade of a page of about 190 geometries made the frame flip 25 to 75 ms longer on Vulkan (an RTX 4090, 5120x1440), every frame of the fade; after, those frames are within the run's noise.

**`<img>` runtime images.** An ordinary `<img src="img/Logo.png">` is read and decoded whole, on the main thread, the first time the document is laid out (RmlUi asks every image for its size then, on screen or not). A page of covers, avatars or downloaded pictures should name them as runtime images instead: `src="/Assets/Covers/Album.png#image-128"` (`Texture::LoadRuntimeImage`, `Docs/Resources-and-Assets.md`, Runtime images).

- `RmlRenderInterface::LoadTexture` reads only the file's header (for the element's size: the image's shape fitted to the size asked for) and queues the decode on a loader thread, scaled to that size with mips.
- Until it arrives nothing is drawn, so what is behind the element shows. Put a placeholder under it if one is wanted.
- The interface asks for the image premultiplied and clamped (`RuntimeImageOptions::Premultiply`), so it is a different cache entry from a material's copy of the same file. `-nomips` in the source is kept; other words are ignored.
- An image nothing has drawn for `RmlRenderInterface::kRuntimeImageIdleFrames` (900) frames gives its texture up, and asks for it again when it is next drawn. A hidden document or a list scrolled past holds no pixels.
- The source has to be a project path with a leading `/` (or an absolute path). A document-relative one goes through RmlUi's URL handling, which drops the `#`. Only `.png` and `.jpg`.

**Long lists.** Layout belongs to the whole document: one changed text anywhere lays every element out again, and every element is visited each frame. A `data-for` over hundreds of rows therefore costs milliseconds per frame and per change. Keep only the rows in view:

```html
<scroll-view model="hud" top="list_top" height="list_height" style="display: block; overflow-y: auto;">
    <div style="display: block; position: relative;" data-style-height="list_total">
        <div class="slot" data-for="row : rows" data-style-top="row.top">...</div>
    </div>
</scroll-view>
```

- `<scroll-view>` (`ScrollViewElement`) is a plain element. Each update it writes its scroll offset and its own height, in dp, to the named model's `top` and `height` values when they change. Set both values before the document loads (a value first set later reloads it).
- The script keeps `rows` as a fixed pool of slots (the view's height in rows plus a few either side), gives the inner box the full run's height (`list_total`, a string such as `"21600dp"`), and gives each slot the `top` of the item it shows, absolutely positioned. Put item k on slot `k mod pool`: scrolling one row then rebinds one slot, and an element keeps its item (hover, focus) while it is in view.
- The offset the script reads is a frame old, so keep a few rows of overscan.
- **Moving the view from the script** (added 2026-12-12): `scroll-to="list_scroll_to"` names a model number, kept at -1. The script sets it to an offset in dp; the element takes it (sets it back to -1) and scrolls there one update later, once the rows the script bound for it have been laid out. Until the reported `top` catches up, bind the window around the target, not the frame-old offset. If the focus was inside the box when the scroll applies, it moves to the box's first visible `autofocus` element: in a windowed list the focused slot may now hold another item, so mark the current row with `data-attrif-autofocus` and ask for a scroll to its own place whenever the list is re-laid out (a new sort, a jump, a search).
- **Navigating it with focus scopes** (`nav-scope`, above): give the box `nav-scope="nowrap" nav-order="position"`. Slots are not in row order in the document, so the scope orders them by their place on screen; and only the window's rows exist, so a wrap would go to the window's edge, not the list's: hence `nowrap`. The overscan rows below the view are what Down moves into; the scope scrolls the new focus into view and the script's window follows the scroll.

### Text warm-up

> Added 2026-11-30 against engine commit fae5746c plus this change. Measured on a game's HUD (Profile build, RTX 4090, 5120x1440): the first frame a hidden outlined label showed cost 9.8 ms of main-thread work against a usual 3.3 ms, in every run; warmed, the longest frame of the run was 5.5 ms. The warm-up made 38 textures (16.4 MB) for the HUD's 35 font styles in 34 ms, while the HUD loaded.

RmlUi makes a font's textures the first time something drawn uses them, on the thread that renders the context:

- One set for each font size and `font-effect` (outline, shadow, glow, blur). An effect's set is filtered glyph by glyph (`Rml::ConvolutionFilter::Run`), a few milliseconds for one size.
- A character outside the ones a size has drawn so far rebuilds every set of that size. Printable ASCII is loaded with every face, so this is the first accent, curly quote or symbol.

So text that only shows later (a score popup, a subtitle, anything under a `data-if`) costs a frame the moment it does. `RmlTextWarmup::Warm( context, characters )` moves that to load:

1. It walks every document of the context, shown or hidden, and for each text node asks the font engine for its font face and effects, as the node itself will (`ElementText::UpdateFontEffects`).
2. It adds `characters` to each of those faces, then loads every texture of each (asking a generated texture for its size is what makes it).

`RmlUiCore` runs it after the first `Context::Update` that follows any document or overlay load, when the new document's styles are resolved (`SetWarmTextOnLoad( false )` turns that off). `RmlUiCore::WarmText( characters )` runs it on request and adds characters beyond ASCII that will be shown later and aren't in a document yet: a song's lyrics, player names. The core keeps them for documents that load afterwards. It logs the textures it made, their size and the time taken.

- Text in an element that doesn't exist at load (a `data-for` row, markup set from code) is warmed only if a text node with the same font size and effect is already in a document.
- A window resize or a text scale change gives `vh`- and `dp`-sized text new font sizes: those are made on first draw again.
- The textures are the ones the text would have made on first draw, made sooner: text that never shows (an error banner in a large size) now holds its texture from load. Each holds every glyph of its size, which is RmlUi's layout, not the warm-up's.
- `RmlRenderInterface::GetGeneratedTextureCount()` and `GetGeneratedTextureBytes()` count generated textures. `Tests/Source/RmlUiTests.cpp` ("warmed text makes no textures when it first shows") checks a hidden outlined label, with and without a character the warm-up was told about.

### The Game View's mouse (ME-262)

In the editor the game's UI reads ImGui's absolute mouse (`io.MousePos`, so a Game View undocked into its own window works). It maps that through `Input::GameViewMapping`: where the Game View draws the game's image, the drawn size, and game pixels per screen pixel on each axis. Fixed display modes shrink a larger render into the panel, so the mapping scales as well as offsets.
- **Only the Game View sets the mapping.** The World View used to overwrite the offset when it rendered last.
- **Real-mouse checks:** `ui-click` dispatches straight to an element, so it never tests this path. `GameMouseFlows.edscript` does:
  - `ui-mouse-move <selector>` warps the OS pointer to the element's centre as the Game View shows it, computed from the image's rect and the context's size (not from the mapping under test);
  - `ui-mouse-down` / `ui-mouse-up` press through `Input::SetSimulatedMouseButtons`.
- **Proof:** the flow clicks a button in Freeform, Fixed 1080p and Ultra-Wide (letterboxed). With the old offset-only mapping, all three missed.
- **Not covered:** an undocked Game View is the same math, but no flow drives it.

### Hot reload

`.rml`/`.rcss` edits arrive as `AssetsChangedEvent`. An `.rcss` edit reloads stylesheets in place (DOM state survives); an `.rml` edit reloads the documents loaded from it. Both log `UI: reloaded N document(s)`, which flows wait on.

### Migrating Ultralight pages

- **Scenes:** a saved `BasicUIView` loads as a `UIDocument` pointing at the same path with `.rml` instead of `.html` (`SceneSerializer::UpgradeComponent`; re-saving writes the new form). Write that `.rml` next to the old page.
- **Markup:** RmlUi has no default stylesheet (block elements need `display: block`), no JavaScript, and no `<script>`. Images resolve relative to the document. (They are decoded on the main thread unless named as runtime images: Images decoded in the background, above.)
- **Logic:** JS functions become view-model values the script sets (`setCredits(n)` becomes `slots.Set("credits", n)` plus `{{ credits }}`). Timers and animations move into the script's `OnUpdate` or into RCSS `@keyframes`/transitions. The `PlaySound`/`LoadScene`/`Quit` globals became the inline actions above.
- **C#:** the `BasicUIView` script class is gone. Its `BasicUIView_ExecuteJS` ABI slot stays (order is the ABI) as a stub that warns once.
- **C++:** subclasses of `BasicUIView` (`OnUILoad` + `BindJSCallback`) port to inline actions or a model; the game's `MenuController` and the template's `ExampleMenuController` were deleted that way.

### ImGui

- Backend init happens in `Engine::Init` (`ImGui_ImplSDL2_InitForOther`): SDL owns native windows and queued input, while bgfx owns graphics surfaces. The render backend is Moonlight's `ImGuiRenderer`, driven by `BGFXRenderer::BeginFrame`/`EndFrame` at **view 255**.
- Consumers: the whole Havana editor (`Docs/Editor-Havana.md`), component/core `OnEditorInspect` methods, `DebugTools` in `ME_GAME_TOOLS` builds, and the `ME_BASIC_PROFILER` overlay. In game builds those two form the debug overlay: hidden by default, **F3** toggles it, `--debug-overlay` starts with it shown and `--no-debug-overlay` keeps it off. The profiler bar carries a frame rate readout above its left end (fps, average and worst frame over the last half second; `FrameProfile::GetFps` / `GetAverageMs` / `GetWorstMs`).
- **Debug panels** (`Engine/DebugPanels.h`, flag `ME_DEBUG_PANELS`: ImGui builds that aren't Retail, so not the Profile build either, nor headless). Any code registers a panel, a path and a draw function, and gets a move-only `DebugPanels::Handle` that removes it when destroyed or `Reset`; keep the handle as a member so the panel lives as long as its owner. The path is `"Tab/Title"`: the window has a tab per first part and a collapsing section per panel, both in name order; a path without a slash goes in the **General** tab, and two panels may share a path. In game builds **F4** toggles the window (`Debug Panels (F4)`, top right the first time) and `--debug-panels` starts it open; `Engine::Run` draws it beside the console (`DebugPanels::UpdateAndDraw`). The editor shows the same panels in a dockable window, **View > Debug Panels** (`DebugPanelsWidget`, action `View.DebugPanels`), which **F4** opens and closes there too, during Play included; a game that reads F4 itself gets the key as well. Main thread only. A draw function may add or remove panels, its own included: removals during a draw are swept after it and additions show the next frame. Do heavy work (rebuilding a scene) from your update, not inside the draw: set a request in the draw and act on it there. Registration code is guarded by `#if USING( ME_DEBUG_PANELS )`; outside it the header declares nothing. Test: `Tests/Source/DebugPanelsTests.cpp`.
- Panels can detach into native windows on Windows, macOS and Linux/X11. `Window/PlatformWindowHooks.cpp` installs only ImGui's renderer callbacks, with stable bgfx view IDs from `RenderView::ImGuiPlatformFirst` through `ImGuiPlatformLast` (currently 12 detached windows). SDL retains its platform callbacks and viewport data; detached close/resize/move events never affect the main engine window. Linux editors prefer X11/XWayland; explicitly selecting `SDL_VIDEODRIVER=wayland` keeps panels in the main window because SDL cannot provide global mouse coordinates there.
- Detached windows render through bgfx window swap chains (`bgfx::createFrameBuffer( SwapChain )`, resized in place with `bgfx::updateSwapChain`). On Linux the SDL window is made resizable after creation, so tiling compositors (Hyprland) can resize it from their borders. Compositor move animations desynchronise XWayland's pointer from the window while dragging, which makes detached panels jump; on Hyprland disable animations for the editor's floating windows (a `noanim` window rule on class `Havana`).
- Tooltips and drag previews stay in their host viewport. This policy is applied centrally in the ImGui submodule's `BeginTooltipEx` (`ThirdParty/ImGui/imgui.cpp`), covering built-in widget tooltips as well as editor calls. Keep that customization when updating the submodule. The regression tests in `Tests/Source/ImGuiViewportTests.cpp` exercise host selection, edge tooltips, drag previews and reattachment without a GPU.

## How to Extend

1. **New screen:** write `Assets/UI/<Name>.rml` + `.rcss`, add a `UIDocument` to an entity in the scene, and wire buttons with inline actions or a C# model. Give focusable elements `tab-index: auto; nav: auto;` so keyboards and gamepads reach them.
2. **New inline action:** add a branch to `RmlActionListener::ProcessEvent` in `RmlUiCore.cpp` (keep the `verb:argument` shape) and document it in the table above.
3. **New automation:** UI edscript commands live in `UIAutomation.cpp`; prove behaviour with a flow under `Assets/Scenes/Tests/` (see "Proof").
4. **Editor/debug UI:** prefer ImGui. Override `OnEditorInspect` on your component/core (free in editor builds), or register a debug panel (`DebugPanels::Get().Add`, above) for tools that should be at hand while the game runs, in game builds and the editor alike. Lay it out with property rows and the `ImGuiTheme` size and color tokens (see "Lay out editor UI" in `Docs/Editor-Havana.md`) so it matches the rest of the editor.

## Caveats & Fragility

- **UI follows its world's main camera (`Camera::GetMain`):** with no main camera (or a zero-size output) documents don't load and nothing composites.
- **No layers yet:** `filter`, `box-shadow`, `mask-image` and shader gradients render nothing; inverse clip masks don't clip.
- **Data bindings are scalar:** numbers and strings only (no lists or structs), and a model's values bind lazily, so a document can briefly render before its first `Set`.
- **Synthesized text input:** typed characters come from key events (US layout); real `SDL_TEXTINPUT`/IME routing is still to do.
- **`RmlUiCore` must be re-added after world unloads** (`Engine::LoadScene` does it); a manually constructed world without that step has components but no UI.

## Proof

- `Assets/Scenes/Tests/UITest.lvl`: screenshot regression (text, image, rounded clip, transform, a button) in RunChecks' test-scene pass.
- `Tests/Source/RmlUiTests.cpp`: no leaked geometry handles on the bgfx Noop backend; the `RmlNavigation:` cases cover scope order across a scroll container, wrap and `nowrap`, the trap in the last visible scope, the settle step after a `data-if` hide and show (and a pointer user left alone), `nav-order="position"`, a text field outside the scope keeping its caret keys, and adjust mode on a range input and through the `adjust` event. `SerializationTests.cpp`: the `BasicUIView` upgrade.
- `UIFlows.edscript` (clicks, assertions, `.rcss` hot reload; it edits the stylesheet, so it self-skips while another Havana is open), `UINavFlows.edscript` (Tab/ShiftTab and dpad focus, South activates, captures at text scale 1.5 and in Spanish), `UIModelFlows.edscript` (`UIProbe.cs` renders a bound value, a click raises `increment`, a C# hot reload keeps the score and runs the edited logic), `MainMenuFlows.edscript` (the ported main menu: keyboard focus, the Options menu opens and closes, then a click loads a scene), and `OptionsFlows.edscript` (the stock options menu by dpad and South only: a quality preset, two volume steps, a rebind of Jump to J and a cancelled one, each checked in the player settings).

## Related Docs

- `Docs/Rendering-Pipeline.md`: the UI band and the composite blend
- `Docs/Architecture.md`: `RmlUiCore`'s place in the frame loop and scene loads
- `Docs/Scripting-DotNet.md`: `UI.Model` from C#
- `Docs/Input.md`: actions, gamepads and the UI's input yield

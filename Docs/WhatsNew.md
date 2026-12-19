# What's New

> Shown by Help > What's New, and once by itself whenever this page changes (ED-3). Newest first.

## December 2026: Havana startup

- Fixed a Windows editor startup crash when graphics settings reset the renderer before the first viewport draw.

## December 2026: background texture loading

- Models and materials now share a single texture cook when they refer to the same asset through different relative paths. On Windows, running texture tools in parallel also leaves the project's working directory intact.

## December 2026: mods in the editor

- **The editor mounts your project's own mods** (folders with a `mod.json` under `<project>/Mods`), so content a project ships as a mod, such as an expansion, opens and saves in place in Havana. Players' installed mods still need `--mods`; `--no-mods` turns both off.
- **Mods no longer catch new files.** A file that doesn't exist yet lands in the game's folder, not in the highest mod, and `Path( ..., true )` lookups (`Engine.cfg`, project settings, the asset watcher) name the game's own files with mods mounted. Before, any mounted mod hid the game's `Engine.cfg` from those lookups.

## December 2026: menus in a straight line

- **Focus scopes** for game UI: put `nav-scope` on a list and Up/Down walk its buttons in document order, wrapping (`nav-scope="nowrap"` stops at the ends), straight through scrolling panels, which arrow keys and the gamepad could not cross before. The last scope shown holds the focus, so a panel over a list is modal by itself; `data-attrif-nav-scope="..."` makes a region the scope from the view model. Coming back to a list lands on the row you left (or on an `autofocus` one). When a `data-if` swap hides the focused button, the focus lands in the scope straight away for gamepad and keyboard players, so their next press moves instead of being spent; mouse users are left alone. `nav-order="position"` orders a windowed list's slots by where they are on screen. Pages without `nav-scope` behave as before.
- **Adjust mode** for value rows: `nav-adjust` on a slider or a stepper lets Accept grab it, Up/Down change it and Accept or Back let go; Left/Right nudge it any time. Range inputs step their value themselves; anything else gets an `adjust` event with a `delta` (`data-event-adjust="bet(ev.delta)"`). It shows `:adjusting` while grabbed. A Back that lets go is not a page Back: check `RmlUiCore::WasUiBackConsumed()` before closing a page on Escape.

## December 2026: automation on in-world pages, setting-cycle

- Editor automation: the `ui-*` selector commands (`ui-click`, `ui-assert-focused`, `ui-assert-text`, `ui-assert-visible`, `ui-assert-class`, `ui-set-text`) now look in the input context first, so a flow can click and assert on an in-world `UISurface` page. New inline action `setting-cycle:<key>|a,b,c` steps a setting to the next listed value, wrapping.
- An automation `input-press Back` now reaches the game: it is queued with the new `RmlUiCore::QueueUiNav` and applied at the start of the UI's next update, so a flow can close a page with Back (follow it with a `wait` before asserting what it closed).
- Settings pages: `data-focus-selected` on a choice (or on the parent of a list of them, generated `data-options` lists included) also gives the selected choice `autofocus`, so a choice list that opens as a focus scope lands on the current value.

## December 2026: bold UI text

- **Inter Bold** ships with the engine, so `font-weight: bold` in a UI stylesheet (and `<h1>`, `<h2>`, `<b>`) now draws bold; before, it drew the regular weight. Pages that asked for bold all along get a little wider text. To add other faces or weights, put the `.ttf`/`.otf` in your project's `Assets/Fonts`.

## December 2026: stretch

- **Stretch Split** and **Stretch Gathered** (Standard material, under Stretch): Split parts a stretched solid surface's colours into a red, a green and a blue strand that wind round each other (**Stretch Twist**), like a lens focusing each colour somewhere else; it draws the mesh three times. Gathered closes what is drawn out on **Stretch Gather**, a point in the world: the part of the surface **Stretch Gather Reach** ahead of its centre lands on it and everything from **Stretch Gather From** on runs to it in a straight line, so everything gathered at the same point meets there and the colours come back together. **Stretch Gather Swirl** (turns) winds the way in round the line through that point, a spiral closing on it, so surfaces gathered together are wound into one, and **Stretch Gather Run** draws what is past the point out that many times as far, one long line from it. From code: `SetStretchSplit( metres, twist )`, `SetStretchGather( amount, point, reach, from, swirl, run )`.
- **Stretch** (Standard material; 0 = off): draws a surface out toward a point in the world and thins it as it lengthens, the end nearer the point the most, like something falling into a black hole. It is done in the vertex shader, so it works on skinned characters and costs nothing when off. Set it from code each frame with `StandardMaterial::SetStretch( amount, centre, toward )`; **Stretch Gradient** and **Stretch Thinning** shape it. Shadows and outlines are still the unstretched shape's.

## December 2026: cooking for the web

- `Havana --cook --platform web` cooks for the coming browser build (WebGL 2.0): shaders as GLSL ES 3.00 (`.essl.bin`), no compute shaders, and textures in formats WebGL 2.0 takes as they are (a BC4 mask ships as R8, a BC5 normal map as RG8; the cook fails on anything else WebGL can't use directly).
- Every engine shader and shader graph target now also compiles for GLSL ES 3.00 in the unit tests, and the OpenGL ES renderer loads ES 3.00 shaders (it used 3.20).
- The renderer logs a clear error at startup when the GPU can't render to half-float targets, which every camera needs.
- A web cook runs on the desktop: the Player on its pak takes the non-compute paths on its own (the cook has no compute shaders), and a cook no longer ships the engine's editor cache. RunChecks runs the Lean Player on a web cook with OpenGL, the Web profile, no threads and the host-driven loop all at once.

## December 2026: a Web hardware profile

- A new built-in hardware profile, **Web**: a browser tab on WebGL 2.0, built from the Xbox 360's budgets with compute off, 2048 textures and a 2 GiB heap. Pick it in Project Settings > Hardware or with `--hardware-profile Web`; enforced, it previews the coming browser build's look on the desktop (`--renderer gl` too, for its renderer).
- Profiles can carry `ShaderLimits`: samplers and uniform vectors per shader stage, draw buffers and the skinning bone palette. The Web profile sets WebGL 2.0's guaranteed minimums, and a unit test holds every engine shader and shader graph target to them.
- When an enforced profile, quality preset or look turns compute off, the log says so, and a frame that still dispatches compute work logs an error.

## December 2026: the window's placement is kept even if the game is killed

- The game's window size, position, mode and display were saved only when it quit normally; a crash or a killed process lost them. They are now saved about a second after they stop changing, the way player settings already were (resizing a window writes once).
- The developer console has `settings`: `settings set Audio.Music 0.5`, `settings Graphics.Quality`, `settings save`, `settings reset`.

## December 2026: a no-threads mode

- `--no-threads` runs the Player or a game with no thread of the engine's own: no job workers, background lane, resource loaders, render thread or file watcher. Everything runs on the main thread; assets still load over the next frames instead of all at once. It is slower, and it is how the coming browser build runs. `MitchEngine_Tests --no-threads` runs the unit tests that way, and `--job-workers 0` now means no job workers instead of one.

## December 2026: reflections with the render thread, and shared executables keep their engine

- Without compute shaders (the Xbox 360 hardware profile, or a GPU without compute), image-based lighting came out nearly black in game builds, where the render thread is on: metal lost its reflections and every surface its sky light. It now matches the single-threaded renderer.
- A shared editor or Player from another checkout now runs its own engine even when the project has an `Engine/` submodule. Before, it used the submodule's shaders and `ScriptCore`, which at another commit were missing or built for other code (shader errors, a script bridge mismatch). The log says when a project's own `Engine/` is skipped; a project's own builds still use it.

## December 2026: a lean game build

- A new Linux game configuration, `config=game_linux_lean` (`.build/Game_linux_Lean/`): Retail's code without C# scripting, audio, sockets, HTTP or child processes, and without ImGui. It links no `libnethost`, `libfmod` or `libcurl`, and only the Assbin importer of Assimp, since it plays cooked models. It is the native twin of the coming WebAssembly build. What each build may use is now set on the build target (`HasScripting`, `HasAudio`, `HasSockets`, `HasHttp`, `HasProcesses`, `HasTools`, `HasImGui`, `HasModelImport`; `Docs/Build-System.md`); a missing SDK still turns its feature off as before, and the existing configurations build exactly as they did.
- The lean build compiles no network sockets or child-process launching: `--server` and `--connect` stop the run with an error saying the build has no network sockets, and opening a file or folder from the game does nothing.
- Retail and Profile builds on Linux now link the Assbin-only Assimp too (`Tools/BuildAssimp.sh --runtime`); they never imported source models.

## December 2026: particles fade at the lens

- **Camera Fade Distance** (Particle System > Rendering, metres, 0 = off): particles fade out as they come within this distance of the camera, gone at the lens. A drifting cloud, smoke or snow system no longer puts a particle over the whole screen when one passes through the camera. Works for CPU and GPU systems and for shader graph particles (recompile a graph made before this to get it).

## December 2026: ambient occlusion on far ground

- Ambient occlusion no longer draws thin black dashes, a pixel tall, along ground a kilometre or more away. Its blur lost track of the depth there, where the depth buffer is only good to metres, and turned the pixels black; its depth tolerance now allows for the buffer's precision.
- Ambient occlusion now fades out with distance where the depth buffer is too coarse for its radius (about 230 m to 460 m with the default 0.5 m radius and a 0.1 m near plane; further with a wider radius or a farther near plane). Nearer scenes look the same.

## December 2026: cloud quality

- **Cloud Quality** (Background > Procedural Sky > Clouds; 0.25 to 4, 1 is what clouds were drawn at before): how finely the sky's clouds are drawn, for a sky that is the whole picture. Above 1 the clouds' picture has more pixels (the screen's own resolution at 4), every billow is shaded by the ones beside it, and the fine detail reaches further off. Below 1 it has fewer. The cloud pass costs about in proportion: at 5120×1440 on an RTX 4090 over a cloud sea, 1.5 ms at 1, 2.8 ms at 2 and 5.8 ms at 4. It can change while a scene plays without the clouds starting over.
- `MaxCloudQuality` in a hardware profile's or quality preset's `Caps` holds it down for players. The built-in presets now set it: Low 0.5 (clouds a little softer than before on Low), Medium 1, High 2, Ultra none; the Steam Deck profile 0.5.
- An overcast keeps its cumulus tops. Near full **Coverage** the clouds join into a deck from the base up and their tops stand out of it, where from above they were cut off flat (a sea of mesas). From below an overcast looks as it did.

## December 2026: clouds in motion

- Clouds hold up in motion. Falling or flying fast through them, a sky whose hour turns quickly, and camera cuts no longer show a dotted or smeared picture: each frame's new samples now correct the whole picture, not one pixel in four. After a cut the clouds come in soft and sharpen within about a tenth of a second.
- The cloud pass costs about half what it did (around 1.6 ms, from 2.9 ms, at 5120×1440 on an RTX 4090).
- **Heap Clearing** (Background > Procedural Sky > Clouds): keeps the heaps off the camera. None stands with any part of it inside the **Clearing Radius**, and each is there whole or not at all, so none is cut through or swells out of the air as the camera passes. **Clearing** now thins the layer only.
- Heaps come in a real range of sizes: a few broad massifs with several summits, more middling ones wider than they are tall, and small ones between, in groups with open sky between them, where they stood as a field of similar towers.
- The high deck is thin, see-through cirrus that fades out along its fibres, where it was white patches with frayed edges.
- Clouds next to a heap that isn't there (at Heaps below 100%, or inside the heap clearing) no longer show holes.

## December 2026: clouds rebuilt

- The procedural sky's clouds are new from the ground up. Cumulus are now grown as real cloud forms (a mound, turrets, flat bases) and carved with fine billows, instead of noise cut at a threshold, so they hold their shape from the ground, from the side and from above. Heaps and the far towers are the same forms at larger sizes.
- Clouds are lit across their surface: bright where they face the sun, shaded round the far side, each billow lit down one flank. Far clouds pale and warm into the air's haze.
- **Cloud Coverage** now means the share of the ground under cloud, and clouds appear one by one and grow as it rises. **Heaps** and **Convection** bring their clouds up whole.
- The high deck is drawn-out cirrus fibres.
- **Ground Color** (Background > Procedural Sky): the colour of the land the sky shows below the horizon from high up, and of the light it bounces onto the clouds' undersides.
- `--sky-settings '{"Time":17.5,"CloudCoverage":0.4}'` on the command line overrides any procedural sky field for a run (numbers with a decimal point).
- The sky's settings and their names are unchanged; scenes need no edits, but will look different.

## December 2026: cumulus heaps, high cloud and cloud shadows

- The procedural sky has three more kinds of cloud to set on a camera (Background > Procedural Sky > Clouds). **Heaps** stands cumulus congestus up from the cloud base, near the camera as well as far off, a kilometre or three across and as tall as **Heap Height**; at Coverage 0 they stand alone in a clear sky. **High Cloud** lays a thin deck far above: patches of cirrus drawn out along the wind and ripples of altocumulus. Both are 0 (off) by default, so existing skies look as they did apart from the lighting below.
- Clouds are lit with more shape: shaded sides take the blue of the sky on that side, crevices and undersides are darker, thin edges in front of the sun glow, and the smallest billows near the camera shade one another.
- **Cloud Shadows** (on by default): the clouds shade the sun where their shadows fall, so patches of shadow move over the ground and stand in fog as shafts, instead of the whole scene dimming at once when a cloud crosses the sun. It covers 4 km round the camera while the sun is more than about 6 degrees up.
- **North Offset** turns the sun, the moon, the stars and the wind round the scene, to light it from the side a shot wants without changing the time of day.
- Flying past or up through cloud no longer drags last frame's picture along: the clouds' frame history follows each cloud by its distance.

## December 2026: UI on screens in the world

- Add a **UISurface** beside a `UIDocument` and the document shows on that entity's mesh instead of over the screen: a laptop, a monitor, a sign. Its settings are the page's pixel size, which face of the box it covers (a primitive Cube's, through the material's tiling), a dp scale, the colour behind the page, and whether it takes input. The mouse works by pointing at the screen in the world (the cursor's ray from the main camera), and the keys, gamepad and `InjectUiNav` go to the page while it is up. Script view models drive it as they drive any document. Hiding the document frees the page and puts the mesh's own textures back; a scene saved meanwhile keeps its own textures. Up to 7 pages show at once. See `Docs/UI-RmlUi-and-ImGui.md`.
- For engine code: `Camera::ScreenToRay` (C#'s `Camera.ScreenToRay` now uses it), `Texture::CreateExternal` for a handle made elsewhere, and `Material::CoverTexture` / `UncoverTexture` to show a texture in a slot without changing what the material saves.

## December 2026: light clusters built on the GPU

- Where compute is available, each camera's clustered light lists are now built by three compute passes instead of on the CPU: the same lists in the same textures, so lighting looks exactly as before. In a concert venue with 42 lights and three cameras this takes the renderer's CPU time for the lists from about 0.7 ms a frame to 0.015 ms, for about 0.03 ms of GPU time a camera. `--no-gpu-light-clusters`, or GPU Light Clusters in RenderCore's inspector, builds them on the CPU as before; without compute the CPU build is used by itself. `--verify-gpu-light-clusters` compares the two builds while the game runs.

## December 2026: froxel fog on transparents

- With froxel fog on (`--froxel-fog`, the renderer's Froxel Fog switch, or a camera's `PostProcess::FroxelFog`), transparent surfaces and particles now take their fog from the same volume as the rest of the scene, so a light shaft in front of glass, smoke or a glow lies over it instead of stopping at it. It covers particles without a shader graph and Standard materials without a separate roughness map (the shader has no sampler stage left for both); other transparents keep the simpler fog. `--no-froxel-fog-forward`, or Froxel Fog On Transparents in RenderCore's inspector, turns it off for comparing. With froxel fog off nothing changes.

## December 2026: volumetric fog caps

- Two new hardware-profile and quality-preset caps for volumetric fog: `MaxVolumetricLightSamples` limits a camera's `VolumetricLightSamples` (the per-light fog march), and `MaxFroxelRows` limits the froxel fog grid's rows, and with them its columns. 0 means no cap, as for every cap. The Steam Deck profile and the **Medium** quality preset now set 4 samples and 60 rows, so a player on Medium sees slightly grainier beams and softer froxel haze; High and Ultra are unchanged. A camera on the per-step march (`VolumetricLightSamples` 0) stays on it under any cap. Both show in Project Settings > Hardware's Feature Caps table.
- Bar, box and rectangle lights in the per-light fog march (`VolumetricLightSamples`) put their samples only where their light can reach (a capsule around a bar, the box grown by its range, the front of a rectangle and its cone) instead of a sphere around them, so they come closer to the per-step march for the same samples: at 4 samples a rectangle light's error against it went from 12% to 5%. The test scene `Assets/Scenes/Tests/FogLightsCompare.lvl` has one light of each kind in fog.

## December 2026: script field undo

- Editing a C# script's field in the Properties panel is undoable: Ctrl+Z puts the old value back and Ctrl+Y redoes it, one step per drag or typed value, as for C++ components. It also works after Play stops or a hot reload, and for every field type the inspector draws.

## December 2026: hidden screens

- A render texture camera (a feed shown on an in-world screen) also skips its frames while every screen showing it is hidden behind other geometry, not only while the screens are out of shot. The renderer puts a GPU occlusion query on each draw that shows a render texture. The answers come a few frames late, so a screen that comes out from behind something can show its old picture for those frames; a camera cut renders the feeds again from its first frame. It is off by default: turn it on with `--render-texture-occlusion` or in RenderCore's inspector. It works only on Direct3D 11, Direct3D 12 and OpenGL, and has not yet been run on Direct3D. Vulkan (the Linux default) and Metal skip as before: in the version of bgfx the engine uses, Vulkan's occlusion queries stall the GPU and then crash, and Metal's are untested and may be read before they are written.

## December 2026: cheaper spot lights

- A spot light now lands only in the light clusters its cone reaches, not every cluster around its whole beam. Lit surfaces walk far shorter light lists: in a concert venue with 42 lights, mostly long narrow spots, the average list went from 32 lights to 6 and the main opaque pass took half the GPU time, with the same picture. Nothing to change in your scenes; `--cluster-spot-spheres` brings back the old lists for comparisons and `--cluster-stats` logs the main camera's list sizes.

## December 2026: clouds seen from inside and above

- The procedural sky's clouds hold up when you look level through or just over the layer (`ViewerAltitude`, a flying camera). The march now takes small steps where there is cloud and large ones through clear air, so a cloud sea has shape toward the horizon and near clouds and cumulonimbus are no longer stippled.
- A sky whose hour, cover or viewer height changes steadily no longer flickers: the clouds' frame history is kept while the sky turns and dropped only when it jumps.
- `ProceduralSkySettings::SceneUnderCloudsBeyond` (runtime, with `SceneUnderClouds`): the scene further than this from the camera lies under the cloud whatever its height, for a faked climb whose far hills would otherwise stand over the cloud sea.

## December 2026: debug panels

- **F4** in a Debug or Release game build opens a window of debug panels that your code registers: `DebugPanels::Get().Add( "Tab/Title", [this]() { ImGui::... } )` returns a handle, and the panel goes when the handle does. Each first part of the path is a tab, each panel a collapsing section. The editor shows the same panels in **View > Debug Panels**, which F4 opens and closes there as well. Retail and Profile builds leave it out; guard your panels with `#if USING( ME_DEBUG_PANELS )`. `--debug-panels` starts it open.

## December 2026: tree leaves

- MitchTree leaf cards are cut to the outline of the twig or spray they picture instead of being drawn as its whole rectangle, most of which the alpha test threw away. A full-detail card covers about half the area it did for about the same triangles (four to six where it had four), and the simplified levels' cards about a fifth less for the same two. Trees with a generated leaf texture get it without a change, and look the same. **Leaves > Fit Cards** in the MitchTree editor switches it off for a recipe.

## Late November 2026: frame time

- The graphics backend runs on its own thread in game builds. When the CPU is the limit, a frame costs the longer of your game's work and the backend's, not their sum: a heavy scene went from 4.6 to 3.3 ms a frame. `--no-render-thread`, or `"RenderThread": false` in `Engine.cfg`, goes back to one thread.
- Frames reach the screen sooner. The engine no longer queues three frames behind the GPU, and a new **Low Latency** player setting (`Graphics.LowLatency`, on by default) starts each frame just in time for the GPU instead of letting it wait in line. With the GPU as the limit, the time from a frame reading input to the GPU finishing it fell from 31 to 18 ms in one scene and from 20 to 10 ms in another, at the same frame rate. `"MaxFrameLatency": 3` in `Engine.cfg` trades that back for a few percent of frame rate.
- Scenery that moves as one (a road sliding past a stage, a platform of props) no longer has its draw data rebuilt every frame: a mesh that only moved keeps what was prepared for it. A scene of 6,400 scrolling trees spends a third less time preparing to render.
- The job workers are one per CPU core rather than one per hardware thread, sleep when there is nothing to do instead of spinning, and split loops without queueing every batch. `--job-workers N` sets the count for a run.
- Volumetric fog takes fewer steps on rays that end at a nearby surface and fewer samples where a light's beam is crossed far from its fixture, for the same picture: a fifth to a third off its cost.
- UI text no longer costs a frame the first time it shows. RmlUi builds a font's textures on first draw, several milliseconds for outlined, shadowed or glowing text; the engine now builds them when a document loads, hidden elements included. `RmlUiCore::WarmText( "..." )` adds characters beyond ASCII you will show later (lyrics, names). `SetWarmTextOnLoad( false )` turns the automatic pass off.
- Levels of detail switch at once on a camera cut (a jump to another shot, a teleport, a snap zoom) instead of cross-fading: after a cut there is nothing to fade from, and thousands of meshes fading at once cost a visible hitch. A camera that moves, however fast, still fades them. A mesh that teleports snaps too.
- Foliage and other cut-out surfaces are shaded once per pixel after the depth prepass, not once per leaf in front (Vulkan; `--cutout-depth-equal` tries it on another backend).
- A render pass you write must set its view's target (`bgfx::setViewFrameBuffer`, `BGFX_INVALID_HANDLE` for the back buffer): a view no longer draws to the back buffer by default.
- RenderDoc no longer loads by itself. Once in the process it slows every graphics call, whether or not you capture: a heavy scene ran a third faster without it. Start with `--renderdoc` (or `ME_RENDERDOC=1`) when you want F11 captures; launching from qrenderdoc still works.

## Late November 2026: scenes full of models

- Models no longer cost main-thread time every frame just for being in the scene. A model that isn't moving is skipped, and one that is has its parts prepared on the job workers. A forest of 6,400 tree models went from 7 ms a frame of render preparation to under 1 ms.
- Static model parts now join GPU-driven culling and occlusion, like plain meshes.

## Late November 2026: guitars, drum kits and wheels

- `Input::GetGamepadKind( slot )` tells a guitar, drum kit, wheel, arcade stick, flight stick or dance pad from a standard pad. They still read as pads: a guitar's frets are the face buttons and its strum bar is the dpad.
- `RmlUiCore::SetGamepadNavEnabled( false )` stops a pad navigating the game UI while it is being played.

## Late November 2026: menus from any controller

- Gamepad East is Back in the game UI: `RmlUiCore::WasUiBackPressed()` is true for a frame, for your pages to read beside Escape.
- `RmlUiCore::InjectUiNav` drives the UI from any device you read yourself (a MIDI kit, a dance mat): up, down, left, right, accept and back.
- The first dpad press on a page with nothing focused now focuses something (an `autofocus` element first) instead of doing nothing, and Up/Down no longer get stuck in a text field.
- `input-press Back` in editor flows.

## Late November 2026: long UI lists without the lag

- UI images can load in the background: `<img src="/Assets/Covers/Album.png#image-128">` decodes off the main thread at the size you ask for, and gives its memory back when it is off screen. A plain `<img>` still decodes the whole file up front.
- UI that fades or changes every frame no longer creates GPU buffers each frame (it stuttered on Vulkan).
- `--frame-log file.csv` writes each frame's time, GPU time, draw calls and per-view times.
- `<scroll-view>` tells your view model where a list is scrolled to, so a long list can keep only the rows in view (UI docs: Long lists).

## Late November 2026: images without a cook

- Runtime images: `Texture::LoadRuntimeImage` puts a .png or .jpg that was never cooked (a download, a file the player picked) on a material, in every build including shipped ones. It decodes in the background, scales to the size you ask for, builds mips, and shows grey until the image is ready.

## Late November 2026: smooth UI edges

- The game UI is multisampled (4x by default), so rotated and transformed boxes and borders no longer stair-step. Players set it with `Graphics.UIAntialiasing`; in the editor it is Game UI MSAA on the RenderCore.

## November 2026: compute shaders

- Compute shaders: `.comp` files compile, cook and hot reload like other shaders, and a `Compute` hardware cap turns them off.
- GPU particles: set a Particle System's Simulation to GPU and a compute shader moves its particles, for effects with many more of them. Anything without compute support falls back to the CPU.
- GPU particles blend Alpha too (smoke, dust): they are sorted back to front on the GPU for each camera. Screen-feed cameras can reuse the main camera's order (GPU Sort Cameras) to save the sort.

## Late October 2026: the gameplay kit

- Make your first game: two tutorials, Coin Hunt (3D) and Coin Hop (2D), built from the templates; every snippet is tested.
- A C# starter kit: health and damage, an inventory, pickups, doors that open with a key, damage zones, checkpoints, spawners and an interaction prompt. The First-Person template uses it.
- Camera rigs: virtual cameras (fixed, follow, orbit, 2D platformer) that a camera brain blends between, plus camera shake.
- AI: behaviour trees, sight and hearing, and a guard that patrols, chases and searches.
- Dialogue: Yarn-style .dialogue files with choices and variables, a stock dialogue box, localized.
- Splines: curves you draw in the World view, for paths, rails and patrols (C# Spline).
- Sequencer: event markers that call your scripts, camera cuts, audio and animation cues, copy/paste/duplicate keys, mute and lock.
- Ragdolls: build one from a skeleton in one click, knock a character down, and it blends back up.
- Play-mode tests: [GameTest] methods that load a level, play it and check the result (game-tests in the console), with simulated input: hold or tap keys, or replay a recording.
- Accessibility: subtitles and sound captions, speaker names, subtitle size and backdrop, high contrast, toggle instead of hold (sprint, crouch), and reduce motion turns off camera shake.
- Multiplayer: a dedicated server; C# replicated fields, predicted fields and RPCs; lag-compensated hits from C# (the server judges a shot the way the shooter saw it), with the player's aim sent in every command.
- Mods: content and script mods loaded from a folder, with a Mods page in the options menu.
- Play options: Simulate (play without scripts), keep a component's values after Stop, play from the scene camera, and Build & Run.
- Prefabs: double-click one to edit it alone (prefab mode), and variants that keep only their differences from a base prefab and follow its changes.
- World view: Drop to Surface (End), Shift-drag to slide objects over surfaces, V-drag to snap to vertices, a Measure tool, camera bookmarks, and grid plane, size and offset.
- Budgets: the Resource Monitor shows what each loaded asset costs in memory, biggest first, against the target hardware; and a host speed factor so a fast dev machine reads like the target.
- Rhythm games: a beat clock that follows the music's real playback position (C# BeatClock).
- Every public C# API member is documented, with a reference page (Docs/API/ScriptCore.md) and IDE tooltips.
- Editor: inspector search and lock, lock picking in the hierarchy; the command palette finds entities, assets, settings and docs; a status indicator for builds, imports and bakes, with toasts that link to the fix; undo for asset renames, moves and deletes (with a Trash), Project Settings and Prefab Apply.

## October 2026: shipping a game in C#

- Player settings: graphics quality presets, volumes, rebinding, language and accessibility, saved per player (C# Settings).
- A stock options menu every template opens with Escape / Start, built from RmlUi settings actions, gamepad-navigable.
- Save games: named slots with thumbnails and playtime, [Save] script fields, atomic background writes (C# SaveGame).
- Loading screens with real progress for background scene loads, and boot splash screens.
- Localization: string tables, a pseudo-locale that shows what isn't translated, and Window > Localization.
- C#: an event bus, await on the game clock, coroutines, timers and tweens, data assets, and a much wider API (queries, physics casts, 2D, animator, particles, audio, cameras, math, a seeded random generator).
- Render textures: cameras that render onto materials (security cameras, mirrors, screens).
- Editor: named workspaces (Scene, Animation, Shader, UI, Debug), View > Reset Layout, preferences that follow you across projects, and this page and the tour (Help > Take the Tour).

## Earlier this year

- Project Hub, templates (First-Person, Third-Person, Top-Down) and C#-only projects on the Player.
- Build Game: one command to a shippable folder with its own .NET.
- RmlUi game UI with C# view models, hot reload and gamepad navigation.

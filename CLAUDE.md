# CLAUDE.md

Guidance for Claude Code when working in MitchEngine, on its own or as a game's `Engine/` submodule.

## Documentation

Engine internals are documented in `Docs/` (index: `Docs/README.md`). Consult those docs before reading code for any engine-internal question. Opinions and priorities live only in `Docs/State-of-the-Engine.md`.

### Task routing

Read the listed doc first; each one names its key files. Paths are relative to `Docs/`.

| Task | Read first |
|------|------------|
| Orient in the codebase, module layout, frame loop, feature flags | `Architecture.md` |
| Add or change a component or core; entity IDs, filters, `World` | `ECS.md`, then `Cores-and-Components-Reference.md` for what exists |
| Anything threaded: jobs, `ParallelFor`, events | `Jobs-and-Events.md` (the threading rulebook) |
| Rendering: draw submission, views, instancing, lighting, shadows, post, AA | `Rendering-Pipeline.md` (`Depth-of-Field.md` for DoF) |
| Materials, shader cooking, a new `.frag`/`.vert`/`.comp` | `Materials-and-Shaders.md` |
| Node-based shaders | `ShaderGraph.md` |
| Terrain, foliage, procedural trees | `Terrain.md`, `Foliage.md`, `MitchTree.md` |
| Loading assets, `.meta` sidecars, resource types | `Resources-and-Assets.md` |
| File paths, mounts, `user://`, paks | `VFS.md` |
| Cooking and shipping a game | `Cooking.md`, `Building.md` |
| Projects, `--project`, C#-only projects | `Projects.md` |
| Scene and prefab JSON, component serialization | `Serialization-and-Scenes.md` |
| Game UI (RmlUi documents, view models, the UI render target) and ImGui | `UI-RmlUi-and-ImGui.md` |
| Editor: widgets, inspectors, undo, picking, play-in-editor, automation scripts | `Editor-Havana.md` |
| C# scripting: bindings, lifecycle, hot reload | `Scripting-DotNet.md`; the API reference is `API/ScriptCore.md` |
| Audio (FMOD) | `Audio.md` |
| Animation, skinning, the `Animator` | `Animation.md` |
| Physics (3D and 2D) | `Physics.md` |
| Navmesh and agents | `Navigation.md` |
| Networking and replication | `Networking.md` |
| Input actions, rebinding, gamepads | `Input.md` |
| Window, OS boundary, `Engine.cfg` | `Platform-Window-Input-Config.md` |
| A player-facing option (graphics, audio, accessibility) | `Player-Settings.md` |
| Budgets, quality caps, target hardware | `Hardware-Profiles.md`, `Look-Presets.md` |
| Save games | `Save-Games.md` |
| Localized strings | `Localization.md` |
| Sequencer, splines | `Sequences.md`, `Splines.md` |
| Mods | `Modding.md` |
| Sharpmake, build targets, third-party defines, the Nix shell | `Build-System.md`, `Development-Environment.md` |
| Deciding what to work on, maturity, known half-finished areas | `State-of-the-Engine.md` |
| Making a game on the engine from scratch | `Tutorials/First-Game-3D.md`, `Tutorials/First-Game-2D.md` |

When a change alters behaviour a doc describes, update that doc in the same change, following the conventions in `Docs/README.md` (facts only outside `State-of-the-Engine.md`, cite symbols not line numbers, the verification stamp).

## Engine Support for Game Features

Games built on the engine are expected to drive engine work. When a game feature or fix needs engine support, build it here rather than working around it in the game, and don't ask permission first. The rules:

- **Nothing game-specific in the engine.** No game names, assets or assumptions; every change has to make sense for the next project too.
- **Integrate it into the engine's systems** instead of adding a one-off flag: player settings (`Docs/Player-Settings.md`), hardware profiles, the editor inspectors, reflection/serialization, whichever apply.
- **Finish it as an engine feature:** update `Docs/` (and `Docs/WhatsNew.md` when it is user-visible) and add a test under `Tests/` where one fits.
- The game then uses the feature like any other project would.

## Platforms and Feature Flags

All changes must compile and run on Win64, macOS and Linux; UWP should not be actively broken. Guard platform- or build-specific code with `#if USING( ME_PLATFORM_* )` / `USING( ME_EDITOR )` and the other Dementia feature flags (`Docs/Architecture.md`), never raw `#ifdef`.

## Code Style

In `.cpp` files, separate function definitions with two blank lines.

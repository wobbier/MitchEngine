# MitchEngine Documentation

Technical documentation for MitchEngine — a C++20, ECS-based game engine built on BGFX, SDL2, Box3D, Recast/Detour, FMOD, and .NET 8 scripting, with a visual editor called Havana. The engine lives in this repository and is consumed as a git submodule (`Engine/`) by game projects such as Drumsmith and MitchGame.

## Doc Map

| Doc | What it covers |
|-----|----------------|
| [Tutorials/First-Game-3D.md](Tutorials/First-Game-3D.md) | **Start here to make a game**: Coin Hunt, from the First-Person template (kit pickups, a script, a HUD, a play-mode test, Build Game) |
| [Tutorials/First-Game-2D.md](Tutorials/First-Game-2D.md) | Coin Hop, its 2D twin on the 2D Platformer template (triggers, EventBus, an RmlUi HUD, a kill zone, tests) |
| [Architecture.md](Architecture.md) | Module layout, `Engine` singleton lifecycle, the verified frame loop, engine-owned vs scene-loaded cores, feature flags |
| [ECS.md](ECS.md) | `EntityID` packing, component storage, `ComponentFilter`, `World` caches and `Simulate()`, registration macros, add-a-component / add-a-core recipes |
| [Jobs-and-Events.md](Jobs-and-Events.md) | `Jobs::JobSystem` (work stealing, helping waits, `ParallelFor`), `EventManager` — **the threading rulebook** |
| [Rendering-Pipeline.md](Rendering-Pipeline.md) | `RenderCore` parallel command build → `BGFXRenderer` submit, view-ID map (editor vs game), instancing, transparency, lighting reality, camera render textures |
| [Depth-of-Field.md](Depth-of-Field.md) | Thin-lens camera controls, near/far bokeh passes, test scene and rendering checks, comparison and limitations |
| [Terrain.md](Terrain.md) | Resident terrain assets/components, heightfields, lit patches, collision, authoring tools, incremental previews, RAW exchange, recovery, source asset operations and stitched camera-driven LODs and bounded runtime detail streaming |
| [Foliage.md](Foliage.md) | Scene-owned terrain foliage, mesh palette, deterministic painting, undo, Reapply and starter playground |
| [MitchTree.md](MitchTree.md) | Procedural trees (`.mtree` recipes): the generator, levels of detail, wind and generated textures, the MitchTree editor with its live preview, the Terrain panel's Trees workspace, `tree-*` automation |
| [Materials-and-Shaders.md](Materials-and-Shaders.md) | Material hierarchy, instance batch keys, offline `shaderc` cooking via the MetaFile system |
| [ShaderGraph.md](ShaderGraph.md) | Node-based shaders: the graph model, typed stage-aware compiler, Lit/Unlit/Particle/Decal/Post Process targets, generated files and runtime binding, the Havana editor and its live previews, adding nodes and targets |
| [Resources-and-Assets.md](Resources-and-Assets.md) | `ResourceCache` load flow, `.meta` sidecars, export/cooking, eviction, resource type inventory |
| [VFS.md](VFS.md) | The mount table behind `Path`/`File`: overlay roots, `user://`, read recording (`--record-deps`), `.mpak` paks |
| [Cooking.md](Cooking.md) | `Havana --cook`: dependencies from scenes and recorded runs, what ships per platform, `AssetRegistry.json`, cooked runs |
| [Projects.md](Projects.md) | What a project is, `--project` and File > Open Project, which engine a project runs on, C#-only projects and the Player, the samples (`Samples/ScriptOnly`, and `Samples/StaticScene` for the Lean build) |
| [Building.md](Building.md) | Build Game (`Havana --build-game`, File > Build Game): build profiles, the Retail compile, scripts, cook and pak, the app-local .NET, bundled libraries and launcher |
| [Cores-and-Components-Reference.md](Cores-and-Components-Reference.md) | Catalog of every core and every component; orphaned-component list |
| [Audio.md](Audio.md) | FMOD `AudioCore`: output modes (silent automated runs), mixer buses, listener, 2D/3D sources with rolloff and doppler, overlapping one-shots, pause and lifecycle |
| [Animation.md](Animation.md) | Clip import, the `Animator` state machine (parameters, transitions, blends, events), `AnimationCore`, bone entities, GPU skinning in every pass |
| [Physics.md](Physics.md) | Box3D `PhysicsCore` and Box2D `Physics2DCore`: bodies, colliders, compound bodies, joints, character movers, fixed step + interpolation, layers, events, queries |
| [Navigation.md](Navigation.md) | Recast/Detour: `NavMeshSurface` bakes (tiled, parallel, async, saved next to the scene), areas and costs, modifiers and links, `NavMeshAgent` crowds, queries, editor and script API |
| [Networking.md](Networking.md) | NET-0..4, 8, 13: relevancy + priority + bandwidth budget, lag compensation (`NetHitbox`, `LagCompensatedRaycast`), owner prediction + rollback (`NetPredictor`), replication (`NetIdentity`, delta snapshots, `NetSchema` `.Replicated()` fields, interpolation, spawns), `BitWriter`/`BitReader`, `NetQuantize`, loopback + conditioned transports, `NetConnection` (acks, RTT, loss, reliable ordered stream), `NetSession` handshake, command frames, `NetClock` dilation, engine-owned `NetCore` |
| [Serialization-and-Scenes.md](Serialization-and-Scenes.md) | `.lvl` JSON format, prefabs, registry-name instantiation, save/load flow, versioning caveats |
| [Scripting-DotNet.md](Scripting-DotNet.md) | CLI script builds, hostfxr bootstrap, script lifecycle, hot reload, the generated API (`ScriptAPI.def`), C# side, platform status, add-a-binding recipe |
| [API/ScriptCore.md](API/ScriptCore.md) | The C# scripting API reference, generated from the XML doc comments (CS-10, `Tools/CheckScriptDocs.py --markdown`) |
| [UI-RmlUi-and-ImGui.md](UI-RmlUi-and-ImGui.md) | RmlUi game UI (documents, inline actions, C# view models, navigation, hot reload, Ultralight migration) and ImGui |
| [Editor-Havana.md](Editor-Havana.md) | `EditorApp`/`Havana`, widgets, command/undo system, entity picking, play-in-editor lifecycle |
| [Input.md](Input.md) | Action maps (`.inputactions`): contexts with priority and consumption, control paths, composites, rebinding and overrides; gamepads (hotplug slots, deadzones, rumble) |
| [WhatsNew.md](WhatsNew.md) | Release notes, newest first (Help > What's New in the editor) |
| [Localization.md](Localization.md) | String tables per language (`Assets/Localization/<code>.json` over the engine's), RmlUi text translation, C# `Loc`, the `qps` pseudo-locale, the missing-string report and the editor's Localization window |
| [Save-Games.md](Save-Games.md) | Save slots in `user://Saves`: world snapshots with `[Save]` script fields, metadata and thumbnails, atomic async writes, queued loads, migrations; C# `SaveGame` |
| [Player-Settings.md](Player-Settings.md) | The player's settings in `user://Settings.json`: quality presets, bus volumes, persisted rebinds, language, accessibility, game values; C# `Settings`, hermetic automated runs and `--user-dir` |
| [Hardware-Profiles.md](Hardware-Profiles.md) | Target hardware profiles ("Xbox 360", "2004 PC"): frame, memory and draw budgets measured every frame, editor and HUD verdicts, enforced GPU feature caps, perf-report budgets |
| [Platform-Window-Input-Config.md](Platform-Window-Input-Config.md) | `IWindow`/`SDLWindow`, dual input contexts, `EngineConfig` persistence — the OS boundary |
| [Development-Environment.md](Development-Environment.md) | Engine-owned Linux SDK environment, private project extensions, VS Code F5 |
| [Build-System.md](Build-System.md) | Sharpmake project graph, target matrix, ThirdParty-existence feature defines, flake.nix, tools |
| [State-of-the-Engine.md](State-of-the-Engine.md) | **Opinions live here**: maturity scorecard, platform matrix, half-finished inventory, improvement themes, priorities |

**Suggested reading order:** to *make a game*, do a tutorial first. To learn the engine, start with [Architecture.md](Architecture.md), then [ECS.md](ECS.md) and [Jobs-and-Events.md](Jobs-and-Events.md) — nearly everything else builds on those three. [State-of-the-Engine.md](State-of-the-Engine.md) is the executive summary of where things stand.

## Conventions

These rules apply to every doc in this directory:

1. **Facts vs opinions.** Every doc except `State-of-the-Engine.md` is factual: what the code does today, including its limits and sharp edges (each doc's *Caveats & Fragility* section). All opinionated assessment — what should change, priorities, maturity ratings — lives **only** in `State-of-the-Engine.md`.
2. **File references** are backticked repo-relative paths from the engine root, e.g. `Source/Engine/Engine.cpp`. Files living in the *game* repo (which embeds this engine at `Engine/`) are referenced with a `../` prefix, e.g. `../flake.nix`. A checked reference must contain at least one `/` — bare backticked filenames (`imgui.h`) are just names, not checked references. This makes stale references scriptable to detect:
   ```bash
   # run from the engine root
   grep -rhoE '`[A-Za-z0-9_. -]+(/[A-Za-z0-9_. -]+)+\.(h|cpp|cs|md|json|nix|lvl)`' Docs/ | tr -d '`' | sort -u \
     | while read -r p; do [ -e "$p" ] || echo "MISSING: $p"; done
   ```
3. **Cite symbols, not line numbers.** Behavioral claims name a function, class, or constant (`kClearView`, `World::Simulate`) so they survive edits and stay greppable.
4. **Diagrams** are Mermaid, at most ~2 per doc, restricted to GitHub-supported types (`flowchart`, `sequenceDiagram`, `classDiagram`, `stateDiagram-v2`, `quadrantChart`), no `%%{init}%%` directives. After editing a diagram, validate that every block still renders:
   ```bash
   # run from the engine root; a parse error prints FAIL for that block
   tmp=$(mktemp -d)
   awk -v dir="$tmp" '/^```mermaid/{n++; f=sprintf("%s/d%02d.mmd", dir, n); next} /^```$/{f=""} f{print > f}' Docs/*.md
   for f in "$tmp"/d*.mmd; do
     nix run nixpkgs#mermaid-cli -- -i "$f" -o "${f%.mmd}.svg" --quiet >/dev/null 2>&1 || echo "FAIL: $f"
   done
   ```
   Known label traps (both hit during validation): `stateDiagram-v2` transition labels cannot contain `::` (write `World Start`, not `World::Start`), and `sequenceDiagram` treats every `;` as a statement separator — including the one terminating an HTML entity like `&lt;` — so keep entities and semicolons out of message text.
5. **Verification stamp.** Each doc opens with `> Verified against engine commit <hash>, <date>.` If you change engine behavior a doc describes, **update the doc and its stamp in the same change** — source wins over docs on conflict, but a known-stale doc is worse than none.
6. **Template** (factual docs): Summary → Overview → Key Files → How It Works → How to Extend (where applicable) → Caveats & Fragility → Related Docs.

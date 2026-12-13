# Modding

> Status: MOD-1 (manifest, discovery, resolver, VFS layers), MOD-2 (per-mod script assemblies) and MOD-3 (net-required mods in the handshake), MOD-6 (the options menu's Mods tab) and MOD-7 (the load-time scan), 2026-10-30.
>
> Updated 2026-12-13 (engine da29cf9f + working tree): mods are VFS layers (misses land in the game, Raw skips them); the editor mounts the project's own mods.

## Overview

A mod is a folder with a `mod.json`. Its files mount over the game's as a VFS layer, so a mod's `Assets/Textures/Sprites/Crate.png` replaces the game's for every logical path that names it. Nothing is copied or patched.

**Mods are trusted.** They run with the same rights as the game, and MOD-2's assemblies get full .NET, so only install mods you trust.
- **What the scanner (MOD-7) does:** `ModScanner` reads each mod assembly's metadata before it loads, without running anything. It logs the assembly `verified`, or a `Mods: X.dll is unverified` warning listing what it reaches: P/Invoke methods, `Process`, `Reflection.Emit`, `NativeLibrary` / `Marshal`, direct file I/O (`File`, `Directory`, `FileStream`...) or sockets / HTTP.
- **What it doesn't do:** it's a label, not a sandbox. Unverified mods still load, and reflection over strings can reach anything.

## Key Files

| File | What |
|---|---|
| `Source/Mods/ModManifest.h` | `mod.json`, `SemVer`, `VersionRange` |
| `Source/Mods/ModResolver.h` | `ModSettings` (the player's order and disabled list) and `ModResolver::Resolve` |
| `Source/Mods/Mods.h` | `ModManager`: discovery, resolving, mounting (`Apply`) |
| `Modules/ScriptCore/Source/Mods/ModScanner.cs` | MOD-7: the load-time metadata scan (`Generators.Tests/ModScannerTests.cs`) |
| `Source/Engine/EngineVersion.h` | `kEngineVersion`, which a mod's `"engine"` range is checked against |
| `Tests/Source/ModResolverTests.cpp` | Ranges, manifests, ordering, cycles, dependencies, VFS layering |
| `Tests/Mods/BlueCrates/` | A texture-override test mod. RunChecks' "Mods" step captures Physics2D with it (`Tests/Mods/Reference/`) |
| `Tests/Mods/ExampleMod/` | A script mod: `ExampleMod.Spinner` in `ExampleMod.dll` (MOD-2) |

## mod.json

```json
{ "id": "com.example.tinted-crates", "name": "Tinted Crates", "version": "1.2.0",
  "engine": ">=0.1 <1", "dependencies": { "com.example.core": "^1.0" },
  "loadAfter": [ "com.example.textures" ], "loadBefore": [], "assemblies": [ "TintedCrates.dll" ],
  "netRequired": false }
```

- **`id`:** required, with no spaces or slashes.
- **Versions:** `1`, `1.2` or `1.2.3`; pre-release and build suffixes are ignored.
- **Ranges:** space-separated comparators that must all hold:
  - `*` matches anything;
  - `>=1.2`, `>1.2`, `<2`, `<=2.1` and `=1.2.3` compare;
  - `1.2` means `>=1.2.0 <1.3.0`;
  - `^1.2.3` keeps the same major (for `0.x`, the same minor);
  - `~1.2` keeps the same minor.

## How It Works

- **Discovery:** every folder with a `mod.json` directly under:
  - `<project>/Mods`;
  - `user://Mods`;
  - any `--mod-dir <folder>`, searched first.

  Folders are taken in name order, and the first of two mods with one id wins.
- **The player's choices:** `user://Config/Mods.json`, `{ "Order": [ ids ], "Disabled": [ ids ] }`. A mod the file doesn't name is enabled and goes after the named ones.
- **Resolving** (`ModResolver::Resolve`):
  - **What's dropped:** disabled mods, mods whose `engine` range doesn't hold `kEngineVersion`, and mods with a dependency that's missing, disabled, dropped or outside its range. A drop cascades to whatever depended on the dropped mod.
  - **Ordering:** dependencies and `loadAfter` targets come first, and `loadBefore` targets later. Ties follow the player's order. Mods caught in a cycle, or depending on one, are dropped.
  - **Reporting:** every drop is a `Mods:` warning naming the mod and the reason.
- **Mounting:** each loaded mod's folder mounts read-only at the VFS root with priority 200 + its place in the order. That's above the game (100) and a pak (150), so later mods win over earlier ones. A mod is a *layer* (`Docs/VFS.md` → Mounts): new files land in the game and `user://`, never in a mod's folder, and Raw paths (`Engine.cfg`, the asset watcher, `ProjectSettings`) name the game's own files. A file the mod already has resolves into the mod's folder, so saving it (a scene opened in the editor) writes it in place.
- **When:** game builds apply mods in `Engine::Init` once `user://` is known; `--no-mods` skips them. The editor applies the project's own mods (`<project>/Mods`: content the project ships as mods, such as a campaign, is there to open and save in place) and the player's (`user://Mods`, `--mod-dir`) only with `--mods`; `--no-mods` skips them too (`ModManager::SearchDirectories`).

## The Mods tab (MOD-6)

The stock options menu (`Assets/UI/Options/Options.rml`) has a **Mods** tab, built from `data-options="mods"` (`Source/UI/Rml/RmlSettings`).
- **Rows:** one per discovered mod, in the player's order: name and version, an On/Off toggle (`mod-toggle:<id>`), Up / Down (`mod-move:<id>|±1`), and its state. The state is Loaded, why it didn't load (the resolver's reason), or "Loads / Unloads after a restart" when the player's choice differs from what's running.
- **Applying changes:** changes write `user://Config/Mods.json` and apply at the next start (mods mount in `Engine::Init`).
- **Tests:** `Mods01Toggle` / `Mods02Restart` turn the BlueCrates test mod off and check it didn't load on the next launch. Their headers carry `--mods --mod-dir Engine/Tests/Mods`, which RunEditorFlows passes on. `assert-mod-loaded <id> | 0/1` checks what loaded.

## Caveats & Fragility

- **The editor's asset browser** lists the game's `Assets` (a Raw path), so a project mod's files are opened from disk or by path, not browsed.
- **Only folder mods so far.** Zip and `.mpak` mods (the design's other forms) aren't discovered yet.
- **Script assemblies (MOD-2):** each DLL in `assemblies` (relative to the mod's folder) loads after the game's `Game.Script`, in load order.
  - **Isolation:** each mod gets its own collectible `GameScriptALC`, which resolves `ScriptCore` and the game's `Game.Script` from the game, so mod scripts can use the game's classes.
  - **Names:** `ScriptRegistry` finds scripts by full name first. A short name only works while it's unique; when it isn't, the game's class wins and a warning names the rest. Scenes and the editor call a clashing script by its full name (`ScriptRegistry.NameOf`): `ExampleMod.Spinner` next to the game's `Spinner`.
  - **Hot reload:** a hot reload of the game's scripts reloads the mods' assemblies too, since they're built against them, and live scripts carry over by full name.
  - **Building one:** build a mod's assembly against `ScriptCore.csproj` and the game's scripts without copying either; `Tests/Mods/ExampleMod/ExampleMod.csproj` shows how.
  - **Test:** RunChecks' "Mod scripts" step runs `Assets/Scenes/Tests/ModScriptTest.lvl` with it.
- **`netRequired` (MOD-3):** the loaded mods marked `netRequired` go into the session handshake as `id@version` (`NetVersion::Mods`; `ModSet` hashes them). A client whose set differs is turned away with the differences, e.g. `version mismatch: mods (the server needs com.example.weapons@2.0.0; you also have com.example.hats@1.0.0)`. Cosmetic mods leave the flag off and can differ between players.
- **Cooked side files:** an override texture's `.dds` and `.meta` are written next to it in the mod folder, the first time it's cooked.
- **`kEngineVersion` is set by hand** (0.1.0) until ME-267 stamps builds.

## Related Docs

- [VFS.md](VFS.md): mounts and priorities.

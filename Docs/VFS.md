# Virtual Filesystem (VFS)

Logical paths in, bytes or physical locations out. The VFS owns the question "where does
`Assets/Foo.png` actually live?" that `Path` used to answer with hardcoded roots.

Code: `Modules/Dementia/Source/VFS/` (`VFS.h`, `Mount.h`, `DirectoryMount.cpp`).
Tests: `Tests/Source/VfsTests.cpp` (layers: "a read-only layer (a mod) serves reads, but misses and primary-only lookups go to the root below").

## Mounts

A mount is `{ prefix, source, priority, writable, display prefix }`:

- **Prefix** — the logical namespace it serves: `""` for the overlay roots, `user://` for
  per-user state. Scheme-shaped prefixes (`name://`) match exactly; `""` serves every
  scheme-less path. A folder prefix ending in `/` (`VFS::kEnginePrefix`, `"Engine/"`) serves
  only the scheme-less paths spelled under it, relative to the folder, alongside the `""`
  mounts in priority order.
- **Source** — an `IMountSource`: `DirectoryMount` (a directory on disk) or `PakMount`
  (one `.mpak`, read-only; VFS-3). Memory sources follow behind the same interface.
- **Priority** — higher wins. Mounts sharing a prefix overlay each other: resolution walks
  them highest-first and the first hit answers. A miss lands on the highest-priority writable
  mount that yields a physical location (paks serve bytes but host no files), which is where a
  write to that logical path would go; only when no writable mount serves the path does it land
  on a read-only one.
- **Layers** — a read-only directory mount (a mod, `Docs/Modding.md`) is a layer over the
  roots. It answers reads like any mount, and a file it has resolves into its folder (so the
  editor saves that file in place), but misses land below it and primary-only lookups pass over
  it. Paks are read-only too, but not layers: they have no physical location and stay primary.
- **Display prefix** — what `Path::GetLocalPath` shows (`"Engine/"` on the engine root), so
  local paths keep round-tripping through scene serialization unchanged.

The defaults reproduce the historical two-root resolver and are installed lazily on first use:

| Prefix | Source | Priority | Notes |
|---|---|---|---|
| `Engine/` | `<engine>` | 101 | Only when the engine isn't `<cwd>/Engine`; see below |
| `""` | `<cwd>` (the game root) | 100 | Writable; where misses land |
| `""` | `<engine>`, normally `<cwd>/Engine` | 0 | The engine fallback; displays as `Engine/...` |
| `user://` | `<cwd>/.tmp/User` | 0 | Dev default; see below |

`VFS::SetDefaultRoots( game, engine )` points them elsewhere and reinstalls them (`GetGameRoot`
and `GetEngineRoot` report them). `Project::InitFromCommandLine` calls it at startup with the
project and its engine (`Docs/Projects.md`). When the engine sits outside the project, as for a
C#-only project running on the editor's engine, the `Engine/` mount makes `Engine/...` spellings
(engine shaders, tools, `Engine/Assets/...` references) resolve to the engine's own files, the
way the project's `Engine/` subfolder serves them otherwise. It sits above the game root so
primary-only lookups (`Path`'s Raw flag) find it first. Reads through it are recorded in their
overlay spelling (`Assets/...`), and writes to `Engine/...` land in the engine.

The mount table is an immutable snapshot swapped under a lock; `Resolve` copies the
snapshot pointer and walks it lock-free, so a remount never races loader threads mid-resolve.

## `user://`

The per-user writable root — player settings, save games, and the shipped build's
`Engine.cfg` user state (`EngineConfig::DefaultUserStatePath()` is `user://Engine.cfg`
outside the editor; the editor keeps `.tmp/Engine.user.cfg`).

Physical location:

- **Editor / tools / unattended runs** — `<cwd>/.tmp/User`, repo-local and gitignored, so
  dev machines and automation stay hermetic.
- **Shipped (attended) game runs** — `SDL_GetPrefPath( ProductOrg, ProductName )`
  (e.g. `~/.local/share/<Org>/<Name>/`), mounted in `Engine::Init`. The identity comes from
  `ProjectSettings` (`Assets/Config/ProjectSettings.json`, `Product` block); changing it
  orphans players' saved state. Unattended runs never call `SDL_GetPrefPath` (it creates the
  directory) and never read the player's `user://Engine.cfg`, keeping captures deterministic.

Writes through `File::Write` / `VFS::WriteText` create missing parent directories.

**Flushing user writes (WEB-14).** Every write through `VFS::WriteText` that lands under
`user://` (the logical form, and the `Path` form behind `File::Write` when the path is under the
user root) notes itself; code that changes user files another way calls `VFS::NoteUserWrite`
after it (the renames in `PlayerSettings::Save` and save games' atomic writes, a deleted save
slot). `VFS::FlushUserWrites` runs the hook set with `VFS::SetUserFlushHook` once if anything was
noted since the last flush; the engine calls it at the end of every `Engine::Tick` and in
`Engine::EndRun` after the last saves. A platform whose files persist only once synced (a
browser's IndexedDB) installs the hook; natively none is installed and a flush does nothing.
`NoteUserWrite` is thread safe (save games write on the background lane); the hook runs on the
main thread.

## Resolution (what `Path` does now)

`Path( logical )` normalizes slashes, then:

1. **Absolute paths** (leading `/`, or a drive `:` on Windows) bypass the mounts entirely. Their local path is only the tail from `Assets` on, so an engine file's loses its `Engine/`. Reads through such a `Path` (`ReadText` / `ReadBytes` / `VfsFileStream`) therefore take the named file whenever the tail resolves to a *different* loose file (`VFS::NamesOtherLooseFile`). Otherwise a stale game-side `Assets/X.meta` would shadow `Engine/Assets/X.meta` when the engine asset re-exports (ME-303). Pak hits stay authoritative.
2. **Scheme paths** (`user://...`) resolve through that scheme's mounts. An unknown scheme
   falls back to the `""` roots, like any relative path always has.
3. **Relative paths** walk the `""` mounts by priority: the game root, then the engine root.
4. **Legacy rewrite**: a missing `Engine/Assets/...` retries as `Assets/...`, so writes
   against engine content land in the project, not the engine.

The local path (`Path::GetLocalPath`) is the answering mount's display spelling, not a search
of the physical path for it. Usually it is the physical path's tail and `GetLocalPath` views
into `FullPath`; when it is not (an engine read through the `"Engine/"` mount is
`<engine root>/Assets/X` on disk and `Engine/Assets/X` locally), `Path` keeps it in
`LocalPathStorage`. So an engine checkout under any folder name keeps its engine local paths,
and `--record-deps` notes its fonts and configs (ME-494: the old substring search only found
`Engine/Assets/X` inside folders whose names ended in "Engine").

`Raw = true` consults only the highest-priority matching mount that isn't a layer (no
fallback, no rewrite) — it means "this literal location, relative to the game root", so
`Path( "Assets/Config/Engine.cfg", true )` and the asset watcher's `Path( "Assets", true )` name
the game's own files however many mods are mounted.

Two deliberate changes from the legacy resolver, both only reachable with inputs that don't
occur in content: absolute paths that don't exist no longer fall back into the engine tree
(they stay as given), and `<junk>/Assets/...` relative paths no longer find the engine copy.
`VfsTests.cpp` holds a verbatim copy of the legacy algorithm and golden-tests the VFS against
it for every file in both `Assets` trees, in both spellings.

## Reads and writes

`File::Read` / `File::Write` go through `VFS::ReadText` / `VFS::WriteText`, and every runtime
loader reads through the same seam (VFS-2): textures, models (and their vertex caches),
shader binaries, terrain assets/heightmaps/sources, navmeshes, sequences, trees, shader
graphs, ImGui fonts, RmlUi documents/stylesheets/fonts, and FMOD (system-level file callbacks pulling
chunks through `VfsFileStream`). `VfsFileStream` is the chunked-read surface for consumers
that stream instead of loading whole files; it reads a window of a physical file through
`IMountSource::GetStreamWindow` — the whole file on directory mounts, the entry's slice of
the archive on pak mounts — so positions are always entry-relative and FMOD streams straight
out of a pak. The deliberate exceptions — the terrain stream archive and texture cache
(random access over huge files) and editor/diagnostic I/O — are allowlisted with reasons in
`Engine/Tools/LintRuntimeIO.py`, which RunChecks and CI run to ban new raw `ifstream`/`fopen`
reads in runtime code. The lint finds the engine from its own location, so it checks the same
files from a game root and from an engine checkout's root; it prints how many files it checked
and fails when that is none.

`ResourceCache` keys on logical paths (`ResourceCache::CacheKey`: the local spelling trimmed
to the last `Assets`), so a logical request and any mount's resolution of it share one cache
entry — an override replaces the resource instead of duplicating it, and the FileWatcher's
physical change paths map back through the same normalization.

`VFS::Enumerate( dir, recursive, visitor )` merges entries across mounts: higher priority
wins duplicates, and the visit is sorted.

## Recording reads (`--record-deps`)

`VFS::SetRecordingReads( true )` makes every successful read through a mount (`ReadText`,
`ReadBytes`, `VfsFileStream::Open`) note the logical path it served, in the overlay spelling:
engine content read as `Engine/Assets/X` is noted as `Assets/X`, the path a cooked tree or pak
serves it under. Misses, existence probes, `user://` state and absolute paths outside the mounts
aren't noted. Any run takes `--record-deps <file>`: recording starts in `Engine::Init` and the
run writes `{ "Version": 1, "Reads": [...] }` when it exits (`Source/Tools/Cook/
CookDependencies.h`). The cooker ships what a recorded run read, which catches the assets
scripts and engine code load by string paths no scene names. Models read their `.assbin` cook
through the VFS too (`ReadFileFromMemory`), so a cook served by a pak loads.

## Paks (`.mpak`, VFS-3)

One file carrying a logical tree: a header, raw entry blobs, then the entry table (paths are
forward-slash, case-preserved). `Mpak::Write` streams entries from a provider;
`Mpak::WriteFromVfs( pak, roots )` packs what the VFS serves under each logical root — so the
game-over-engine overlay bakes in at pack time — and the `pack-assets out.mpak | root,root`
edscript command drives it from a flow or a headless editor run. `PakMount::Open` parses the
table; every read opens its own window on the archive, so loader threads never share stream
state. `VFS::MountPak( prefix, pak, priority )` mounts one, and the game mounts `--pak
<file>` at priority 150 before project settings load, so a working directory with no
`Assets/` still serves every logical path (`VfsTests.cpp` round-trips bytes, stats,
enumeration and windowed streams; a packaged Lighting run reproduces the showcase reference).
Dependency-aware packing is the cooker's job: `Havana --cook --pak <file>` packs exactly what
the scenes need, sources stripped (`Cooking.md`); `pack-assets` stays for packing named roots
wholesale. A cooked tree or pak carries `AssetRegistry.json`, and `Engine::Init` loads it right
after the `--pak` mount (`CookedAssets`): a stat-only mount at priority -1000 answers that the
stripped sources exist, without serving bytes. Without `--pak`, a `Game.mpak` beside the
executable mounts the same way (`CookedAssets::kShippedPak`): that is how a Build Game output
serves its content from any working directory (`Building.md`). `VFS::Unmount( source )` drops one
mount.

The layout, all little-endian: `Mpak::Header` (24 bytes, written as the struct: `MPAK`, u32
version 1, u64 table offset, u64 entry count), the blobs, then per entry a u16 path length, the
path, u64 offset and u64 size. No field follows the native word size; `FormatGoldenTests.cpp`
pins the exact bytes of a two-entry pak (and `static_assert`s the header's offsets) so a
32-bit target (wasm32) writes and reads the same files (WEB-19).

## Roadmap

- **VFS-3 leftovers** — retail reads only paks, mods and `user://`; the terrain stream
  archive and texture cache adopt `GetStreamWindow` (they still random-access physical
  files, allowlisted in the lint); per-entry compression flags.
- **Mods** mount at priority 200 + load order (MOD-1).

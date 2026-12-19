# Resources and Assets

All asset loading funnels through the `ResourceCache` singleton: a thread-safe, string-keyed map of `SharedPtr<Resource>` with synchronous loading plus **background loading** for textures, models, shaders and resident terrain, `.meta` JSON sidecars per asset (carrying asset GUIDs), and an editor/tools-only cook step (`Export()`) that compiles sources (`.png`, `.fbx`, `.vert`…) into runtime formats (`.dds`, `.assbin`, `.<platform>.bin`). Unreferenced resources are kept alive for a grace period, and tools builds hot reload assets when files change. Images that are never cooked (downloads, the player's own files) load as **runtime images**: a `.png` / `.jpg` decoded in the background in every build. This doc covers the load flow, async loads, runtime images, the metadata/cook system, hot reload, the resource type inventory, and how to add a new type.

> Verified against engine commit dab803a2, 2026-10-08; model import (animation and skin data) against 07617c5f, 2026-10-09; pass-through assets against afce7083, 2026-10-09; async loading against 4d4de548, 2026-10-10; async shader loads against 488b07f1 plus the non-blocking shaders change, 2026-10-16; terrain resources against `73fbac9d` plus the resident terrain change, 2026-10-18; render textures against 89e036be plus the render texture change, 2026-10-29; runtime images, `ReloadAsync` and the upload budget against c0a89290 plus the ME-423 change, 2026-11-27.

## Overview

A `Resource` is anything constructed from a `Path` with a `Load()` override. `ResourceCache::Get<T>(path)` loads on the spot; components call it directly during deserialization (prefab JSON…), so a cold `Get<ModelResource>` reads and builds the model on the calling (main) thread. `GetAsync<T>(path)` returns at once and loads types that support it on loader threads. Textures (material, model and particle textures, asset-browser thumbnails) and models (`Model` components) load this way, so a scene's assets no longer block its first frame. A 2K texture cost about 30 ms of main-thread time before and costs under 0.1 ms now. Shaders load this way too (`Docs/Materials-and-Shaders.md`). Sound clips open in the background through FMOD's own non-blocking loader instead, and audio also has a streaming option (see `Docs/Audio.md`).

Cooking is driven by metadata, not by a build step: in `ME_TOOLS` builds, `Get` checks whether the asset's compiled twin exists / whether the source changed, and shells out to the appropriate compiler on the spot. Shipped (non-tools) builds only ever read the compiled files, except for runtime images (below), which are decoded from the image file itself in every build. A shipped build's content comes from the dependency cooker (`Havana --cook`, `Docs/Cooking.md`). It ships the compiled twins without their sources or `.meta` files and folds the import settings and GUIDs into `AssetRegistry.json`, which `LoadMetadata` and `AssetDatabase` read in cooked runs.

## Key Files

| Path | Role |
|------|------|
| `Modules/Dementia/Source/Resource/ResourceCache.h` | `Get<T>` template — the whole load/cook decision tree |
| `Modules/Dementia/Source/Resource/ResourceCache.cpp` | `Dump`, `TryToDestroy`, `LoadMetadata`, the async loader threads (`PumpAsyncLoads`, `WaitForAsyncLoads`, `CompleteLoad`), tools-only `FindByName` |
| `Modules/Dementia/Source/Resource/Resource.h` | Base class: `Load`, `Reload`, the async split (`SupportsAsyncLoad`, `LoadAsync`, `FinishAsyncLoad`), `IsLoading`, `HasLoadFailed`, `Metadata`, `FilePath` |
| `Modules/Dementia/Source/Resource/MetaFile.h` | `MetaBase` — sidecar contract: `Export()`, `GetExtension2()`, `FlaggedForExport` |
| `Modules/Dementia/Source/Resource/MetaRegistry.h` | Extension → metadata factory map, `ME_REGISTER_METADATA` |
| `Modules/Dementia/Source/Resource/AssetMetaCache.h` / `.cpp` | Timestamp cache backing the "was it modified" check |
| `Modules/Moonlight/Source/Graphics/Texture.h` / `Modules/Moonlight/Source/Graphics/Texture.cpp` | Texture resource + `texturec` cook; `Texture::LoadRuntimeImage`; `Texture::CreateExternal` (a non-owning texture over a handle made elsewhere, e.g. a UI surface's target) |
| `Modules/Moonlight/Source/Graphics/RuntimeImage.h` / `Modules/Moonlight/Source/Graphics/RuntimeImage.cpp` | Runtime images' CPU half: header check, decode, area downscale and mips in linear light (no GPU, any thread) |
| `Modules/Moonlight/Source/Graphics/ModelResource.h` / `Modules/Moonlight/Source/Graphics/ModelResource.cpp` | Assimp model resource + `assbin` cook |
| `Modules/Moonlight/Source/Graphics/ShaderFile.h` | Shader binary resource + `shaderc` cook (see `Docs/Materials-and-Shaders.md`) |
| `Source/Resources/JsonResource.h`, `Source/Resources/SoundResource.h` | Engine-side resource types |

## How It Works

### `Get<T>` decision tree

```mermaid
sequenceDiagram
    participant C as Caller (main thread)
    participant RC as ResourceCache
    participant MR as MetaRegistry
    participant Tool as External compiler (shaderc/texturec/assimp)
    C->>RC: Get<T>(path)
    RC->>RC: m_resourceStack.find(path.FullPath)
    alt cache hit
        RC-->>C: dynamic_pointer_cast<T> (null if T mismatches!)
    else miss
        RC->>MR: LoadMetadata(path) — factory by file extension
        MR-->>RC: MetaBase subclass (or null if extension unregistered)
        RC->>RC: compiledFileExists? (path + "." + GetExtension2())
        opt ME_TOOLS && (FlaggedForExport || !compiledFileExists)
            RC->>Tool: metaFile->Export() — shell out, blocking
            RC->>RC: metaFile->Save(), AssetMetaCache::Update
        end
        RC->>RC: construct T(path, args...), SetMetadata, T::Load()
        RC->>RC: m_resourceStack[FullPath] = res
        RC-->>C: SharedPtr<T>
    end
```

Details that matter:

- **Cache hits skip everything** — no metadata check, no export check, and the result is `dynamic_pointer_cast<T>`: calling `Get<Texture>` on a path already cached as another type returns **null silently**.
- The missing-file paths differ: source missing + compiled missing + not flagged → `YIKES("Failed to load resource: …")` and a null return; source missing but compiled present → logs `"Shit don't exist bro: …"` and **continues** (loads from the compiled file).
- `ResourceCache::CacheKey` uses forward slashes and the logical asset path across mounts. It folds interior `./` and `../` segments under `Assets/` so a model-relative texture and a direct request share one load and one cook. This is lexical and does not require a disk lookup.
- On Win64, `PlatformUtils::SystemCall` passes the tool directory to the child process. Parallel texture cooks leave the game's working directory unchanged.

### Async loads

`GetAsync<T>` runs the same decision tree up to the load. For a type whose `SupportsAsyncLoad()` is true, the resource is then cached and marked loading (`IsLoading()`), and it is queued:

1. A **loader thread** runs `LoadAsync()`, the CPU part (file IO and decoding; no GPU calls, no engine state). There are a few loader threads (a quarter of the cores, 1–4), separate from the job workers, so frame jobs never wait behind a file read.
2. The **main thread** runs `FinishAsyncLoad()` (the GPU upload). The engine calls `PumpAsyncLoads()` every frame before the late update and render, which finishes completed loads for up to 2 ms and up to the upload budget, always at least one.
3. The resource is then ready, or `HasLoadFailed()` (logged).

Rules:

- **`Get` always returns a loaded resource.** A `Get` of a path that is still loading finishes it on the spot: it runs the background part itself if no loader thread has started it, or waits for it. `CompleteLoad(resource)` does the same explicitly; hot reload uses it before `Reload()`.
- **Consumers must tolerate not-yet-loaded resources.** The renderer binds neutral fallbacks for a texture whose `TexHandle` isn't valid yet, and the asset browser shows the type icon until a thumbnail arrives.
- **`WaitForAsyncLoads()`** finishes everything and helps with queued loads (loading screens). It runs every background part first, then the main-thread parts **in request order**, so GPU objects (and their handles, which feed batch keys and draw order) are created in the same order every run. Deterministic runs (`--frame-time`) call it every frame instead of pumping, so captures never depend on IO timing. `PumpAsyncLoads` finishes in completion order, except that a budgeted upload that has to wait (below) is passed by the loads behind it that fit.
- **Uploads can be budgeted by size.** bgfx runs single-threaded, so the copy to the GPU happens inside `bgfx::frame()` on the main thread, after the pump and outside its 2 ms. A resource may report what it is about to upload (`Resource::GetPendingUploadBytes`), and one pump leaves a load that would take it over `SetAsyncUploadBudget` (`kDefaultAsyncUploadBudget`, 8 MiB; 0 turns the limit off) for the next pump, and carries on with the ones that fit. A burst of such loads then spreads over frames instead of uploading in one. The first budgeted load of a pump always goes through, however large. Today only runtime images report their size; cooked textures, models and shaders report 0, are never held back, and finish past any runtime images that are waiting. `WaitForAsyncLoads` ignores the budget.
- **No loader threads in the no-threads mode** (`--no-threads`, `Jobs::IsNoThreads`; `Docs/Jobs-and-Events.md`). `GetAsync` still queues and returns at once, and `PumpAsyncLoads` first runs the queued background parts on the main thread, in request order, for up to its time budget (always one), then finishes them as above (so a pump can take up to twice its budget). An asset therefore arrives over the next frames, as with threads, but only while something pumps: code that polls `IsLoading()` without the engine's frame (or a `PumpAsyncLoads` / `WaitForAsyncLoads` of its own) waits forever. `WaitForAsyncLoads` and `CompleteLoad` already run queued loads on the caller; tools builds' reimports run one export per `PumpReimports`, and all of them in `WaitForReimports`. `GetPoolThreadCount()` is 0.
- **`ReloadAsync(resource)`** loads a resource again in the background, on the same object: `LoadAsync` on a loader thread, then `FinishAsyncLoad` on the main thread, with `IsLoading()` true in between. Only resources that say they can (`Resource::SupportsAsyncReload`: runtime images; cooked and render textures reload through `Reload()` and hot reload). A load that failed is tried again; a loaded runtime image picks up its changed file, keeps its old image until the new one is uploaded, and keeps it (with `HasLoadFailed()` set) when the new load fails. It returns false while the resource is still loading. Components that check the load state before drawing (`SpriteRenderer`, `Decal`, `Tilemap`) stop showing the texture while it reloads and after a failed reload; mesh materials only read `TexHandle` and keep showing it.
- **`ReleaseAll()` cancels**: queued loads are dropped and marked failed, and the loader threads are joined. Engine shutdown does this before tearing the GPU down.
- **`GetPendingLoadCount()`** counts queued, running and not-yet-finished loads, for progress bars.
- To make a type async, override the three virtuals. Types that don't opt in load synchronously through `Load()` even when requested with `GetAsync`. Each async type's `Load()` is simply both parts:
  - `Texture` reads and parses the DDS in `LoadAsync` (`m_pendingImage`) and creates the bgfx texture in `FinishAsyncLoad`. A `.rendertexture` reads its settings there instead and creates its render target (`Docs/Rendering-Pipeline.md`, Render textures).
  - `ModelResource` reads the cooked `.assbin` with Assimp and builds the animation clips in `LoadAsync`. It makes meshes (GPU buffers), materials and the node tree in `FinishAsyncLoad`.
  - `ShaderFile` reads its compiled binary in `LoadAsync` and creates the bgfx shader in `FinishAsyncLoad`, which also builds the programs that were waiting for it (`Docs/Materials-and-Shaders.md`).
- **First-time cooks happen in the background too** (tools builds). When `GetAsync` finds an asset that needs cooking (no compiled file, or flagged for export) and its meta says the cook is safe off the main thread (`MetaBase::ExportsInBackground`: textures, models and shaders), the loader thread runs `Export()` and saves the meta before `LoadAsync`. The main thread only records the result in the meta cache, in `FinishAsyncLoad`. A scene full of new assets therefore opens at once, and its textures and models pop in as `texturec` and Assimp finish (several in parallel). A synchronous `Get` still cooks on the spot.
- **File-watcher changes never wait for an initial import.** A sidecar notification with unchanged import settings and GUID is ignored (the importer wrote it itself). Actual changes arriving while a resource loads are deferred until it is ready, with edited settings preserved if the first cook saves its older metadata. `PumpReimports` processes them without blocking; `WaitForReimports` explicitly drains the initial loads first.
- **Models expand when ready.** `Model::Init` requests its model with `GetAsync`, and while the model is loading the component waits in a pending list. `Model::ExpandPendingModels` runs right after the engine finishes loads each frame, before the cameras' late update and rendering, and creates private poses/render parts (or the legacy node entities) then. Expanded children saved in the scene exist meanwhile, without geometry. An `Animator` doesn't bind until its entity's `Model` is ready (`Model::IsReady`).

New model instances use a compact hierarchy: the Model owns private node transforms and render
parts, including FBX pivots and material splits. They retain individual bounds, LODs, materials,
shadow draws and picking without creating an entity for each part. Picking selects the model or
the nearest exposed node. The Model inspector lists source nodes and their materials; **Expose as
entity** creates a regular child with a `ModelNode` component. Parent cameras, lights, props and
scripts beneath it. Its source path is independent of the entity's name. Moving the exposed
entity edits a persistent attachment offset; its source node continues to drive the mesh.

Files without `Compact` keep their expanded hierarchy. **Compact hierarchy** is an undoable
conversion: it stores node/material edits in the Model and removes generated entities, while
preserving entities with custom components, authored children or component references and their
GUIDs. Existing mesh entities needed by those components remain renderable. The editor automation
commands are `model-compact` and `model-expose <source path or name>` on the selected Model.

Compact model files store `Compact: true`, `Parts` keyed by source-node/mesh paths, and authored
`Nodes` overrides. Path segments escape separators and distinguish duplicate sibling names by
occurrence, so unrelated siblings can be reordered without changing identities. Reordering
identically named siblings or renaming a source node still changes its path. Expanded imports
retain the earlier naming rules: identity wrappers without animation may collapse, and material
splits with empty/repeated names use `<node>_Mesh_<index>`.

Keep Assimp optimized even in engine Debug builds: `Tools/BuildAssimp.sh` builds the Linux static FBX/OBJ/Assbin importer and Assbin exporter with `CMAKE_BUILD_TYPE=Release`, then installs Assimp and zlib into `ThirdParty/Lib/Assimp/linux/Release`. An empty CMake build type produces unoptimized tangent-generation code. `Tools/BuildAssimp.sh --runtime` builds the library for builds without tools (Retail, Profile, Lean: `CommonTarget.HasModelImport` false) into `ThirdParty/Lib/Assimp/linux/Runtime`: the Assbin importer only and no exporters, since those builds only read cooked `.assbin` models (`ModelResource` includes `assimp/Exporter.hpp` only with `ME_TOOLS`). Windows and macOS link their full library in every build. Both variants put back the in-tree `contrib/zlib/zconf.h`, which zlib's CMake renames when configured out of tree. The 10,000-candle FBX has 19.54 million triangles; its optimized first cook took approximately 117 seconds on this development machine.

Models convert declared source units to metres by default (`ConvertUnits: true`); unitless files are treated as metres. `ImportScale` multiplies the converted size. Explicit `ConvertUnits: false` remains an override for incorrect source units. Sidecars that omit `ConvertUnits` are flagged for one recook even when the source timestamp is unchanged, then save the explicit setting.

For renamed textures, a model's `.meta` can contain a `TextureRemaps` object mapping the source filename to its replacement path, e.g. `"TextureRemaps": { "Old_Color.png": "../Textures/New_Color.png" }`. Paths are relative to the model, or project asset paths such as `Assets/Textures/New_Color.png`. The cook replaces matching texture references (including raw FBX material maps), accepting Windows or Unix source paths and preserving texture slots and wrap modes. Remaps apply only to that model. A newer sidecar containing remaps invalidates its older cook even when edited while the editor is closed; reopen scenes after reimporting to bind the repaired materials.

New model cooks store their effective import scale in the root node's `MitchEngineImportScale` metadata. Model components save that value as `BakedImportScale`. On reopening after an import-scale change, saved imported-node translations are multiplied by the new/old ratio, retaining local edits while matching the cooked vertices, bone offsets and animation keys. The placed Model entity is unchanged. Older scenes and cooks without this value repair a centimetre/metre mismatch only when at least two saved node translations, and at least 75% of comparable translations, agree on a factor of 100 or 0.01. Other legacy edits are preserved.

### Runtime images

`Moonlight::Texture::LoadRuntimeImage( path, options )` makes a texture from a `.png` or `.jpg` that has no cooked `.dds`: an image that arrived while the game runs (a download, a file the player picked) or that a project never cooks. It works the same in every build configuration. Assets a project ships keep loading through `Get` / `GetAsync` and the cook.

```cpp
Moonlight::RuntimeImageOptions options;     // MaxSize 512, Mips true, Wrap WrapMode::Wrap
options.MaxSize = 256;
options.Wrap = Moonlight::WrapMode::Clamp;
SharedPtr<Moonlight::Texture> cover = Moonlight::Texture::LoadRuntimeImage( Path( "Assets/Covers/Album.jpg" ), options );
material->SetTexture( Moonlight::TextureType::Diffuse, cover );   // grey now, the image a few frames later
```

`options.Premultiply` multiplies colour by alpha after the decode, in every mip (`#image-128-clamp-premul`). It is for renderers that blend premultiplied: the game UI asks for it when an `<img>` names a runtime image (`Docs/UI-RmlUi-and-ImGui.md`, Images decoded in the background). Materials leave it off. It does not apply to an image read from its cooked `.dds`.

What happens:

1. **The request** (main thread) returns at once. It builds the texture's cache path, `<image>#image-<MaxSize>` plus the options that differ from the defaults (`Assets/Covers/Album.jpg#image-256-clamp`; `Texture::MakeRuntimeImagePath`), and asks the cache for that path with `GetAsync<Texture>`. The texture is cached and queued like any async load. Its `TexHandle` is the renderer's shared 1x1 grey (`DefaultTexture::Gray`) and its size reads 1x1 until the image arrives, so a material can take it straight away. `Texture::IsPlaceholder()` tells the grey from the image (`IsLoading()` is also true during a later reload, and false after a failure). The grey is a colour: in a normal, opacity or roughness slot it would be read as data, so the placeholder suits colour slots.
2. **A loader thread** (`Texture::LoadRuntimeImagePixels`) reads the file through the VFS and hands the bytes to `RuntimeImage::Decode`:
   - The file's own header is checked first (`RuntimeImage::ReadHeader`): kind, size, EXIF orientation, and whether a jpg has its end marker.
   - bimg decodes it (lodepng for png, stb_image for jpg).
   - It is scaled down by area, in linear light, to `MaxSize` on its longest side (`RuntimeImage::FitSize`: shape kept, never enlarged; an image already small enough keeps its exact pixels) and turned upright by its EXIF orientation.
   - The full mip chain is built, each level the one above halved by area in linear light with alpha averaged as is. That is what `texturec` does for a cooked texture's mips.
   - The result is one RGBA8 block.
3. **The main thread** (`Texture::FinishAsyncLoad`, from `PumpAsyncLoads`) hands that block to bgfx without copying it and swaps `TexHandle` from the grey to the new texture. Materials notice through `MaterialRevision::MarkExternalChange`, as for any texture that finishes loading.

The texture is uploaded like a cooked one: no sRGB flag (shaders decode colour themselves), the options' wrap mode, RGBA8 instead of a block-compressed format. Colour is therefore treated the same in a cooked and an uncooked copy of one image. They can still differ in size and sharpness: the cooked copy is block-compressed, keeps the image's full size unless a cap makes it start at a smaller mip (a 3000 image under a 512 cap uploads its 375 mip, where a runtime image is made exactly 512), and `texturec` drops an odd last row or column at each mip where the runtime path averages it in. The hardware profile's texture size cap (`Texture::SetMaxUploadSize`) applies to runtime images with mips as it does to cooked ones.

**Caching.** The cache path is the identity. The same image with the same options is one texture, also while it is still loading, and a material's JSON that names `Assets/Covers/Album.jpg#image-256-clamp` gets that same texture. The spelling has to be the one `MakeRuntimeImagePath` writes (size, then wrap, then `-nomips`, then `-premul`): `#image-256-nomips-clamp` or `#image-0` load the same pixels as a second texture. Different options (another `MaxSize`, `Mips` or `Wrap`) are a separate texture with its own decode and its own memory. `MaxSize` 0 and anything over `RuntimeImage::kMaxTextureSide` (4096) both mean 4096. The image may be named by a project path (`Assets/...`, `user://...`) or an absolute one; both spellings of a file in the project share an entry when the absolute one is spelled the way the engine resolves it (no `..`, same letter case, no symlink in between; otherwise it loads as a second texture). A file outside the project whose path ends like a project path (`/some/where/Assets/Covers/Album.jpg`) gets a tag from its full path (`-h<8 hex digits>`), so it never shares an entry with the project's file. A hand-written path to such a file without the tag means the project's file. The same tag goes on a project path with a second `Assets` in it (`Assets/Packs/A/Assets/Cover.png`, or a file called `My Assets.png`), because local paths start at the last `Assets`; tagged images are read by their full path on disk, so those don't load from a pak. A tagged path is only good for the running session: saved through a material it keeps just its `Assets/...` tail, so don't serialize materials that hold images from outside the project. Keep-alive, `Evict` and `ReleaseAll` treat runtime images like every other resource. A texture nobody holds any more still finishes loading and is evicted after the keep-alive time.

**Nothing is cooked or written.** The `#image-` path has no registered extension, so `LoadMetadata` returns nothing: no `.meta`, no `texturec`, no `.dds` next to the image, in tools and editor builds either. `LoadRuntimeImage` always loads in the background; a synchronous `ResourceCache::Get<Texture>` of an `#image-` path works too, and decodes on the calling thread.

**Concurrency and cost.** Decodes run on the loader threads (1 to 4, shared with every other async load), so at most that many images are being decoded at once, and other loads queued behind a few hundred images wait their turn (as images wait behind other assets, including their first-time cooks in tools builds). The main thread pays for the request and for the upload. `PumpAsyncLoads` spreads the uploads by size (above): a 512 texture with mips is 1.33 MiB, so at most 6 finish per frame under the default budget. A texture bigger than the budget (2048 and up) uploads alone in its frame.

Measured on 2026-11-27 (Linux, debug bgfx, Vulkan, no window): uploading a 512 RGBA8 texture with mips costs 0.2 to 0.27 ms of `bgfx::frame()` on an RTX 4090 and 0.3 ms on lavapipe, and scales with size (a 1024 one: 0.66 to 1.15 ms). Six per frame is therefore about 1.5 ms; 64 in one frame, which the budget prevents, took 17 ms. The request and the main-thread half of the finish (`Texture::FinishAsyncLoad`: no copy, one bgfx call) are microseconds; `Tests/Source/RuntimeImageTests.cpp` prints them.

**Failures.** A file that is missing, empty, cut short, not a png or jpg, of an unsupported bit depth, or too big (below) logs `Runtime image <path>: <reason>`, followed by the cache's own `Resource failed to load` line, and leaves `HasLoadFailed()` set and the grey in place. A cut file is never half loaded: a jpg without its end marker is refused, and a png's own checksums catch a cut. (A jpg damaged in the middle has no checksum to fail, and decodes with the damage.) A failure isn't final: `LoadRuntimeImage` of a failed image queues one more attempt on the same `Texture` object, and the file is looked up again by path at that time, so a material that already holds the texture shows the image once a download completes. Each request of a failed image is one attempt and two error lines, so check `Path::Exists` for optional images and don't ask every frame. A file that changed after it loaded is picked up with `ResourceCache::ReloadAsync( texture )`; tools builds do not hot reload runtime images by themselves.

**What decodes:**

| Input | Result |
|---|---|
| png: RGB, RGBA (8 or 16 bits per channel), 8-bit palette, with or without transparency or a colour key, interlaced or not | RGBA8 (16-bit channels rounded to 8) |
| png: greyscale and grey + alpha, 8 or 16 bits | The grey in all three colour channels, alpha kept |
| png: 1, 2 or 4 bits per channel or palette index | Refused: bimg's reader gets those greys too dark and can leave the last texels unwritten |
| jpg: baseline and progressive, YCbCr, greyscale, CMYK / YCCK | RGBA8, opaque |
| jpg with an EXIF orientation (1 to 8) | Turned upright; width and height swap for the quarter turns. The texture cooker ignores the tag, so a cooked copy of such a file is not turned |
| Any shape, power of two or not, up to 8192 on a side and 50 million texels (25 million for a 16-bit png), in a file of up to 64 MiB (`RuntimeImage::kMaxSourceSide`, `kMaxSourceTexels`, `kMaxFileBytes`) | Scaled to `MaxSize`; mips go down to 1x1 |
| Bigger than that | Refused from the header, before anything is decoded |
| jpg: 12 bits per channel; more than one frame header | Refused from the header |
| jpg: arithmetic coding, lossless | Refused by the decoder |
| Anything else (webp, gif, bmp, tga, dds, HDR formats), whatever the file is called | Refused: the kind comes from the file's first bytes, not its extension |

**Cooked builds.** A recorded cook ships an image the game read raw as those exact bytes (`Docs/Cooking.md`), so a runtime image inside the project works from a cooked tree or a pak. When a cook shipped the image as its `.dds` only (some scene also uses it as a normal texture and its source was stripped), the runtime image loads from that twin and applies `MaxSize` by starting at the first mip that fits. That copy is what the cook made: block-compressed, at one of its mip sizes, and not turned by an EXIF orientation.

**Tests:** `Tests/Source/RuntimeImageTests.cpp`, with its images in `Tests/Assets/RuntimeImages/` (`Generate.sh` there remakes them byte for byte).

### Metadata sidecars

`LoadMetadata` looks up the file **extension** in the `MetaRegistry` and constructs the registered `MetaBase` subclass. If `<asset>.meta` exists it's parsed and deserialized; in **editor builds** a missing `.meta` is created on the spot and the asset is flagged for export. A sidecar that isn't valid JSON for its type (e.g. the Unity YAML `.meta` files that ship with asset packs) logs an error and loads with default settings instead of aborting; tools builds move it aside to `<asset>.meta.invalid`, so a fresh sidecar (and a stable GUID) is written in its place. `FlaggedForExport` is also set when `AssetMetaCache` (a JSON timestamp cache in `.tmp/MetadataCache.json`, loaded at `ResourceCache` construction and saved on every update and at destruction) sees a different `LastModified` than the sidecar — and it defaults to *modified* for assets it has never seen. The editor and game runs share that cache: it's written to a temp file and renamed into place, and an unreadable one is rebuilt rather than fatal.

Registered metadata types:

| Extension | Metadata type | Compiled twin (`GetExtension2`) | Cook tool |
|-----------|---------------|--------------------------------|-----------|
| `png`, `jpg` | `TextureResourceMetadata` (+Jpg) | `dds` | `texturec` (`--as dds`, optional `-m` mips). **Format:** `Auto` (the default) picks per image when it's cooked (`ResolveOutputFormat`): BC5 for normal maps (`Type: NormalMap`, or a file named like one: `normal` anywhere, or ending `_nrm`, `_nor`, `_ddn`, `_nm`; cooked with `-n`, and every shader rebuilds z from xy; a texture put in a material's **Normal** slot in the editor is marked `Type: NormalMap` and recooked, whatever its name: `TextureResourceMetadata::MarkAsNormalMap`, ME-239), BC3 when any pixel isn't opaque, BC1 otherwise; HDR images stay uncompressed. `None` keeps pixels exact (pixel art, fonts, UI, data); `BC1`, `BC3`, `BC4` and `BC5` force a format. bimg's `texturec` can't encode BC6H or BC7. A web cook (`Docs/Cooking.md`) re-encodes the formats bgfx's WebGL2 backend would decode on the CPU or reject (`Moonlight::WebTextures::FallbackFormat`: BC4 → R8, BC5 → RG8, ...) through `TextureResourceMetadata::ExportTo`. |
| `fbx`, `obj` | `ModelResourceMetadata` (+Obj) | `assbin` | Assimp binary export (triangulated, smooth normals, tangents, at most 4 bone weights per vertex, left-handed); clips and skin weights survive into the `assbin` — see `Docs/Animation.md`. The prebuilt Linux Assimp only has the FBX, OBJ and Assbin importers. Texture references that don't exist (an artist's absolute or Windows path) are relinked by name: the same file next to the model or in a `Textures` folder, the same stem with a shipped image format, then the first image starting with the stem (`Texture_01.psd` → `Texture_01_A.png`); each relink is logged. **Import settings:** `ImportScale` and `ConvertUnits` (the FBX `UnitScaleFactor`, so centimetre assets like Synty's import at metre size) are baked into the cook: node translations, vertices, bone offsets and animation positions are scaled, and transforms keep a scale of 1. `DoubleSided` stamps every material in the file two-sided at cook time (`$mat.twosided`, mapped to `FaceMode` Both on load) for sources without back faces, such as Synty walls. Open scenes keep the old cook until they're reopened (models don't hot reload). **Levels of detail:** `GenerateLODs` with `LODLevels`, `LODReduction`, `LODTransition` and `LODMaxError` simplify each mesh when the model loads (not baked into the cook; `Docs/Rendering-Pipeline.md`) |
| `vert`, `frag`, `comp` | `ShaderFileMetadata` / `FragShaderFileMetadata` / `ComputeShaderFileMetadata` | `<renderer>.bin` (e.g. `spirv.bin`, `dx11.bin`, `metal.bin`) | `shaderc` from `Tools/<platform>/` |
| `cube` | `ColorLutMetadata` | — | Parsed directly at load (Adobe/Resolve 3D LUT text): `LUT_3D_SIZE` N and N³ rows into an RGBA16F volume texture for the tonemap pass; non-identity domains warn and sample as 0..1 |
| `wav`, `mp3` | `AudioResourceMetadata` (+Mp3) — declared in `Source/Components/Audio/AudioSource.h` | — | none (pass-through: loaded by FMOD as is, see `Docs/Audio.md`) |
| `mat` | `MaterialResourceMetadata` (declared in `Modules/Moonlight/Source/Graphics/Material.h`) | `mat` | none (pass-through) |
| `inputactions` | `InputActionsMetadata` (`Source/Input/InputActionsAsset.h`) | `inputactions` | none (pass-through); a data asset, edited in the asset browser |
| `rendertexture` | `RenderTextureMetadata` (`Modules/Moonlight/Source/Graphics/Texture.h`) | `rendertexture` | none (pass-through: the JSON settings are the asset, loaded as a `Texture` that owns a render target, `Docs/Rendering-Pipeline.md`); a data asset whose settings (size, mips, wrap) are edited in the asset browser. Saving hot reloads the texture, which recreates its target only when the settings changed |
| `terrain`, `terrainc` | `TerrainMetadata`, `TerrainCookedMetadata` | same extension (pass-through) | Source manifest/pages or an explicit cooked package; `TerrainResource` decodes and prepares immutable resident CPU geometry in a background load (`Docs/Terrain.md`) |

**Changing formats in bulk:** `Tools/SetTextureFormat.py` rewrites the `"Format"` of texture metas under a folder (`--from None --to Auto` by default, `--exclude` globs, `--tracked-only`, `--dry-run`) and deletes their `.dds`, and `Havana --cook-textures [folder]` then cooks every texture whose `.dds` is missing or stale on all cores, without opening the editor (only textures that already have an engine `.meta`). Moving MitchGame's 448 tracked textures from `None` to `Auto` on 2026-10-24 took their cooked size from 6.67 GiB to 1.81 GiB, and the recook 82 s on 32 cores.

A metadata type can make its asset a **data asset** by returning a reflected object from `MetaBase::GetEditableType` / `GetEditableData`: the asset browser then draws it with the reflection inspector and writes it back through `SaveEditableData` (see `InputActionsMetadata` and `RenderTextureMetadata`).

Extensions **not** in this table (e.g. `.json`, `.lvl`, `.html`) get **no metadata**: `LoadMetadata` returns null, no cook step runs, and `Get` goes straight to `T::Load()` on the source file.

### Lifetime: keep-alive eviction

`m_resourceStack` holds one owning `SharedPtr` per resource. `ResourceCache::Dump()` runs at the bottom of every frame but does its work at most four times a second: a resource whose only owner is the cache is remembered as unreferenced, and evicted once it has stayed unreferenced for `SetKeepAliveSeconds` (default 15 s). Anything referenced again before then is kept. `ReleaseAll()` drops every cache reference; `TryToDestroy(Resource*)` erases one refcount-1 entry immediately.

### Hot reload (tools builds)

`Engine::Run` starts a `FileWatcher` (`Modules/Dementia/Source/Resource/FileWatcher.h`) over `Assets/` and `Engine/Assets/` before `Game::OnStart`. It polls file modification times on a background thread (build artefacts like `.bin`, `.d`, `.dds`, `.assbin` are ignored) and `Engine::PollAssetChanges` consumes the changes at the start of each frame: `ResourceCache::OnFilesChanged` re-exports each affected cached resource from its metadata and calls `Resource::Reload()`. Slow cooks run on reimport threads: shaders, textures and models (`MetaBase::ExportsInBackground`). Their reload comes from `PumpReimports`, called at the start of each frame, so the editor never freezes on `shaderc`, `texturec` or an Assimp export. A file that changes again while compiling is compiled again before it reloads, and `WaitForReimports` drains them. Editing a `.meta` reimports the asset it describes, and changed `.prefab` files clear the prefab cache. A resource type only reloads if it overrides `Reload()`.

### Asset GUIDs

`MetaBase` reads and writes a `"GUID"` (hex) in each `.meta`; one is generated the first time a meta is written. Prefabs carry their GUID inside (`"AssetGUID"`). `AssetDatabase` (`Modules/Dementia/Source/Resource/AssetDatabase.h`) maps GUID ↔ project path:

- It is filled by scanning `.meta` files and prefabs, at startup in tools builds and lazily (`EnsureScanned`) in game builds.
- It is updated whenever a meta is read or saved.
- It follows editor moves (`Move`), keeping the former paths (`FindMovedPath`). `ResourceCache::Get` of a path that moved this session loads from the new path.

Components store asset paths; saved scenes and prefabs record the GUIDs behind them and remap moved paths on load (`Docs/Serialization-and-Scenes.md`, "Asset references").

### Tools-only path resolution

`ResourceCache::FindByName(root, filename)` (`ME_TOOLS` only) does a **recursive directory walk** matching by bare filename — convenient for editor asset lookups, `O(entire asset tree)` per call, and returns the *first* match, so duplicate filenames in different folders are ambiguous.

## How to Extend

### Add a resource type

1. Subclass `Resource`:

```cpp
// Source/Resources/CurveResource.h
#pragma once
#include "Resource/Resource.h"

class CurveResource
    : public Resource
{
public:
    CurveResource( const Path& path ) : Resource( path ) {}
    virtual bool Load() override;    // parse FilePath (or its compiled twin); return success
private:
    // parsed data
};
```

2. (Optional — only if the type needs cooking or import settings) add a `MetaBase` subclass and register it against the extension:

```cpp
struct CurveMetadata : public MetaBase
{
    CurveMetadata( const Path& p ) : MetaBase( p ) {}
    virtual std::string GetExtension2() const override { return "curvebin"; }
    virtual void Export() override { /* write FilePath + ".curvebin" */ }
    virtual void OnSerialize( json& outJson ) override {}
    virtual void OnDeserialize( const json& inJson ) override {}
};
ME_REGISTER_METADATA( "curve", CurveMetadata );
```

3. Load it anywhere with `ResourceCache::GetInstance().Get<CurveResource>( Path( "Assets/Curves/Jump.curve" ) )` and **store the `SharedPtr`** on whatever owns it — otherwise it is evicted after the keep-alive period.
4. If the resource wraps GPU/API handles, release them in the destructor — that *is* reliably called on eviction (unlike cores; see `Docs/ECS.md`).

## Caveats & Fragility

- **Synchronous cooks still block.** A cook requested with `Get` (or for a type without a background cook) runs on the main thread, as does the main-thread half of a model (meshes, materials, nodes: about a third of its load).
- **The cache is thread safe, GPU resources aren't**: `Get` takes a recursive mutex (held during `Load`), but loading textures/shaders/models creates bgfx objects, so call `Get`/`GetAsync` from the main thread (see `Docs/Jobs-and-Events.md`); only `LoadAsync` runs elsewhere.
- **Type-mismatched cache hits return null** (logged as an error). Two systems loading the same path as different types is still a bug.
- **Keep-alive is time-based, not budget-based**: there is no memory cap.
- **Editor builds mutate the asset tree on read**: missing `.meta` files are created, sidecars are rewritten, exports are triggered — running the editor is not read-only with respect to `Assets/`.
- **Cook failures are soft**: `Export()` implementations shell out and don't propagate failure; a failed compile typically surfaces later as a missing/stale compiled twin (`YIKES` on next run) or a broken load.
- **`AssetMetaCache` treats unknown assets as modified** — a fresh checkout re-exports everything it touches on first editor run.
- **Path-string keying**: `Assets/Foo.png` vs an absolute path to the same file are distinct cache entries; consistency of how callers build `Path`s is load-bearing.
- **Runtime images are uncompressed**: RGBA8 with mips is 1.33 MiB at 512 and 5.33 MiB at 1024, four to eight times a cooked BC texture of that size. They also bypass import settings (no `.meta`): no normal-map handling, no format choice. Use them for images that can't be cooked.
- **A runtime image's first decode can't be cancelled**: dropping the texture doesn't remove it from the loader queue.
- **Runtime images trust their source up to a point**: sizes are checked from the header before decoding, but a png's compressed data is inflated by lodepng without a limit of its own, so a crafted png inside the 64 MiB file limit can still make a loader thread allocate far more than its header claims. Decode images from sources the project controls or the player chose.
- **`Texture::TexHandle` may be borrowed**: a runtime image without pixels holds the shared grey default. Only the texture itself destroys its handle (`Texture::ReleaseHandle`); code that destroys another texture's `TexHandle` directly would destroy the placeholder for everyone.
- **`FindByName` first-match semantics** with duplicate filenames across folders.

## Related Docs

- `Docs/Materials-and-Shaders.md` — the `shaderc` cook in full detail
- `Docs/Jobs-and-Events.md` — why `Get` must stay on the main thread
- `Docs/Serialization-and-Scenes.md` — components resolving asset paths during deserialize
- `Docs/State-of-the-Engine.md` — async-loading and cache-policy improvement notes

# Materials and Shaders

Materials are code-defined `Material` subclasses (a `Resource` specialization) registered by name. Each `Mesh` component owns a **unique material instance**, created via `CreateInstance()` and serialized inline into the component's JSON. The workhorse is **`StandardMaterial`**, metallic-roughness PBR in glTF conventions.

Shaders are bgfx `.vert`/`.frag` (and `.comp` compute) sources compiled to per-backend binaries by `shaderc`, either in batch (`Tools/BuildShaders.sh`) or on demand by the resource-metadata cook. In tools builds they **hot reload**: editing a shader, a shared `.sh` include or a `.var` file recompiles it and swaps the program in place. This doc covers the material contract, the instancing batch key, the shader pipeline, compute shaders and how to add a material.

> Verified against engine commit 1fa55311, 2026-10-09 (overhaul Wave 3); shader loading and the program registry against 488b07f1 plus the non-blocking shaders change, 2026-10-16; `Offset` and render texture inputs against 89e036be plus the render texture change, 2026-10-29; per-instance data in `Standard.vert` against 78e47156 plus that change (ME-365), 2026-11-12; compute shaders against 367830e4 plus the compute plumbing change, 2026-11-14, and against ff71f21c plus the GPU particles change (the first dispatch), 2026-11-14; the GPU culling patterns against a4d109f1 plus the ME-389 change, 2026-11-15; the portable and web (GLSL ES 3.00) profiles against 8f619e23 plus the staged overhaul work and the WEB-22 change (ME-461), 2026-12-09. `Stretch` against 74f31aa3 plus that change, 2026-12-11 (its split and gather 2026-12-12, the same way): unit tests, and stills on an RTX 4090 under Xvfb (Vulkan) of skinned meshes; the GLSL build compiles, Direct3D and Metal are untried.

## Overview

A material type *is* a C++ class that knows its shader pair, its uniforms, and how to upload them in `Use()`. Materials ride inside `Mesh` JSON; the `.mat` extension has a registered metadata type that isn't used in practice. `ShaderGraphMaterial` is the exception: its shaders, parameters and render state come from a compiled shader graph (`<Graph>.sg/Material.json`, `Source/ShaderGraph/`).

## Key Files

| Path | Role |
|------|------|
| `Modules/Moonlight/Source/Graphics/Material.h` / `Material.cpp` | Base class: render/blend/face modes, textures, batch key, alpha cutoff hook, registry macros |
| `Modules/Moonlight/Source/Graphics/MaterialRevision.h` | Draw-state revisions: per material, and the global and external change counts retained mesh commands compare (ME-399) |
| `Modules/Moonlight/Source/Materials/StandardMaterial.h` / `.cpp` | PBR material (the default for meshes, primitives and imported models) |
| `Modules/Moonlight/Source/Materials/DiffuseMaterial.h` | Legacy names `DiffuseMaterial` / `WhiteMaterial`, now `StandardMaterial` subclasses so old scenes load |
| `Modules/Moonlight/Source/Shaders/UnlitMaterial.h` | Unlit material (note: under `Shaders/`, not `Materials/`) |
| `Modules/Moonlight/Source/Materials/ShaderGraphMaterial.h` | Node-graph material: per-material values for a compiled graph (`ShaderGraphAsset`) |
| `Modules/Moonlight/Source/Materials/FoliageMaterial.h` | Bark and leaves of generated trees (MitchTree): Standard plus wind, baked crown occlusion and leaf translucency |
| `Assets/Shaders/Foliage.vert` / `.frag`, `FoliageShadow.vert` / `.frag`, `Wind.sh` | The foliage programs and the shared vertex wind |
| `Source/Components/Graphics/WindZone.h` | The scene's wind (direction, strength, gusts, turbulence) |
| `Source/ShaderGraph/` | Shader graph model, node library and compiler (bgfx shader sources from `.shadergraph` files) |
| `Assets/Shaders/StandardSurface.sh` | `shadeStandardSurface`: the forward shading shared by `Standard.frag` and Lit graphs |
| `Modules/Moonlight/Source/Graphics/ShaderCommand.h` | A shader pair's program; shares a hot-reloadable `ProgramRef` |
| `Modules/Moonlight/Source/Utils/BGFXUtils.cpp` | Program registry (`AcquireProgram`, `RebuildProgramsUsing`), startup prefetch (`AcquireComputeProgram`, `PrefetchShaders`, `FindEngineShaderStages`), `LoadProgram`, `GetPlatformString` |
| `Modules/Moonlight/Source/Graphics/ShaderFile.h` | Compiled-shader resource, `Reload`, and the `shaderc` cook (`ShaderFileMetadata::Export`) |
| `Modules/Moonlight/Source/Graphics/ShaderDependencies.cpp` | Maps changed `.sh` includes / `.var` files to the shaders built from them |
| `Assets/Shaders/Standard.vert` / `.frag`, `Lighting.sh` | The PBR shader and the shared lighting library |
| `Assets/Shaders/StandardCutout.sh`, `StandardDepth.frag`, `StandardDepthSolid.frag` | Standard's discards (shared by the colour and depth shaders) and the depth prepass fragment shaders |
| `Tools/BuildShaders.sh` | Batch compile (SPIR-V + GLSL 430) of everything, or a filtered subset |

## How It Works

### Class hierarchy

```mermaid
classDiagram
    Resource <|-- Material
    Material <|-- StandardMaterial
    StandardMaterial <|-- DiffuseMaterial
    StandardMaterial <|-- WhiteMaterial
    Material <|-- UnlitMaterial
    Material <|-- ShaderGraphMaterial
    StandardMaterial <|-- FoliageMaterial
    class Material {
        RenderingMode RenderMode
        BlendMode AlphaBlendMode
        RenderFaceMode FaceMode
        bool SupportsInstancing
        Vector3 DiffuseColor
        Vector2 Tiling
        ShaderCommand MeshShader
        vector~SharedPtr~Texture~~ Textures
        +Init()*
        +Use()*
        +CreateInstance()* SharedPtr~Material~
        +GetRenderState(state) uint64
        +GetInstanceBatchKey() uint64
        +GetAlphaCutoff() float
    }
    class StandardMaterial {
        float Opacity, Metallic, Roughness
        float NormalStrength, OcclusionStrength
        Vector3 EmissiveColor
        float EmissiveIntensity, AlphaCutoff
    }
```

`ME_REGISTER_MATERIAL_NAME(Type, "Display name")` registers a material under its **class name**. Scene JSON stores that name as `"Type"`, and the material's constructor `TypeName` must match it. The registered names are `StandardMaterial`, `DiffuseMaterial`, `WhiteMaterial`, `UnlitMaterial`, `ShaderGraphMaterial` and `FoliageMaterial`. The display names ("Standard (PBR)", "Diffuse (legacy)", …) appear in the editor's material dropdown.

### StandardMaterial

| Input | Source |
|-------|--------|
| Base colour | `DiffuseColor` (sRGB, linearised in `Use()`) × `Opacity`, times the Diffuse texture (sRGB) |
| Normal | Normal texture: tangent space, Z reconstructed (two-channel maps work), scaled by `NormalStrength` |
| Metallic / roughness | Factors × `MetallicRoughness` texture (glTF packing: **G = roughness, B = metallic**); separate `Metallic` and `Roughness` textures use R and override the corresponding packed channel. `InvertRoughness` supports gloss maps. |
| Occlusion | `Occlusion` texture R, blended by `OcclusionStrength`; also drives specular occlusion |
| Emissive | `EmissiveColor` × `EmissiveIntensity` (HDR) × Emissive texture |
| Opacity | Alpha of base colour × Opacity texture R; `AlphaCutoff > 0` alpha-tests (also in shadow maps) |
| Spectral rim | `Rim` 0-1 (`u_pbrTextureParams.w`, `Standard.frag` only): alpha thins where the surface faces the eye and the edges add the emissive colour, for ghosts and holograms. The surface also goes to one colour (its tones in the emissive's hue), takes 40% of the scene's light, loses its metal and gloss, and its emissive follows its tones, so it reads the same under a night wash and in daylight. Use with `Transparent` and an emissive colour |
| Shell | `Shell` (bool): a transparent material that draws only its outermost surface, so the mesh's own far side and inside faces don't show through it (`Docs/Rendering-Pipeline.md` → Shell). In the instancing batch key. |
| Stretch | `Stretch` (0 = off) draws the surface out toward a world point and thins it, in the vertex shader (`Assets/Shaders/Stretch.sh`, included by `Standard.vert` and `StandardSkinned.vert`): a body falling at a great mass. About `StretchCentre` (world), along the line to `StretchToward` (world): a point `s` metres ahead of the centre lengthens by `1 + Stretch × exp(StretchGradient × s)`, so `Stretch` 5 is six times as long at the centre and `StretchGradient` (per metre; 0 = evenly) lengthens the end nearer the point more; what lies across the line is scaled by that lengthening to the power `-StretchThin` (0.5 keeps the volume, 0 the width). Normals and tangents follow (the stretch's only: not the gather's or the split's). **Gather:** `StretchGathered` (0..1) closes the surface's own line (the axis) on a straight line to `StretchGather` (world), what lies across it keeping its width. The line starts where the stretch puts what was `StretchGatherFrom` metres ahead of `StretchCentre` (negative: behind it; what is further back stays put) and a point of the axis goes `StretchGathered × (1 − (1 − u)²)` of the way to the point `u` along it, `u` running 0 to 1 from there to where the stretch puts what was `StretchGatherReach` metres ahead. So the part of the surface `StretchGatherReach` ahead of the centre (its leading tip) lands on the gather point however much or little it is stretched, what is further ahead goes on from the point along the axis, and surfaces with different centres gathered at one point meet there. `StretchGatherSwirl` (turns, 0 = straight in) then turns where that leaves each point about the line through the gather point along the axis, by `StretchGatherSwirl × StretchGathered × u` of a turn, so the way in is a spiral closing on that line and surfaces gathered together wind round each other into it; the culling bounds grow by the swing. `StretchGatherRun` (1 = as stretched) draws what is past the point out along the axis that many times as far: one long line out of it (`SetStretchGather( amount, point, reach, from, swirl, run )`). **Split:** `StretchSplit` (metres, 0 = off) parts a solid surface's colours: the mesh is drawn three times, writing red, green and blue in turn (`Material::GetChannelDraws`, `BGFXRenderer::ChannelDraws`), red `StretchSplit × (1 − 1/lengthening)` to one side of where the stretch puts it and blue as far to the other, the side turning round the axis `StretchTwist` times a metre, so the strands wind round each other; the gather closes them with the rest (`SetStretchSplit( metres, twist )`). Channel draws take no depth prepass and are not instanced or GPU-culled; each later one is nudged nearer the eye in depth by `2 × StretchSplit + 1 cm` (`stretchDepth`) so it lies on the one before where they overlap, which leaves a channel missing where one limb overlaps another further behind it than that, at the strand's edge. Transparent materials draw once, unsplit. Set the stretch with `SetStretch( amount, centre, toward )` each frame from code (the inspector has them too, and they save when `Stretch` isn't 0). `Moonlight::VertexStretch` (`Graphics/VertexStretch.h`) is the same map on the CPU: `Material::ExpandBounds` grows a mesh's culling bounds by it, so a stretched mesh isn't culled by its unstretched box. The two have to be kept the same by hand. In the instancing batch key while on. Limits: the depth prepass and the shell depth draw are stretched (same vertex shader, `Material::BindVertexState` binds `u_stretch` before the prepass submit), but shadow casters, outlines, picking and the overdraw view draw the unstretched shape; materials with their own vertex shader (foliage, terrain, shader graphs) don't stretch. Drumsmith strings its band out with it as they fall down a wormhole. |
| UVs | Every map samples at `uv × Tiling + Offset` (`u_uvTransform`; `Foliage.frag` too, and alpha-tested shadow casters and the overdraw view cut their holes there: `u_shadowAlpha` carries the tiling, `u_shadowUvOffset` the offset). `Offset` is saved only when it isn't (0, 0). The built-in primitives map v up their faces, so `Tiling` (1, -1) with `Offset` (0, 1) shows an image upright on them |

Any texture slot can name a `.rendertexture` instead of an image: a camera's live, tonemapped image, display-encoded and decoded like any image (`Docs/Rendering-Pipeline.md`, Render textures). Emissive suits a screen, Diffuse a lit print. The material inspector, its pickers and drag and drop take render textures too.

`Standard.frag` evaluates the sun (shadowed) and the other directional lights, clustered point/spot lights (optionally shadowed), unshadowed bar/box/rectangle emitters, and image-based ambient. See `Docs/Rendering-Pipeline.md`.

Model import (`ModelResource.cpp`) maps assimp's PBR keys onto these fields:

- `AI_MATKEY_BASE_COLOR`, metallic and roughness factors, emissive colour.
- `BASE_COLOR`, `METALNESS`/`DIFFUSE_ROUGHNESS` (or glTF's packed `UNKNOWN` slot), `EMISSIVE`, `AMBIENT_OCCLUSION`/`LIGHTMAP` and `NORMALS` textures.
- It falls back to the legacy diffuse colour and texture.

Max Physical FBX materials also retain their raw `3dsMax|Parameters` properties. The importer reads their base-color, normal/bump, metalness, roughness and cutout maps, replacing scalar/color placeholders when Max uses a map. Invalid roughness values from legacy shininess conversion use a valid fallback. A missing normal-map connection can resolve the shipped `_Normal` companion of an explicitly referenced `_Roughness` texture. Transparency and backface-culling settings select blend/cutout and sidedness; an opacity map with alpha cutoff stays in the opaque/shadow passes.

Model meshes save `ImportedMaterialDefaults` alongside their material. Reopening rebases values that still equal those defaults and retains user edits, including removed texture slots. Older scenes compare against the former importer's defaults so newly supported maps and corrected factors apply without resetting authored materials.

### Standard's discards and the depth prepass

`Standard.frag` drops a fragment for three reasons: it is behind the draw's portal clip plane, the screen-door fade drops its texel, or its alpha is under `AlphaCutoff`. The tests, the uv they use and the base colour the alpha comes from are functions in `StandardCutout.sh` (`standardClipped`, `standardUv`, `standardBase`, `standardCutout`), with the uniforms they read.

The renderer's depth prepass (`Docs/Rendering-Pipeline.md`, Depth prepass) draws every opaque Standard surface a first time with `Standard.vert` or `StandardSkinned.vert` and a depth-only fragment shader: `StandardDepthSolid.frag` when the surface can't drop a fragment, otherwise `StandardDepth.frag`, which makes the same calls into `StandardCutout.sh` and nothing else. The colour pass then only shades fragments at the depth the prepass left, so the two must agree on every fragment:

- A new discard in `Standard.frag`, or a change to an existing one, goes into `StandardCutout.sh` so both shaders get it. If it depends on a new uniform or texture, the renderer has to bind that before the prepass submit (`BGFXRenderer::BindMeshDrawState`), and the CPU test that picks the solid variant has to know when it can fire.
- Anything that moves `gl_Position` in `Standard.vert` or `StandardSkinned.vert` applies to both passes on its own, as they share the vertex shader binary. Its inputs must be bound before the prepass submit too (`u_eraParams` and `u_bones` are).
- The fragment shaders declare `Standard.frag`'s inputs in the same order. Their `.var` files are copies of `Standard.var`.

A material that draws with other shaders is left out of the prepass and renders as it always did. To bring one in it needs the same pair: its own vertex shader with a fragment shader that only makes its discards, returned from `Material::GetDepthPrepassProgram` (the renderer picks it for any program other than the stock Standard ones). `FoliageMaterial` does this: `FoliageDepth.frag` repeats `Foliage.frag`'s alpha cutout, so a change to one must go into the other, and `FoliageDepth.var` is a copy of `Foliage.var`.

### FoliageMaterial

`.mtree` trees load with one `FoliageMaterial` per part (`Part` Bark or Leaves), filled from the recipe; the Model component's imported-material merge keeps per-part edits across regenerations. Their meshes carry a second vertex stream (`WindVertex`, bound by `MeshData::BindVertexBuffer` as stream 1 and read as `a_color0`): R leaf flutter, G branch phase, B branch sway weight, A baked crown occlusion.

- **Wind** (`Wind.sh`, in the colour and the shadow vertex shaders): branches sway on their own phase, leaves flutter along their normal, then the whole tree leans from its base, keeping each vertex's distance to it. `FoliageSettings` scales each motion for the tree (`TrunkLean`, `BranchSway` and `LeafFlutter` in metres, from the recipe's Wind settings and the tree's flexibility). The scene's wind comes from the first active `WindZone` (frame uniforms `u_wind`, `u_windParams`); with none, foliage moves in a light breeze. Gust fronts roll downwind across a forest, and each instance's position offsets its phase.
- **Leaves**: alpha tested on both faces (`AlphaCutoff`, `FaceMode`), with light passing through when back-lit (`Translucency`: diffuse transmission plus a forward lobe toward the viewer, shadowed like the sun). `Foliage.frag` enables it with `SURFACE_TRANSLUCENCY` in `StandardSurface.sh`; other shaders compile unchanged.
- **Crown occlusion** darkens ambient light fully and direct light partly. `Variation` tints each branch slightly differently per tree.
- **Shadows**: `GetShadowProgram` is `FoliageShadow`, which applies the same wind; `UseShadowCaster()` binds its uniforms and the leaf alpha.
- A mesh without the wind stream doesn't suit it: unbound attributes read the position stream.

### The material contract

- **`Init()`**: create uniform handles. Convention: `inline static` handles guarded with `bgfx::isValid`, shared by all instances.
- **`Use()`**: upload per-instance uniforms right before submit (after the renderer bound textures and lighting).
- **`CreateInstance()`**: clone. Every mesh gets its own material object, which is why instancing can't key on material pointers.
- **`GetRenderState(state)`**: merges blend mode (transparent only) and face mode into the base state bits.
- **`GetAlphaCutoff()`**: > 0 for alpha-tested materials, so the shadow depth pass discards the same texels.
- **`GetShadowProgram()`** / **`UseShadowCaster()`**: an optional caster program of the material's own, and the call that binds its uniforms and textures (the renderer binds none for it; the default calls `Use()`).

### The instancing batch key

`Material::GetInstanceBatchKey()` hashes:

- the program index;
- the diffuse, normal and opacity texture indices;
- `GetRenderState(0)`;
- `DiffuseColor`, `Tiling` and `Offset`, bit-exact.

`StandardMaterial` extends it with its other three textures and all of its scalar parameters. Meshes with `SupportsInstancing == true` and equal `(vertexBuffer, indexBuffer, batchKey)` draw as one instanced batch using the *first* command's material.

**The invariant to preserve:** anything your material reads in `Use()` or contributes to `GetRenderState` **must be mixed into the batch key**. If it isn't, visually different instances batch together and silently render with the representative's values.

**And the second one:** a change to anything the key hashes (or to transparency, instancing, the alpha cutoff, the shadow program or `CastsShadows`) must bump the material's revision (ME-399). Static meshes keep their draw commands across frames and only re-read a material whose revision moved (`Docs/Rendering-Pipeline.md`, "Material revisions"). Write fields through the setters (`SetDiffuseColor`, `SetTiling`, `SetOffset`, `SetRenderMode`, `SetFaceMode`, `SetBlendMode`, `SetSupportsInstancing`, `SetTexture`, `ClearTextures`, `LoadShader`, `StandardMaterial::Set*`, `FoliageMaterial::SetFoliage`), which bump only when the value differs, or call `MarkChanged()` after writing a public field. Inside a material class, bulk writes (deserialising, syncing) use `Writable( Field ) = ...` and one `MarkChanged()`; `SetDrawValue( Field, value )` is the compare-and-bump helper for a new setter. Mark a new draw-state field `ME_MATERIAL_FIELD` so `Engine/Tools/AuditMaterialWrites.py` finds its direct writes. Texture handles and shader programs changing under a material are tracked globally (`MaterialRevision::MarkExternalChange`), so a material holding them needs nothing extra. A missed bump shows as a static mesh keeping its old look; `--verify-retained-meshes` (and debug builds, sampled) log it.

The one way past the key is per-instance data (`Mesh::InstanceData`, `Docs/Rendering-Pipeline.md` Per-instance data): three floats per mesh that ride in the instance buffer, not the material, for the stock Standard program only. `Standard.vert` reads `xy` as an offset added to the mesh's uv before `Tiling` and `Offset`, so meshes drawing different tiles of one atlas (the same texture, `Tiling` one tile) batch together.

Instancing-capable vertex shaders are **instance-only**: they read the model matrix from `i_data0..3` (`TEXCOORD7..4` in the `.var`), so every draw of that material, transparent ones included, feeds an instance buffer. `Standard.vert` takes the bottom row (`i_data0..2.w`) as the per-instance data and rebuilds it as (0, 0, 0, 1); a shader of your own that builds the matrix with `mtxFromCols(i_data0, i_data1, i_data2, i_data3)` as it is never gets non-zero values there.

### Shader pipeline

Each program is `Foo.vert` + `Foo.frag` + **`Foo.var`** (bgfx varying definition, one per base name). A compute program is a single `Foo.comp` with no `.var` (see Compute shaders). Binaries land **next to the source** as `Foo.vert.<profile>.bin`, where `<profile>` is `Moonlight::GetPlatformString()`: `spirv`, `glsl`, `dx11`, `metal` or `essl`. `ShaderFile` loads the binary next to the resolved source (`Path` resolves game `Assets/` first, then `Engine/Assets/`).

```mermaid
flowchart LR
    S["Foo.vert / Foo.frag / Foo.var, Foo.comp<br/>(+ .sh includes)"] -->|"ResourceCache::Get / GetAsync&lt;ShaderFile&gt;<br/>(tools: cook if flagged)"| E["ShaderFileMetadata::Export<br/>shaderc --depends"]
    E --> B["Foo.frag.spirv.bin<br/>+ .d depfile"]
    B --> SF["ShaderFile: bgfx::createShader"]
    SF --> REG["AcquireProgram(vert, frag)<br/>AcquireComputeProgram(comp)<br/>shared ProgramRef"]
    REG --> SC["ShaderCommand::GetProgram()"]
    W["FileWatcher: .vert/.frag/.comp/.sh/.var changed"] -->|"ExpandShaderChanges (depfiles)"| HR["Export + ShaderFile::Reload"]
    HR -->|"RebuildProgramsUsing"| REG
```

- **Loading**: `ShaderFile` loads like a texture. `ResourceCache::GetAsync` cooks it if needed and reads the binary on a loader thread, then creates the shader on the main thread; `Get` does both on the spot.
  - At startup `BGFXRenderer::Create` requests every `.vert` / `.frag` / `.comp` under the engine's `Assets/Shaders` at once (`.comp` only when the backend supports compute: bgfx's GL backend aborts on a shader that fails to compile) (`PrefetchShaders( FindEngineShaderStages() )`) and keeps them. Cold cooks therefore run in parallel (all 48 stages added about 0.55 s to a cold start on the dev machine, against about 1.9 s for the 41 that used to cook one at a time), and the passes created next, with their shadow / IBL "supported" checks, find their shaders loaded.
  - `AcquireProgram( vert, frag, ShaderLoad::Async )` never blocks. It hands back a `ProgramRef` that stays invalid until both shaders have loaded; finishing a shader builds the programs waiting for it. Materials (`Material::LoadShader`, the skinned variant of `StandardMaterial`) load this way, and `RenderCore` skips a mesh, as the renderer skips the sky, until `ShaderCommand::IsLoaded()`. The engine's own shaders are loaded by then, so only shaders a game adds take a frame or more.
- **Cook**: `Export` runs the platform's `shaderc` with absolute paths. Linux uses `Engine/Tools/RunShaderCompiler.sh` so vendored binaries can run with the current Nix loader. It uses `Tools/linux/shaderc`, which ships with the prebuilt bgfx libraries; an old compiler under `ThirdParty/bgfx/.build` must not override it:
  - `-i Engine/Assets/Shaders` so engine includes resolve;
  - the profile picked from the running renderer (`spirv` / `430` / `s_5_0` / `metal` / `300_es`; GLSL ES 3.00 is what WebGL2 and every GLES 3 device run);
  - always a `--depends` depfile;
  - `--varyingdef Foo.var` for vertex and fragment stages, nothing for a compute stage.

  It captures the compiler's output (`PlatformUtils::RunCommand`) and logs failures with the full error text.

  If cached binaries were produced by an older bgfx compiler, regenerate them with `Engine/Tools/NixEnv.sh Engine/Tools/BuildShaders.sh`. Existing files alone do not prove compatibility: the renderer rejects old binary formats even when they are newer than their shader source.
- **Hot reload** (tools builds):
  1. The asset watcher reports a changed `.vert`/`.frag`/`.comp`, or a `.sh`/`.var`, which `ExpandShaderChanges` maps to every shader whose depfile lists it.
  2. The shader is re-exported **on a reimport thread** (`ShaderFileMetadata::ExportsInBackground`), so the editor keeps running while `shaderc` works, several shaders at once when an include changed. When it's done, `ResourceCache::PumpReimports` (start of the next frame) saves the meta and `ShaderFile::Reload` creates the new shader. A shader edited again mid-compile compiles again before it reloads.
  3. Every program acquired through the registry is rebuilt in place. `ShaderCommand::GetProgram()` reads the shared `ProgramRef`, so materials, post-processing, IBL, shadow, particle and picking passes all pick it up.

  Programs created with raw `LoadProgram` (the UI composite and RmlUi document shaders) don't reload.
- **Metas**: a shader's `.meta` lives next to its source (engine shader metas are committed in the engine repo). A missing `.meta` makes the editor cook that shader at startup.
- **Portable profiles** (`ShaderCompiler::GetPortableProfiles`): what shaderc can produce on this OS for every stage (SPIR-V, GLSL 430, Metal, and D3D on Windows). `GetPortableProfiles( Stage )` adds the web profile (`GetWebProfile`: `--platform asm.js -p 300_es`) for vertex and fragment stages; compute stages never get it, because GLSL ES 3.00 (and WebGL2) has no compute and each compute pass has a non-compute fallback. The shader graph tests compile every generated stage for these profiles, and `Tests/Source/EsslShaderStageTests.cpp` compiles every `.vert` and `.frag` under `Assets/Shaders` for GLSL ES 3.00 (84 of 84 build, 2026-12-09). A stage that cannot be ES 3.00 goes in that test's `EsslExclusions` map with the reason; the test fails on a failing stage that is not listed and on a listed stage that builds or no longer exists. shaderc does not validate the ESSL it emits: WEB-S1 (ME-436) checked every stage's output with `glslangValidator` once by hand; the unit test only runs shaderc.
- **Batch**: `Tools/BuildShaders.sh [filter]` compiles SPIR-V and GLSL 430 for every engine shader (`.vert`, `.frag` and `.comp`; a compute shader needs no `.var`) (or those whose path contains the filter) and refreshes shadow copies under the game's `Assets/Shaders`.

## How to Extend

### Compute shaders

Compute shaders are `Foo.comp` sources that go through the same pipeline as the other stages: `shaderc --type compute` (no varying def), a `ComputeShaderFileMetadata` so the cooker and the editor treat `.comp` like `.vert`/`.frag`, a `<renderer>.bin` binary next to the source, and hot reload. Nothing about them is specific to one feature; particles, volumetric fog froxels and anything else that wants the GPU to compute use the same path.

To add a compute pass:

1. Write `Assets/Shaders/<Area>/Foo.comp` (no `.var`). Start with `#include "bgfx_compute.sh"` (vendored next to `bgfx_shader.sh`), declare buffers and images with its macros (`BUFFER_RO`, `BUFFER_WO`, `BUFFER_RW`, `IMAGE2D_*`, `IMAGE3D_*`) and give the entry point a group size with `NUM_THREADS( x, y, z )`. Its `.meta` is created by the first cook like any shader's.
2. Get the program with `Moonlight::AcquireComputeProgram( "Assets/Shaders/<Area>/Foo.comp" )` (`Utils/BGFXUtils.h`; `ShaderLoad::Async` works as for `AcquireProgram`). It returns the shared `ProgramRef`; read `Handle` at dispatch time, because hot reload rebuilds it in place. The handle is invalid while the shader loads or if it failed to compile.
3. Dispatch from the main thread inside the frame: bind buffers with `bgfx::setBuffer( stage, handle, access )` or images with `bgfx::setImage`, set uniforms with `bgfx::setUniform` as for a draw, then `bgfx::dispatch( view, program, groupsX, groupsY, groupsZ )`. `Moonlight::ComputeGroupCount( items, groupSize )` is the ceiling division for the group counts. Work that runs once a frame and is read by the cameras goes in `BGFXRenderer::RunFrameCompute`, which runs before every camera view; give the pass its own named view from the allocator there (as `DispatchGpuParticles` does). Job threads only fill plain data for it; every bgfx call stays on the main thread.
4. **Gate it and keep a fallback.** `BGFXRenderer::IsComputeActive()` is true when the `Compute` feature cap is on (`Docs/Hardware-Profiles.md`), the backend reports `BGFX_CAPS_COMPUTE`, and the renderer draws something (not the Noop backend). Every system that uses compute must also have a path that works when it is false: the 2004 PC and Xbox 360 profiles turn it off on purpose, and backends without `BGFX_CAPS_COMPUTE` lack it. The renderer logs once at startup whether compute is supported.

Rules that keep a compute shader portable:

- **Buffers are vec4 elements.** D3D11 types a compute vertex buffer as RGBA32F, so declare compute vertex buffers as `vec4` and index multi-vec4 records by hand (`data[i * 4 + k]` for a four-vec4 record). Create them with `bgfx::createDynamicVertexBuffer` and `BGFX_BUFFER_COMPUTE_READ_WRITE` (or `_READ` / `_WRITE`). Integer data goes in an index buffer created with `BGFX_BUFFER_INDEX32` and `BGFX_BUFFER_COMPUTE_*`, read as `uint`.
- **Images and volumes**: create the texture with `BGFX_TEXTURE_COMPUTE_WRITE` and bind it with `bgfx::setImage`. This is the route for 3D textures a compute pass fills, such as froxel volumes.
- **Uniforms are floats.** Counts and indices reach the shader as floats, exact up to 2^24; convert with `uint( x + 0.5 )`. Avoid `linear` and other HLSL keywords as names.
- **Ordering**: within one view, every dispatch runs before every draw, whatever the submit order. Across views, bgfx runs them in view order, so put a compute pass in a view that is ordered before the views that read its results (`bgfx::setViewOrder` if the ids are not already in that order).

The worked example is GPU particles (`Modules/Moonlight/Source/Particles/GpuParticles.cpp`, `Assets/Shaders/Particles/ParticleSim.comp`, `Docs/Rendering-Pipeline.md`): two four-vec4 record buffers per system, a vec4 uniform array plus a mat4, one dispatch per system in the frame compute view, and the instance buffer then bound to a draw with `bgfx::setInstanceDataBuffer`. The alpha sort (`ParticleSort*.comp`) shows the rest: a per-camera pass in a view of its own (it needs the camera, so not in `RunFrameCompute`), groupshared memory with `SHARED` and `barrier()` (barriers only in uniform control flow: loop bounds from uniforms are fine), a `.sh` include shared by several compute shaders, a chain of dependent dispatches in one view, and an indirect buffer (`bgfx::createIndirectBuffer`, bound with `setBuffer` and declared `BUFFER_WO( name, uvec4, n )`) that a dispatch fills and `bgfx::submit( view, program, indirect )` draws from. Write the indexed arguments as two `uvec4`s yourself (`(indexCount, instanceCount, firstIndex, baseVertex)`, `(firstInstance, 0, 0, 0)`): `bgfx_compute.sh`'s `drawIndexedIndirect` adds `bgfx_indirectArgBase`, a predefined uniform only the GL backend sets.

A pass that reads what was drawn this frame is the second example: the luminance histogram for eye adaptation (`RenderPasses/TextureHistogram.cpp`, `Assets/Shaders/Post/Histogram*.comp`, `ExposureHistogram.comp`; `Rendering-Pipeline.md` > Eye adaptation). It samples a texture from a compute shader (`SAMPLER2D` + `texture2DLod`, bound with `bgfx::setTexture`), keeps per-group counts in `SHARED` memory with `barrier()` instead of atomics, merges them in a second dispatch in the next view, and writes a 1x1 `BGFX_TEXTURE_COMPUTE_WRITE` image (`IMAGE2D_WO( name, r32f, stage )`, `bgfx::setImage`) that a later fragment pass samples.

GPU-driven culling (ME-389; `Culling/GpuMeshCulling.cpp`, `Assets/Shaders/Culling/GpuCull*.comp`, `Rendering-Pipeline.md` > GPU-driven culling and indirect draws) shows a few other patterns:
- **Ordered stream compaction without atomics**: count per group (a groupshared reduction), a running offset per segment, then a write at each item's rank (a groupshared Hillis-Steele scan). The output keeps input order, so the result does not depend on thread timing. Each segment (instance batch) is padded to whole groups, so a group never straddles two.
- **Integer ids in an index buffer** (`createDynamicIndexBuffer( n, BGFX_BUFFER_INDEX32 | BGFX_BUFFER_COMPUTE_READ )`, declared `BUFFER_RO( name, uint, stage )`).
- **One dispatch for several views**, with the view as `gl_WorkGroupID.y` and the planes in a uniform array.
- **Persistent records with a scatter pass**: a frame's changed rows go up as one small dynamic buffer, and a dispatch writes them into place.
- **Indirect draws over a region of a compute-written instance buffer**: `setInstanceDataBuffer( dynamicVb, start, num )`, then `bgfx::submit( view, program, indirect, index )`. That also works for a submit with `BGFX_DISCARD_NONE` followed by a second submit (the depth prepass).
- **A mip chain built in compute** (ME-400's depth pyramid, `GpuCullDepthPyramid.comp`): one dispatch writes five mips of one texture (five `IMAGE2D_WO` bindings of the same texture at different mips, `bgfx::setImage( stage, texture, mip, ... )`; stages past the last real mip get a mip that is never written), reducing in groupshared memory. The next pass reads the last of them through a sampler at an explicit lod, so it writes into a *different* texture: a texture bound as an image and a sampler in one dispatch would need two layouts at once on Vulkan, and D3D11 can't load typed UAVs portably. Reading one texel exactly: point-clamp sampler flags on `setTexture` and the texel's centre uv with `texture2DLod`. A depth texture samples like any other (`.x`).
- **Keep a result rather than recompute it in another program.** Two compute programs that evaluate the same float test (a projection, a divide, a `floor`) can round differently. When one pass's count must match another pass's writes, write the per-item result to a buffer in the first and read it in the second (`s_occState`).
- **Dispatches that must not see the draws before them get a view after those draws** (the pyramid reads the prepass depth, so its views come after the prepass view), and draws that need their results go in a view after that (the second prepass view).
`GpuCullingTests.cpp` runs the passes' arithmetic on the CPU (`SimulateGpuCull`) against a plain cull, and checks the shader's constants against the C++ ones. Its occlusion cases ray cast small scenes on the CPU, build the pyramid with `BuildHiZ`, and check that every box `HiZBoxVisible` calls hidden is behind the depth at every pixel it covers.

The third is froxel volumetric fog (`PostProcess::RenderFog`, `Assets/Shaders/Post/FogFroxel*.comp`, `FogFroxel.sh`, `FogFroxel.frag`; `Rendering-Pipeline.md` > Fog): a per-camera chain of three dispatches, each in its own view, over RGBA16F 3D textures. It shows the rules for compute that reads the scene's lighting:

- **Write images write-only, read through samplers.** D3D11 can't load a typed RGBA16F UAV without typed-UAV-load support, so each volume is written with `IMAGE3D_WO( name, rgba16f, stage )` and the next pass reads it with `SAMPLER3D` + `texture3DLod` (bound with `bgfx::setTexture`), ping-ponging two volumes where a pass needs last frame's. Images and samplers share one stage array: keep their stages apart (the fog passes use 0 for the image, 1-2 for their samplers, and `Lighting.sh` owns 8-15).
- **One view per dependent dispatch.** A pass that samples the previous pass's image goes in the next view; bgfx orders views, not dispatches inside one.
- **No `Common.sh` in compute.** It pulls `ShaderLib.sh`, which samples with implicit LOD (`texture2D`, HLSL `Sample`), and compute shaders have no derivatives. Include `Lighting.sh` and `Fog.sh` directly: they use only `texture2DLod`, `textureCubeLod` and the shadow compare (`SampleCmpLevelZero`), all compute-safe.
- **Check the format before relying on it.** `FrameBuffer::EnsureFroxelTargets` asks `bgfx::getCaps()->formats[RGBA16F]` for `BGFX_CAPS_FORMAT_TEXTURE_3D` and `BGFX_CAPS_FORMAT_TEXTURE_IMAGE_WRITE` and returns false (the march takes over) without them.

What has been checked: the compile tests (`Tests/Source/ShaderGraphTests.cpp`, including the froxel fog shaders, and `ParticleTests.cpp` for `ParticleSim.comp`) build for `spirv`, `430` and `metal` on Linux (and `s_5_0` on a Windows host, not run here); `StageFromPath`, the cook classification and the `Compute` cap have unit tests. Dispatches have run on Vulkan: on an RTX 4090 with NVIDIA's driver, and on lavapipe (Mesa's software renderer), where `ParticleSim.comp` writes the instance buffer a draw then reads, and editing it in a running editor rebuilt the program. GPU particles have also dispatched on Mesa OpenGL 4.3 (lavapipe, `--renderer gl`, ME-375), matching the CPU emitter, and the `"Compute": false` profiles fall back cleanly on GL. D3D11, D3D12 and Metal have not run a dispatch, so the vec4-element rule above comes from bgfx's own compute examples, not from testing here (ME-375 holds the Windows/macOS checklist; on D3D the read of `s_particleState` through a `RWBuffer<float4>` needs typed UAV loads of RGBA32F, the first thing to suspect if particles stick at their spawn point).

### Add a lit material type

1. Subclass `StandardMaterial`, or `Material` for a different shading model, and register it:

```cpp
#pragma once
#include "Materials/StandardMaterial.h"

class ClearcoatMaterial
    : public StandardMaterial
{
public:
    ClearcoatMaterial()
        : StandardMaterial( "ClearcoatMaterial" )   // uses the Standard shader unless you LoadShader another
    {
    }

    SharedPtr<Material> CreateInstance() final
    {
        return MakeShared<ClearcoatMaterial>( *this );
    }

    // Any extra state read in Use() must be folded into the key, and changes bump the revision.
    uint64_t GetInstanceBatchKey() const override;
    void SetClearcoat( float InValue ) { SetDrawValue( Clearcoat, InValue ); }

    ME_MATERIAL_FIELD float Clearcoat = 1.f;
};
ME_REGISTER_MATERIAL_NAME( ClearcoatMaterial, "Clearcoat" )
```

2. For a custom shader:
   - Author `Assets/Shaders/Foo.vert`, `.frag` and `.var`.
   - Include `Common.sh` and `Lighting.sh`, build a `Surface`, and call `shadeLight` / `shadeClusteredLights` / `ambientLighting` (copy `Standard.frag`'s structure).
   - Include `Fog.sh` and end with `fogForward` like `Standard.frag`. Otherwise the shader stays unfogged when drawn as a transparent (after the fog pass); for opaque draws it's a no-op.
   - Instanced shaders read the model matrix from `i_data0..3`.
   - Note that bgfx's shaderc only allows `gl_FragCoord` inside `main()`.
   - A custom shader isn't in the depth prepass (see Standard's discards and the depth prepass), so its opaque draws shade every layer the depth test lets through, as before.
3. Override `OnSerialize`/`OnDeserialize` for new fields; the base handles modes, colour, tiling, offset and textures.
4. Run `Tools/BuildShaders.sh Foo`, or just open the editor (it cooks), then edit live.

## Caveats & Fragility

- `VertexStretch::Pack` writes five vec4s, including the gather settings in the last one. It takes a reference to a 20-float array so old four-vec4 callers fail at compile time.

- **Batch-key completeness is on you.** A missing field causes silent, scene-dependent mis-batching.
- **So are revision bumps.** A direct write to a material field without `MarkChanged()` is not seen by a static mesh's kept command (ME-399). TerrainMaterial's layer fields are the exception: `RenderCore` writes them every frame for terrain patches, which are never kept.
- **Uniform names are global in bgfx.** Two materials declaring the same name with different types collide; the lighting library reserves `u_light*`, `u_cluster*`, `u_shadow*`, `u_cascade*`, `u_spotShadow*`, `u_env*`, `u_ambient*` and samplers on stages 8–15.
- **Blocking requests still block.** `ShaderLoad::Blocking`, `ShaderCommand`'s default, cooks and loads a missing shader on the spot; the renderer's passes ask that way, right after the startup prefetch has loaded everything. Hot reloads compile in the background, and until a recompile lands the old program keeps drawing. Editing `Common.sh` recompiles every loaded shader.
- **Froxel fog in a forward shader** (ME-395): define `FOG_FROXEL_STAGE` to a sampler stage the shader leaves free before including `Fog.sh`, and `fogForward` reads the camera's froxel volume (`s_froxelFog`) whenever `u_fogForward.z` is 1. The renderer binds the volume and sets that flag only for the variants it knows (`StandardFroxel.frag`, stage 7; `ParticleFroxel.frag`, stage 2; see `Rendering-Pipeline.md` > Fog); keep such a shader a separate variant, so the shader it comes from compiles exactly as before and draws nothing new when froxel fog is off.
- **Shader graph limits**: 16 parameter vec4s (`u_sgParams`) and 8 textures (stages 0-7) per graph; picking ignores a graph's vertex offset.
- **`.mat` metadata is vestigial.** Materials live inside `Mesh` JSON.
- **Unknown material names become `StandardMaterial`** (`Mesh::OnDeserialize` fallback); a renamed material class degrades scenes without errors.
- **Windows/macOS cook paths** were rewritten during the overhaul but are only verified on Linux.

## Related Docs

- `Docs/ShaderGraph.md` — node-based materials, particle / decal / post-process graphs
- `Docs/Rendering-Pipeline.md` — where `Use`, batching, lighting and shadows execute
- `Docs/Resources-and-Assets.md` — the metadata, cook and file-watcher machinery
- `Docs/Serialization-and-Scenes.md` — the `Mesh` JSON that embeds materials

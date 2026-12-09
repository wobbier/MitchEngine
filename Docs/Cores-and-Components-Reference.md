# Cores and Components Reference

The catalog: every core (system) and component the engine ships, what each core filters on, when it updates, and which components are decorative or orphaned. Audio, Physics, Animation, Navigation, Rendering, UI, and Scripting have their own docs.

> Verified against engine commit 047f57b8, 2026-07-10; the rendering rows (RenderCore, ParticleCore, Mesh, Light, PostProcess, ParticleSystem) against 1fa55311, 2026-10-09 (overhaul Wave 3); the physics rows against 8fdd99b1, 2026-10-09 (overhaul Wave 4); the animation rows (AnimationCore, Animator, Model, Mesh skinning) against 07617c5f, 2026-10-09; the audio rows against afce7083, 2026-10-09; the scripting rows against 6a4b006f, 2026-10-09; the navigation rows against 8d6769a5, 2026-10-10; resident terrain and render ordering against `73fbac9d` plus the resident terrain change, 2026-10-18; the Light and PostProcess rows against 94407e9d plus the concert lighting change, 2026-10-29; the Camera and CameraCore rows against 89e036be plus the render texture change, 2026-10-29; the ParticleCore and ParticleSystem rows against ff71f21c plus the GPU particles change, 2026-11-14.

## Overview

Cores come in two flavors (see `Docs/Architecture.md`): **engine-owned** (created in `Engine::Init`, ticked explicitly by the frame loop) and **scene-loaded** (declared in a `.lvl` file's `"Cores"` array, ticked via `World::UpdateLoadedCores` — *only while the world is started*, i.e. Play mode or game builds). Filters use the DSL from `Docs/ECS.md`.

## Cores

| Core | Filter | Flavor | One-liner |
|------|--------|--------|-----------|
| `SceneCore` (`Source/Cores/SceneCore.h`) | `Transform` | engine-owned | Owns the root transform entity and the scene hierarchy |
| `CameraCore` (`Source/Cores/Cameras/CameraCore.h`) | `Camera` + `Transform` | engine-owned | Builds `Moonlight::CameraData` commands; makes its world's `SingletonCamera` (the main camera, ME-297) with its default camera as the fallback; sizes and schedules render texture cameras |
| `RenderCore` (`Source/Cores/Rendering/RenderCore.h`) | `Transform` + (`Mesh`, `Model` or `Terrain`) | engine-owned | Gathers `Light`s and `Decal`s, parallel AABB cull + `MeshCommand` fill for every mesh — see `Docs/Rendering-Pipeline.md` |
| `ParticleCore` (`Source/Cores/Rendering/ParticleCore.h`) | `Transform` + `ParticleSystem` | engine-owned | Simulates particle systems (job per system) into renderer batches; runs in edit mode too, so effects preview live. Decides each system's CPU/GPU path on the main thread and creates its compute buffers; a GPU system only runs its emitter in the job (the renderer dispatches the rest) |
| `AudioCore` (`Source/Cores/AudioCore.h`) | `AudioSource` | engine-owned | FMOD: mixer buses, listener placement, 3D source sync, overlapping one-shots, pause with the game — see `Docs/Audio.md` |
| `RmlUiCore` (`Source/Cores/UI/RmlUiCore.h`) | `UIDocument` | engine-owned | RmlUi documents: one context per world (plus one per shown `UISurface`), input and gamepad navigation, hot reload, inline actions, C# view models, offscreen render composited over the main camera — see `Docs/UI-RmlUi-and-ImGui.md` |
| `TerrainCore` (`Source/Cores/TerrainCore.h`) | `Transform` + `Terrain` | engine-owned | Publishes/validates resident terrain, completes required collision assets before play, and reports collision readiness — see `Docs/Terrain.md` |
| `PhysicsCore` (`Source/Cores/PhysicsCore.h`) | `Transform` + one of (`Rigidbody`, a collider, `Terrain`, `CharacterController`, `PhysicsJoint`) | engine-owned | Box3D world: fixed-step simulation (play mode), interpolated poses, edit-mode body sync, `CollisionEvent`s, queries, character mover — see `Docs/Physics.md`. Old scenes' `"PhysicsCore"` core entries resolve to it |
| `Physics2DCore` (`Source/Cores/Physics2DCore.h`) | `Transform` + one of (`Rigidbody2D`, a 2D collider, `CharacterController2D`, `PhysicsJoint2D`) | engine-owned | The Box2D counterpart in the XY plane: same lifecycle, events (`Is2D`), layers and queries — see `Docs/Physics.md` |
| `AnimationCore` (`Source/Cores/AnimationCore.h`) | `Transform` + `Animator` | engine-owned | Plays Animators while the world is started: binds clips to node entities by name, steps state machines, samples poses in parallel, writes Transforms, fires `AnimationEvent`s — see `Docs/Animation.md` |
| `NavigationCore` (`Source/Cores/NavigationCore.h`) | `Transform` + one of (`NavMeshSurface`, `NavMeshAgent`) | engine-owned | Recast / Detour: loads or bakes (async, saved next to the scene) each surface's navmesh, runs a DetourCrowd per navmesh while the world is started, path / sample / raycast queries, debug draw — see `Docs/Navigation.md` |
| `ScriptCore` (`Source/Cores/Scripting/ScriptCore.h`) | `ScriptComponent` | engine-owned (scripting builds) | .NET script lifecycle while the world is started: `OnStart` after a physics sync, `OnFixedUpdate` before each physics step, `OnUpdate` after the scene-loaded cores, `OnDestroy` with the entity; inspector has Rebuild && Reload — see `Docs/Scripting-DotNet.md`. Old scenes' `"ScriptCore"` core entries resolve to it |
| `SelfDestructor` (`Source/Cores/Utility/SelfDestructCore.h`) | `SelfDestruct` | scene-loaded | Kills entities when their `Lifetime` expires (note the class name — not "SelfDestructCore") |
| `FlyingCameraCore` (`Source/Cores/Cameras/FlyingCameraCore.h`) | `FlyingCamera` + `Camera` + `Transform` | scene-loaded | Free-fly camera: the `Move` / `Look` actions (or WASD + right-drag), E / Q or shoulders to rise and sink, sprint — see `Docs/Input.md` |
| `EditorCore` (`Modules/Havana/Source/Cores/EditorCore.h`) | — | editor-only | Selection/gizmo state — see `Docs/Editor-Havana.md` |

### Update phases at a glance

```mermaid
flowchart TD
    A["World::Simulate: membership synchronization"] --> T["TerrainCore: resident data and transform validation"]
    T --> P["Fixed steps: game cores, scripts and Game fixed update, then physics"]
    P --> B["Game cores and ScriptCore Update"]
    B --> C["SceneNodes Update and Game OnUpdate"]
    C --> N["Navigation Update"]
    N --> D2["Animation Update"]
    D2 --> LU["Game cores and scripts LateUpdate"]
    LU --> D["Audio Update"]
    D --> E["Particles Update"]
    E --> F["UI Update"]
    F --> R["Resource finalization and pending model expansion"]
    R --> G["Cameras Update, engine-owned LateUpdate hooks"]
    G --> M["Terrain publication and RenderCore command preparation"]
```

`CameraCore::Update` runs **only inside the LateUpdate block** — camera moves made in `Game::OnUpdate`/scripts apply the same frame; camera *reads* during update see last frame's matrices.

Physics (Box3D) has its own deep dive: `Docs/Physics.md`.

Audio (FMOD) has its own deep dive: `Docs/Audio.md`.

## Components

| Component | File | Purpose |
|-----------|------|---------|
| `Transform` | `Source/Components/Transform.h` | Hierarchy node: position/rotation/scale, parent/children (`SharedPtr<Transform>` links), name. Dirty-flag cached matrices — see below |
| `Camera` | `Source/Components/Camera.h` | Projection (perspective, or orthographic with `OrthographicSize` = half the view height in metres), FOV, near/far (metres, default 0.1/1000), clear type (color/skybox/procedural), per-camera `ProceduralSky` (time of day, time scale, latitude, turbidity, month; moon phase, sun/moon size, moon and star brightness; cloud coverage, density, altitude, thickness, wind speed and direction; see `Docs/Rendering-Pipeline.md`, Procedural sky), main-camera flag; a render texture target (`TargetTexture`, a `.rendertexture` it renders into every `UpdateInterval` frames instead of the screen) and pass switches (`SunShadows`, `AmbientOcclusion`, `VolumetricFog`; see `Docs/Rendering-Pipeline.md`, Render textures); `CullingMask`, the entity layers it draws (`Docs/Rendering-Pipeline.md`, Overlay cameras → Culling masks); `Camera::GetMain( world )` (the world's main camera: `SingletonCamera`, a world singleton, ME-297) and the static `Camera::EditorCamera` (Havana's own) |
| `Terrain` | `Source/Components/Graphics/Terrain.h` | Resident terrain asset reference, lit surface settings and static collision; internal patches remain outside the entity hierarchy — see `Docs/Terrain.md` |
| `Mesh` | `Source/Components/Graphics/Mesh.h` | One renderable mesh: `MeshData*` (primitives share one geometry per shape: Plane, Cube, Sphere, Cylinder, Capsule), per-instance material (default `StandardMaterial`), `CastShadows`, renderer cache slot `Id`. Skinned meshes resolve their bone entities by name and build a bone palette each frame (`UpdateSkin`) |
| `Model` | `Source/Components/Graphics/Model.h` | Assimp model instance with private node poses and render parts. Expose selected source nodes as ordinary `ModelNode` entities. Legacy files retain their expanded hierarchy; the inspector provides an undoable compact conversion and lists animation clips |
| `TwoBoneIK` / `LookAtIK` | `Source/Components/Animation/IKConstraints.h` | Inverse kinematics on bones after the poses are written: a limb reaching a target (with a pole), or a bone chain aiming at one (angle limit) — see `Docs/Animation.md` |
| `Animator` | `Source/Components/Animation/Animator.h` | Plays the Model's (or `ClipSource`'s, or code-built) clips on private model poses or expanded node entities: states, 1D blends, parameter / exit-time transitions with cross-fades, event markers; `Play`, `SetFloat` / `SetBool` / `SetTrigger` |
| `Light` | `Source/Components/Lighting/Light.h` | Directional / Point / Spot / Bar / Box / Rectangle: colour, intensity, range, cone angles; bar length/radius along local X, box XYZ size, rectangle face width/height on local XY emitting along forward (+Z) through the spot cone angles (a feathered panel beam measured from the face; 89 is a near hemisphere). Bar/box/rectangle are unshadowed extended emitters. Other types support shadows (texel-unit biases, shadow distance). Scenes' old `DirectionalLight` components migrate on load |
| `Decal` | `Source/Components/Graphics/Decal.h` | Projects an albedo (plus optional normal map, metallic, roughness, emissive) through the entity's box scaled by `Size`, along its forward axis, onto the opaque surfaces inside; lit like them, faded on surfaces turned away (`AngleFade`), ordered by `SortOrder` |
| `PostProcess` | `Source/Components/Graphics/PostProcess.h` | Per-camera exposure (manual / auto), tonemapper, bloom, SSAO, height fog (analytic or volumetric: up to 256 steps, temporal accumulation, local-light anisotropy), temporal AA, depth of field, colour grading, vignette, film grain (`FilmGrain`, `FilmGrainSize`, `FilmGrainFrame`), FXAA |
| `ParticleSystem` | `Source/Components/Effects/ParticleSystem.h` | Emitter: shapes, rate + burst, randomized ranges, over-lifetime size/colour/alpha, gravity/drag/noise, world or local space, billboard/stretched/flat soft particles with flipbooks. `Simulation`: CPU (default, the reference) or GPU (a compute shader where compute is available, otherwise CPU; Alpha systems are sorted per camera on the GPU, `GpuSortCameras`; count and bounds are estimates) |
| `Rigidbody` | `Source/Components/Physics/Rigidbody.h` | Static / kinematic / dynamic body: mass, damping, gravity scale, CCD, axis locks, interpolation; forces, velocities, `MoveTo`, `Teleport` |
| `BoxCollider` / `SphereCollider` / `CapsuleCollider` / `MeshCollider` | `Source/Components/Physics/Colliders.h` | Collision shapes (centre, trigger, friction, restitution, density); compound into an ancestor's `Rigidbody`, static on their own |
| `PhysicsJoint` | `Source/Components/Physics/PhysicsJoint.h` | Fixed / hinge / ball-socket / slider / distance joint with limits, motor, spring, break force |
| `CharacterController` | `Source/Components/Physics/CharacterController.h` | Upright capsule moved by the Box3D mover: walk, slopes, ground snap, jump, push |
| `Rigidbody2D` | `Source/Components/Physics/Rigidbody2D.h` | 2D body in the XY plane: type, mass, damping, gravity scale, bullet, freeze rotation, interpolation; forces, velocities, `MoveTo`, `Teleport` |
| `BoxCollider2D` / `CircleCollider2D` / `CapsuleCollider2D` / `PolygonCollider2D` / `EdgeCollider2D` | `Source/Components/Physics/Colliders2D.h` | 2D shapes (offset, trigger, friction, restitution, density); polygons up to 8 hull vertices, edges as two-sided segments |
| `PhysicsJoint2D` | `Source/Components/Physics/PhysicsJoint2D.h` | Fixed / hinge / slider / distance / wheel joint with limits, motor, spring, break force |
| `CharacterController2D` | `Source/Components/Physics/CharacterController2D.h` | Platformer capsule on the Box2D mover: run, slopes, ground snap, jump with coyote time, push |
| `AudioSource` | `Source/Components/Audio/AudioSource.h` | Clip on a mixer bus: volume, pitch, mute, loop, PlayOnAwake, 2D/3D spatial blend, min/max distance, rolloff, doppler, priority; `Play`, `PlayOneShot` (overlapping), `Stop`, `Pause`; also declares the `wav`/`mp3` metadata types |
| `AudioListener` | `Source/Components/Audio/AudioListener.h` | Where the game hears from; the first active one wins (else the camera) |
| `NavMeshSurface` | `Source/Components/Navigation/NavMeshSurface.h` | Bakes and holds a navmesh for one agent size: sources (all / children / volume, colliders and/or meshes, layer mask), default area, Recast settings, output file, bake on load; inspector Bake / Clear |
| `NavMeshAgent` | `Source/Components/Navigation/NavMeshAgent.h` | Crowd agent: speed, acceleration, turning, stopping distance, radius / height, avoidance quality, area mask, base offset, link jump arc; `SetDestination`, `Stop`, `Warp`, path state |
| `NavMeshModifier` / `NavMeshModifierVolume` / `NavMeshLink` / `NavMeshObstacle` | `Source/Components/Navigation/NavMeshModifiers.h` | Bake markup: ignore or re-area geometry (optionally its children), re-mark a box, connect two points off-mesh; obstacles carve the navmesh at runtime |
| `ScriptComponent` | `Source/Components/Scripting/ScriptComponent.h` | Script by type name + `m_dotnetHandle` (int, stable across hot reloads) + started flag + saved-fields JSON; the instance is created on load and started on Play |
| `UIDocument` | `Source/Components/UI/UIDocument.h` | An `.rml` document shown by `RmlUiCore` (visibility, sort order as z-index); old scenes' Ultralight `BasicUIView` loads as one |
| `UISurface` | `Source/Components/UI/UISurface.h` | Shows the entity's `UIDocument` on its mesh (a face of its box) instead of the screen, with its own context, target and raycast mouse input — see `Docs/UI-RmlUi-and-ImGui.md` |
| `FlyingCamera` | `Source/Components/Cameras/FlyingCamera.h` | Free-fly parameters (speed etc.) for `FlyingCameraCore` |
| `DebugCube` | `Source/Components/Debug/DebugCube.h` | Debug visualization cube |
| `SelfDestruct` | `Source/Cores/Utility/SelfDestructCore.h` | Lifetime in seconds; the core kills the entity when it expires (declared in the core's header, not `Source/Components/`) |

### Transform dirty-flag semantics

`Transform` tracks `IsLocalToWorldDirty` / `IsWorldToLocalDirty` separately. `SetDirty(true)`:

- **early-outs if already dirty** (`if( Dirty && IsLocalToWorldDirty ) return;`) — repeated mutation of the same subtree costs one flag write, and
- **propagates eagerly to children** (recursive), so any descendant's cached matrix is invalidated immediately.

Matrix recompute is **lazy** — `GetLocalToWorldMatrix()` rebuilds (parent-first) only when dirty. A static scene costs near-zero per frame; the expensive pattern is *wide* mutation (e.g. physics writing every awake dynamic body's transform each frame). World-space setters (`SetWorldPosition`) convert through the parent's `GetWorldToLocalMatrix`.

## Caveats & Fragility

- **Expanded legacy models keep their generated entities.** New compact models own their render parts; exposed `ModelNode` entities remain ordinary scene children. Removing a Model leaves those children, but they no longer follow a source pose.
- **The main camera is per world** (`SingletonCamera`, ME-297; `EditorCamera` stays a static) and is used by resize, UI sizing, and picking; worlds without a main camera silently skip those paths.
- **Component headers pull editor includes**: several component headers include `imgui.h`/`HavanaUtils.h` unconditionally (e.g. `Source/Cores/Utility/SelfDestructCore.h`) — kept building by ImGui being present in most configs (`ME_IMGUI` covers editor, tools, and profiling builds).
- **`SelfDestructor` vs "SelfDestructCore"** naming mismatch — grep for the class, not the filename.

## Related Docs

- `Docs/ECS.md` — filter DSL, registration, core lifecycle hooks
- `Docs/Architecture.md` — which cores tick where in the frame
- `Docs/Animation.md` — `Animator` and `AnimationCore` in depth
- `Docs/Navigation.md` — navmesh surfaces, agents and `NavigationCore` in depth
- `Docs/Rendering-Pipeline.md`, `Docs/UI-RmlUi-and-ImGui.md`, `Docs/Scripting-DotNet.md` — the specialized cores in depth
- `Docs/State-of-the-Engine.md` — verdicts on the orphaned pieces

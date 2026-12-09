# Animation

For scripted game-object transforms and reflected camera/component properties, see
[Object and property sequences](Sequences.md), authored with the ImSequencer window.

Skeletal animation runs in three stages:

- **Import:** `ModelResource` turns Assimp animations into `AnimationClip`s, and turns skin weights into a second vertex stream.
- **Playback:** the engine-owned `AnimationCore` plays `Animator` components. It writes poses to the compact Model's private node transforms, or to node entities in legacy expanded imports.
- **Skinning:** `RenderCore` builds a bone palette per skinned render part from the evaluated nodes, and the renderer skins on the GPU in the main, shadow and picking passes.

Expose a source node from the Model inspector to create an ordinary attachment entity. Its children
(a camera, weapon, hat or emitter) follow the evaluated pose, including IK, before late-update
consumers read it. Renaming that entity does not change its animation binding. Expanded imports
still support direct bone parenting. The editor's play snapshot restores the authored pose on Stop.

Baked vertex animation moves vertices, not source-node transforms. Exposing a material group on
the Sponza knight therefore does not create a moving head/hand socket. Such attachments require
separately authored/baked transform tracks or a skeletal export.

> Verified against engine commit 07617c5f, 2026-10-09 (overhaul Wave 4); layers, 2D blends and root motion against b0f082f8, 2026-10-10; additive layers and editor previews against 2d07489b, 2026-10-10; `ClipSource` background loads against ac23d33f plus the background loads change, 2026-10-16; the FBX skin repair against 78e47156 plus the skin repair change, 2026-11-12.

## Overview

| Concept | Type | Notes |
|---------|------|-------|
| Clip | `Moonlight::AnimationClip` | Name, duration in seconds, one `AnimationChannel` per animated node (position / rotation / scale keys with their own times) |
| Player | `Animator` component | On the entity whose descendants the clips animate (usually the `Model` entity) |
| Playback system | `AnimationCore` | Engine-owned. Binds, steps the state machine, samples on the job system, writes Transforms |
| State | `AnimatorState` | One clip, or a blend over `BlendClips`: 1D by one float parameter, 2D by two (freeform, gradient band). Has speed, loop and layer settings |
| Layer | `AnimatorLayer` | Its own states and cross-fades over the bones in its `Mask` (each with its descendants), blended over the layers below by `Weight`: `Override` replaces their pose, `Additive` adds its motion |
| Transition | `AnimatorTransition` | From (or any state) → To. Condition on a parameter, optional exit time, cross-fade duration |
| Parameter | `AnimatorParameter` | Float, Bool or Trigger (a trigger is consumed by the transition that fires on it) |
| Event marker | `AnimatorEventMarker` | Normalized time in a state. Fires an `AnimationEvent` each time playback passes it |
| Skinned mesh | `Mesh` with `MeshData::IsSkinned()` | Up to 128 bones and 4 weights per vertex |

## Key Files

| Path | Role |
|------|------|
| `Modules/Moonlight/Source/Scene/AnimationClip.h` / `.cpp` | Clip and channel data; `AnimationClip::Sample` (linear position/scale, slerped rotation, clamped at the ends) |
| `Modules/Moonlight/Source/Graphics/ModelResource.cpp` | `ProcessAnimations` (keys converted to seconds), `ProcessSkin` (top-4 weights, offsets, bone radii) |
| `Modules/Moonlight/Source/Graphics/MeshData.h` | `kMaxBones`, `BoneNames`, `BoneOffsets`, `BoneRadii`, the skin vertex buffer (`InitSkin` / `GetSkinBuffer`) |
| `Modules/Moonlight/Source/Graphics/ShaderStructures.h` | `SkinWeightsVertex`: 4 × `uint8` indices (normalized) + 4 × float weights, stream 1 |
| `Source/Components/Animation/Animator.h` / `.cpp` | Component, state-machine data, runtime API, `AnimationEvent` |
| `Source/Cores/AnimationCore.h` / `.cpp` | Binding, state machine, sampling, pose writing |
| `Source/Components/Graphics/Mesh.cpp` | `ResolveBones`, `UpdateSkin` (palette + posed bounds), `GetWorldBounds` |
| `Assets/Shaders/Skinning.sh` | `u_bones[MAX_BONES]` (128 unless a build defines it: the web cook uses the Web profile's `MaxSkinBones`, `Docs/Cooking.md`) and `skinMatrix(indices, weights)` |
| `Assets/Shaders/StandardSkinned.vert`, `ShadowDepthSkinned.vert`, `Picking/picking_skinned.vert` | Skinned variants of the main, shadow and picking vertex shaders |
| `Tests/Source/AnimationTests.cpp` | Sampling, playback, transitions, 1D / 2D blends, events, layers, root motion |

## How It Works

### Import

FBX combined animation channels are rebased when Assimp retains a static helper chain above
their target node. This prevents pre-rotations and bind translations from being applied twice;
channels targeting the helper nodes themselves retain their original local keys.

FBX skins on a transformed root mesh are repaired while cooking
(`ModelResourceMetadata::RepairRootMeshSkins`). Assimp's FBX importer (5.1 to 5.4) builds each
bone's offset from the transform of the mesh's parent rather than the mesh's own place in the
scene. Blender exports an armature and its mesh as two objects at the scene root, each scaled 100x
and turned -90 degrees about X, so such a skin bound as if the mesh had no transform and drew a
hundredth of its size, lying down. Where a mesh sits at the scene root (under nothing but its own
`$AssimpFbx$` helper nodes) with a transform, and most of its bones' offsets just undo the bone's
own place in the scene, the cook multiplies the mesh's transform into every offset. Offsets that
already account for it are left alone, as are rigs exported out of their bind pose, meshes under
another object, and every format but FBX. Models cooked before this keep their old offsets until
their `.assbin` is deleted or they're reimported. Proof: ModelImportTests' transformed root mesh
case.

For assets supplied as baked USD vertex animation, `Tools/BakeUsdVertexAnimation.py INPUT.usd
OUTPUT.obj` creates an OBJ, MTL, and `.obj.vertexcache` sidecar (requires Python `usd-core` and
`numpy`). The cache retains every authored vertex position and interpolates between frames.
The OBJ groups geometry by material. Source vertex IDs stored in its color channel survive
Assimp welding, UV/normal splits and vertex reordering, including coincident vertices with
different motion. Each instance samples into a dynamic vertex buffer once when its clock changes;
main, shadow and picking passes reuse that posed buffer with the regular shaders. Sampling jobs
cover disjoint vertex ranges, shading bases follow the posed neighboring triangle, and posed
bounds are combined from those ranges. A paused/edit-mode pose performs no sampling or upload.
Keep the vertex-cache sidecar beside the OBJ when distributing the asset. The importer adds a
`Baked animation` clip and a `__VertexAnimationClock` node; ordinary Animator playback, preview,
scrubbing, and Stop drive/restore its clock. Each model instance owns its posed buffers; samples are
shared as immutable data. Sponza's knight uses this path because the supplied FBX contains Maya
control curves and no exported skin clusters/weights.

`ModelResource::Load` (and the `.assbin` export in `ModelResourceMetadata::Export`) read with `aiProcess_LimitBoneWeights` in addition to the usual flags.

- **Clips.** `ProcessAnimations` creates one `AnimationClip` per `aiAnimation`. Key times are divided by `mTicksPerSecond` (25 when the file leaves it at 0). An unnamed animation is called `Animation N`.
- **Skin.** `ProcessSkin` handles every mesh with bones:
  - It keeps the four strongest influences per vertex, normalizes them, and uploads them as vertex stream 1.
  - It records each bone's name and offset (inverse bind) matrix.
  - It records a **reach radius**: the largest distance from the bone to a vertex it moves by more than 5%.
  - A mesh with more than `MeshData::kMaxBones` (128) bones logs a warning and stays unskinned.

### Binding

`AnimationCore::Bind` runs on an Animator's first update after `World::Start`. `OnStart` unbinds every Animator, so the bind pose is the scene as authored.

1. **Find the clips.** In order:
   1. clips handed over with `Animator::UseClips` (procedural or code-built animation);
   2. the clips of the model at `ClipSource`, which lets several characters share one rig's clips. That model loads in the background, and the Animator binds on the first update after it's ready (as it already waits for its own `Model`);
   3. the clips of the `Model` on the same entity.
2. **Build the states.** If `States` is empty, every clip becomes a state of the same name.
3. **Bind channels to nodes.** For compact Models, each channel's `NodeName` first matches the private source-node tree. For expanded imports it matches the Animator entity and its descendants. A name found more than once binds to its first match, with ancestors before descendants. Each binding remembers the node's local position, rotation and scale as its bind pose.
4. **Layers.** The base layer drives every binding. Each `AnimatorLayer` gets a bone mask: a binding is in it when its node, or any ancestor up to the Animator, is named in `Mask`. An empty mask means every binding.
5. **Root.** The root binding is the `RootBone` binding, or the animated node closest to the Animator. World up is stored in its parent's space, which is what "horizontal" means for root motion.
6. **Start playing.** With `PlayOnStart`, `DefaultState` starts on the base layer (the first base-layer state when empty), and every layer with a `DefaultState` starts it.

### Each frame

`AnimationCore::Update` runs in `Engine::Run` after `Game::OnUpdate`, and before audio, particles and `RenderCore`. Gameplay therefore sets parameters for the same frame's pose. It only advances while the world is started (play mode, or game builds).

1. **State machine** (main thread, per Animator, per layer):
   1. Pending `Play()` calls apply first, each in its state's layer. A name that is a clip but not a state becomes an implicit base-layer state.
   2. If the layer isn't cross-fading, the first matching transition into one of its states fires. Transitions are checked in declaration order.
   3. Time advances by `delta × Animator::Speed × state Speed`. Non-looping states clamp at their end.
   4. Event markers passed during the step fire `AnimationEvent { Entity, State, Name }`, once per lap.
2. **Sampling** (`ParallelFor` over the playing Animators):
   - **Starting pose.** Each binding starts from its bind pose, and keyed properties override it. A clip with only rotation keys therefore keeps the authored positions.
   - **1D blends.** The two `BlendClips` around the parameter value are blended. Their thresholds are sorted at sample time, and the clips stay in phase by normalized time.
   - **2D blends** (`BlendParameterY` set). Each clip sits at `(Threshold, ThresholdY)`. Weights use gradient band interpolation (freeform cartesian):
     - each clip's weight falls off towards every other clip, then the weights are normalized;
     - a point exactly on a clip plays only that clip, and a point outside every band plays the nearest clip;
     - at most the eight strongest clips are sampled.
   - **Cross-fades.** The previous state is blended in with a smoothstep weight over the transition's `Duration`.
   - **Layers.** Each playing layer above the base acts on its masked bindings, scaled by its `Weight` (`SetLayerWeight` at runtime):
     - **Override** layers replace the pose (blended by weight).
     - **Additive** layers add their motion. The layer's state is also sampled at its first frame (time 0, same blend weights), its *reference*. The difference between the pose and the reference is added on top: the position offset, the rotation `inverse(reference) × pose` applied in the bone's frame (slerped from identity by weight), and the scale ratio. Cross-fades blend the two states' differences. So a breathing or flinch clip authored on any pose adds just its motion to whatever plays below.
   - **Root motion** (base layer). The root binding's travel since last frame is summed over the weighted clips (and cross-faded), handling loop wraps, and its vertical part dropped. So is its **turn**: the change in its heading about up, from a swing-twist decomposition of each clip's rotation change. `GetRootMotion()` reports the travel in world space, and `GetRootTurn()` the turn in degrees about world up.
3. **Write** (serial): `SetPosition` / `SetRotation` / `SetScale` on each private or entity node's `Transform`. Exposed attachment entities are synchronized from the resulting model-space pose.
4. **Root motion** (with `ApplyRootMotion`): the root bone is held above the entity horizontally (vertical motion stays in the bone), and the entity moves by the travel instead: through `CharacterController::Move` when it has one, so it still collides, or by moving its Transform. With `RootRotation` (on by default) the root also keeps its bind heading (tilt and roll stay in the bone), and the entity turns by the turn about world up.

5. **Inverse kinematics** (`AnimationCore::SolveIK`, serial, after every pose is written): each active `TwoBoneIK`, then each `LookAtIK`, in the world. They work on any bones, animated or not, so procedural rigs work too. The late update then sees the solved pose (`Docs/Architecture.md`).

`Animator::Stop()` freezes the pose. Setting `Speed` to 0 does the same but keeps transitions and events live.

### Sprite flipbooks

Flipbooks (LOOK-S4) are clips too, so 2D characters get the same state machine as skinned ones:
- **The asset.** A `.spriteanim` (`Graphics/SpriteSheet.h`, `SpriteAnimation`) is JSON naming a `Sheet` (`.spritesheet`), `FramesPerSecond`, `Loop` and its `Frames` (sprite names). It is edited in the asset browser through reflection.
- **The clip.** `Animator::SpriteClips` lists `.spriteanim` paths. `Bind` turns each into an `AnimationClip` named after its file, with one `SpriteKey` per frame (`AnimationClip::Sprites`, `SampleSprite`) and `Duration` = frames / fps. The clips join the model's clips, or are the only clips: an Animator with sprite clips binds without a Model. Without `States`, each clip's state takes the file's `Loop`. `UseClips` clips with sprite keys work the same way.
- **Each frame.** After the state machine steps, `AnimationCore::ApplySprite` reads the base layer's current state and writes that clip's key into the entity's `SpriteRenderer` (`Sheet`, `SpriteName`), only when it changed. Looping states wrap by the clip's duration.
  - Frames can't blend. A cross-fade switches at its midpoint, and a 1D or 2D blend state shows the clip nearest the parameters (8-way facing from a 2D blend works).
  - Transitions, exit times, events, `Speed` and C#'s `Animator` API all work unchanged. Stop restores the authored sprite with the scene.
- **Limits.**
  - Exit-time transitions fire on the update after the state reaches its exit time, so a looping state shows its first frame for one update before switching. Use a non-looping state, or an exit time a little under 1, to avoid it.
  - Edit-mode previews don't flip sprites yet.
  - Sprite clips are read when the Animator binds; re-enter Play after editing one.
- **Proof:** AnimationTests' flipbook case (frames at exact times through an exit-time transition, then looping), SpriteSheetTests (parsing, `ToClip`, `SampleSprite`), and `SpriteAnimFlows.edscript` on `../Assets/Scenes/Tests/SpriteAnimTest.lvl` (the generated Hero: Idle then Walk, frames in order, two captured walk frames, the authored frame back after Stop).

### Inverse kinematics

The constraints are components (`Source/Components/Animation/IKConstraints.h`, math in `Source/Animation/IKSolver.cpp`), usually placed on the character. They point at bones by entity reference. A Model's node entities keep their GUIDs in a saved scene (`Model::Expand` reuses children by name), so the references survive reloads.

| Component | Fields | What it does |
|-----------|--------|--------------|
| `TwoBoneIK` | `Tip` (the end bone; its parent and grandparent bend), `Target`, optional `Pole`, `Weight`, `MatchTargetRotation` | Feet on uneven ground, hands on handles. An analytic solve (law of cosines): the root and middle bones rotate in world space so the tip lands on the target. Bone lengths hold. Out of reach, the chain points at the target, fully stretched, and `IsReached()` is false. The middle joint bends toward the pole, or keeps the animation's bend direction without one. `Weight` slerps from the animated pose. `MatchTargetRotation` also turns the tip to the target's rotation |
| `LookAtIK` | `Bone` (empty: this entity), `Target`, `AimAxis` (bone space), `Weight`, `MaxAngle`, `ChainLength` | Heads, eyes, turrets. The aim turns from its animated direction toward the target, by at most `MaxAngle` degrees, spread over `ChainLength` bones (the bone and its parents): each takes its share of what's left, so the last finishes the turn exactly |

Scripts drive them through the generic field access (`entity.SetField( "TwoBoneIK", "Weight", 0.5f )`, `Docs/Scripting-DotNet.md`). Move targets in `OnUpdate`: IK runs before the late update. Unit tested (reach, out of reach, pole, weight, target rotation, limits, chains). AnimationFlows checks a tip reaching its target in play.
### Editor previews

In edit mode `AnimationCore::Update` runs only previews (`UpdatePreviews`). `Animator::StartPreview( state )` binds the Animator to the current (authored) pose. The core then plays just that state on its layer, with no state machine, events, cross-fades or root motion moving the entity, at `PreviewTime` (advancing while `PreviewPlaying`). It samples and writes the pose like play does.

The authored pose always comes back:

- **Stopping** (`StopPreview`, `StopAllPreviews`, the inspector's Stop) writes the bind pose and unbinds.
- **Saving** (`Scene::SaveCopy`) and **autosaving** call `RestorePreviewPoses` first. The file gets the authored pose, and the preview poses again on its next update.
- **Play** (`EditorApp::StartGame`, and `AnimationCore::OnStart`) ends previews before the snapshot, so play binds to the authored pose.
- **Selecting something else** ends a preview: it lives while its inspector is drawn (`kPreviewIdleUpdates` updates of grace).

### Transition conditions

| Condition | Passes when |
|-----------|-------------|
| `Always` | Always. Combine with `ExitTime` for "when the clip finishes" |
| `Greater` / `Less` | The parameter is above / below `Threshold` |
| `True` / `False` | The parameter is non-zero / zero (a missing parameter counts as false) |
| `Trigger` | The trigger is set. Firing clears it |

`ExitTime ≥ 0` also requires the source state's normalized time to have reached it. Looping states count past 1, so 1.0 means "after one full play".

### Skinning

Skinning runs in two places:

- **CPU side**, inside `RenderCore`'s parallel mesh job, which runs after `Transform::UpdateAll` so world matrices are clean. `Mesh::UpdateSkin` does the work:
  - It resolves bone entities once, through `ResolveBones`. The search is by name, depth-first below the nearest ancestor with a `Model`. A missing bone falls back to that root.
  - It writes the palette `inverse(meshWorld) × boneWorld × offset` for each bone.
  - It returns world bounds built from each bone's reach sphere. Culling, the editor's selection bounds and Frame Selected all use these bounds, through `Mesh::GetWorldBounds`.
- **Renderer side.** The `MeshCommand` carries `SkinPalette` / `SkinBoneCount`, and skinned meshes opt out of instancing. `BGFXRenderer::RenderSkinnedMesh` draws each one with a one-entry instance buffer, the skin stream on vertex stream 1, and `u_bones`. The other passes do the same:
  - Shadow casters (sun cascades and spot lights) use `ShadowDepthSkinned`.
  - The editor picking pass uses `picking_skinned`. A click therefore selects what is drawn, not the bind pose.

`Material::GetSkinnedProgram()` returns the skinned program. `StandardMaterial` loads `StandardSkinned.vert` + `Standard.frag` lazily. Materials that don't override it draw skinned meshes in the bind pose.

Bone indices are stored as normalized `Uint8`. `skinMatrix` multiplies them by 255. A vertex with no weights keeps the identity and stays rigid with the mesh.

### Editor

- **Inspector.** `Animator` fields are reflected: clip source, default state, speed, and the state machine (parameters, states, transitions, events, layers with their blending), editable like any other component.
  - In edit mode it has a **Preview** button: a state picker, Play / Pause, a time scrubber and Stop.
  - During play it shows the current state, time, blend status and animated-node count, and a clip list (clicking a clip plays it with a 0.2 s fade).
- **Actions.** `Animation.PreviewSelected` previews the selected Animator's default state, and `Animation.StopPreviews` ends every preview (both are in the command palette).
- **Regression script.** `../Assets/Scenes/Tests/AnimationFlows.edscript` runs against `AnimationTest.lvl`. It checks:
  - the bind pose holds in edit mode;
  - posed skinned meshes frame and pick correctly;
  - an edit-mode preview poses the bones, a scene saved mid-preview holds the authored pose, and stopping restores it;
  - the bones move in play;
  - the hat stays on the tip bone;
  - Stop restores the bind pose.

## How to Extend

- **Locomotion:** a 2D blend state over `MoveX` / `MoveY` parameters (idle at 0,0, walks and runs around it), an "UpperBody" layer masked to the spine for aiming or waving, an additive "Breathing" layer, and `ApplyRootMotion` with a `CharacterController` so the feet don't slide.
- **Drive an Animator from gameplay:** call `SetFloat` / `SetBool` / `SetTrigger` in `OnUpdate`, and `Play("State", fade)` for direct control. Listen for `AnimationEvent` (`Listen<AnimationEvent>` on an `EventReceiver`) for footsteps, hit frames and similar.
- **Procedural clips:** build `Moonlight::AnimationClip`s in code and pass them with `UseClips`. The unit tests do exactly this.
- **Attach props:** expose the source bone in the Model inspector, then parent the prop to the resulting entity. In expanded imports, parent directly to the bone entity.
- **A new skinned material:** override `GetSkinnedProgram()`. Pair a vertex shader that includes `Skinning.sh` and declares `a_indices` / `a_weight` in its `.var` with the material's fragment shader.

## Caveats & Fragility

- **Additive references are the first frame.** There's no separate reference clip or pose, so author additive clips to start at their rest pose.
- **Root motion comes from the base layer**, as horizontal travel plus the turn about up. Pitch and roll stay in the bone, and the travel isn't re-oriented by the turn within a frame.
- **2D blends use one family.** Freeform cartesian only (no directional or polar variants). Clips are phase-matched to the first clip's length, so clips of very different lengths drift.
- **Previews show one state.** An edit-mode preview plays a single state, without transitions, other layers or parameters changing. Posing bones by hand in edit mode (without a preview) is saved with the scene.
- **Name-based clip binding.** Clips and skins find source nodes by name. Duplicate names bind to the first match. Compact attachments use escaped source paths and survive entity renaming; renaming bones in an expanded hierarchy still breaks name-based binding.
- **Linear key interpolation only.** FBX cubic tangents are lost on import. Keys are found by linear scan, so very long clips cost more per sample.
- **Model units default to metres.** Declared source units (e.g. centimetres in Synty FBX) are converted while cooking vertices, node translations, bone offsets and animation positions together. Files without unit metadata are assumed to use metres. `ImportScale` is an additional multiplier; an explicit `ConvertUnits: false` opts out for incorrect source metadata. Old sidecars without `ConvertUnits` are recooked once under the metre default.
- **Linux Assimp importers:** the prebuilt Linux Assimp library includes only the FBX, OBJ and Assbin importers. glTF / GLB models don't load there.
- **Skinned meshes draw one by one.** They aren't instanced. Each one costs one draw per view (camera, shadow cascade, spot light).
- **Bounds come from bone reach spheres.** They are conservative (larger than the mesh). Vertices weighted under 5% don't count toward a bone's reach.

## Related Docs

- `Docs/Rendering-Pipeline.md`: where skinned draws sit in the frame
- `Docs/Cores-and-Components-Reference.md`: `Animator`, `AnimationCore`, `Model`, `Mesh`
- `Docs/Resources-and-Assets.md`: model import and `.assbin` cooking
- `Docs/Editor-Havana.md`: the edscript automation commands

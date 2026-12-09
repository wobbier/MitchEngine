# StaticScene: a scriptless smoke scene

The smallest project the leanest build can run: one scene (`Assets/Scenes/Main.lvl`, also the
startup scene) with built-in meshes (a ground plane, a cube, a sphere and a pillar), two lights (a
shadowed directional sun and a blue point light) and one texture, plus `Engine.cfg`, settings and
`Project/Game.meproj`. It has no C# scripts, audio, networking or UI, and nothing in it needs
cooking or a child process:

- the meshes are the engine's primitives (`MeshType`), not model files;
- the texture is named as a runtime image (`Assets/Textures/Tiles.png#image-512`), which every
  build decodes from the `.png` itself, so no `texturec` or `.dds` is needed.

It is the engine's own reference scene for the Lean build (`config=game_linux_lean`) and the
no-threads mode, which are the native base of the browser build. The scene is static and the
captures are deterministic (fixed frame time and frame count): see
[Projects](../../Docs/Projects.md#the-samples).

```bash
# Run it in the Player (from the engine checkout; a game checkout says Engine/Samples/StaticScene)
./.build/Game_linux_Lean/Player --project Samples/StaticScene --no-audio
```

`Assets/Textures/Tiles.png` was generated for this sample (a 128x128 tile pattern, own work, same
licence as the engine).

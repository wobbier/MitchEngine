#pragma once
#include "Graphics/Material.h"
#include "Graphics/VertexStretch.h"

// Metallic-roughness PBR material (glTF conventions). The base colour is Material::DiffuseColor and
// the Diffuse texture slot; MetallicRoughness (G rough, B metal), Occlusion, Emissive, Normal and
// Opacity slots are optional. AlphaCutoff > 0 enables alpha testing.
class StandardMaterial
    : public Moonlight::Material
{
public:
    StandardMaterial();

    void Init() override;
    void Use() override;
    SharedPtr<Material> CreateInstance() override;
    uint64_t GetInstanceBatchKey() const override;
    float GetAlphaCutoff() const override { return AlphaCutoff; }
    bgfx::ProgramHandle GetSkinnedProgram() override;
    void BindVertexState( int InChannel = -1 ) override;
    int GetChannelDraws() const override;
    void ExpandBounds( AABB& ioWorldBounds ) const override;

    void OnSerialize( json& OutJson ) override;
    void OnDeserialize( const json& InJson ) override;

#if USING( ME_TOOLS )
    void OnEditorInspect() override;
#endif

    // All of these are in the instancing batch key: write them through the setters, or call
    // MarkChanged() after writing a field (ME-399).
    void SetOpacity( float InValue );
    void SetMetallic( float InValue );
    void SetRoughness( float InValue );
    void SetNormalStrength( float InValue );
    void SetOcclusionStrength( float InValue );
    void SetEmissiveColor( const Vector3& InValue );
    void SetEmissiveIntensity( float InValue );
    void SetAlphaCutoff( float InValue );
    void SetInvertRoughness( bool InValue );
    void SetRim( float InValue );
    void SetShell( bool InValue );
    bool IsShell() const override { return Shell; }
    // The stretch, all at once: how much, about which world point and toward which.
    void SetStretch( float InAmount, const Vector3& InCentre, const Vector3& InToward );
    void SetStretchGradient( float InValue );
    void SetStretchThin( float InValue );
    // The stretch's colour split: how far the red and blue strands stand off, and their twist.
    void SetStretchSplit( float InMetres, float InTwist );
    // The stretch's gather: how far (0..1) what is drawn out closes on a world point, how far
    // ahead of the stretch's centre (metres, unstretched) the part is that lands on it, and
    // where the gather starts (the same way; negative: behind the centre).
    void SetStretchGather( float InAmount, const Vector3& InPoint, float InReach = 1.f, float InFrom = 0.f, float InSwirl = 0.f, float InRun = 1.f );
    // The stretch as the vertex shader has it (nothing when Stretch is 0 or the two points meet).
    Moonlight::VertexStretch GetStretch() const;

    ME_MATERIAL_FIELD float Opacity = 1.f;
    ME_MATERIAL_FIELD float Metallic = 0.f;
    ME_MATERIAL_FIELD float Roughness = 0.5f;
    ME_MATERIAL_FIELD float NormalStrength = 1.f;
    ME_MATERIAL_FIELD float OcclusionStrength = 1.f;
    ME_MATERIAL_FIELD Vector3 EmissiveColor = Vector3( 0.f, 0.f, 0.f );
    ME_MATERIAL_FIELD float EmissiveIntensity = 1.f;
    ME_MATERIAL_FIELD float AlphaCutoff = 0.f;
    ME_MATERIAL_FIELD bool InvertRoughness = false;
    // A spectral rim, 0 (off) to 1: the surface thins where it faces the eye and its edges glow
    // with the emissive colour, so a see-through figure reads as a ghost, not as tinted glass.
    // Wants RenderingMode::Transparent and an emissive colour.
    ME_MATERIAL_FIELD float Rim = 0.f;
    // Transparent, but only the outermost surface: what is see-through is the world behind the
    // mesh, not the mesh's own far side, its inside faces or the limb behind a limb. Every Shell
    // mesh on screen shares one surface (the nearest), drawn after the other transparents and the
    // particles, and it writes depth, so depth of field focuses on it. For a ghost.
    ME_MATERIAL_FIELD bool Shell = false;
    // The surface drawn out toward a point in the world and thinned across the way, in the vertex
    // shader (Stretch.sh, Moonlight::VertexStretch): spaghettified. Stretch is how many of its own
    // lengths are added where StretchCentre is (0: off, the surface as it is; 5: six times as
    // long there). StretchGradient is how much faster the end nearer StretchToward lengthens, per
    // metre (0: evenly), and StretchThin how much it thins as it lengthens (0.5 keeps its volume,
    // 0 its width). World space: a runtime effect to drive from code, though it saves like any
    // field. Shadows and outlines are still the unstretched shape's.
    // StretchSplit (metres, 0 = off) parts a stretched solid surface's colours, like a lens that
    // focuses each somewhere else: red stands that far to one side of the drawn-out surface, blue
    // to the other, green between, and the side turns round the line StretchTwist times a metre,
    // so the three wind round each other. It costs two more draws of the mesh.
    // StretchGathered (0..1) closes what is drawn out on a straight line to StretchGather
    // (world): the part of the surface StretchGatherReach metres ahead of the centre (unstretched)
    // lands on that point however far it is drawn, and the line starts at the part
    // StretchGatherFrom ahead of the centre (negative: behind it; what is further back stays
    // where the stretch put it). Every surface gathered at the same point meets the others
    // there, and the split's colours come back together. StretchGatherSwirl (turns) winds the
    // way in round the line through the point along the axis: a spiral closing on that line, so
    // surfaces gathered together are wound into one. StretchGatherRun: how many times as far
    // what is past the point runs on from it (1: as stretched), for one long line out of it.
    ME_MATERIAL_FIELD float Stretch = 0.f;
    ME_MATERIAL_FIELD float StretchGradient = 0.35f;
    ME_MATERIAL_FIELD float StretchThin = 0.5f;
    ME_MATERIAL_FIELD Vector3 StretchCentre = Vector3( 0.f, 0.f, 0.f );
    ME_MATERIAL_FIELD Vector3 StretchToward = Vector3( 0.f, 0.f, 0.f );
    ME_MATERIAL_FIELD float StretchSplit = 0.f;
    ME_MATERIAL_FIELD float StretchTwist = 0.f;
    ME_MATERIAL_FIELD float StretchGathered = 0.f;
    ME_MATERIAL_FIELD Vector3 StretchGather = Vector3( 0.f, 0.f, 0.f );
    ME_MATERIAL_FIELD float StretchGatherReach = 1.f;
    ME_MATERIAL_FIELD float StretchGatherFrom = 0.f;
    ME_MATERIAL_FIELD float StretchGatherSwirl = 0.f;
    ME_MATERIAL_FIELD float StretchGatherRun = 1.f;

protected:
    // Subclasses that keep their own registry name (e.g. the legacy DiffuseMaterial), or also draw
    // with their own program (FoliageMaterial).
    StandardMaterial( const std::string& InTypeName );
    StandardMaterial( const std::string& InTypeName, const std::string& InShaderPath );

private:
    // StandardSkinned.vert + Standard.frag, created on first use (shared through the program registry).
    Moonlight::ShaderCommand m_skinnedShader;
    bool m_skinnedShaderRequested = false;

    inline static bgfx::UniformHandle u_baseColor = BGFX_INVALID_HANDLE;
    inline static bgfx::UniformHandle u_pbrParams = BGFX_INVALID_HANDLE;
    inline static bgfx::UniformHandle u_emissive = BGFX_INVALID_HANDLE;
    inline static bgfx::UniformHandle u_uvTransform = BGFX_INVALID_HANDLE;
    inline static bgfx::UniformHandle u_pbrTextureParams = BGFX_INVALID_HANDLE;
    inline static bgfx::UniformHandle u_stretch = BGFX_INVALID_HANDLE;
};

ME_REGISTER_MATERIAL_NAME( StandardMaterial, "Standard (PBR)" )

#include "StandardMaterial.h"
#include "Utils/HavanaUtils.h"
#include <cmath>
#include <cstring>

#if USING( ME_TOOLS )
#include <imgui.h>
#include "Widgets/MaterialWidgets.h"
#endif

namespace
{
    float SrgbToLinear( float c )
    {
        return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
    }

    uint64_t FloatBits( float f )
    {
        uint32_t bits = 0u;
        std::memcpy( &bits, &f, sizeof( bits ) );
        return bits;
    }

    uint64_t Mix( uint64_t h, uint64_t v )
    {
        return h ^ ( v + 0x9e3779b97f4a7c15ULL + ( h << 6 ) + ( h >> 2 ) );
    }

    float ReadFloat( const json& InJson, const char* InKey, float InFallback )
    {
        auto it = InJson.find( InKey );
        return ( it != InJson.end() && it->is_number() ) ? it->get<float>() : InFallback;
    }
}


StandardMaterial::StandardMaterial()
    : StandardMaterial( "StandardMaterial" )
{
}


StandardMaterial::StandardMaterial( const std::string& InTypeName )
    : StandardMaterial( InTypeName, "Assets/Shaders/Standard" )
{
}


StandardMaterial::StandardMaterial( const std::string& InTypeName, const std::string& InShaderPath )
    : Moonlight::Material( InTypeName, InShaderPath )
{
    SetSupportsInstancing( true );
}


bgfx::ProgramHandle StandardMaterial::GetSkinnedProgram()
{
    if( !m_skinnedShaderRequested )
    {
        m_skinnedShaderRequested = true;
        m_skinnedShader = Moonlight::ShaderCommand( "Assets/Shaders/StandardSkinned", "Assets/Shaders/Standard", Moonlight::ShaderLoad::Async );
    }
    return m_skinnedShader.GetProgram();
}


void StandardMaterial::Init()
{
    if( !bgfx::isValid( u_baseColor ) )
    {
        u_baseColor = bgfx::createUniform( "u_baseColor", bgfx::UniformType::Vec4 );
        u_pbrParams = bgfx::createUniform( "u_pbrParams", bgfx::UniformType::Vec4 );
        u_emissive = bgfx::createUniform( "u_emissive", bgfx::UniformType::Vec4 );
        u_uvTransform = bgfx::createUniform( "u_uvTransform", bgfx::UniformType::Vec4 );
        u_pbrTextureParams = bgfx::createUniform( "u_pbrTextureParams", bgfx::UniformType::Vec4 );
        u_stretch = bgfx::createUniform( "u_stretch", bgfx::UniformType::Vec4, 5 );
    }
}


void StandardMaterial::Use()
{
    // Colours are authored in sRGB; shading is linear.
    const float baseColor[4] = { SrgbToLinear( DiffuseColor.x ), SrgbToLinear( DiffuseColor.y ), SrgbToLinear( DiffuseColor.z ), Opacity };
    const float pbr[4] = { Metallic, Roughness, NormalStrength, OcclusionStrength };
    const float emissive[4] = { SrgbToLinear( EmissiveColor.x ) * EmissiveIntensity, SrgbToLinear( EmissiveColor.y ) * EmissiveIntensity, SrgbToLinear( EmissiveColor.z ) * EmissiveIntensity, AlphaCutoff };
    const float uvTransform[4] = { Tiling.x, Tiling.y, Offset.x, Offset.y };
    bgfx::setUniform( u_baseColor, baseColor );
    bgfx::setUniform( u_pbrParams, pbr );
    bgfx::setUniform( u_emissive, emissive );
    bgfx::setUniform( u_uvTransform, uvTransform );
    const float maps[4] = { GetTexture( Moonlight::TextureType::Metallic ) ? 1.f : 0.f, GetTexture( Moonlight::TextureType::Roughness ) ? 1.f : 0.f, InvertRoughness ? 1.f : 0.f, Rim };
    bgfx::setUniform( u_pbrTextureParams, maps );
    BindVertexState( GetChannelDraw() );
}


void StandardMaterial::BindVertexState( int InChannel )
{
    // With every draw, stretched or not: a uniform left unset keeps the last draw's value.
    float stretch[20];
    GetStretch().Pack( stretch, InChannel );
    bgfx::setUniform( u_stretch, stretch, 5 );
}


int StandardMaterial::GetChannelDraws() const
{
    return Stretch > 0.f && StretchSplit != 0.f ? GetStretch().Channels() : 1;
}


Moonlight::VertexStretch StandardMaterial::GetStretch() const
{
    Moonlight::VertexStretch stretch = Moonlight::VertexStretch::Make( StretchToward.InternalVector, StretchCentre.InternalVector, Stretch, StretchGradient, StretchThin );
    stretch.Split = StretchSplit;
    stretch.Twist = StretchTwist;
    stretch.Gathered = StretchGathered;
    stretch.Gather = StretchGather.InternalVector;
    stretch.GatherReach = StretchGatherReach;
    stretch.GatherFrom = StretchGatherFrom;
    stretch.GatherSwirl = StretchGatherSwirl;
    stretch.GatherRun = StretchGatherRun;
    return stretch;
}


void StandardMaterial::ExpandBounds( AABB& ioWorldBounds ) const
{
    if( Stretch > 0.f )
    {
        GetStretch().Expand( ioWorldBounds );
    }
}


SharedPtr<Moonlight::Material> StandardMaterial::CreateInstance()
{
    return MakeShared<StandardMaterial>( *this );
}


void StandardMaterial::SetOpacity( float InValue )
{
    SetDrawValue( Opacity, InValue );
}


void StandardMaterial::SetMetallic( float InValue )
{
    SetDrawValue( Metallic, InValue );
}


void StandardMaterial::SetRoughness( float InValue )
{
    SetDrawValue( Roughness, InValue );
}


void StandardMaterial::SetNormalStrength( float InValue )
{
    SetDrawValue( NormalStrength, InValue );
}


void StandardMaterial::SetOcclusionStrength( float InValue )
{
    SetDrawValue( OcclusionStrength, InValue );
}


void StandardMaterial::SetEmissiveColor( const Vector3& InValue )
{
    SetDrawValue( EmissiveColor, InValue );
}


void StandardMaterial::SetEmissiveIntensity( float InValue )
{
    SetDrawValue( EmissiveIntensity, InValue );
}


void StandardMaterial::SetAlphaCutoff( float InValue )
{
    SetDrawValue( AlphaCutoff, InValue );
}


void StandardMaterial::SetInvertRoughness( bool InValue )
{
    SetDrawValue( InvertRoughness, InValue );
}


void StandardMaterial::SetRim( float InValue )
{
    SetDrawValue( Rim, InValue );
}


void StandardMaterial::SetShell( bool InValue )
{
    SetDrawValue( Shell, InValue );
}


void StandardMaterial::SetStretch( float InAmount, const Vector3& InCentre, const Vector3& InToward )
{
    SetDrawValue( Stretch, std::max( InAmount, 0.f ) );
    SetDrawValue( StretchCentre, InCentre );
    SetDrawValue( StretchToward, InToward );
}


void StandardMaterial::SetStretchGradient( float InValue )
{
    SetDrawValue( StretchGradient, InValue );
}


void StandardMaterial::SetStretchThin( float InValue )
{
    SetDrawValue( StretchThin, InValue );
}


void StandardMaterial::SetStretchSplit( float InMetres, float InTwist )
{
    SetDrawValue( StretchSplit, std::max( InMetres, 0.f ) );
    SetDrawValue( StretchTwist, InTwist );
}


void StandardMaterial::SetStretchGather( float InAmount, const Vector3& InPoint, float InReach, float InFrom, float InSwirl, float InRun )
{
    SetDrawValue( StretchGathered, std::clamp( InAmount, 0.f, 1.f ) );
    SetDrawValue( StretchGather, InPoint );
    SetDrawValue( StretchGatherReach, InReach );
    SetDrawValue( StretchGatherFrom, std::min( InFrom, InReach - 0.01f ) );
    SetDrawValue( StretchGatherSwirl, InSwirl );
    SetDrawValue( StretchGatherRun, std::max( InRun, 0.f ) );
}


uint64_t StandardMaterial::GetInstanceBatchKey() const
{
    uint64_t h = Material::GetInstanceBatchKey();
    auto texId = [this]( Moonlight::TextureType type ) -> uint64_t {
        const Moonlight::Texture* texture = GetTexture( type );
        return ( texture && bgfx::isValid( texture->TexHandle ) ) ? texture->TexHandle.idx : 0xFFFFu;
    };
    h = Mix( h, texId( Moonlight::TextureType::MetallicRoughness ) );
    h = Mix( h, texId( Moonlight::TextureType::Emissive ) );
    h = Mix( h, texId( Moonlight::TextureType::Occlusion ) );
    h = Mix( h, texId( Moonlight::TextureType::Metallic ) );
    h = Mix( h, texId( Moonlight::TextureType::Roughness ) );
    h = Mix( h, InvertRoughness );
    h = Mix( h, Shell );
    for( float value : { Opacity, Metallic, Roughness, NormalStrength, OcclusionStrength, EmissiveColor.x, EmissiveColor.y, EmissiveColor.z, EmissiveIntensity, AlphaCutoff, Rim } )
    {
        h = Mix( h, FloatBits( value ) );
    }
    // (A stretched material only batches with one stretched the same way about the same point.)
    if( Stretch > 0.f )
    {
        for( float value : { Stretch, StretchGradient, StretchThin, StretchCentre.x, StretchCentre.y, StretchCentre.z, StretchToward.x, StretchToward.y, StretchToward.z, StretchSplit, StretchTwist, StretchGathered, StretchGather.x, StretchGather.y, StretchGather.z, StretchGatherReach, StretchGatherFrom, StretchGatherSwirl, StretchGatherRun } )
        {
            h = Mix( h, FloatBits( value ) );
        }
    }
    return h;
}


void StandardMaterial::OnSerialize( json& OutJson )
{
    Material::OnSerialize( OutJson );
    OutJson["Opacity"] = Opacity;
    OutJson["Metallic"] = Metallic;
    OutJson["Roughness"] = Roughness;
    OutJson["NormalStrength"] = NormalStrength;
    OutJson["OcclusionStrength"] = OcclusionStrength;
    OutJson["EmissiveColor"] = { EmissiveColor.x, EmissiveColor.y, EmissiveColor.z };
    OutJson["EmissiveIntensity"] = EmissiveIntensity;
    OutJson["AlphaCutoff"] = AlphaCutoff;
    OutJson["InvertRoughness"] = InvertRoughness;
    if( Rim != 0.f )
    {
        OutJson["Rim"] = Rim;
    }
    if( Shell )
    {
        OutJson["Shell"] = Shell;
    }
    if( Stretch != 0.f )
    {
        OutJson["Stretch"] = Stretch;
        OutJson["StretchGradient"] = StretchGradient;
        OutJson["StretchThin"] = StretchThin;
        OutJson["StretchCentre"] = { StretchCentre.x, StretchCentre.y, StretchCentre.z };
        OutJson["StretchToward"] = { StretchToward.x, StretchToward.y, StretchToward.z };
        if( StretchSplit != 0.f )
        {
            OutJson["StretchSplit"] = StretchSplit;
            OutJson["StretchTwist"] = StretchTwist;
        }
        if( StretchGathered != 0.f )
        {
            OutJson["StretchGathered"] = StretchGathered;
            OutJson["StretchGather"] = { StretchGather.x, StretchGather.y, StretchGather.z };
            OutJson["StretchGatherReach"] = StretchGatherReach;
            OutJson["StretchGatherFrom"] = StretchGatherFrom;
            if( StretchGatherSwirl != 0.f )
            {
                OutJson["StretchGatherSwirl"] = StretchGatherSwirl;
            }
            if( StretchGatherRun != 1.f )
            {
                OutJson["StretchGatherRun"] = StretchGatherRun;
            }
        }
    }
}


void StandardMaterial::OnDeserialize( const json& InJson )
{
    Material::OnDeserialize( InJson );
    SetOpacity( ReadFloat( InJson, "Opacity", Opacity ) );
    SetMetallic( ReadFloat( InJson, "Metallic", Metallic ) );
    const float roughness = ReadFloat( InJson, "Roughness", Roughness );
    SetRoughness( std::isfinite( roughness ) && roughness >= 0.f && roughness <= 1.f ? roughness : 0.5f );
    SetNormalStrength( ReadFloat( InJson, "NormalStrength", NormalStrength ) );
    SetOcclusionStrength( ReadFloat( InJson, "OcclusionStrength", OcclusionStrength ) );
    SetEmissiveIntensity( ReadFloat( InJson, "EmissiveIntensity", EmissiveIntensity ) );
    SetAlphaCutoff( ReadFloat( InJson, "AlphaCutoff", AlphaCutoff ) );
    SetInvertRoughness( InJson.value( "InvertRoughness", InvertRoughness ) );
    SetRim( ReadFloat( InJson, "Rim", Rim ) );
    SetShell( InJson.value( "Shell", false ) );
    const auto point = [&InJson]( const char* InKey, const Vector3& InDefault ) {
        auto found = InJson.find( InKey );
        return found != InJson.end() && found->is_array() && found->size() == 3 ? Vector3( ( *found )[0].get<float>(), ( *found )[1].get<float>(), ( *found )[2].get<float>() ) : InDefault;
    };
    SetStretch( ReadFloat( InJson, "Stretch", 0.f ), point( "StretchCentre", Vector3( 0.f, 0.f, 0.f ) ), point( "StretchToward", Vector3( 0.f, 0.f, 0.f ) ) );
    SetStretchGradient( ReadFloat( InJson, "StretchGradient", 0.35f ) );
    SetStretchThin( ReadFloat( InJson, "StretchThin", 0.5f ) );
    SetStretchSplit( ReadFloat( InJson, "StretchSplit", 0.f ), ReadFloat( InJson, "StretchTwist", 0.f ) );
    SetStretchGather( ReadFloat( InJson, "StretchGathered", 0.f ), point( "StretchGather", Vector3( 0.f, 0.f, 0.f ) ), ReadFloat( InJson, "StretchGatherReach", 1.f ), ReadFloat( InJson, "StretchGatherFrom", 0.f ), ReadFloat( InJson, "StretchGatherSwirl", 0.f ), ReadFloat( InJson, "StretchGatherRun", 1.f ) );
    auto emissive = InJson.find( "EmissiveColor" );
    if( emissive != InJson.end() && emissive->is_array() && emissive->size() == 3 )
    {
        SetEmissiveColor( Vector3( ( *emissive )[0].get<float>(), ( *emissive )[1].get<float>(), ( *emissive )[2].get<float>() ) );
    }
}


#if USING( ME_TOOLS )
void StandardMaterial::OnEditorInspect()
{
    // Material edits live in the owning Mesh's JSON, so the inspector's per-interaction diff
    // makes each gesture here one undo step (UX-12).
    Material::OnEditorInspect();
    auto spec = []( MeWidgets::Unit InUnit, double InMax, double InDefault, int InDecimals ) {
        MeWidgets::NumberSpec result;
        result.FieldUnit = InUnit;
        result.HasRange = true;
        result.Min = 0.0;
        result.Max = InMax;
        result.HasDefault = true;
        result.Default = InDefault;
        result.Decimals = InDecimals;
        return result;
    };
    // Every edit goes through a setter, which bumps the draw-state revision (ME-399).
    using Setter = void ( StandardMaterial::* )( float );
    auto row = [this]( const char* InLabel, float InValue, Setter InSet, const MeWidgets::NumberSpec& InSpec ) {
        double value = InValue;
        if( MeWidgets::UnitRow( InLabel, value, InSpec ) )
        {
            ( this->*InSet )( static_cast<float>( value ) );
        }
    };
    const float baseColor[3] = { DiffuseColor.x, DiffuseColor.y, DiffuseColor.z };
    row( "Opacity", Opacity, &StandardMaterial::SetOpacity, spec( MeWidgets::Unit::Percent, 1.0, 1.0, -1 ) );

    double metallic = Metallic;
    double roughness = Roughness;
    if( MeWidgets::MetalRoughPad( "Surface", metallic, roughness, baseColor ) )
    {
        SetMetallic( static_cast<float>( metallic ) );
        SetRoughness( static_cast<float>( roughness ) );
    }
    row( "Metallic", Metallic, &StandardMaterial::SetMetallic, spec( MeWidgets::Unit::None, 1.0, 0.0, 2 ) );
    row( "Roughness", Roughness, &StandardMaterial::SetRoughness, spec( MeWidgets::Unit::None, 1.0, 0.5, 2 ) );

    const MeWidgets::NumberSpec normal = spec( MeWidgets::Unit::Multiplier, 2.0, 1.0, 2 );
    row( "Normal Strength", NormalStrength, &StandardMaterial::SetNormalStrength, normal );
    double normalStrength = NormalStrength;
    if( MeWidgets::BumpPreview( "Relief", normalStrength, normal, baseColor ) )
    {
        SetNormalStrength( static_cast<float>( normalStrength ) );
    }
    row( "Occlusion Strength", OcclusionStrength, &StandardMaterial::SetOcclusionStrength, spec( MeWidgets::Unit::Percent, 1.0, 1.0, -1 ) );

    HavanaUtils::Label( "Emissive" );
    Vector3 emissiveColor = EmissiveColor;
    if( ImGui::ColorEdit3( "##Emissive", &emissiveColor.x ) )
    {
        SetEmissiveColor( emissiveColor );
    }
    double ev = MeWidgets::MaterialMath::IntensityToEV( EmissiveIntensity );
    if( MeWidgets::UnitRow( "Emissive Intensity", ev, MeWidgets::MaterialMath::EmissiveSpec() ) )
    {
        SetEmissiveIntensity( static_cast<float>( MeWidgets::MaterialMath::EVToIntensity( ev ) ) );
    }
    const float emissive[3] = { EmissiveColor.x, EmissiveColor.y, EmissiveColor.z };
    double intensity = EmissiveIntensity;
    if( MeWidgets::EmissiveStrip( "Glow", intensity, emissive ) )
    {
        SetEmissiveIntensity( static_cast<float>( intensity ) );
    }
    row( "Alpha Cutoff", AlphaCutoff, &StandardMaterial::SetAlphaCutoff, spec( MeWidgets::Unit::Percent, 1.0, 0.0, -1 ) );
    row( "Spectral Rim", Rim, &StandardMaterial::SetRim, spec( MeWidgets::Unit::Percent, 1.0, 0.0, -1 ) );
    HavanaUtils::Label( "Outer Shell Only" );
    bool shell = Shell;
    if( ImGui::Checkbox( "##Shell", &shell ) )
    {
        SetShell( shell );
    }
    if( ImGui::IsItemHovered() )
    {
        ImGui::SetTooltip( "Transparent materials only: draw just the outermost surface, so the mesh's far side and inside faces don't show through it" );
    }
    // The stretch: drawn out toward a world point and thinned (usually driven from code).
    HavanaUtils::Label( "Stretch" );
    float stretch = Stretch;
    if( ImGui::DragFloat( "##Stretch", &stretch, 0.05f, 0.f, 50.f, "%.2f" ) )
    {
        SetStretch( stretch, StretchCentre, StretchToward );
    }
    if( ImGui::IsItemHovered() )
    {
        ImGui::SetTooltip( "Draws the surface out toward Stretch Toward and thins it: how many of its own lengths are added at Stretch Centre (0 = off)" );
    }
    if( Stretch > 0.f )
    {
        HavanaUtils::Label( "Stretch Centre" );
        Vector3 centre = StretchCentre;
        if( ImGui::DragFloat3( "##StretchCentre", &centre.x, 0.05f ) )
        {
            SetStretch( Stretch, centre, StretchToward );
        }
        HavanaUtils::Label( "Stretch Toward" );
        Vector3 toward = StretchToward;
        if( ImGui::DragFloat3( "##StretchToward", &toward.x, 0.05f ) )
        {
            SetStretch( Stretch, StretchCentre, toward );
        }
        HavanaUtils::Label( "Stretch Gradient" );
        float gradient = StretchGradient;
        if( ImGui::DragFloat( "##StretchGradient", &gradient, 0.01f, -2.f, 2.f, "%.2f /m" ) )
        {
            SetStretchGradient( gradient );
        }
        HavanaUtils::Label( "Stretch Thinning" );
        float thin = StretchThin;
        if( ImGui::DragFloat( "##StretchThin", &thin, 0.01f, 0.f, 2.f, "%.2f" ) )
        {
            SetStretchThin( thin );
        }
        HavanaUtils::Label( "Stretch Split" );
        float split = StretchSplit;
        if( ImGui::DragFloat( "##StretchSplit", &split, 0.002f, 0.f, 2.f, "%.3f m" ) )
        {
            SetStretchSplit( split, StretchTwist );
        }
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Parts the stretched surface's colours: red this far to one side, blue to the other (solid surfaces; two more draws of the mesh)" );
        }
        HavanaUtils::Label( "Stretch Twist" );
        float twist = StretchTwist;
        if( ImGui::DragFloat( "##StretchTwist", &twist, 0.005f, -4.f, 4.f, "%.3f turns/m" ) )
        {
            SetStretchSplit( StretchSplit, twist );
        }
        HavanaUtils::Label( "Stretch Gathered" );
        float gathered = StretchGathered;
        if( ImGui::SliderFloat( "##StretchGathered", &gathered, 0.f, 1.f ) )
        {
            SetStretchGather( gathered, StretchGather, StretchGatherReach, StretchGatherFrom, StretchGatherSwirl, StretchGatherRun );
        }
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Closes what is drawn out on the line to Stretch Gather: surfaces gathered at the same point meet there" );
        }
        HavanaUtils::Label( "Stretch Gather" );
        Vector3 gather = StretchGather;
        if( ImGui::DragFloat3( "##StretchGather", &gather.x, 0.05f ) )
        {
            SetStretchGather( StretchGathered, gather, StretchGatherReach, StretchGatherFrom, StretchGatherSwirl, StretchGatherRun );
        }
        HavanaUtils::Label( "Stretch Gather Reach" );
        float reach = StretchGatherReach;
        if( ImGui::DragFloat( "##StretchGatherReach", &reach, 0.01f, -8.f, 8.f, "%.2f m" ) )
        {
            SetStretchGather( StretchGathered, StretchGather, reach, StretchGatherFrom, StretchGatherSwirl, StretchGatherRun );
        }
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "How far ahead of Stretch Centre, unstretched, the part of the surface is that lands on Stretch Gather" );
        }
        HavanaUtils::Label( "Stretch Gather From" );
        float from = StretchGatherFrom;
        if( ImGui::DragFloat( "##StretchGatherFrom", &from, 0.01f, -8.f, 8.f, "%.2f m" ) )
        {
            SetStretchGather( StretchGathered, StretchGather, StretchGatherReach, from, StretchGatherSwirl, StretchGatherRun );
        }
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Where the gather starts: how far ahead of Stretch Centre, unstretched (negative: behind it). What is further back stays put" );
        }
        HavanaUtils::Label( "Stretch Gather Swirl" );
        float swirl = StretchGatherSwirl;
        if( ImGui::DragFloat( "##StretchGatherSwirl", &swirl, 0.01f, -8.f, 8.f, "%.2f turns" ) )
        {
            SetStretchGather( StretchGathered, StretchGather, StretchGatherReach, StretchGatherFrom, swirl, StretchGatherRun );
        }
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Winds the way in to Stretch Gather round the line through it: a spiral that tightens onto the point" );
        }
        HavanaUtils::Label( "Stretch Gather Run" );
        float run = StretchGatherRun;
        if( ImGui::DragFloat( "##StretchGatherRun", &run, 0.05f, 0.f, 100.f, "%.2f x" ) )
        {
            SetStretchGather( StretchGathered, StretchGather, StretchGatherReach, StretchGatherFrom, StretchGatherSwirl, run );
        }
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "How many times as far what is past Stretch Gather runs on from it: one long line out of the point" );
        }
    }
}
#endif

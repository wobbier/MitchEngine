#include "PCH.h"
#include "Components/UI/UISurface.h"

#include "Components/Graphics/Mesh.h"
#include "Components/Transform.h"
#include "ECS/Entity.h"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

#if USING( ME_EDITOR )
#include "imgui.h"
#include "Utils/HavanaUtils.h"
#endif

namespace
{
    constexpr const char* kFaceNames[] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };
    static_assert( sizeof( kFaceNames ) / sizeof( kFaceNames[0] ) == static_cast<size_t>( UISurface::SurfaceFace::Count ) );


    // The material's Tiling and Offset (uv * Tiling + Offset), or none.
    void MaterialMapping( Entity* InEntity, Vector2& OutTiling, Vector2& OutOffset )
    {
        OutTiling = Vector2( 1.f, 1.f );
        OutOffset = Vector2( 0.f, 0.f );
        if( InEntity == nullptr || !InEntity->HasComponent<Mesh>() )
        {
            return;
        }
        const Mesh& mesh = InEntity->GetComponent<Mesh>();
        if( mesh.MeshMaterial )
        {
            OutTiling = mesh.MeshMaterial->Tiling;
            OutOffset = mesh.MeshMaterial->Offset;
        }
    }
}


UISurface::UISurface()
    : Component( "UISurface" )
{
}


void UISurface::Init()
{
}


UISurface::FaceFrame UISurface::GetFaceFrame( SurfaceFace InFace )
{
    // The primitive Cube's faces (Primitives/Cube.h): u runs along the tangent, v against the
    // bitangent (normal x tangent).
    FaceFrame frame;
    switch( InFace )
    {
    case SurfaceFace::PositiveX: frame.Normal = Vector3( 1.f, 0.f, 0.f ); frame.Tangent = Vector3( 0.f, 0.f, 1.f ); break;
    case SurfaceFace::NegativeX: frame.Normal = Vector3( -1.f, 0.f, 0.f ); frame.Tangent = Vector3( 0.f, 0.f, -1.f ); break;
    case SurfaceFace::PositiveY: frame.Normal = Vector3( 0.f, 1.f, 0.f ); frame.Tangent = Vector3( 1.f, 0.f, 0.f ); break;
    case SurfaceFace::NegativeY: frame.Normal = Vector3( 0.f, -1.f, 0.f ); frame.Tangent = Vector3( 1.f, 0.f, 0.f ); break;
    case SurfaceFace::PositiveZ: frame.Normal = Vector3( 0.f, 0.f, 1.f ); frame.Tangent = Vector3( -1.f, 0.f, 0.f ); break;
    case SurfaceFace::NegativeZ:
    default: frame.Normal = Vector3( 0.f, 0.f, -1.f ); frame.Tangent = Vector3( 1.f, 0.f, 0.f ); break;
    }
    frame.Bitangent = frame.Normal.Cross( frame.Tangent );
    frame.Center = frame.Normal;
    return frame;
}


bool UISurface::RayToPixel( const Matrix4& InLocalToWorld, SurfaceFace InFace, const Vector2& InTiling, const Vector2& InOffset,
    const Vector2& InResolution, const Vector3& InOrigin, const Vector3& InDirection, Vector2& OutPixel, float* OutDistance )
{
    const glm::mat4& localToWorld = InLocalToWorld.GetInternalMatrix();
    const glm::mat4 worldToLocal = glm::inverse( localToWorld );
    const glm::vec3 origin = glm::vec3( worldToLocal * glm::vec4( InOrigin.x, InOrigin.y, InOrigin.z, 1.f ) );
    const glm::vec3 direction = glm::vec3( worldToLocal * glm::vec4( InDirection.x, InDirection.y, InDirection.z, 0.f ) );

    const FaceFrame frame = GetFaceFrame( InFace );
    const glm::vec3 normal( frame.Normal.x, frame.Normal.y, frame.Normal.z );
    // The face's plane is dot(p, normal) = 1. A ray along it, or coming from behind it, misses.
    const float denominator = glm::dot( direction, normal );
    if( denominator > -1e-6f )
    {
        return false;
    }
    const float t = ( 1.f - glm::dot( origin, normal ) ) / denominator;
    if( t < 0.f )
    {
        return false;
    }
    const glm::vec3 hit = origin + direction * t;
    const float a = glm::dot( hit, glm::vec3( frame.Tangent.x, frame.Tangent.y, frame.Tangent.z ) );
    const float b = glm::dot( hit, glm::vec3( frame.Bitangent.x, frame.Bitangent.y, frame.Bitangent.z ) );
    if( std::abs( a ) > 1.f || std::abs( b ) > 1.f )
    {
        return false;
    }
    // The Cube's face UVs, then the material's mapping, as the shader samples it.
    const float u = std::clamp( ( a + 1.f ) * 0.5f * InTiling.x + InOffset.x, 0.f, 1.f );
    const float v = std::clamp( ( 1.f - b ) * 0.5f * InTiling.y + InOffset.y, 0.f, 1.f );
    OutPixel = Vector2( u * InResolution.x, v * InResolution.y );
    if( OutDistance != nullptr )
    {
        const glm::vec3 worldHit = glm::vec3( localToWorld * glm::vec4( hit, 1.f ) );
        *OutDistance = glm::length( worldHit - glm::vec3( InOrigin.x, InOrigin.y, InOrigin.z ) );
    }
    return true;
}


bool UISurface::GetWorldRect( WorldRect& OutRect )
{
    Entity* entity = Parent.Get();
    if( entity == nullptr || !entity->HasComponent<Transform>() )
    {
        return false;
    }
    const Matrix4& localToWorld = entity->GetComponent<Transform>().GetLocalToWorldMatrix();
    Vector2 tiling;
    Vector2 offset;
    MaterialMapping( entity, tiling, offset );

    const FaceFrame frame = GetFaceFrame( Face );
    const glm::mat4& matrix = localToWorld.GetInternalMatrix();
    const auto toWorld = [&matrix]( const Vector3& InVector, float InW ) {
        const glm::vec3 world = glm::vec3( matrix * glm::vec4( InVector.x, InVector.y, InVector.z, InW ) );
        return Vector3( world.x, world.y, world.z );
    };
    const Vector3 tangent = toWorld( frame.Tangent, 0.f );
    const Vector3 bitangent = toWorld( frame.Bitangent, 0.f );
    OutRect.Center = toWorld( frame.Center, 1.f );
    OutRect.HalfWidth = tangent.Length();
    OutRect.HalfHeight = bitangent.Length();
    // The page's x grows with u, and its y with v: with a flipping tiling the page's top is where
    // v (before the mapping) is largest.
    OutRect.Right = ( tangent / std::max( OutRect.HalfWidth, 1e-6f ) ) * ( tiling.x < 0.f ? -1.f : 1.f );
    OutRect.Up = ( bitangent / std::max( OutRect.HalfHeight, 1e-6f ) ) * ( tiling.y < 0.f ? -1.f : 1.f );
    Vector3 normal = toWorld( frame.Normal, 0.f );
    OutRect.Normal = normal.Length() > 1e-6f ? normal.Normalized() : Vector3( 0.f, 0.f, -1.f );
    return true;
}


void UISurface::OnSerialize( json& outJson )
{
    outJson["Resolution"] = { Resolution.x, Resolution.y };
    outJson["Face"] = kFaceNames[static_cast<int>( Face )];
    outJson["DpRatio"] = DpRatio;
    outJson["ClearColor"] = { ClearColor.x, ClearColor.y, ClearColor.z };
    outJson["Interactive"] = Interactive;
    outJson["ShowOnDiffuse"] = ShowOnDiffuse;
    outJson["ShowOnEmissive"] = ShowOnEmissive;
}


void UISurface::OnDeserialize( const json& inJson )
{
    if( inJson.contains( "Resolution" ) && inJson["Resolution"].is_array() && inJson["Resolution"].size() == 2 )
    {
        Resolution = Vector2( inJson["Resolution"][0].get<float>(), inJson["Resolution"][1].get<float>() );
    }
    if( inJson.contains( "Face" ) && inJson["Face"].is_string() )
    {
        const std::string face = inJson["Face"];
        for( int i = 0; i < static_cast<int>( SurfaceFace::Count ); ++i )
        {
            if( face == kFaceNames[i] )
            {
                Face = static_cast<SurfaceFace>( i );
            }
        }
    }
    if( inJson.contains( "DpRatio" ) )
    {
        DpRatio = inJson["DpRatio"];
    }
    if( inJson.contains( "ClearColor" ) && inJson["ClearColor"].is_array() && inJson["ClearColor"].size() == 3 )
    {
        ClearColor = Vector3( inJson["ClearColor"][0].get<float>(), inJson["ClearColor"][1].get<float>(), inJson["ClearColor"][2].get<float>() );
    }
    if( inJson.contains( "Interactive" ) )
    {
        Interactive = inJson["Interactive"];
    }
    if( inJson.contains( "ShowOnDiffuse" ) )
    {
        ShowOnDiffuse = inJson["ShowOnDiffuse"];
    }
    if( inJson.contains( "ShowOnEmissive" ) )
    {
        ShowOnEmissive = inJson["ShowOnEmissive"];
    }
}


#if USING( ME_EDITOR )
void UISurface::OnEditorInspect()
{
    HavanaUtils::EditableVector( "Resolution", Resolution, 1024.f );
    Resolution.x = std::clamp( std::round( Resolution.x ), 16.f, 4096.f );
    Resolution.y = std::clamp( std::round( Resolution.y ), 16.f, 4096.f );
    HavanaUtils::Label( "Face" );
    int face = static_cast<int>( Face );
    if( ImGui::Combo( "##UISurfaceFace", &face, kFaceNames, static_cast<int>( SurfaceFace::Count ) ) )
    {
        Face = static_cast<SurfaceFace>( face );
    }
    if( HavanaUtils::Float( "Dp ratio", DpRatio ) )
    {
        DpRatio = std::clamp( DpRatio, 0.25f, 8.f );
    }
    HavanaUtils::ColorButton( "Clear colour", ClearColor );
    HavanaUtils::Label( "Interactive" );
    ImGui::Checkbox( "##UISurfaceInteractive", &Interactive );
    HavanaUtils::Label( "On diffuse" );
    ImGui::Checkbox( "##UISurfaceDiffuse", &ShowOnDiffuse );
    HavanaUtils::Label( "On emissive" );
    ImGui::Checkbox( "##UISurfaceEmissive", &ShowOnEmissive );
    HavanaUtils::Label( "Showing" );
    ImGui::TextUnformatted( m_showing ? "yes" : "no" );
}
#endif

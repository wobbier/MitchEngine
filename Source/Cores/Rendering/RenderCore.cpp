#include "PCH.h"
#include "RenderCore.h"
#include "Components/Debug/DebugCube.h"
#include "Components/Debug/DebugCube.h"
#include "Components/Graphics/Model.h"
#include "Components/Transform.h"
#include "ECS/ComponentFilter.h"
#include "CLog.h"
#include "Graphics/ShaderCommand.h"
#include "Resource/Resource.h"

#include "Components/Camera.h"
#include <iostream>
#include "Components/Physics/Rigidbody.h"
#include "Resource/ResourceCache.h"
#include "Graphics/ModelResource.h"
#include "RenderCommands.h"
#include "Components/Lighting/Light.h"
#include "Components/Graphics/Decal.h"
#include "Components/Graphics/SpriteRenderer.h"
#include "Components/Graphics/Tilemap.h"
#include "Components/Graphics/TextRenderer.h"
#include "Components/Graphics/Outline.h"
#include "Components/Graphics/WindZone.h"
#include "Components/Graphics/Mesh.h"
#include "Components/Graphics/OccluderFade.h"
#include <cstring>
#include <algorithm>
#include "Cores/PhysicsCore.h"
#include "Cores/UI/RmlUiCore.h"
#include "Components/Graphics/Terrain.h"
#include "Components/Graphics/TerrainFoliage.h"
#include "Materials/StandardMaterial.h"
#include "Materials/TerrainMaterial.h"
#include "Terrain/TerrainSurface.h"
#include "Debug/DebugDraw.h"
#include "Utils/BGFXUtils.h"
#include <glm/gtc/matrix_transform.hpp>
#include "Engine/Engine.h"
#include "Renderer.h"
#include "Camera/CameraData.h"
#include "RenderPasses/PickingPass.h"
#include "Utils/ImGuiUtils.h"
#include "Core/CommandLine.h"
#include "Profiling/FrameStats.h"
#include <limits>
#include <unordered_set>
#include <chrono>
#include <atomic>
#include "Terrain/TerrainStreamCache.h"


namespace
{
    // --verify-retained-meshes: the first field a kept command got wrong (ME-390; Visible and
    // CullDeferred are checked by the caller, ME-401).
    std::string DescribeCommandDifference( const Moonlight::MeshCommand& InKept, const Moonlight::MeshCommand& InBuilt )
    {
        if( InKept.Transform != InBuilt.Transform ) return "Transform";
        if( InKept.BatchKey != InBuilt.BatchKey ) return "BatchKey";
        if( InKept.CastShadows != InBuilt.CastShadows ) return "CastShadows";
        if( InKept.Lod != InBuilt.Lod || InKept.IndexBufferIdx != InBuilt.IndexBufferIdx || InKept.CrossfadeLod != InBuilt.CrossfadeLod ) return "Lod";
        if( InKept.DitherFade != InBuilt.DitherFade ) return "DitherFade";
        if( InKept.WorldBounds.Min.InternalVector != InBuilt.WorldBounds.Min.InternalVector || InKept.WorldBounds.Max.InternalVector != InBuilt.WorldBounds.Max.InternalVector ) return "WorldBounds";
        if( InKept.Outlined != InBuilt.Outlined || InKept.OutlineWidth != InBuilt.OutlineWidth || InKept.OutlineColor.InternalVector != InBuilt.OutlineColor.InternalVector ) return "Outline";
        if( InKept.Active != InBuilt.Active ) return "Active";
        if( InKept.Retained != InBuilt.Retained ) return "Retained";
        if( InKept.LayerBit != InBuilt.LayerBit ) return "LayerBit";
        return "another field";
    }
}


struct RenderCore::TerrainDraw
{
    std::shared_ptr<const TerrainData::ResidentTerrain> Source;
    std::vector<std::shared_ptr<Moonlight::MeshData>> Geometry;
    std::vector<std::shared_ptr<Mesh>> Parts;
    std::unique_ptr<TerrainDraw> Previous;
    std::shared_ptr<TerrainData::ResidentTerrain> Active;
    std::vector<std::shared_ptr<Moonlight::MeshIndexData>> Fallback, Warmup;
    struct Retired { std::shared_ptr<const TerrainData::ResidentPatch> Patch; uint8_t Frames = 3; };
    std::vector<Retired> Retiring;
    SharedPtr<TerrainMaterial> Surface;
    std::shared_ptr<Moonlight::TerrainTextureSet> LayerTextures;
    std::shared_ptr<const TerrainData::Surface> PaintedSurface;
    std::vector<TerrainData::PatchLodChoice> Choices;
    bool Drawable = false;
    uint16_t RetryFrames = 0;
    std::string RetryError;
};

void RenderCore::RemoveTerrainDraw( uint64_t InEntityID )
{
    auto found = m_terrainDraws.find( InEntityID );
    if( found == m_terrainDraws.end() ) return;
    auto draw = std::move( found->second ); m_terrainDraws.erase( found );
    RetireTerrainDraw( std::move( draw ) );
}


void RenderCore::RetireTerrainDraw( std::unique_ptr<TerrainDraw> draw, const TerrainDraw* keep )
{
    std::unordered_set<unsigned int> retained;
    if( keep ) for( const auto& part : keep->Parts ) if( part ) retained.insert( part->GetId() );
    while( draw )
    {
        // Reused overlapping patches keep their command IDs; other commands retire before buffers.
        if( Moonlight::IsGpuAlive() )
            for( const auto& part : draw->Parts ) if( part && !retained.contains( part->GetId() ) )
            { GetEngine().GetRenderer().GetMeshCache().Pop( part->GetId() ); retained.insert( part->GetId() ); }
        if( Moonlight::IsGpuAlive() && draw->Source && draw->Source->Streamed )
        {
            RetiringTerrain pins; pins.Patches = draw->Active->Patches;
            pins.Patches.insert( pins.Patches.end(), draw->Active->CoveragePatches.begin(), draw->Active->CoveragePatches.end() );
            for( const auto& retired : draw->Retiring ) pins.Patches.push_back( retired.Patch );
            m_retiringTerrains.push_back( std::move( pins ) );
        }
        auto previous = std::move( draw->Previous ); draw.reset(); draw = std::move( previous );
    }
}


void RenderCore::ClearTerrainDraws()
{
    ClearFoliageDraws();
    while( !m_terrainDraws.empty() ) RemoveTerrainDraw( m_terrainDraws.begin()->first );
    m_terrainTopology.clear();
}

void RenderCore::OnRemovedFromWorld() { ClearTerrainDraws(); }

RenderCore::TerrainDraw* RenderCore::PrepareTerrainDraw( Entity& InEntity, Terrain& InTerrain, std::span<const TerrainData::LodView> views )
{
    auto data = InTerrain.GetData();
    if( auto* stats = InTerrain.GetStreamingStats(); stats && !stats->CoverageReady )
    { InTerrain.m_lodError = stats->Pressure; RemoveTerrainDraw( InEntity.GetId().Value() ); return nullptr; }
    const uint64_t id = InEntity.GetId().Value();
    if( data->PagedCoverage && data->Patches.empty() )
    {
        RemoveTerrainDraw( id ); InTerrain.m_patchLods.clear(); InTerrain.m_lodTriangles = InTerrain.m_fullTriangles = 0;
        InTerrain.m_lodError = "Loading paged terrain coverage"; return nullptr;
    }
    std::unique_ptr<TerrainDraw> priorWindow;
    auto previous = m_terrainDraws.find( id );
    if( previous != m_terrainDraws.end() && ( previous->second->Source->AssetGUID != data->AssetGUID || previous->second->Source->StreamRevision != data->StreamRevision || ( !data->PagedCoverage && previous->second->Parts.size() != data->Patches.size() ) ||
        previous->second->Source->Heights->GetSettings().PatchQuads != data->Heights->GetSettings().PatchQuads || previous->second->Source->Heights->GetSettings().TilesX != data->Heights->GetSettings().TilesX || previous->second->Source->Heights->GetSettings().TilesZ != data->Heights->GetSettings().TilesZ ) ) RemoveTerrainDraw( id );
    previous = m_terrainDraws.find( id );
    bool hierarchyChange = false;
    if( previous != m_terrainDraws.end() && data->Hierarchical )
    {
        const auto& old = *previous->second;
        hierarchyChange = old.Source->CoverageNodes != data->CoverageNodes || old.Source->Patches != data->Patches || ( !old.Previous && old.Active->Patches != data->Patches );
    }
    if( previous != m_terrainDraws.end() && data->PagedCoverage && ( previous->second->Source->CoverageTiles != data->CoverageTiles || hierarchyChange ) )
    {
        priorWindow = std::move( previous->second ); m_terrainDraws.erase( previous );
        if( priorWindow->Previous )
        {
            auto stable = std::move( priorWindow->Previous ); RetireTerrainDraw( std::move( priorWindow ), stable.get() ); priorWindow = std::move( stable );
        }
    }
    auto& draw = m_terrainDraws[id];
    if( !draw )
    {
        draw = std::make_unique<TerrainDraw>();
        draw->Surface = MakeShared<TerrainMaterial>();
        draw->Surface->Init();
        draw->Geometry.resize( data->Patches.size() );
        draw->Parts.resize( data->Patches.size() );
        draw->Fallback.resize( data->Patches.size() );
        draw->Active = std::make_shared<TerrainData::ResidentTerrain>( *data ); draw->Source = data;
        draw->Active->CollisionTiles.clear(); draw->Active->ResidencyPins.clear();
        draw->Previous = std::move( priorWindow );
        if( draw->Previous )
        {
            std::map<std::tuple<int64_t, int64_t, uint8_t>, size_t> old;
            for( size_t i = 0; i < draw->Previous->Parts.size(); ++i ) if( draw->Previous->Geometry[i] )
            { const auto origin = draw->Previous->Active->Patches[i]->Mesh.SampleOrigin; old[{ origin.X, origin.Z, draw->Previous->Active->Patches[i]->SpanLevel }] = i; }
            for( size_t i = 0; i < data->Patches.size(); ++i )
            {
                const auto origin = data->Patches[i]->Mesh.SampleOrigin; const auto found = old.find( { origin.X, origin.Z, data->Patches[i]->SpanLevel } );
                if( found == old.end() ) continue;
                const size_t j = found->second;
                draw->Parts[i] = draw->Previous->Parts[j]; draw->Geometry[i] = draw->Previous->Geometry[j];
                draw->Active->Patches[i] = draw->Previous->Active->Patches[j]; draw->Fallback[i] = draw->Previous->Fallback[j];
            }
        }
    }
    for( auto it = draw->Retiring.begin(); it != draw->Retiring.end(); )
        if( --it->Frames == 0 ) it = draw->Retiring.erase( it ); else ++it;
    const auto started = std::chrono::steady_clock::now();
    uint64_t uploaded = 0;
    const bool streamed = data->Streamed;
    const bool deterministic = CommandLine::GetFloat( "--frame-time", 0 ) > 0;
    if( streamed && ( InTerrain.UploadKiB < 16 || InTerrain.UploadKiB > 16384 || !std::isfinite( InTerrain.UploadMilliseconds ) || InTerrain.UploadMilliseconds < 0.1f || InTerrain.UploadMilliseconds > 16.f ) )
    { InTerrain.m_lodError = "Invalid terrain upload budget"; return nullptr; }
    const uint64_t uploadLimit = streamed ? uint64_t( InTerrain.UploadKiB ) * 1024 : UINT64_MAX;
    std::string uploadError;
    const bool initial = std::any_of( draw->Geometry.begin(), draw->Geometry.end(), []( const auto& geometry ) { return !geometry; } );
    // Establish complete coarse coverage before showing the first streamed frame. Subsequent
    // detail/eviction uploads replace individual patches while the previous grid remains usable.
    auto target = streamed && initial && InTerrain.m_stream && !data->PagedCoverage ? InTerrain.m_stream->GetArchive().Coverage : data;
    if( data->PagedCoverage && initial )
    {
        auto coarse = std::make_shared<TerrainData::ResidentTerrain>( *data ); coarse->Patches = data->CoveragePatches; target = std::move( coarse );
    }
    {
        OPTICK_EVENT( "RenderCore::UpdateTerrainPatches" );
        for( size_t i = 0; i < target->Patches.size(); ++i )
        {
            const auto& patch = target->Patches[i];
            if( draw->Geometry[i] && ( draw->Active->Patches[i] == patch || ( initial && draw->Previous ) ) ) continue;
            const auto* weights = target->PagedCoverage && target->Heights->GetSurface() ? &target->CoveragePatches[i]->Weights : nullptr;
            const uint64_t bytes = patch->Mesh.Vertices.size() * sizeof( Moonlight::PosNormTexTanBiVertex ) + patch->Mesh.Lods.front().Indices.size() * 4 + 24 + ( weights ? weights->size() * 4 : 0 );
            if( bytes > uploadLimit ) { uploadError = "A terrain patch exceeds Upload KiB; increase the budget or cook smaller patches"; continue; }
            const double elapsed = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - started ).count();
            if( bytes > uploadLimit - uploaded || ( streamed && !deterministic && uploaded && elapsed >= InTerrain.UploadMilliseconds ) ) break;
            const uint32_t grid = uint32_t( ( uint64_t( data->Heights->GetSettings().PatchQuads ) << patch->SpanLevel ) >> patch->BaseLod );
            const uint8_t last = static_cast<uint8_t>( patch->Mesh.Lods.size() - 1 );
            const uint64_t fallbackKey = ( uint64_t( grid ) << 16 ) | ( uint64_t( last ) << 8 );
            std::shared_ptr<Moonlight::MeshIndexData> fallback;
            if( streamed )
            {
                auto found = m_terrainTopology.find( fallbackKey );
                if( found == m_terrainTopology.end() )
                {
                    std::vector<uint32_t> indices; std::string error;
                    if( !TerrainData::BuildStitchedIndices( grid, grid, 0, indices, error ) ) { uploadError = error; break; }
                    auto topology = std::make_shared<Moonlight::MeshIndexData>( std::move( indices ) );
                    if( !bgfx::isValid( topology->GetBuffer() ) ) { uploadError = "Terrain fallback topology upload failed"; break; }
                    found = m_terrainTopology.emplace( fallbackKey, std::move( topology ) ).first;
                }
                fallback = found->second;
            }
            std::vector<Moonlight::PosNormTexTanBiVertex> vertices;
            vertices.reserve( patch->Mesh.Vertices.size() );
            for( const auto& v : patch->Mesh.Vertices )
            {
                Moonlight::PosNormTexTanBiVertex vertex;
                vertex.Position = v.Position; vertex.Normal = v.Normal;
                vertex.TextureCoord = Vector2( v.U, v.V );
                const auto n = v.Normal.InternalVector;
                auto tangent = glm::vec3( 1.f, 0.f, 0.f ) - n * n.x;
                if( glm::dot( tangent, tangent ) < 1e-8f ) tangent = glm::vec3( 0.f, 0.f, 1.f );
                tangent = glm::normalize( tangent );
                vertex.Tangent = Vector3( tangent ); vertex.BiTangent = Vector3( glm::normalize( glm::cross( tangent, n ) ) );
                vertices.push_back( vertex );
            }
            auto geometry = std::make_unique<Moonlight::MeshData>( std::move( vertices ), patch->Mesh.Lods.front().Indices, draw->Surface );
            if( !bgfx::isValid( geometry->GetVertexBuffer() ) || !bgfx::isValid( geometry->GetIndexBuffer( 0 ) ) )
            { uploadError = "Terrain vertex upload failed; retaining previous coverage"; break; }
            auto mesh = std::make_unique<Mesh>( geometry.get() );
            if( weights && !static_cast<TerrainMaterial&>( *mesh->MeshMaterial ).SetWeights( *weights,
                static_cast<uint16_t>( target->Heights->GetSettings().PatchQuads + 1 ) ) )
            { uploadError = "Terrain weight upload failed; retaining previous coverage"; break; }
            draw->PaintedSurface.reset();
            // Retire command references before a geometry replacement. Retain its cache pin for
            // three render frames, covering BGFX's deferred buffer retirement.
            // A shrinking window can reuse every old part, then replace detail before its
            // Previous window retires below. Let that owner release shared command slots once;
            // freeing them here too lets retirement pop a slot already reused by a new patch.
            if( draw->Parts[i] && draw->Parts[i].use_count() == 1 ) GetEngine().GetRenderer().GetMeshCache().Pop( draw->Parts[i]->GetId() );
            draw->Parts[i].reset();
            if( draw->Geometry[i] )
            {
                draw->Retiring.push_back( { draw->Active->Patches[i], 3 } );
                draw->Geometry[i].reset(); // Queue BGFX retirement now; keep its reservation pin until completion.
            }
            mesh->Id = GetEngine().GetRenderer().GetMeshCache().Push( Moonlight::MeshCommand() );
            draw->Geometry[i] = std::move( geometry );
            draw->Parts[i] = std::move( mesh ); draw->Active->Patches[i] = patch; draw->Fallback[i] = std::move( fallback ); uploaded += bytes;
        }
        draw->Source = data;
    }
    if( std::any_of( draw->Geometry.begin(), draw->Geometry.end(), []( const auto& geometry ) { return !geometry; } ) )
    { InTerrain.m_lodError = uploadError.empty() ? "Uploading terrain coverage window" : uploadError; return draw->Previous && draw->Previous->Drawable ? draw->Previous.get() : nullptr; }
    if( draw->Previous && !data->Hierarchical ) RetireTerrainDraw( std::move( draw->Previous ), draw.get() );
    draw->Active->Heights = data->Heights;
    data = draw->Active;
    const auto translation = InEntity.GetComponent<Transform>().GetWorldPosition();
    TerrainData::LodSettings settings{ InTerrain.LodPixelError, InTerrain.LodHysteresis, InTerrain.ForcedLod };
    std::vector<TerrainData::PatchLodChoice> choices;
    std::string error;
    bool ready = TerrainData::SelectTerrainLods( *data, translation, views, settings, draw->Choices, choices, error );
    if( ready && draw->RetryFrames ) { --draw->RetryFrames; ready = false; error = draw->RetryError; }
    std::vector<std::shared_ptr<Moonlight::MeshIndexData>> topologies( data->Patches.size() );
    if( ready ) for( size_t i = 0; i < choices.size(); ++i )
    {
        const auto choice = choices[i];
        const uint32_t q = uint32_t( ( uint64_t( data->Heights->GetSettings().PatchQuads ) << data->Patches[i]->SpanLevel ) >> data->Patches[i]->BaseLod );
        const uint8_t localLevel = choice.Level - data->Patches[i]->BaseLod;
        if( !localLevel && !choice.Edges ) continue; // Existing base representation buffer.
        const uint64_t key = ( static_cast<uint64_t>( q ) << 16 ) | ( static_cast<uint64_t>( localLevel ) << 8 ) | choice.Edges;
        auto found = m_terrainTopology.find( key );
        if( found == m_terrainTopology.end() )
        {
            const double elapsed = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - started ).count();
            if( streamed && !deterministic && uploaded && elapsed >= InTerrain.UploadMilliseconds ) { error = "Terrain index patterns are queued within the upload time budget"; ready = false; break; }
            std::vector<uint32_t> indices;
            if( !TerrainData::BuildStitchedIndices( q, 1u << localLevel, choice.Edges, indices, error ) ) { ready = false; break; }
            const uint64_t bytes = indices.size() * 4;
            if( bytes > uploadLimit - uploaded ) { error = "Terrain index patterns are queued within the upload budget"; ready = false; break; }
            uploaded += bytes;
            auto topology = std::make_shared<Moonlight::MeshIndexData>( std::move( indices ) );
            if( !bgfx::isValid( topology->GetBuffer() ) )
            {
                error = "Terrain topology upload failed; drawing full detail"; ready = false;
                draw->RetryFrames = 120; draw->RetryError = error; break;
            }
            found = m_terrainTopology.emplace( key, std::move( topology ) ).first;
            draw->Warmup.push_back( found->second );
        }
        topologies[i] = found->second;
    }
    if( !ready && data->Hierarchical ) { InTerrain.m_lodError = error; return draw->Previous && draw->Previous->Drawable ? draw->Previous.get() : nullptr; }
    if( ready && draw->Previous ) RetireTerrainDraw( std::move( draw->Previous ), draw.get() );
    if( !ready )
    {
        choices.assign( data->Patches.size(), {} );
        for( size_t i = 0; i < choices.size(); ++i )
        {
            if( streamed ) { choices[i].Level = data->Patches[i]->BaseLod + static_cast<uint8_t>( data->Patches[i]->Mesh.Lods.size() - 1 ); topologies[i] = draw->Fallback[i]; }
            else topologies[i].reset();
        }
    }
    else draw->Warmup.clear();
    InTerrain.m_lodError = error.empty() ? uploadError : error;
    draw->Choices = std::move( choices ); InTerrain.m_patchLods = draw->Choices;
    InTerrain.m_lodTriangles = InTerrain.m_fullTriangles = 0;
    static const Vector3 colors[] = { { 0.2f, 0.85f, 0.3f }, { 0.95f, 0.8f, 0.15f }, { 1.f, 0.4f, 0.15f }, { 0.2f, 0.65f, 1.f }, { 0.65f, 0.3f, 1.f }, { 0.95f, 0.3f, 0.7f } };
    const auto& surface = data->Heights->GetSurface();
    if( draw->PaintedSurface != surface )
    {
        Moonlight::TerrainTexturePaths paths{}; bool any = false;
        if( surface ) for( size_t layer = 0; layer < 4; ++layer )
        {
            const auto& source = surface->Layers[layer];
            const std::string refs[] = { source.BaseColorMap, source.NormalMap, source.OrmMap };
            for( size_t kind = 0; kind < 3; ++kind ) if( !refs[kind].empty() )
            { paths[layer][kind] = Path( refs[kind] ).FullPath; any = true; }
        }
        draw->LayerTextures = any ? Moonlight::TerrainTextureSet::Acquire( paths, CommandLine::Has( "--terrain-texture-atlas" ) ) : nullptr;
    }
    if( draw->LayerTextures )
    {
        draw->LayerTextures->Update( deterministic );
        if( !draw->LayerTextures->GetError().empty() ) InTerrain.m_lodError = draw->LayerTextures->GetError();
        else if( draw->LayerTextures->IsLoading() && !draw->LayerTextures->IsReady() ) InTerrain.m_lodError = "Preparing terrain layer textures";
    }
    bool surfaceReady = true;
    for( size_t i = 0; i < draw->Parts.size(); ++i )
    {
        auto& part = draw->Parts[i];
        draw->Geometry[i]->SetIndexTopology( std::move( topologies[i] ) );
        InTerrain.m_lodTriangles += draw->Geometry[i]->GetIndexCount() / 3;
        InTerrain.m_fullTriangles += ( uint64_t( data->Heights->GetSettings().PatchQuads ) << data->Patches[i]->SpanLevel ) * ( uint64_t( data->Heights->GetSettings().PatchQuads ) << data->Patches[i]->SpanLevel ) * 2;
        // Materials prepare themselves in parallel jobs, so each patch keeps its own instance.
        auto& material = static_cast<TerrainMaterial&>( *part->MeshMaterial );
        material.DiffuseColor = InTerrain.ShowResidency && streamed ? ( data->Patches[i]->BaseLod ? Vector3( 0.25f, 0.55f, 0.9f ) : Vector3( 0.2f, 0.85f, 0.3f ) ) : ( InTerrain.ShowLods ? colors[draw->Choices[i].Level % 6] : InTerrain.Color );
        material.Roughness = std::clamp( InTerrain.Roughness, 0.f, 1.f );
        if( surface )
        {
            for( size_t layer = 0; layer < 4; ++layer )
            {
                const auto& source = surface->Layers[layer]; material.Layers[layer] = { source.Color[0], source.Color[1], source.Color[2], source.Roughness };
                // Validated on load/save, but a C++ caller can still set it to 0/inf: never divide by it blindly.
                material.Mapping[layer] = { 1.f / std::max( source.TileSize, 0.01f ), source.NormalStrength, source.Metallic, source.FlipNormalY ? -1.f : 1.f };
            }
            if( !streamed && draw->PaintedSurface != surface )
                surfaceReady &= material.SetWeights( TerrainData::BuildSurfacePatch( *surface, data->Patches[i]->Mesh.SampleOrigin,
                    data->Heights->GetSettings().PatchQuads ), static_cast<uint16_t>( data->Heights->GetSettings().PatchQuads + 1 ) );
        }
        material.SetLayerTextures( draw->LayerTextures );
        material.TerrainTranslation = Vector2( translation.x, translation.z );
        material.LayersEnabled = surface && !InTerrain.ShowLods && !InTerrain.ShowResidency;
        part->CastShadows = InTerrain.CastShadows;
        if( InTerrain.ShowPatches )
        {
            AABB bounds = data->Patches[i]->Mesh.Bounds;
            bounds.Min += data->Patches[i]->Offset + translation; bounds.Max += data->Patches[i]->Offset + translation;
            const auto color = colors[draw->Choices[i].Level % 6];
            DebugDraw::Box( bounds, Vector4( color.x, color.y, color.z, 1.f ), 0, DebugDraw::EditorOnly );
        }
    }
    if( surfaceReady ) draw->PaintedSurface = surface;
    else InTerrain.m_lodError = "Terrain weight texture upload failed";
    draw->Drawable = true;
    return draw.get();
}

RenderCore::RenderCore()
    : Base( ComponentFilter().Requires<Transform>().RequiresOneOf<Mesh>().RequiresOneOf<Model>().RequiresOneOf<Terrain>().RequiresOneOf<TerrainFoliage>() )
{
    SetIsSerializable( false );
    //m_renderer = &GetEngine().GetRenderer();
    //m_renderer->RegisterDeviceNotify(this);
}

void RenderCore::Init()
{
    CLog::GetInstance().Log( CLog::LogType::Debug, "RenderCore Initialized..." );
    LodBias = CommandLine::GetFloat( "--lod-bias", LodBias );
    //m_renderer->ClearDebugColliders();
    ClearTerrainDraws();
    if( !m_sharesRenderer )
    {
        GetEngine().GetRenderer().ClearMeshes();
    }
}

void RenderCore::HideCommands()
{
    // Empty commands draw nothing, in no view or shadow, until the next Update fills them again.
    auto& cache = GetEngine().GetRenderer().GetMeshCache();
    Moonlight::MeshCommand empty;
    for( const auto& entry : m_meshCommands ) cache.Update( entry.second, empty );
    for( const auto& entry : m_compactCommands ) for( unsigned int id : entry.second.Ids ) cache.Update( id, empty );
    for( const auto& entry : m_terrainDraws ) for( const auto& part : entry.second->Parts ) if( part ) cache.Update( part->GetId(), empty );
    for( const auto& entry : m_foliageDraws ) for( const auto& instance : entry.second.Instances ) for( const auto& part : instance.second.Parts ) if( part ) cache.Update( part->GetId(), empty );
}

void RenderCore::OnEntityAdded( Entity& NewEntity )
{
    if( NewEntity.HasComponent<Mesh>() )
    {
        NewEntity.GetComponent<Mesh>().Id = GetEngine().GetRenderer().GetMeshCache().Push( Moonlight::MeshCommand() );
        m_meshCommands[NewEntity.GetId().Value()] = NewEntity.GetComponent<Mesh>().Id;
    }
}

void RenderCore::ReleaseCompactParts( Entity& InEntity )
{
    auto parts = m_compactCommands.find( InEntity.GetId().Value() );
    if( parts != m_compactCommands.end() )
    {
        for( unsigned int id : parts->second.Ids ) { ForgetRetained( id ); GetEngine().GetRenderer().GetMeshCache().Pop( id ); }
        m_compactCommands.erase( parts );
        if( Model* model = InEntity.TryGetComponent<Model>() )
            for( auto& part : model->GetRenderParts() ) part.Renderer->Id = std::numeric_limits<unsigned int>::max();
    }
}


void RenderCore::OnEntityRemoved( Entity& InEntity )
{
    RemoveTerrainDraw( InEntity.GetId().Value() );
    RemoveFoliageDraw( InEntity.GetId().Value() );
    ReleaseCompactParts( InEntity );
    auto direct = m_meshCommands.find( InEntity.GetId().Value() );
    if( direct != m_meshCommands.end() )
    {
        ForgetRetained( direct->second );
        GetEngine().GetRenderer().GetMeshCache().Pop( direct->second );
        m_meshCommands.erase( direct );
        if( Mesh* mesh = InEntity.TryGetComponent<Mesh>() ) mesh->Id = std::numeric_limits<unsigned int>::max();
    }
}

RenderCore::~RenderCore()
{
    ClearTerrainDraws();
    CLog::GetInstance().Log( CLog::LogType::Debug, "RenderCore Destroyed..." );
}

void RenderCore::Update( const UpdateContext& inUpdateContext )
{
    OPTICK_CATEGORY( "RenderCore::Update", Optick::Category::Rendering );
    // ME-323: another world is on screen (a killcam's replay world, or the game world during one).
    if( !m_presented )
    {
        if( !m_hidden )
        {
            HideCommands();
            m_hidden = true;
        }
        return;
    }
    m_hidden = false;
    for( auto it = m_retiringTerrains.begin(); it != m_retiringTerrains.end(); )
        if( --it->Frames == 0 ) it = m_retiringTerrains.erase( it ); else ++it;
    auto& Renderables = GetEntities();
    Engine& engine = *inUpdateContext.GetSystem<Engine>();
    BGFXRenderer& renderer = engine.GetRenderer();

    // maybe this is fine?
    // (a few minutes later) it's not...
    renderer.m_time.x = inUpdateContext.GetDeltaTime();
    renderer.m_time.y = inUpdateContext.GetTotalTime();

    // Resolve dirty world matrices first so the light gather and mesh jobs below only read them.
    Transform::UpdateAll( GetWorld() );
    struct RenderItem
    {
        Mesh* Instance;
        Matrix4 World;
        EntityHandle Owner;
        bool Outlined = false;
        Vector3 OutlineColor;
        float OutlineWidth = 0.f;
        bool Retainable = false;    // an entity's own Mesh: its command may be kept across frames (ME-390)
        bool Verify = false;        // --verify-retained-meshes: rebuilt only to check the kept command
    };
    std::vector<RenderItem> items;
    // The Outline component sits on the mesh's entity, or on a compact model's root for its parts.
    const auto applyOutline = []( RenderItem& InItem, Entity& InRoot ) {
        const Outline* outline = InItem.Owner ? InItem.Owner->TryGetComponent<Outline>() : nullptr;
        if( !outline || !outline->IsEnabled() ) outline = InRoot.TryGetComponent<Outline>();
        if( outline && outline->IsEnabled() )
        {
            InItem.Outlined = true;
            InItem.OutlineColor = outline->Color;
            InItem.OutlineWidth = outline->Width;
        }
    };
    std::unordered_set<uint64_t> terrains;
    // Terrain honors every rendering camera plus World View, using the current late-update snapshot.
    std::vector<TerrainData::LodView> terrainViews;
    const auto addTerrainView = [&]( const Moonlight::CameraData& camera ) {
        // Render texture cameras skip frames (UpdateInterval) but stay views, or the terrain they see
        // would change detail every other frame.
        if( ( !camera.ShouldRender && !camera.Target ) || camera.RenderGroup != 0 || camera.OutputSize.x <= 0 || camera.OutputSize.y <= 0 ) return;
        const auto& projection = camera.ProjectionMatrix.GetInternalMatrix();
        TerrainData::LodView view;
        view.Position = camera.Position; view.Forward = camera.Front; view.Up = camera.Up;
        view.PixelsX = std::abs( projection[0][0] ) * camera.OutputSize.x * 0.5;
        view.PixelsY = std::abs( projection[1][1] ) * camera.OutputSize.y * 0.5;
        view.Near = camera.Near; view.Orthographic = camera.Projection == Moonlight::ProjectionType::Orthographic; view.ForceFine = camera.IsOblique;
        terrainViews.push_back( view );
    };
    for( const auto& camera : renderer.GetCameraCache().Commands ) addTerrainView( camera );
#if USING( ME_EDITOR )
    addTerrainView( engine.EditorCamera );
#endif

    // Retained mesh commands (ME-390): a cleared cache's ids mean nothing any more.
    ++m_gatherCount;
    auto& meshCache = renderer.GetMeshCache();
    if( m_retainedGeneration != renderer.GetMeshCacheGeneration() )
    {
        m_retainedOwner.clear();
        m_retainedMaterial.clear();
        m_retainedGeneration = renderer.GetMeshCacheGeneration();
    }
    const bool retain = renderer.RetainMeshCommands;
    const bool verifyRetained = retain && renderer.VerifyRetainedMeshes;
    // Material revisions (ME-399), read once before the gather: a change during it shows next frame.
    // No material changed since the last gather: kept commands skip their materials entirely. No
    // texture, program or graph changed: they compare their material's revision. Else full checks.
    // --no-material-revisions: the full check every frame (the A/B switch).
    static const bool useMaterialRevisions = !CommandLine::Has( "--no-material-revisions" );
    const uint64_t materialChanges = Moonlight::MaterialRevision::GetChangeCount();
    const uint64_t materialExternalChanges = Moonlight::MaterialRevision::GetExternalChangeCount();
    const bool materialsExternalQuiet = useMaterialRevisions && materialExternalChanges == m_materialExternalChanges;
    const bool materialsQuiet = materialsExternalQuiet && materialChanges == m_materialChanges;
    // Kept commands whose material check the revision skipped but a full check failed: a material
    // write that missed MarkChanged(). Checked on every one under --verify-retained-meshes, and on
    // one in 61 in debug builds.
    std::atomic<uint32_t> materialMissed{ 0 };
    std::string materialMissedWhat;
    auto& cameras = renderer.GetCameraCache();

    // Levels of detail follow the view being looked through: the scene view's camera while
    // editing, else the main camera (one level per mesh per frame, shared by every pass).
    const Moonlight::CameraData* lodCamera = nullptr;
#if USING( ME_EDITOR )
    if( !m_playing )
    {
        lodCamera = &engine.EditorCamera;
    }
#endif
    for( const Moonlight::CameraData& cam : cameras.Commands )
    {
        if( !lodCamera && cam.IsMain && cam.ShouldRender && cam.RenderGroup == 0 )
        {
            lodCamera = &cam;
        }
    }
    const float lodBias = LodBias;
    const double now = inUpdateContext.GetTotalTime();
    // On a cut (the camera levels are picked for jumped: another shot, a teleport, another camera
    // made main, a snap zoom) levels snap, and the fades in flight end with it. Left to fade, every
    // mesh whose level changed is rebuilt and drawn on its own, both levels at once, for the next
    // LodCrossfadeSeconds: thousands of them after a cut across a dense scene.
    bool lodCameraCut = false;
    if( lodCamera )
    {
        lodCameraCut = Moonlight::StepLodCamera( m_lodCameraState, lodCamera->Position.x, lodCamera->Position.y, lodCamera->Position.z, lodCamera->FOV,
            lodCamera->Projection == Moonlight::ProjectionType::Orthographic, lodCamera->OrthographicSize );
    }
    else
    {
        m_lodCameraState.Valid = false;
    }
    const float lodCrossfade = lodCameraCut ? 0.f : LodCrossfadeSeconds;
    const float fadeStep = m_occluderFadeRate * inUpdateContext.GetDeltaTime();
    UpdateOccluderFades();
    const auto selectLod = [&]( const Moonlight::MeshData* InMesh, const AABB& InWorldBounds ) -> uint8_t {
        const uint8_t lodCount = InMesh->GetLodCount();
        if( lodCount == 0 || !lodCamera )
        {
            return 0;
        }
        const float radius = InWorldBounds.GetExtents().Length();
        const float distance = ( InWorldBounds.GetCenter() - lodCamera->Position ).Length();
        const float height = Moonlight::RelativeScreenHeight( radius, distance, lodCamera->FOV, lodCamera->Projection == Moonlight::ProjectionType::Orthographic, lodCamera->OrthographicSize );
        return Moonlight::SelectLod( height, InMesh->GetLodHeights(), lodCount, lodBias );
    };

#if USING( ME_EDITOR )
    Moonlight::CameraData& editorCamera = engine.EditorCamera;
#endif
    // Each camera's visibility flags, one per mesh cache id (a command's VisibilityIndex is its
    // id, so a kept command stays valid). Sized again after the gather, which can push commands.
    const auto sizeVisibleFlags = [&]( bool InClear ) {
        const size_t commandCount = meshCache.Commands.size();
#if USING( ME_EDITOR )
        InClear ? editorCamera.VisibleFlags.assign( commandCount, 0 ) : editorCamera.VisibleFlags.resize( commandCount, 0 );
#endif
        for( Moonlight::CameraData& cam : cameras.Commands )
        {
            InClear ? cam.VisibleFlags.assign( commandCount, 0 ) : cam.VisibleFlags.resize( commandCount, 0 );
        }
    };
    {
        OPTICK_EVENT( "RenderCore::VisibleFlags" );
        sizeVisibleFlags( true );
    }
    // Culls world bounds against every world camera, flagging the ones that see command InId.
    const auto cullBounds = [&]( const AABB& InBounds, unsigned int InId ) -> bool {
        bool isVisible = false;
        for( Moonlight::CameraData& cam : cameras.Commands )
        {
            // Editor previews draw their own meshes only.
            if( cam.RenderGroup != 0 )
            {
                continue;
            }
            if( !cam.ShouldCull )
            {
                isVisible = true;
                continue;
            }
            if( cam.ViewFrustum.Intersects( InBounds ) )
            {
                isVisible = true;
                if( InId < cam.VisibleFlags.size() ) cam.VisibleFlags[InId] = 1;
            }
        }
#if USING( ME_EDITOR )
        if( editorCamera.ViewFrustum.Intersects( InBounds ) )
        {
            isVisible = true;
            if( InId < editorCamera.VisibleFlags.size() ) editorCamera.VisibleFlags[InId] = 1;
        }
#endif
        return isVisible;
    };
    // The meshes the GPU path culls and draws (ME-389), as of its last update: a kept command among
    // them skips cullBounds (ME-401), and the visible lists below leave them out. Membership changes
    // in the renderer's next update are covered there: a mesh that leaves is visited from
    // GetOpaqueLeft() and tested by CameraSeesMesh. --no-defer-gpu-culls: cull them here too (A/B).
    const std::vector<uint8_t>& gpuCulled = renderer.GetGpuCulledMeshes();
    static const bool deferGpuCulls = !CommandLine::Has( "--no-defer-gpu-culls" );
    // What a kept command took from its material and no longer matches (nullptr: all of it holds).
    // CastsShadows is kept per command (RetainedMaterial), with the mesh's own flags.
    const auto retainedMaterialDiffers = []( const Moonlight::MeshCommand& InCommand, Moonlight::Material& InMaterial, uint64_t InId ) -> const char* {
        // Once a frame per drawn mesh: materials whose program comes from a reloadable asset sync here.
        InMaterial.PrepareForDraw();
        if( !InMaterial.MeshShader.IsLoaded() )
        {
            return "shader not loaded";
        }
        if( InCommand.IsTransparent != InMaterial.IsTransparent() )
        {
            return "IsTransparent";
        }
        if( InCommand.IsShell != ( InMaterial.IsTransparent() && InMaterial.IsShell() ) )
        {
            return "IsShell";
        }
        if( InCommand.SupportsInstancing != ( InMaterial.SupportsInstancing && ( InMaterial.IsTransparent() || InMaterial.GetChannelDraws() == 1 ) ) )
        {
            return "SupportsInstancing";
        }
        if( InCommand.AlphaCutoff != InMaterial.GetAlphaCutoff() )
        {
            return "AlphaCutoff";
        }
        if( InCommand.CustomShadow != bgfx::isValid( InMaterial.GetShadowProgram( false ) ) )
        {
            return "CustomShadow";
        }
        uint64_t batchKey = InMaterial.GetInstanceBatchKey();
        if( glm::dot( InCommand.PortalClipPlane, InCommand.PortalClipPlane ) > 0.f )
        {
            batchKey ^= InId * 0x9E3779B97F4A7C15ull;
        }
        return batchKey != InCommand.BatchKey ? "BatchKey" : nullptr;
    };
    // An entity's own Mesh whose kept command still matches everything it was built from: then
    // only its visibility runs this frame (ME-390). Anything else is rebuilt by the mesh job.
    // Runs on gather workers: it reads the entity, writes only this command's Visible and flags.
    // A compact model's part passes its world matrix (InPartWorld) and the model's entity
    // (InOutlineRoot, whose Outline its parts take): `entity` is then the part's node entity, and
    // the caller has checked the model's own transform and poses.
    const auto retainedHolds = [&]( Entity& entity, Mesh& mesh, uint64_t id, const glm::mat4* InPartWorld = nullptr, Entity* InOutlineRoot = nullptr ) -> bool {
        const unsigned int slot = mesh.Id;
        if( slot >= m_retainedOwner.size() || m_retainedOwner[slot] != id || slot >= meshCache.Commands.size() )
        {
            return false;
        }
        Moonlight::MeshCommand& command = meshCache.Commands[slot];
        Moonlight::Material* material = mesh.MeshMaterial.get();
        Moonlight::MeshData* geometry = mesh.MeshReferece;
        if( !geometry || !material || command.SingleMesh != geometry || command.MeshMaterial.get() != material || command.ID != id || mesh.PortalImage
            || mesh.IsSkinned() || mesh.HasVertexAnimation() || bgfx::isValid( mesh.m_posedVertices ) )
        {
            return false;
        }
        // Moved, and (if every other check below passes) nothing else: the command is kept and
        // only where it is changes. A whole forest sliding past a moving stage is then a matrix
        // and a bounding box per mesh, not a rebuilt command each.
        bool moved = false;
        glm::mat4 movedTo( 1.f );
        if( InPartWorld )
        {
            if( *InPartWorld != command.Transform )
            {
                moved = true;
                movedTo = *InPartWorld;
            }
        }
        else
        {
            Transform* transform = entity.TryGetComponent<Transform>();
            if( !transform || transform->IsDirty() )
            {
                return false;
            }
            const glm::mat4& world = transform->GetLocalToWorldMatrix().GetInternalMatrix();
            if( world != command.Transform )
            {
                moved = true;
                movedTo = world;
            }
        }
        // Screen-door fades and LOD crossfades change every frame they run.
        if( mesh.DitherFade != 0.f || command.DitherFade != 0.f || mesh.m_lodCrossfade.From != 0xFF || command.CrossfadeLod != 0xFF
            || ( !m_occluderTargets.empty() && m_occluderTargets.contains( id ) ) )
        {
            return false;
        }
        const bool active = entity.IsActiveInHierarchy();
        // Turning the entity off or on is a change (the GPU-driven path, ME-389, has no Visible).
        if( command.Active != active )
        {
            return false;
        }
        // A layer change is too (Camera::CullingMask).
        if( command.LayerBit != ( 1u << ( entity.GetLayer() & 31u ) ) )
        {
            return false;
        }
        if( command.PortalClipPlane != mesh.PortalClipPlane || command.InstanceData != mesh.InstanceData || command.Type != mesh.GetType() )
        {
            return false;
        }
        // The material (ME-399): read only when it, or a texture, program or graph it reads, may have
        // changed since this command was last checked. Else what the command took from it holds.
        if( slot >= m_retainedMaterial.size() )
        {
            return false;
        }
        RetainedMaterial& keptMaterial = m_retainedMaterial[slot];
        const bool materialSame = materialsQuiet || ( materialsExternalQuiet && material->GetRevision() == keptMaterial.Revision );
#if USING( ME_DEBUG )
        const bool auditMaterial = materialSame && ( verifyRetained || ( slot + m_gatherCount ) % 61 == 0 );
#else
        const bool auditMaterial = materialSame && verifyRetained;
#endif
        if( !materialSame || auditMaterial )
        {
            // Read before PrepareForDraw: a sync it makes is checked again next frame.
            const uint32_t revision = material->GetRevision();
            const char* differs = retainedMaterialDiffers( command, *material, id );
            if( !differs && auditMaterial && material->CastsShadows() != keptMaterial.CastsShadows )
            {
                differs = "CastsShadows";
            }
            if( differs )
            {
                if( auditMaterial && materialMissed.fetch_add( 1 ) == 0 )
                {
                    materialMissedWhat = material->GetTypeName() + " on entity " + std::to_string( id ) + ", " + differs;
                }
                return false;
            }
            keptMaterial.Revision = revision;
            keptMaterial.CastsShadows = material->CastsShadows();
        }
        if( command.CastShadows != ( mesh.CastShadows && active && keptMaterial.CastsShadows ) )
        {
            return false;
        }
        // The level this frame's camera picks must be the one shown, with no crossfade to start.
        AABB worldBounds = command.WorldBounds;
        if( moved )
        {
            worldBounds = geometry->Bounds.Transformed( Matrix4( movedTo ) );
            // (Where the material's vertex shader puts it: a stretched surface reaches further.)
            material->ExpandBounds( worldBounds );
        }
        const uint8_t lod = selectLod( geometry, worldBounds );
        const uint8_t shown = std::min<uint8_t>( lod, geometry->GetLodCount() );
        if( mesh.m_lodCrossfade.Shown != lod || command.Lod != shown || command.VertexBufferIdx != geometry->GetVertexBuffer().idx
            || command.IndexBufferIdx != geometry->GetIndexBuffer( shown ).idx )
        {
            return false;
        }
        const Outline* outline = entity.TryGetComponent<Outline>();
        if( InOutlineRoot && ( !outline || !outline->IsEnabled() ) )
        {
            outline = InOutlineRoot->TryGetComponent<Outline>();
        }
        const bool outlined = outline && outline->IsEnabled();
        if( command.Outlined != outlined || ( outlined && ( command.OutlineColor.InternalVector != outline->Color.InternalVector || command.OutlineWidth != outline->Width ) ) )
        {
            return false;
        }
        if( moved )
        {
            // A change the renderer has to hear of (its shadow casters and GPU cull records follow
            // the marks), written in place: this command is this entity's, on this worker.
            command.Transform = movedTo;
            command.WorldBounds = worldBounds;
            meshCache.MarkChanged( slot );
        }
        // In the GPU path's set (ME-401): its cull runs on the GPU, so the cameras' test is left to
        // whoever draws or picks it on the CPU after all (Moonlight::CameraSeesMesh). Its flags stay 0.
        const bool deferCull = deferGpuCulls && slot < gpuCulled.size() && gpuCulled[slot] != 0;
        if( command.CullDeferred != deferCull )
        {
            command.CullDeferred = deferCull;
        }
        const bool visible = ( deferCull || cullBounds( command.WorldBounds, slot ) ) && active;
        if( command.Visible != visible )
        {
            command.Visible = visible;
        }
        return true;
    };
    {
        OPTICK_EVENT( "RenderCore::Gather" );
        // Everything an entity can need, on the main thread: registering or releasing its mesh
        // command, terrain and foliage draws, a compact model's parts.
        const auto gatherEntity = [&]( Entity& entity ) {
            if( auto* terrain = entity.TryGetComponent<Terrain>(); terrain && terrain->IsEnabled() && entity.IsActiveInHierarchy() && terrain->GetData() )
            {
                terrains.insert( entity.GetId().Value() );
                TerrainDraw* draw = PrepareTerrainDraw( entity, *terrain, terrainViews );
                if( draw )
                {
                    const auto& world = entity.GetComponent<Transform>().GetLocalToWorldMatrix().GetInternalMatrix();
                    for( size_t i = 0; i < draw->Parts.size(); ++i )
                        items.push_back( { draw->Parts[i].get(), Matrix4( glm::translate( world, draw->Source->Patches[i]->Offset.InternalVector ) ), entity.GetHandle() } );
                }
            }
            if( auto* foliage = entity.TryGetComponent<TerrainFoliage>(); foliage && foliage->IsEnabled() && entity.IsActiveInHierarchy() )
                PrepareFoliageDraw( entity, *foliage, terrainViews, [&]( Mesh* mesh, const Matrix4& matrix ) { items.push_back( { mesh, matrix, entity.GetHandle() } ); } );
            else RemoveFoliageDraw( entity.GetId().Value() );
            Mesh* directMesh = entity.TryGetComponent<Mesh>();
            if( Mesh* mesh = directMesh; mesh && mesh->IsEnabled() )
            {
                if( mesh->Id == std::numeric_limits<unsigned int>::max() ) mesh->Id = renderer.GetMeshCache().Push( Moonlight::MeshCommand() );
                m_meshCommands[entity.GetId().Value()] = mesh->Id;
                items.push_back( { mesh, mesh->PortalImage ? mesh->PortalImageWorld : entity.GetComponent<Transform>().GetLocalToWorldMatrix(), entity.GetHandle() } );
                items.back().Retainable = true;
                applyOutline( items.back(), entity );
            }
            else
            {
                auto previous = m_meshCommands.find( entity.GetId().Value() );
                if( previous != m_meshCommands.end() )
                {
                    ForgetRetained( previous->second );
                    renderer.GetMeshCache().Pop( previous->second ); m_meshCommands.erase( previous );
                    if( directMesh ) directMesh->Id = std::numeric_limits<unsigned int>::max();
                }
            }
            Model* model = entity.TryGetComponent<Model>();
            if( !model || !model->IsEnabled() || !model->IsCompact() ) return;
            model->UpdatePoseMatrices();
            CompactParts& compact = m_compactCommands[entity.GetId().Value()];
            compact.Seen = m_gatherCount;
            auto& ids = compact.Ids;
            for( auto& part : model->GetRenderParts() )
            {
                if( model->IsPartExternal( part ) ) continue;
                Mesh& mesh = *part.Renderer;
                if( mesh.Id == std::numeric_limits<unsigned int>::max() )
                {
                    mesh.Id = renderer.GetMeshCache().Push( Moonlight::MeshCommand() );
                    ids.push_back( mesh.Id );
                }
                items.push_back( { &mesh, model->GetPartWorld( part ), model->GetNodeEntity( part.NodeIndex ) } );
                items.back().Retainable = true;
                applyOutline( items.back(), entity );
            }
        };
        // A compact model already registered (every part has its command; the model's transform
        // and node poses are clean): its parts are gathered here, and a part whose kept command
        // still holds (retainedHolds, which also runs its visibility) has nothing to gather. Runs on
        // gather workers: reads only, but for this model's Seen stamp. Else gatherEntity has it.
        const auto gatherCompact = [&]( Entity& entity, Model& model, uint64_t id, std::vector<RenderItem>& outItems ) -> bool {
            const auto found = m_compactCommands.find( id );
            const Transform* transform = entity.TryGetComponent<Transform>();
            if( found == m_compactCommands.end() || !transform || transform->IsDirty() || !model.IsPoseClean() )
            {
                return false;
            }
            for( const auto& part : model.GetRenderParts() )
            {
                if( part.Renderer->Id == std::numeric_limits<unsigned int>::max() || model.IsPartExternal( part ) )
                {
                    return false;
                }
            }
            for( auto& part : model.GetRenderParts() )
            {
                EntityHandle owner = model.GetNodeEntity( part.NodeIndex );
                const Matrix4 world = model.GetPartWorld( part );
                const bool holds = retain && owner && retainedHolds( *owner.Get(), *part.Renderer, owner->GetId().Value(), &world.GetInternalMatrix(), &entity );
                if( holds && !verifyRetained )
                {
                    continue;
                }
                outItems.push_back( { part.Renderer.get(), world, owner } );
                outItems.back().Retainable = true;
                outItems.back().Verify = holds;
                applyOutline( outItems.back(), entity );
            }
            found->second.Seen = m_gatherCount;
            return true;
        };
        // The common case, a mesh already registered last frame, needs only reads (components,
        // a clean world matrix, and finds on maps nothing writes until the merge), so workers
        // gather those; anything else is left for gatherEntity, in entity order.
        const auto gatherReadOnly = [&]( Entity& entity, std::vector<RenderItem>& outItems ) -> bool {
            if( entity.HasComponent<Terrain>() || entity.HasComponent<TerrainFoliage>() )
            {
                return false;
            }
            const uint64_t id = entity.GetId().Value();
            if( !m_foliageDraws.empty() && m_foliageDraws.contains( id ) )
            {
                return false;
            }
            Mesh* mesh = entity.TryGetComponent<Mesh>();
            if( Model* model = entity.TryGetComponent<Model>(); model && model->IsEnabled() && model->IsCompact() )
            {
                // (An entity with a Mesh of its own beside the model takes the serial path.)
                return !mesh && gatherCompact( entity, *model, id, outItems );
            }
            // Most often its kept command still holds, and there's nothing to gather (ME-390).
            if( retain && mesh && mesh->IsEnabled() && retainedHolds( entity, *mesh, id ) )
            {
                if( verifyRetained )
                {
                    outItems.push_back( { mesh, entity.GetComponent<Transform>().GetLocalToWorldMatrix(), entity.GetHandle() } );
                    outItems.back().Retainable = true;
                    outItems.back().Verify = true;
                    applyOutline( outItems.back(), entity );
                }
                return true;
            }
            const auto command = m_meshCommands.find( id );
            if( !mesh || !mesh->IsEnabled() )
            {
                return command == m_meshCommands.end();   // else its command is released
            }
            if( command == m_meshCommands.end() || command->second != mesh->Id )
            {
                return false;
            }
            Transform* transform = mesh->PortalImage ? nullptr : entity.TryGetComponent<Transform>();
            if( !mesh->PortalImage && ( !transform || transform->IsDirty() ) )
            {
                return false;
            }
            outItems.push_back( { mesh, mesh->PortalImage ? mesh->PortalImageWorld : transform->GetLocalToWorldMatrix(), entity.GetHandle() } );
            outItems.back().Retainable = true;
            applyOutline( outItems.back(), entity );
            return true;
        };

        struct GatherChunk
        {
            std::vector<RenderItem> Items;
            // Entities for gatherEntity: (index into Renderables, how many of Items come before it).
            std::vector<std::pair<uint32_t, uint32_t>> Deferred;
        };
        constexpr uint32_t kGatherChunkSize = 256;
        const uint32_t entityCount = static_cast<uint32_t>( Renderables.size() );
        std::vector<GatherChunk> chunks( ( entityCount + kGatherChunkSize - 1 ) / kGatherChunkSize );
        engine.GetJobSystem().ParallelFor( "Render Prep: Gather", static_cast<uint32_t>( chunks.size() ), 1, [&]( uint32_t begin, uint32_t end ) {
            OPTICK_EVENT( "Gather Job" );
            for( uint32_t c = begin; c < end; ++c )
            {
                GatherChunk& chunk = chunks[c];
                if( !retain )
                {
                    chunk.Items.reserve( kGatherChunkSize );
                }
                const uint32_t last = std::min( entityCount, ( c + 1 ) * kGatherChunkSize );
                for( uint32_t i = c * kGatherChunkSize; i < last; ++i )
                {
                    if( !gatherReadOnly( Renderables[i], chunk.Items ) )
                    {
                        chunk.Deferred.push_back( { i, static_cast<uint32_t>( chunk.Items.size() ) } );
                    }
                }
            }
        } );

        // Merge in entity order, so items come out as a serial gather would make them.
        size_t gathered = 0;
        for( const GatherChunk& chunk : chunks )
        {
            gathered += chunk.Items.size();
        }
        items.reserve( gathered );
        for( GatherChunk& chunk : chunks )
        {
            uint32_t copied = 0;
            for( const auto& [index, before] : chunk.Deferred )
            {
                items.insert( items.end(), chunk.Items.begin() + copied, chunk.Items.begin() + before );
                copied = before;
                gatherEntity( Renderables[index] );
            }
            items.insert( items.end(), chunk.Items.begin() + copied, chunk.Items.end() );
        }
    }
    // The serial part of the gather may have pushed commands.
    sizeVisibleFlags( false );
    if( m_retainedOwner.size() < meshCache.Commands.size() )
    {
        m_retainedOwner.resize( meshCache.Commands.size(), 0 );
    }
    if( m_retainedMaterial.size() < m_retainedOwner.size() )
    {
        m_retainedMaterial.resize( m_retainedOwner.size() );
    }
    {
        OPTICK_EVENT( "RenderCore::PruneDraws" );
        for( auto it = m_terrainDraws.begin(); it != m_terrainDraws.end(); )
        {
            const uint64_t id = it->first;
            ++it;
            if( !terrains.contains( id ) ) RemoveTerrainDraw( id );
        }
        // Patterns are shared across instances; release unused patterns after every instance updates.
        for( auto it = m_terrainTopology.begin(); it != m_terrainTopology.end(); )
            if( it->second.use_count() == 1 ) it = m_terrainTopology.erase( it ); else ++it;

        for( auto it = m_compactCommands.begin(); it != m_compactCommands.end(); )
        {
            if( it->second.Seen == m_gatherCount ) { ++it; continue; }
            for( unsigned int id : it->second.Ids ) { ForgetRetained( id ); renderer.GetMeshCache().Pop( id ); }
            EntityHandle entity = GetWorld().FindEntityByIDValue( it->first );
            if( entity ) if( Model* model = entity->TryGetComponent<Model>() )
                for( auto& part : model->GetRenderParts() ) part.Renderer->Id = std::numeric_limits<unsigned int>::max();
            it = m_compactCommands.erase( it );
        }
    }

    // The first active WindZone blows (else the renderer's default breeze).
    {
        OPTICK_EVENT( "RenderCore::Wind" );
        Moonlight::WindCommand wind;
        bool found = false;
        GetWorld().Each<Transform, WindZone>( [&]( Entity& entity, Transform& transform, WindZone& zone ) {
            if( !found && entity.IsActiveInHierarchy() && zone.IsEnabled() )
            {
                wind = zone.BuildCommand( transform );
                found = true;
            }
        } );
        renderer.SetWind( wind );
    }

    // Lights are rebuilt every frame (cheap: a handful of POD commands).
    {
        OPTICK_EVENT( "RenderCore::Lights" );
        std::vector<Moonlight::LightCommand>& lights = renderer.GetLights();
        lights.clear();
        GetWorld().Each<Transform, Light>( [&]( Entity& entity, Transform& transform, Light& light ) {
            // A local light turned right down (a venue's story group that isn't showing, a rig
            // light between cues) lights nothing, but would still take one of a cluster's 64
            // places: in a scene with many of them the lights that are on were being dropped.
            const bool dark = light.Intensity <= 0.f && light.LightType != Moonlight::LightType::Directional;
            if( entity.IsActiveInHierarchy() && light.IsEnabled() && !dark )
            {
                lights.push_back( light.BuildCommand( transform ) );
            }
        } );
    }

    // Decals likewise. One whose albedo is still streaming in waits rather than drawing a solid tint.
    {
        OPTICK_EVENT( "RenderCore::Decals" );
        std::vector<Moonlight::DecalCommand>& decals = renderer.GetDecals();
        decals.clear();
        GetWorld().Each<Transform, Decal>( [&]( Entity& entity, Transform& transform, Decal& decal ) {
            if( entity.IsActiveInHierarchy() && decal.IsEnabled() && decal.Resolve() )
            {
                Moonlight::DecalCommand command = decal.BuildCommand( transform );
                command.LayerBit = 1u << ( entity.GetLayer() & 31u );
                // A zero scale can't be projected through.
                if( std::abs( glm::determinant( command.World ) ) > 1e-12f )
                {
                    decals.push_back( command );
                }
            }
        } );
    }

    // Sprites (LOOK-S2): one command each, numbered in gathering order for stable sorting ties.
    {
        OPTICK_EVENT( "RenderCore::Sprites" );
        std::vector<Moonlight::SpriteCommand>& sprites = renderer.GetSprites();
        sprites.clear();
        GetWorld().Each<Transform, SpriteRenderer>( [&]( Entity& entity, Transform& transform, SpriteRenderer& sprite ) {
            if( entity.IsActiveInHierarchy() && sprite.IsEnabled() && sprite.Resolve() )
            {
                Moonlight::SpriteCommand command = sprite.BuildCommand( transform );
                command.Sequence = static_cast<uint32_t>( sprites.size() );
                command.ID = entity.GetId().Value();
                command.LayerBit = 1u << ( entity.GetLayer() & 31u );
                sprites.push_back( command );
            }
        } );
        // World-space text (LOOK-S12): one SDF glyph sprite per character; billboards face the main camera.
        glm::mat3 cameraRotation( 1.f );
        for( const Moonlight::CameraData& camera : renderer.GetCameraCache().Commands )
        {
            if( camera.IsMain )
            {
                cameraRotation = glm::transpose( glm::mat3( camera.View.GetInternalMatrix() ) );
                break;
            }
        }
        GetWorld().Each<Transform, TextRenderer>( [&]( Entity& entity, Transform& transform, TextRenderer& text ) {
            if( entity.IsActiveInHierarchy() && text.IsEnabled() )
            {
                const size_t first = sprites.size();
                text.BuildCommands( transform, cameraRotation, sprites, entity.GetId().Value() );
                for( size_t i = first; i < sprites.size(); ++i ) sprites[i].LayerBit = 1u << ( entity.GetLayer() & 31u );
            }
        } );
        // Tilemaps (LOOK-S5): one sprite per filled cell, batched like any sprites.
        GetWorld().Each<Transform, Tilemap>( [&]( Entity& entity, Transform& transform, Tilemap& tilemap ) {
            if( entity.IsActiveInHierarchy() && tilemap.IsEnabled() && tilemap.Resolve() )
            {
                const size_t first = sprites.size();
                tilemap.BuildCommands( transform, sprites, entity.GetId().Value() );
                for( size_t i = first; i < sprites.size(); ++i ) sprites[i].LayerBit = 1u << ( entity.GetLayer() & 31u );
            }
        } );
    }

    // Allocation/uploads stay on this thread. Workers fill disjoint vertex ranges so a
    // large material mesh doesn't monopolize one worker, and paused poses do no sampling.
    struct VertexAnimationJob
    {
        Mesh* Instance;
        size_t Begin, End;
        AABB Bounds;
    };
    std::vector<Mesh*> vertexAnimations;
    {
        OPTICK_EVENT( "RenderCore::VertexAnimation" );
        std::vector<VertexAnimationJob> vertexJobs;
        for( const RenderItem& item : items )
        {
            Mesh& mesh = *item.Instance;
            if( mesh.HasVertexAnimation() || bgfx::isValid( mesh.m_posedVertices ) ) mesh.PrepareVertexAnimation();
            if( mesh.HasVertexAnimation() && mesh.BeginVertexAnimation() )
            {
                vertexAnimations.push_back( &mesh );
                const size_t count = mesh.m_vertexAnimationVertices.size();
                for( size_t begin = 0; begin < count; begin += 4096 )
                    vertexJobs.push_back( { &mesh, begin, std::min( begin + 4096, count ), AABB() } );
            }
        }
        engine.GetJobSystem().ParallelFor( "Render Prep: Vertices", static_cast<uint32_t>( vertexJobs.size() ), 1,
            [&]( uint32_t begin, uint32_t end ) {
                OPTICK_EVENT( "Vertex Animation" );
                for( uint32_t i = begin; i < end; ++i )
                {
                    auto& job = vertexJobs[i];
                    job.Bounds = job.Instance->SampleVertexAnimation( job.Begin, job.End );
                }
            } );
        size_t job = 0;
        for( Mesh* mesh : vertexAnimations )
        {
            AABB bounds;
            while( job < vertexJobs.size() && vertexJobs[job].Instance == mesh ) bounds.Encapsulate( vertexJobs[job++].Bounds );
            mesh->EndVertexAnimation( bounds );
        }
    }

    // --verify-retained-meshes: kept commands that differ from a rebuild (the first one's id).
    std::atomic<uint32_t> retainedWrong{ 0 };
    std::atomic<uint32_t> retainedWrongFirst{ UINT32_MAX };
    std::string retainedWrongField;
    engine.GetJobSystem().ParallelFor( "Render Prep: Mesh Commands", static_cast<uint32_t>( items.size() ), 128, [&]( uint32_t batchBegin, uint32_t batchEnd )
            {
                OPTICK_CATEGORY( "Mesh Job", Optick::Category::Debug );
                for( uint32_t entIndex = batchBegin; entIndex < batchEnd; ++entIndex )
                {
                    //OPTICK_CATEGORY( "Update Transform", Optick::Category::Scene );
                    const RenderItem& item = items[entIndex];
                    {
                        Mesh& model = *item.Instance;
                        const unsigned int id = model.GetId();
                        // Read first (ME-399): a change made while this builds is checked next frame.
                        const uint32_t materialRevision = model.MeshMaterial ? model.MeshMaterial->GetRevision() : 0;
                        if( model.MeshMaterial )
                        {
                            model.MeshMaterial->PrepareForDraw();
                        }
                        // Meshes without geometry (e.g. a Model still loading) or whose material's
                        // shaders are still loading have nothing to draw yet.
                        if( !model.MeshReferece || !model.MeshMaterial || !model.MeshMaterial->MeshShader.IsLoaded() )
                        {
                            ForgetRetained( id );
                            // Its last command stays in the cache but is not current: no longer
                            // retained, so the GPU-driven path (ME-389) stops drawing it.
                            if( id < meshCache.Commands.size() && meshCache.Commands[id].Retained )
                            {
                                meshCache.Commands[id].Retained = false;
                                meshCache.MarkChanged( id );
                            }
                            // Not culled this frame, so no camera sees it (its flags stay 0).
                            if( id < meshCache.Commands.size() )
                            {
                                meshCache.Commands[id].CullDeferred = false;
                            }
                            continue;
                        }

                        const glm::mat4& meshMatrix = item.World.GetInternalMatrix();
                        // Cull the mesh's world-space bounding box, not just its origin: big
                        // objects whose pivot leaves the view must still be drawn.
                        // Skinned meshes are bounded by their bones' reach in the current pose.
                        const bool skinned = model.IsSkinned();
                        AABB worldBounds = model.HasVertexAnimation() ? model.GetWorldBounds( item.World )
                            : skinned ? model.UpdateSkin( meshMatrix ) : model.MeshReferece->Bounds.Transformed( item.World );
                        // (Where the material's vertex shader puts it: a stretched surface reaches further.)
                        if( model.MeshMaterial )
                        {
                            model.MeshMaterial->ExpandBounds( worldBounds );
                        }
                        const bool isVisible = cullBounds( worldBounds, id );

                        // Every mesh gathered gets a fresh command, visible or not: shadow passes
                        // need casters outside the camera views. VisibilityIndex is the command's
                        // own id, so a command kept from an earlier frame matches this frame's flags.
                        {
                            Moonlight::MeshCommand command;
                            command.Visible = isVisible && item.Owner->IsActiveInHierarchy();
                            command.Active = item.Owner->IsActiveInHierarchy();
                            // Which cameras draw it (Camera::CullingMask).
                            command.LayerBit = 1u << ( item.Owner->GetLayer() & 31u );
                            // Kept across frames: an entity's own static Mesh (ME-390).
                            command.Retained = retain && item.Retainable && !model.PortalImage && !skinned && !model.HasVertexAnimation() && !bgfx::isValid( model.m_posedVertices );
                            command.WorldBounds = worldBounds;
                            command.CastShadows = model.CastShadows && item.Owner->IsActiveInHierarchy() && ( !model.MeshMaterial || model.MeshMaterial->CastsShadows() );
                            command.SingleMesh = model.MeshReferece;
                            command.MeshMaterial = model.MeshMaterial;
                            command.Transform = meshMatrix;
                            command.PortalClipPlane = model.PortalClipPlane;
                            command.InstanceData = model.InstanceData;
                            command.Type = model.GetType();
                            command.VisibilityIndex = static_cast<int>( id );
                            command.ID = item.Owner->GetId().Value();
                            command.Outlined = item.Outlined;
                            command.OutlineColor = item.OutlineColor;
                            command.OutlineWidth = item.OutlineWidth;

                            uint8_t lod = selectLod( model.MeshReferece, worldBounds );
                            // A new level fades in over the old one through complementary dithers
                            // (ME-279), rather than popping.
                            float crossfade = 1.f;
                            // A mesh that jumped since its last command (scenery on a loop sent
                            // back to its start, a teleport) snaps to its level, like everything
                            // does on a camera cut: the level it showed belongs to where it was.
                            float crossfadeSeconds = lodCrossfade;
                            if( crossfadeSeconds > 0.f && id < meshCache.Commands.size() )
                            {
                                const Moonlight::MeshCommand& before = meshCache.Commands[id];
                                if( before.ID == item.Owner->GetId().Value() && before.SingleMesh == model.MeshReferece )
                                {
                                    const glm::vec3 jump = glm::vec3( meshMatrix[3] ) - glm::vec3( before.Transform[3] );
                                    if( glm::dot( jump, jump ) > Moonlight::kLodCutDistance * Moonlight::kLodCutDistance )
                                    {
                                        crossfadeSeconds = 0.f;
                                    }
                                }
                            }
                            Moonlight::StepLodCrossfade( model.m_lodCrossfade, lod, now, crossfadeSeconds, crossfade );
                            lod = model.m_lodCrossfade.Shown;
                            Moonlight::FillMeshCommand( command, model.MeshReferece, model.MeshMaterial, lod );
                            // Occluders between an OccluderFade camera and its target dither away.
                            auto target = m_occluderTargets.find( command.ID );
                            const float fadeTo = target != m_occluderTargets.end() ? target->second : 0.f;
                            model.DitherFade = model.DitherFade < fadeTo ? std::min( model.DitherFade + fadeStep, fadeTo ) : std::max( model.DitherFade - fadeStep, fadeTo );
                            if( model.m_lodCrossfade.From != 0xFF && model.MeshReferece && model.m_lodCrossfade.From <= model.MeshReferece->GetLodCount() )
                            {
                                command.CrossfadeLod = model.m_lodCrossfade.From;
                                // Never exactly 0: that would draw both levels whole.
                                command.DitherFade = -std::max( crossfade, 1e-4f );
                            }
                            else if( model.DitherFade > 0.f )
                            {
                                command.DitherFade = std::min( model.DitherFade, 1.f );
                            }
                            // Instanced batches share one fade: a fading mesh only batches with its
                            // equals (instancing-capable shaders draw nothing outside a batch).
                            if( glm::dot( command.PortalClipPlane, command.PortalClipPlane ) > 0.f )
                                command.BatchKey ^= command.ID * 0x9E3779B97F4A7C15ull;
                            if( command.DitherFade != 0.f )
                            {
                                uint32_t fadeBits = 0;
                                std::memcpy( &fadeBits, &command.DitherFade, sizeof( fadeBits ) );
                                command.BatchKey ^= ( uint64_t( fadeBits ) + 1 ) * 0xD6E8FEB86659FD93ull;
                            }
                            if( model.HasVertexAnimation() )
                            {
                                command.PosedVertices = model.m_posedVertices;
                                command.SupportsInstancing = false;
                            }
                            if( skinned )
                            {
                                command.SkinPalette = model.m_skinPalette.data();
                                command.SkinBoneCount = static_cast<uint16_t>( model.m_skinPalette.size() );
                                command.SupportsInstancing = false;
                            }

                            if( id >= meshCache.Commands.size() )
                            {
                                continue;
                            }
                            Moonlight::MeshCommand& kept = meshCache.Commands[id];
                            if( item.Verify )
                            {
                                // Only built to check the kept command: it must match. One whose cull
                                // was left to the GPU path (ME-401) is visible when active, and must be
                                // in the GPU set; the rebuild's cull set its flags, which agree.
                                const bool deferredRight = !kept.CullDeferred || ( id < gpuCulled.size() && gpuCulled[id] != 0 );
                                const bool keptVisible = kept.CullDeferred ? command.Active : command.Visible;
                                if( !Moonlight::SameMeshCommand( kept, command ) || kept.Visible != keptVisible || !deferredRight )
                                {
                                    if( retainedWrong.fetch_add( 1 ) == 0 )
                                    {
                                        retainedWrongFirst = id;
                                        retainedWrongField = !deferredRight ? "CullDeferred outside the GPU set"
                                            : kept.Visible != keptVisible ? "Visible" : DescribeCommandDifference( kept, command );
                                    }
                                }
                                continue;
                            }
                            const bool keep = command.Retained;
                            if( id < m_retainedOwner.size() )
                            {
                                m_retainedOwner[id] = keep ? command.ID : 0;
                                // What it was built from (ME-399).
                                if( keep && id < m_retainedMaterial.size() )
                                {
                                    m_retainedMaterial[id] = { materialRevision, model.MeshMaterial->CastsShadows() };
                                }
                            }
                            if( !retain )
                            {
                                meshCache.Update( id, command );
                            }
                            else if( Moonlight::SameMeshCommand( kept, command ) )
                            {
                                // Nothing the renderer keeps changed (terrain, foliage and compact
                                // model parts are gathered every frame): no change to note.
                                kept.Visible = command.Visible;
                                kept.CullDeferred = false;
                            }
                            else
                            {
                                kept = command;
                                meshCache.MarkChanged( id );
                            }
                        }
                    }
                }
            } );
    if( retainedWrong > 0 )
    {
        CLog::Log( CLog::LogType::Error, "Retained mesh commands: " + std::to_string( retainedWrong.load() ) + " differ from a rebuild in frame "
            + std::to_string( renderer.GetFrameIndex() + 1 ) + ", first mesh command " + std::to_string( retainedWrongFirst.load() ) + " (" + retainedWrongField + ")" );
    }
    if( materialMissed > 0 )
    {
        CLog::Log( CLog::LogType::Error, "Retained mesh commands: " + std::to_string( materialMissed.load() ) + " materials changed without a revision bump in frame "
            + std::to_string( renderer.GetFrameIndex() + 1 ) + ", first " + materialMissedWhat + " (write through a setter or call Material::MarkChanged)" );
    }
    // Every kept command was checked or rebuilt against the counts read before the gather (ME-399).
    m_materialChanges = materialChanges;
    m_materialExternalChanges = materialExternalChanges;

    // Each camera's visible meshes as a list of mesh cache ids, so its draw loop walks those rather
    // than every command. Ascending, the order a full scan visits them: instance batches (and their
    // draw order) are made first-seen. Stamped with the frame about to render: only that frame's
    // Render uses them, so a camera this core didn't refresh falls back to the scan.
    {
        OPTICK_EVENT( "RenderCore::VisibleMeshes" );
        std::vector<Moonlight::CameraData*> listed;
        for( Moonlight::CameraData& cam : cameras.Commands )
        {
            listed.push_back( &cam );
        }
#if USING( ME_EDITOR )
        listed.push_back( &editorCamera );
#endif
        const uint64_t frame = renderer.GetFrameIndex() + 1;
        const size_t commandCount = renderer.GetMeshCache().Commands.size();
        // The meshes the GPU culls and draws (gpuCulled, read before the gather) stay out of the
        // lists; one byte per id, so eight at a time come off with a mask.
        engine.GetJobSystem().ParallelFor( "Render Prep: Visible Meshes", static_cast<uint32_t>( listed.size() ), 1, [&]( uint32_t begin, uint32_t end )
            {
                for( uint32_t c = begin; c < end; ++c )
                {
                    Moonlight::CameraData& cam = *listed[c];
                    // Flags are by command id, so the list comes out ascending and unique.
                    cam.VisibleMeshes.clear();
                    const size_t count = std::min( cam.VisibleFlags.size(), commandCount );
                    const uint8_t* flags = cam.VisibleFlags.data();
                    const size_t masked = cam.RenderGroup == 0 ? std::min( gpuCulled.size(), count ) : 0;
                    const uint8_t* mask = gpuCulled.data();
                    const auto listed = [&]( size_t InId ) { return flags[InId] && ( InId >= masked || !mask[InId] ); };
                    size_t id = 0;
                    for( ; id + 8 <= count; id += 8 )
                    {
                        uint64_t word = 0;
                        std::memcpy( &word, flags + id, sizeof( word ) );
                        if( id + 8 <= masked )
                        {
                            uint64_t gpuWord = 0;
                            std::memcpy( &gpuWord, mask + id, sizeof( gpuWord ) );
                            word &= ~gpuWord;
                        }
                        if( word == 0 )
                        {
                            continue;
                        }
                        for( size_t k = id; k < id + 8; ++k )
                        {
                            if( listed( k ) ) cam.VisibleMeshes.push_back( static_cast<uint32_t>( k ) );
                        }
                    }
                    for( ; id < count; ++id )
                    {
                        if( listed( id ) ) cam.VisibleMeshes.push_back( static_cast<uint32_t>( id ) );
                    }
                    cam.VisibleMeshesFrame = frame;
                    cam.VisibleMeshesExcludeGpu = masked > 0;
                }
            } );
    }

    {
        OPTICK_EVENT( "RenderCore::UploadVertexAnimation" );
        for( Mesh* mesh : vertexAnimations ) mesh->UploadVertexAnimation();
    }

#if USING( ME_EDITOR )
    renderer.SetDebugDrawEnabled( EnableDebugDraw );
#endif
}

void RenderCore::OnDeviceLost()
{
}


void RenderCore::UpdateOccluderFades()
{
    OPTICK_EVENT( "RenderCore::UpdateOccluderFades" );
    m_occluderTargets.clear();
    // Its own world's physics (ME-297: a core reaches per-world state through its world).
    PhysicsCore* physics = GetWorld().GetCore<PhysicsCore>();
    if( !physics || !m_playing )
    {
        return;
    }
    World& world = GetWorld();
    std::vector<std::pair<EntityHandle, OccluderFade*>> cameras;
    // OccluderFade's pool, not every entity: a scene without one pays nothing here.
    world.Each<Transform, OccluderFade>( [&]( Entity& InEntity, Transform&, OccluderFade& InFade ) {
        cameras.emplace_back( world.GetEntity( InEntity.GetId() ), &InFade );
    } );
    for( auto& [camera, fade] : cameras )
    {
        EntityHandle target;
        world.ForEachEntity( [&]( Entity& InEntity ) {
            if( !target && InEntity.GetName() == fade->Target && InEntity.HasComponent<Transform>() )
            {
                target = world.GetEntity( InEntity.GetId() );
            }
        } );
        if( !target )
        {
            continue;
        }
        const Vector3 from = camera->GetComponent<Transform>().GetWorldPosition();
        const Vector3 to = target->GetComponent<Transform>().GetWorldPosition();
        const Vector3 line = to - from;
        const float length = line.Length();
        if( length < 1e-3f )
        {
            continue;
        }
        const Vector3 direction = line * ( 1.f / length );
        // The line and four more around it, Radius out.
        Vector3 side = direction.Cross( Vector3( 0.f, 1.f, 0.f ) );
        side = side.Length() < 1e-3f ? Vector3( 1.f, 0.f, 0.f ) : side.Normalized();
        const Vector3 up = side.Cross( direction ).Normalized();
        const Vector3 offsets[5] = { Vector3(), side * fade->Radius, side * -fade->Radius, up * fade->Radius, up * -fade->Radius };
        for( const Vector3& offset : offsets )
        {
            for( const RaycastHit& hit : physics->RaycastAll( from + offset, direction, length - 0.05f ) )
            {
                if( !hit.Entity || hit.Entity == target || hit.Entity == camera )
                {
                    continue;
                }
                // The hit entity and its children: their meshes.
                std::vector<EntityHandle> pending{ hit.Entity };
                while( !pending.empty() )
                {
                    EntityHandle entity = pending.back();
                    pending.pop_back();
                    float& amount = m_occluderTargets[entity->GetId().Value()];
                    amount = std::max( amount, std::clamp( fade->Amount, 0.f, 1.f ) );
                    if( Transform* transform = entity->TryGetComponent<Transform>() )
                    {
                        for( Transform* child : transform->GetChildren() )
                        {
                            if( child && child->Parent )
                            {
                                pending.push_back( child->Parent );
                            }
                        }
                    }
                }
            }
        }
        m_occluderFadeRate = fade->FadeSeconds > 0.f ? fade->Amount / fade->FadeSeconds : 1000.f;
    }
}

void RenderCore::OnDeviceRestored()
{
}

void RenderCore::OnStart()
{
    m_playing = true;
}


void RenderCore::OnStop()
{
    m_playing = false;
    ClearTerrainDraws();
    for( Entity& entity : GetEntities() )
    {
        if( Mesh* mesh = entity.TryGetComponent<Mesh>() ) mesh->Id = std::numeric_limits<unsigned int>::max();
        if( Model* model = entity.TryGetComponent<Model>() )
            for( auto& part : model->GetRenderParts() ) part.Renderer->Id = std::numeric_limits<unsigned int>::max();
    }
    if( m_sharesRenderer )
    {
        // Another world's commands stay: only this core's go.
        auto& cache = GetEngine().GetRenderer().GetMeshCache();
        for( const auto& entry : m_meshCommands ) cache.Pop( entry.second );
        for( const auto& entry : m_compactCommands ) for( unsigned int id : entry.second.Ids ) cache.Pop( id );
    }
    m_compactCommands.clear(); m_meshCommands.clear(); m_retainedOwner.clear();
    if( !m_sharesRenderer )
    {
        GetEngine().GetRenderer().ClearMeshes();
    }
    //m_renderer->ClearDebugColliders();
}

#if USING( ME_EDITOR )

void RenderCore::OnEditorInspect()
{
    BGFXRenderer& renderer = GetEngine().GetRenderer();
    const bgfx::Caps* caps = bgfx::getCaps();
    const bgfx::Stats* stats = bgfx::getStats();
    ImGui::PushID( "RenderCore" );

    // Sub-sections of the core's inspector, laid out like a component's categories.
    auto section = []( const char* label ) {
        return ImGui::TreeNodeEx( label, ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding );
    };
    auto checkbox = []( const char* label, bool& value ) {
        HavanaUtils::Label( label );
        return ImGui::Checkbox( ( std::string( "##" ) + label ).c_str(), &value );
    };

    if( section( "Rendering" ) )
    {
        Base::OnEditorInspect();
        if( caps )
        {
            HavanaUtils::Label( "Backend" );
            ImGui::TextUnformatted( bgfx::getRendererName( caps->rendererType ) );
        }
        HavanaUtils::Label( "Scene" );
        ImGui::Text( "%zu cameras, %zu lights, %zu decals, %zu sprites", renderer.GetCameraCache().Commands.size(), renderer.GetLights().size(), renderer.GetDecals().size(), renderer.GetSprites().size() );
        if( checkbox( "Enable Debug Draw", EnableDebugDraw ) )
        {
            renderer.SetDebugDrawEnabled( EnableDebugDraw );
        }
        HavanaUtils::Label( "LOD Bias" );
        ImGui::SliderFloat( "##LODBias", &LodBias, 0.f, 4.f, "%.2f" );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Scales mesh screen size before choosing LOD: above 1 keeps detail longer; 0 draws the coarsest level" );
        }
        checkbox( "Retained Mesh Commands", renderer.RetainMeshCommands );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Static meshes keep their draw commands and shadow casters across frames; only what changed is rebuilt. Off rebuilds every mesh each frame, as before" );
        }
        checkbox( "GPU Culling", renderer.EnableGpuCulling );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Retained static opaque meshes and their shadow casters are culled per camera and shadow view in compute and drawn indirect (needs compute and draw indirect). Off culls and batches them on the CPU, as before" );
        }
        if( renderer.IsGpuCullingActive() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%u meshes, %u casters, %u dispatches", renderer.GetGpuCulledCount( false ), renderer.GetGpuCulledCount( true ), renderer.GetGpuCullDispatches() );
        }
        checkbox( "Occlusion Culling", renderer.EnableOcclusionCulling );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "With GPU culling and the depth prepass: main and editor cameras also cull the GPU-drawn meshes hidden behind others, against a depth pyramid, in two phases so nothing pops. Off culls by the frustum only" );
        }
        if( renderer.IsGpuCullingActive() && renderer.EnableOcclusionCulling )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%u pyramids", renderer.GetOcclusionPyramids() );
        }
        checkbox( "Depth Prepass", renderer.EnableDepthPrepass );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Opaque Standard surfaces draw depth-only first, so the lit pass shades each pixel once instead of once per layer. Off draws every mesh once, as before" );
        }
        checkbox( "Cutouts Test Depth Equal", renderer.CutoutDepthEqual );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "After the prepass, alpha cutouts, dither fades and foliage shade only the fragments the prepass kept (an EQUAL depth test), not every cut-out texel in front of them. Needs both passes to rasterize the same depth: on by default on Vulkan. Holes in foliage mean this backend's two passes disagree: turn it off" );
        }
        checkbox( "Froxel Fog", renderer.EnableFroxelFog );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Volumetric fog is lit into a 3D grid and integrated in compute (where compute is active) instead of ray marched per pixel: several times cheaper, but narrow beams come out softer. Off (the default) uses the march" );
        }
        checkbox( "Froxel Fog On Transparents", renderer.EnableFroxelFogForward );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "While froxel fog draws, transparent Standard surfaces (without a separate roughness map) and particles read its volume for the fog in front of them, so light shafts lie over them too. Off gives them the analytic fog, as with the march" );
        }
        checkbox( "GPU Light Clusters", renderer.EnableGpuLightClusters );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Each camera's clustered light lists are built in compute (where compute is active) instead of on the CPU: the same lists, without the per-cluster tests or the uploads on the CPU. Off builds them on the CPU" );
        }
        if( renderer.EnableGpuLightClusters )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( renderer.IsLastClusterBuildGpu() ? "on the GPU" : "on the CPU" );
        }
        checkbox( "Skip Unseen Render Textures", renderer.SkipUnseenRenderTextures );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Render texture cameras skip the frames nothing drawn lately showed their image in. Off renders every render texture on its interval" );
        }
        checkbox( "Render Texture Occlusion", renderer.RenderTextureOcclusion );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "With Skip Unseen Render Textures: screens hidden behind other geometry don't count as showing their render texture (GPU occlusion queries, answered a few frames late). Off by default; Direct3D 11/12 and OpenGL only" );
        }
        if( !renderer.IsRenderTextureOcclusionSupported() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "unsupported on this backend" );
        }
        ImGui::TreePop();
    }

    if( section( "Presentation" ) )
    {
        bool vsync = renderer.IsVSyncEnabled();
        if( checkbox( "VSync", vsync ) )
        {
            renderer.SetVSyncEnabled( vsync );
        }
        checkbox( "Composite Game UI", renderer.EnableUIComposite );
        if( ImGui::IsItemHovered() )
        {
            ImGui::SetTooltip( "Composites the HTML UI over the main camera" );
        }
#if USING( ME_RMLUI )
        if( RmlUiCore* ui = GetWorld().GetCore<RmlUiCore>() )
        {
            const char* uiLevels[] = { "Off", "2x", "4x", "8x", "16x" };
            const int uiSamples[] = { 0, 2, 4, 8, 16 };
            int uiLevel = 0;
            for( int i = 0; i < 5; ++i )
            {
                if( uiSamples[i] == ui->GetAntialiasing() )
                {
                    uiLevel = i;
                }
            }
            HavanaUtils::Label( "Game UI MSAA" );
            if( ImGui::Combo( "##GameUIMSAA", &uiLevel, uiLevels, 5 ) )
            {
                ui->SetAntialiasing( uiSamples[uiLevel] );
            }
            if( ImGui::IsItemHovered() )
            {
                ImGui::SetTooltip( "Samples for the HTML UI's render target: smooths rotated and transformed UI edges. In use: %dx", std::max( 1, ui->GetActiveAntialiasing() ) );
            }
        }
#endif
        const char* levels[] = { "Off", "2x", "4x", "8x", "16x" };
        int level = static_cast<int>( renderer.GetMSAALevel() );
        HavanaUtils::Label( "Backbuffer MSAA" );
        if( ImGui::Combo( "##BackbufferMSAA", &level, levels, 5 ) )
        {
            renderer.SetMSAALevel( static_cast<BGFXRenderer::MSAALevel>( level ) );
        }
        if( stats )
        {
            HavanaUtils::Label( "Backbuffer" );
            ImGui::Text( "%u x %u", stats->width, stats->height );
        }
        ImGui::TextWrapped( "MSAA requests samples for the backbuffer. Camera HDR targets are single-sample; use FXAA or TAA in Camera Post-processing for scene edges. The backend may reduce the requested sample count." );
        ImGui::TextDisabled( "Global rendering controls apply to this session." );
        ImGui::TreePop();
    }

    if( section( "Shadows" ) )
    {
        BGFXRenderer::ShadowSettings& shadows = renderer.Shadows;
        checkbox( "Enable Shadows", shadows.Enabled );
        if( !renderer.m_shadowsSupported )
        {
            ImGui::TextWrapped( "Shadow comparison sampling is unavailable on this backend." );
        }
        ImGui::BeginDisabled( !shadows.Enabled || !renderer.m_shadowsSupported );
        checkbox( "Show Shadow Cascades", shadows.DebugCascades );
        // Resolutions are per cascade/light/face. Check the complete atlas against the GPU limit.
        auto resolutionCombo = [&]( const char* label, uint16_t& value, int kind ) {
            HavanaUtils::Label( label );
            if( ImGui::BeginCombo( ( std::string( "##" ) + label ).c_str(), std::to_string( value ).c_str() ) )
            {
                const uint16_t sizes[] = { 128, 256, 512, 1024, 2048, 4096 };
                for( uint16_t size : sizes )
                {
                    if( ( kind == 0 && size < 512 ) || ( kind == 2 && size > 2048 ) )
                    {
                        continue;
                    }
                    const uint32_t spot = kind == 1 ? size : shadows.SpotResolution;
                    const uint32_t point = kind == 2 ? size : shadows.PointResolution;
                    const uint32_t width = kind == 0 ? size * 2 : spot * 2 + point * 4;
                    const uint32_t height = kind == 0 ? size * 2 : std::max( spot * 2, point * 4 );
                    const bool supported = !caps || ( width <= caps->limits.maxTextureSize && height <= caps->limits.maxTextureSize );
                    ImGui::BeginDisabled( !supported );
                    if( ImGui::Selectable( std::to_string( size ).c_str(), value == size ) )
                    {
                        value = size;
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndCombo();
            }
        };
        resolutionCombo( "Cascade Resolution", shadows.CascadeResolution, 0 );
        resolutionCombo( "Spot Shadow Resolution", shadows.SpotResolution, 1 );
        resolutionCombo( "Point Shadow Resolution", shadows.PointResolution, 2 );
        HavanaUtils::Label( "Sun Atlas" );
        ImGui::Text( "%u x %u", shadows.CascadeResolution * 2u, shadows.CascadeResolution * 2u );
        HavanaUtils::Label( "Local Atlas" );
        ImGui::Text( "%u x %u", shadows.SpotResolution * 2u + shadows.PointResolution * 4u,
            std::max( shadows.SpotResolution * 2u, shadows.PointResolution * 4u ) );
        ImGui::TextWrapped( "Four sun cascades, up to four shadowed spots and two shadowed points. Light components control shadow distance and bias." );
        ImGui::EndDisabled();
        ImGui::TreePop();
    }

    if( section( "Environment Lighting" ) )
    {
        checkbox( "Enable Environment Lighting", renderer.EnableEnvironmentLighting );
        ImGui::BeginDisabled( !renderer.EnableEnvironmentLighting );
        HavanaUtils::Label( "Environment Intensity" );
        ImGui::SliderFloat( "##EnvironmentIntensity", &renderer.EnvironmentIntensity, 0.f, 4.f, "%.2f" );
        ImGui::TextWrapped( "Ambient diffuse and reflections come from each camera's sky, skybox or clear color." );
        ImGui::EndDisabled();
        ImGui::TreePop();
    }

    // bgfx timestamps are ticks. CPU and GPU timers may have different frequencies.
    auto drawTime = []( int64_t ticks, int64_t frequency ) {
        if( frequency > 0 && ticks >= 0 )
        {
            ImGui::Text( "%.3f ms", static_cast<double>( ticks ) * 1000.0 / static_cast<double>( frequency ) );
        }
        else
        {
            ImGui::TextDisabled( "Unavailable" );
        }
    };
    if( section( "Performance" ) )
    {
        if( stats )
        {
            HavanaUtils::Label( "CPU Frame" );
            drawTime( stats->cpuTimeFrame, stats->cpuTimerFreq );
            HavanaUtils::Label( "Render Thread" );
            drawTime( stats->cpuTimeEnd - stats->cpuTimeBegin, stats->cpuTimerFreq );
            HavanaUtils::Label( "GPU Frame" );
            drawTime( stats->gpuTimeEnd - stats->gpuTimeBegin, stats->gpuTimerFreq );
            HavanaUtils::Label( "Draw Calls" );
            ImGui::Text( "%u", stats->numDraw );
            HavanaUtils::Label( "Triangles" );
            ImGui::Text( "%u", stats->numPrims[bgfx::Topology::TriList] );
            HavanaUtils::Label( "Compute / Blit Calls" );
            ImGui::Text( "%u / %u", stats->numCompute, stats->numBlit );
            HavanaUtils::Label( "Textures / Framebuffers" );
            ImGui::Text( "%u / %u", stats->numTextures, stats->numFrameBuffers );
            HavanaUtils::Label( "Texture Memory" );
            ImGui::Text( "%.1f MiB", stats->textureMemoryUsed / ( 1024.0 * 1024.0 ) );
            HavanaUtils::Label( "Render Target Memory" );
            ImGui::Text( "%.1f MiB", stats->rtMemoryUsed / ( 1024.0 * 1024.0 ) );
            HavanaUtils::Label( "GPU Memory" );
            if( stats->gpuMemoryUsed >= 0 )
            {
                ImGui::Text( "%.1f MiB", stats->gpuMemoryUsed / ( 1024.0 * 1024.0 ) );
            }
            else
            {
                ImGui::TextDisabled( "Unavailable" );
            }
        }
        else
        {
            ImGui::TextDisabled( "Renderer statistics are unavailable." );
        }
        ImGui::TreePop();
    }
    if( section( "View Stats" ) )
    {
        ImGui::TextWrapped( "Open the Profiler window to collect per-view GPU timings." );
        if( stats && stats->viewStats && ImGui::BeginTable( "ViewStats", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV ) )
        {
            ImGui::TableSetupColumn( "View" );
            ImGui::TableSetupColumn( "CPU ms", ImGuiTableColumnFlags_WidthFixed, ImGuiTheme::Em( 4.f ) );
            ImGui::TableSetupColumn( "GPU ms", ImGuiTableColumnFlags_WidthFixed, ImGuiTheme::Em( 4.f ) );
            ImGui::TableHeadersRow();
            for( uint16_t i = 0; i < stats->numViews; ++i )
            {
                const bgfx::ViewStats& view = stats->viewStats[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextUnformatted( view.name );
                ImGui::TableSetColumnIndex( 1 );
                drawTime( view.cpuTimeEnd - view.cpuTimeBegin, stats->cpuTimerFreq );
                ImGui::TableSetColumnIndex( 2 );
                if( FrameStats::Get().DetailedGpuTimings )
                {
                    drawTime( view.gpuTimeEnd - view.gpuTimeBegin, stats->gpuTimerFreq );
                }
                else
                {
                    ImGui::TextDisabled( "Unavailable" );
                }
            }
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    if( section( "Picking Pass" ) )
    {
        if( auto& pickingPass = renderer.m_pickingPass )
        {
            if( bgfx::isValid( pickingPass->m_pickingRT ) )
            {
                const float width = std::max( 1.f, std::min( HavanaUtils::RowWidth(), pickingPass->m_width * 4.f ) );
                const float height = width * pickingPass->m_height / std::max( 1.f, static_cast<float>( pickingPass->m_width ) );
                ImGui::Image( pickingPass->m_pickingRT, ImVec2( width, height ) );
            }
            HavanaUtils::Label( "Picking Field of View" );
            ImGui::SliderFloat( "##PickingFOV", &pickingPass->m_fov, 1.0f, 60.0f );
            checkbox( "Force Picking Draw", pickingPass->ForceDraw );
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

#endif

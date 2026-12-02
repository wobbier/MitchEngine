#include "GpuClusterBuilder.h"
#include "ClusterBuilder.h"
#include "Utils/BGFXUtils.h"
#include "CLog.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <random>

namespace
{
    // One vec4 per element: compute buffers stay vec4-only for D3D11.
    const bgfx::VertexLayout& ClusterCountLayout()
    {
        static const bgfx::VertexLayout layout = []() {
            bgfx::VertexLayout result;
            result.begin().add( bgfx::Attrib::Position, 4, bgfx::AttribType::Float ).end();
            return result;
        }();
        return layout;
    }

    constexpr const char* kCountShader = "Assets/Shaders/Clusters/ClusterCount.comp";
    constexpr const char* kOffsetsShader = "Assets/Shaders/Clusters/ClusterOffsets.comp";
    constexpr const char* kFillShader = "Assets/Shaders/Clusters/ClusterFill.comp";
    constexpr uint64_t kTargetsKeptFrames = 600;
    constexpr uint64_t kClampPoint = BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

    void DestroyTexture( bgfx::TextureHandle& InOutTexture )
    {
        if( bgfx::isValid( InOutTexture ) )
        {
            bgfx::destroy( InOutTexture );
        }
        InOutTexture = BGFX_INVALID_HANDLE;
    }
}


Moonlight::GpuClusterBuilder::GpuClusterBuilder()
{
    m_countProgram = AcquireComputeProgram( kCountShader, ShaderLoad::Async );
    m_offsetsProgram = AcquireComputeProgram( kOffsetsShader, ShaderLoad::Async );
    m_fillProgram = AcquireComputeProgram( kFillShader, ShaderLoad::Async );
    m_counts = bgfx::createDynamicVertexBuffer( ClusterBuilder::kClusterCount, ClusterCountLayout(), BGFX_BUFFER_COMPUTE_READ_WRITE );
    m_input = bgfx::createTexture2D( ClusterBuilder::kGpuInputWidth, kInputRows, false, 1, bgfx::TextureFormat::RGBA32F, kClampPoint );
    bgfx::setName( m_input, "Cluster Build Input" );
    s_clusterInput = bgfx::createUniform( "s_clusterInput", bgfx::UniformType::Sampler );
    u_clusterBuild = bgfx::createUniform( "u_clusterBuild", bgfx::UniformType::Vec4 );
}


Moonlight::GpuClusterBuilder::~GpuClusterBuilder()
{
    if( !IsGpuAlive() )
    {
        return;
    }
    for( auto& entry : m_targets )
    {
        DestroyTexture( entry.second.Grid );
        DestroyTexture( entry.second.Indices );
    }
    DestroyTexture( m_input );
    if( bgfx::isValid( m_counts ) )
    {
        bgfx::destroy( m_counts );
    }
    for( bgfx::UniformHandle uniform : { s_clusterInput, u_clusterBuild } )
    {
        if( bgfx::isValid( uniform ) )
        {
            bgfx::destroy( uniform );
        }
    }
}


bool Moonlight::GpuClusterBuilder::IsSupported()
{
    const bgfx::Caps* caps = bgfx::getCaps();
    if( !caps || !( caps->supported & BGFX_CAPS_COMPUTE ) )
    {
        return false;
    }
    const uint32_t write = BGFX_CAPS_FORMAT_TEXTURE_IMAGE_WRITE;
    return ( caps->formats[bgfx::TextureFormat::RGBA32F] & write ) && ( caps->formats[bgfx::TextureFormat::R32F] & write );
}


bool Moonlight::GpuClusterBuilder::IsReady() const
{
    const auto ready = []( const SharedPtr<ProgramRef>& InProgram ) { return InProgram && bgfx::isValid( InProgram->Handle ); };
    return ready( m_countProgram ) && ready( m_offsetsProgram ) && ready( m_fillProgram ) && bgfx::isValid( m_counts ) && bgfx::isValid( m_input );
}


const Moonlight::GpuClusterBuilder::Targets* Moonlight::GpuClusterBuilder::AcquireTargets( const void* InKey, uint64_t InFrame )
{
    Targets& targets = m_targets[InKey];
    if( !bgfx::isValid( targets.Grid ) )
    {
        // The CPU-filled pair's sizes (FrameBuffer), written by compute.
        targets.Grid = bgfx::createTexture2D( ClusterBuilder::kGridX * ClusterBuilder::kGridY, ClusterBuilder::kGridZ, false, 1, bgfx::TextureFormat::RGBA32F, kClampPoint | BGFX_TEXTURE_COMPUTE_WRITE );
        bgfx::setName( targets.Grid, "Cluster Grid (GPU)" );
        targets.Indices = bgfx::createTexture2D( ClusterBuilder::kIndexWidth, ClusterBuilder::kIndexHeight, false, 1, bgfx::TextureFormat::R32F, kClampPoint | BGFX_TEXTURE_COMPUTE_WRITE );
        bgfx::setName( targets.Indices, "Cluster Light Indices (GPU)" );
    }
    if( !bgfx::isValid( targets.Grid ) || !bgfx::isValid( targets.Indices ) )
    {
        DestroyTexture( targets.Grid );
        DestroyTexture( targets.Indices );
        m_targets.erase( InKey );
        return nullptr;
    }
    targets.LastUsedFrame = InFrame;
    return &targets;
}


void Moonlight::GpuClusterBuilder::Prune( uint64_t InFrame )
{
    for( auto it = m_targets.begin(); it != m_targets.end(); )
    {
        if( InFrame > it->second.LastUsedFrame + kTargetsKeptFrames )
        {
            DestroyTexture( it->second.Grid );
            DestroyTexture( it->second.Indices );
            it = m_targets.erase( it );
        }
        else
        {
            ++it;
        }
    }
}


bool Moonlight::GpuClusterBuilder::Dispatch( bgfx::ViewId InView, const ClusterBuilder& InBuilder, const Targets& InTargets, uint64_t InFrame )
{
    if( InFrame != m_inputFrame )
    {
        m_inputFrame = InFrame;
        m_inputRowsUsed = 0;
        m_frameBuilds = 0;
    }
    // More lights than the input holds (the renderer keeps 256 a frame, so only in theory): the CPU
    // build keeps them all.
    if( InView == UINT16_MAX || !InBuilder.HasClusterBoxes() || InBuilder.GetPreparedLights().size() > ClusterBuilder::kGpuMaxLights || !IsReady() )
    {
        return false;
    }
    const uint32_t rows = InBuilder.PackGpuInput( m_packed );
    if( m_inputRowsUsed + rows > kInputRows )
    {
        return false;
    }
    // Every update lands before the frame's first view; each build reads its own rows.
    const uint32_t firstRow = m_inputRowsUsed;
    m_inputRowsUsed += rows;
    ++m_frameBuilds;
    bgfx::updateTexture2D( m_input, 0, 0, 0, static_cast<uint16_t>( firstRow ), ClusterBuilder::kGpuInputWidth, static_cast<uint16_t>( rows ), bgfx::copy( m_packed.data(), static_cast<uint32_t>( m_packed.size() * sizeof( float ) ) ) );

    const float params[4] = { static_cast<float>( InBuilder.GetGpuLightCount() ), static_cast<float>( firstRow ), 0.f, 0.f };
    const uint32_t groups = ComputeGroupCount( ClusterBuilder::kClusterCount, kGroupSize );

    bgfx::setUniform( u_clusterBuild, params );
    bgfx::setTexture( 0, s_clusterInput, m_input, static_cast<uint32_t>( kClampPoint ) );
    bgfx::setBuffer( 1, m_counts, bgfx::Access::Write );
    bgfx::dispatch( InView, m_countProgram->Handle, groups, 1, 1 );

    bgfx::setUniform( u_clusterBuild, params );
    // The scan reads no input, but the shared header declares the sampler: bind it on every backend.
    bgfx::setTexture( 0, s_clusterInput, m_input, static_cast<uint32_t>( kClampPoint ) );
    bgfx::setBuffer( 1, m_counts, bgfx::Access::ReadWrite );
    bgfx::setImage( 2, InTargets.Grid, 0, bgfx::Access::Write, bgfx::TextureFormat::RGBA32F );
    bgfx::dispatch( InView, m_offsetsProgram->Handle, 1, 1, 1 );

    bgfx::setUniform( u_clusterBuild, params );
    bgfx::setTexture( 0, s_clusterInput, m_input, static_cast<uint32_t>( kClampPoint ) );
    bgfx::setBuffer( 1, m_counts, bgfx::Access::Read );
    bgfx::setImage( 2, InTargets.Indices, 0, bgfx::Access::Write, bgfx::TextureFormat::R32F );
    bgfx::dispatch( InView, m_fillProgram->Handle, groups, 1, 1 );
    return true;
}


Moonlight::GpuClusterVerifier::GpuClusterVerifier()
    : m_scratch( MakeUnique<ClusterBuilder>() )
{
    m_gpuGrid.resize( ClusterBuilder::kClusterCount * 4 );
    m_gpuIndices.resize( ClusterBuilder::kMaxIndices );
}


Moonlight::GpuClusterVerifier::~GpuClusterVerifier()
{
    if( m_pending )
    {
        // A read is still on its way into these buffers (the render thread, or the frames
        // bgfx::shutdown runs): leave them to it rather than free memory it may write.
        new std::vector<float>( std::move( m_gpuGrid ) );
        new std::vector<float>( std::move( m_gpuIndices ) );
    }
    if( !IsGpuAlive() )
    {
        return;
    }
    DestroyTexture( m_gridReadback );
    DestroyTexture( m_indexReadback );
}


void Moonlight::GpuClusterVerifier::Request( bgfx::ViewId InView, const GpuClusterBuilder::Targets& InTargets, const ClusterBuilder& InCpu, const std::string& InLabel )
{
    if( m_pending || InView == UINT16_MAX )
    {
        return;
    }
    if( !bgfx::isValid( m_gridReadback ) )
    {
        const uint64_t flags = BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_POINT;
        m_gridReadback = bgfx::createTexture2D( ClusterBuilder::kGridX * ClusterBuilder::kGridY, ClusterBuilder::kGridZ, false, 1, bgfx::TextureFormat::RGBA32F, flags );
        m_indexReadback = bgfx::createTexture2D( ClusterBuilder::kIndexWidth, ClusterBuilder::kIndexHeight, false, 1, bgfx::TextureFormat::R32F, flags );
    }
    bgfx::TextureRegion gridSource, gridCopy, indexSource, indexCopy;
    gridSource.init( InTargets.Grid );
    gridCopy.init( m_gridReadback );
    indexSource.init( InTargets.Indices );
    indexCopy.init( m_indexReadback );
    bgfx::blit( InView, gridCopy, gridSource );
    bgfx::blit( InView, indexCopy, indexSource );
    const uint32_t gridFrame = bgfx::read( gridCopy, m_gpuGrid.data() );
    const uint32_t indexFrame = bgfx::read( indexCopy, m_gpuIndices.data() );
    m_readyFrame = std::max( gridFrame, indexFrame );
    m_cpuGrid = InCpu.GetGrid();
    m_cpuIndices.assign( InCpu.GetIndices().begin(), InCpu.GetIndices().begin() + InCpu.GetStats().Assignments );
    m_label = InLabel;
    m_pending = true;
}


void Moonlight::GpuClusterVerifier::Poll( uint32_t InSubmittedFrame )
{
    if( !m_pending || InSubmittedFrame < m_readyFrame )
    {
        return;
    }
    m_pending = false;
    ++m_checked;
    uint32_t differing = 0;
    uint32_t firstDiffering = UINT32_MAX;
    uint32_t assignments = 0;
    uint32_t nonEmpty = 0;
    uint32_t longest = 0;
    for( uint32_t cluster = 0; cluster < ClusterBuilder::kClusterCount; ++cluster )
    {
        const float* gpu = &m_gpuGrid[cluster * 4];
        const float* cpu = &m_cpuGrid[cluster * 4];
        const uint32_t count = static_cast<uint32_t>( gpu[1] );
        assignments += count;
        nonEmpty += count > 0 ? 1u : 0u;
        longest = std::max( longest, count );
        bool same = gpu[0] == cpu[0] && gpu[1] == cpu[1];
        const uint32_t offset = static_cast<uint32_t>( cpu[0] );
        for( uint32_t i = 0; same && i < static_cast<uint32_t>( cpu[1] ); ++i )
        {
            same = offset + i < m_cpuIndices.size() && m_gpuIndices[offset + i] == m_cpuIndices[offset + i];
        }
        if( !same )
        {
            ++differing;
            firstDiffering = std::min( firstDiffering, cluster );
        }
    }
    const double perCluster = nonEmpty > 0 ? static_cast<double>( assignments ) / nonEmpty : 0.0;
    if( differing == 0 )
    {
        INFO( "Renderer", std::format( "GPU light clusters match the CPU build ({}): {} assignments, {} non-empty clusters, {:.2f} lights per non-empty cluster, longest list {}", m_label, assignments, nonEmpty, perCluster, longest ) );
        return;
    }
    ++m_failed;
    const float* gpu = &m_gpuGrid[firstDiffering * 4];
    const float* cpu = &m_cpuGrid[firstDiffering * 4];
    YIKES( std::format( "Renderer: GPU light clusters differ from the CPU build ({}): {} of {} clusters; first {} has offset {} count {} on the GPU, offset {} count {} on the CPU", m_label, differing, ClusterBuilder::kClusterCount, firstDiffering, gpu[0], gpu[1], cpu[0], cpu[1] ) );
}


std::vector<Moonlight::LightCommand> Moonlight::GpuClusterVerifier::RandomLights( uint32_t InSeed, const glm::mat4& InCameraWorld, float InFar, bool InCrowded )
{
    std::mt19937 random( InSeed );
    auto uniform = [&]( float InMin, float InMax ) { return std::uniform_real_distribution<float>( InMin, InMax )( random ); };
    auto unitVector = [&]() {
        glm::vec3 v;
        do
        {
            v = glm::vec3( uniform( -1.f, 1.f ), uniform( -1.f, 1.f ), uniform( -1.f, 1.f ) );
        } while( glm::dot( v, v ) < 1e-4f || glm::dot( v, v ) > 1.f );
        return glm::normalize( v );
    };
    const uint32_t count = InCrowded ? 240u : 48u;
    const float depth = std::min( InFar, InCrowded ? 30.f : 80.f );
    std::vector<LightCommand> lights;
    lights.reserve( count );
    for( uint32_t i = 0; i < count; ++i )
    {
        LightCommand light;
        // View space (+z or -z forward, whichever the camera uses: both halves get lights), some
        // behind the eye and past the sides so the near plane and the frustum edges are crossed.
        const float z = uniform( -0.2f, 1.f ) * depth;
        const glm::vec3 local( uniform( -1.2f, 1.2f ) * ( std::abs( z ) + 1.f ), uniform( -1.2f, 1.2f ) * ( std::abs( z ) + 1.f ), i % 2 == 0 ? z : -z );
        light.Position = Vector3( glm::vec3( InCameraWorld * glm::vec4( local, 1.f ) ) );
        light.Range = InCrowded ? uniform( 5.f, 40.f ) : uniform( 0.3f, 20.f );
        light.Direction = Vector3( unitVector() );
        const uint32_t kind = static_cast<uint32_t>( uniform( 0.f, 10.f ) );
        if( kind < 4 )
        {
            light.Type = LightType::Point;
        }
        else if( kind < 8 )
        {
            light.Type = LightType::Spot;
            const float outer = glm::radians( uniform( 1.f, 80.f ) );
            light.CosOuter = std::cos( outer );
            light.CosInner = std::cos( outer * 0.8f );
        }
        else
        {
            light.Type = kind == 8 ? LightType::Bar : ( uniform( 0.f, 1.f ) < 0.5f ? LightType::Box : LightType::Rectangle );
            light.HalfSize = Vector3( uniform( 0.05f, 2.f ), uniform( 0.02f, 1.f ), uniform( 0.02f, 1.f ) );
        }
        lights.push_back( light );
    }
    return lights;
}

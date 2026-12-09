#include <doctest/doctest.h>
#include "ShaderTestSupport.h"
#include "Lighting/ClusterBuilder.h"
#include "Lighting/GpuClusterBuilder.h"
#include "Graphics/ShaderCompiler.h"
#include "Path.h"
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <fstream>
#include <limits>
#include <sstream>

// The GPU light cluster build (ME-415) can't run here: the tests use bgfx's Noop backend, which has
// no compute. These cases run the build's algorithm on the CPU instead, line for line as
// Assets/Shaders/Clusters/ClusterBuild.sh and its three passes do it, reading nothing but the packed
// input texture (ClusterBuilder::PackGpuInput), and check its lists equal ClusterBuilder::Build's
// for random scenes. The shaders themselves are checked against the CPU build on a real GPU by
// --verify-gpu-light-clusters (GpuClusterVerifier).
namespace
{
    using Moonlight::ClusterBuilder;

    struct EmulatedGpuBuild
    {
        std::vector<float> Grid = std::vector<float>( ClusterBuilder::kClusterCount * 4, 0.f );
        std::vector<float> Indices = std::vector<float>( ClusterBuilder::kMaxIndices, 0.f );
        uint32_t Assignments = 0;
    };

    // ClusterBuild.sh's passes over the packed input.
    EmulatedGpuBuild RunGpuAlgorithm( const std::vector<float>& InInput, uint32_t InLights )
    {
        auto texel = [&]( uint32_t InTexel ) {
            const float* t = &InInput[static_cast<size_t>( InTexel ) * 4];
            return glm::vec4( t[0], t[1], t[2], t[3] );
        };
        auto clusterBox = [&]( uint32_t InCluster, glm::vec3& OutMin, glm::vec3& OutMax ) {
            const uint32_t x = InCluster % ClusterBuilder::kGridX;
            const uint32_t y = ( InCluster / ClusterBuilder::kGridX ) % ClusterBuilder::kGridY;
            const uint32_t z = InCluster / ( ClusterBuilder::kGridX * ClusterBuilder::kGridY );
            const glm::vec2 depths = glm::vec2( texel( ClusterBuilder::kGpuSliceTexel + z ) );
            glm::vec2 lo( 3.402823e38f );
            glm::vec2 hi( -3.402823e38f );
            for( uint32_t corner = 0; corner < 4; ++corner )
            {
                const glm::vec4 ray = texel( ( x + ( corner & 1 ) ) + ( y + ( corner >> 1 ) ) * ClusterBuilder::kCornersX );
                const glm::vec2 p0 = glm::vec2( ray.x, ray.y ) + glm::vec2( ray.z, ray.w ) * depths.x;
                const glm::vec2 p1 = glm::vec2( ray.x, ray.y ) + glm::vec2( ray.z, ray.w ) * depths.y;
                lo = glm::min( lo, glm::min( p0, p1 ) );
                hi = glm::max( hi, glm::max( p0, p1 ) );
            }
            OutMin = glm::vec3( lo, depths.x );
            OutMax = glm::vec3( hi, depths.y );
        };
        auto takesLight = [&]( uint32_t InLight, uint32_t InCluster, const glm::vec3& InMin, const glm::vec3& InMax ) {
            const uint32_t base = ClusterBuilder::kGpuLightTexel + InLight * ClusterBuilder::kGpuLightTexels;
            const glm::vec4 tiles = texel( base + 1 );
            const glm::vec4 slices = texel( base + 2 );
            const float x = static_cast<float>( InCluster % ClusterBuilder::kGridX );
            const float y = static_cast<float>( ( InCluster / ClusterBuilder::kGridX ) % ClusterBuilder::kGridY );
            const float z = static_cast<float>( InCluster / ( ClusterBuilder::kGridX * ClusterBuilder::kGridY ) );
            if( x < tiles.x || x > tiles.y || y < tiles.z || y > tiles.w || z < slices.x || z > slices.y )
            {
                return false;
            }
            const glm::vec4 sphere = texel( base );
            const glm::vec3 center( sphere );
            const glm::vec3 delta = center - glm::clamp( center, InMin, InMax );
            if( glm::dot( delta, delta ) > sphere.w )
            {
                return false;
            }
            if( slices.z < 0.f )
            {
                return true;
            }
            const glm::vec4 apex = texel( base + 3 );
            return ClusterBuilder::ConeTouchesBox( glm::vec3( apex ), glm::vec3( texel( base + 4 ) ), slices.z, apex.w, InMin, InMax, 1.01f, 0.01f );
        };

        EmulatedGpuBuild result;
        std::vector<uint32_t> counts( ClusterBuilder::kClusterCount, 0 );
        for( uint32_t cluster = 0; cluster < ClusterBuilder::kClusterCount; ++cluster )
        {
            glm::vec3 boxMin, boxMax;
            clusterBox( cluster, boxMin, boxMax );
            for( uint32_t i = 0; i < InLights && counts[cluster] < ClusterBuilder::kMaxLightsPerCluster; ++i )
            {
                counts[cluster] += takesLight( i, cluster, boxMin, boxMax ) ? 1u : 0u;
            }
        }
        uint32_t running = 0;
        for( uint32_t cluster = 0; cluster < ClusterBuilder::kClusterCount; ++cluster )
        {
            const uint32_t first = std::min( running, ClusterBuilder::kMaxIndices );
            const uint32_t kept = std::min( counts[cluster], ClusterBuilder::kMaxIndices - first );
            running += counts[cluster];
            result.Grid[cluster * 4 + 0] = static_cast<float>( first );
            result.Grid[cluster * 4 + 1] = static_cast<float>( kept );
            result.Assignments += kept;
            glm::vec3 boxMin, boxMax;
            clusterBox( cluster, boxMin, boxMax );
            uint32_t written = 0;
            for( uint32_t i = 0; i < InLights && written < kept; ++i )
            {
                if( takesLight( i, cluster, boxMin, boxMax ) )
                {
                    result.Indices[first + written++] = texel( ClusterBuilder::kGpuLightTexel + i * ClusterBuilder::kGpuLightTexels + 2 ).w;
                }
            }
        }
        return result;
    }


    // Builds InLights both ways and checks every cluster's offset, count and indices match.
    void CheckBuildsMatch( const std::vector<Moonlight::LightCommand>& InLights, const glm::mat4& InView, const glm::mat4& InProjection, float InNear, float InFar )
    {
        ClusterBuilder builder;
        builder.Build( InLights, Matrix4( InView ), Matrix4( InProjection ), InNear, InFar, 1920.f, 1080.f );
        REQUIRE( builder.HasClusterBoxes() );
        REQUIRE( builder.GetPreparedLights().size() <= ClusterBuilder::kGpuMaxLights );
        std::vector<float> input;
        const uint32_t rows = builder.PackGpuInput( input );
        CHECK( rows <= ClusterBuilder::kGpuMaxInputRows );
        CHECK( rows <= Moonlight::GpuClusterBuilder::kInputRows );
        const EmulatedGpuBuild gpu = RunGpuAlgorithm( input, builder.GetGpuLightCount() );

        CHECK( gpu.Assignments == builder.GetStats().Assignments );
        uint32_t differing = 0;
        for( uint32_t cluster = 0; cluster < ClusterBuilder::kClusterCount; ++cluster )
        {
            const float* cpu = &builder.GetGrid()[cluster * 4];
            bool same = gpu.Grid[cluster * 4] == cpu[0] && gpu.Grid[cluster * 4 + 1] == cpu[1];
            const uint32_t first = static_cast<uint32_t>( cpu[0] );
            for( uint32_t i = 0; same && i < static_cast<uint32_t>( cpu[1] ); ++i )
            {
                same = gpu.Indices[first + i] == builder.GetIndices()[first + i];
            }
            differing += same ? 0u : 1u;
        }
        CHECK( differing == 0 );
    }


    glm::mat4 CameraWorld( const glm::vec3& InPosition, float InYaw, float InPitch )
    {
        glm::mat4 world = glm::translate( glm::mat4( 1.f ), InPosition );
        world = glm::rotate( world, InYaw, glm::vec3( 0.f, 1.f, 0.f ) );
        return glm::rotate( world, InPitch, glm::vec3( 1.f, 0.f, 0.f ) );
    }


    // Restores ClusterBuilder::TestSpotCones however the case ends.
    struct SpotConesGuard
    {
        bool Saved = ClusterBuilder::TestSpotCones;
        ~SpotConesGuard() { ClusterBuilder::TestSpotCones = Saved; }
    };
}


TEST_CASE( "GPU light clusters: the compute build's algorithm makes the CPU build's lists (random scenes, ME-415)" )
{
    const float nearPlane = 0.1f;
    const float farPlane = 150.f;
    const glm::mat4 perspective = glm::perspectiveLH( glm::radians( 60.f ), 16.f / 9.f, nearPlane, farPlane );
    for( uint32_t seed = 0; seed < 24; ++seed )
    {
        CAPTURE( seed );
        const glm::mat4 world = CameraWorld( glm::vec3( seed * 1.7f - 20.f, 1.5f + seed * 0.3f, seed * -2.1f ), seed * 0.7f, ( seed % 5 ) * 0.15f - 0.3f );
        const glm::mat4 view = glm::inverse( world );
        glm::mat4 projection = perspective;
        if( seed % 3 == 1 )
        {
            // A temporal AA jitter of a fraction of a pixel.
            projection[2][0] += 0.37f / 1920.f * projection[2][3];
            projection[2][1] -= 0.81f / 1080.f * projection[2][3];
        }
        const bool crowded = seed % 4 == 3;
        CheckBuildsMatch( Moonlight::GpuClusterVerifier::RandomLights( seed, world, farPlane, crowded ), view, projection, nearPlane, farPlane );
    }
}


TEST_CASE( "GPU light clusters: lists match under an orthographic projection and without cone tests" )
{
    const glm::mat4 world = CameraWorld( glm::vec3( 0.f, 10.f, -30.f ), 0.3f, 0.4f );
    const glm::mat4 view = glm::inverse( world );
    const glm::mat4 ortho = glm::orthoLH( -20.f, 20.f, -11.25f, 11.25f, 0.5f, 120.f );
    CheckBuildsMatch( Moonlight::GpuClusterVerifier::RandomLights( 101, world, 120.f, false ), view, ortho, 0.5f, 120.f );

    SpotConesGuard guard;
    ClusterBuilder::TestSpotCones = false;
    const glm::mat4 perspective = glm::perspectiveLH( glm::radians( 75.f ), 21.f / 9.f, 0.05f, 300.f );
    CheckBuildsMatch( Moonlight::GpuClusterVerifier::RandomLights( 102, world, 300.f, false ), view, perspective, 0.05f, 300.f );
}


TEST_CASE( "GPU light clusters: a crowded scene reaches the per-cluster cap and the index list's end" )
{
    // Many large lights around the eye: the near clusters cap at 64 (the first lights by index) and
    // the lists run past the 131,072 indices, so both builds must cut them the same way.
    const glm::mat4 world( 1.f );
    std::vector<Moonlight::LightCommand> lights;
    for( uint32_t i = 0; i < 200; ++i )
    {
        Moonlight::LightCommand light;
        light.Type = Moonlight::LightType::Point;
        light.Position = Vector3( static_cast<float>( i % 10 ) - 5.f, static_cast<float>( ( i / 10 ) % 4 ) - 2.f, static_cast<float>( i / 40 ) * 10.f + 5.f );
        light.Range = 120.f;
        lights.push_back( light );
    }
    const glm::mat4 projection = glm::perspectiveLH( glm::radians( 60.f ), 16.f / 9.f, 0.1f, 100.f );
    ClusterBuilder builder;
    builder.Build( lights, Matrix4( world ), Matrix4( projection ), 0.1f, 100.f, 1920.f, 1080.f );
    CHECK( builder.GetStats().MaxLights == ClusterBuilder::kMaxLightsPerCluster );
    CHECK( builder.GetStats().Assignments == ClusterBuilder::kMaxIndices );
    CheckBuildsMatch( lights, world, projection, 0.1f, 100.f );
}


// The three passes (a sampler read in compute, a groupshared scan, RGBA32F and R32F image writes)
// build for every portable profile, like the other compute shaders.
TEST_CASE( "shader compiler: the GPU light cluster shaders compile for every portable profile" )
{
    if( ShaderTestSupport::SkipWithoutShaderc() )
    {
        return;
    }
    const std::filesystem::path directory = std::filesystem::path( Path( ".tmp/ClusterBuildShaderTests" ).FullPath );
    std::filesystem::remove_all( directory );
    std::filesystem::create_directories( directory );
    std::string failures;
    for( const char* name : { "ClusterCount", "ClusterOffsets", "ClusterFill" } )
    {
        const std::string source = Path( std::string( "Assets/Shaders/Clusters/" ) + name + ".comp" ).FullPath;
        REQUIRE( std::filesystem::exists( source ) );
        for( const Moonlight::ShaderCompiler::Profile& profile : Moonlight::ShaderCompiler::GetPortableProfiles() )
        {
            Moonlight::ShaderCompiler::Request request;
            request.SourcePath = source;
            request.OutputPath = ( directory / ( std::string( name ) + ".comp." + profile.Name + ".bin" ) ).string();
            request.ShaderStage = Moonlight::ShaderCompiler::Stage::Compute;
            request.TargetProfile = profile;
            const Moonlight::ShaderCompiler::Result result = Moonlight::ShaderCompiler::Compile( request );
            if( !result.Success || !std::filesystem::exists( request.OutputPath ) )
            {
                failures += std::string( name ) + " [" + profile.Name + "]\n" + result.Log + "\n";
            }
        }
    }
    CHECK_MESSAGE( failures.empty(), failures );
    std::filesystem::remove_all( directory );
}


// ClusterBuild.sh spells out the layout constants; they must stay ClusterBuilder's and
// GpuClusterBuilder's.
TEST_CASE( "GPU light clusters: the shader's layout constants match the C++ ones" )
{
    std::ifstream file( Path( "Assets/Shaders/Clusters/ClusterBuild.sh" ).FullPath );
    REQUIRE( file.good() );
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    auto has = [&]( const std::string& InDefine ) { return source.find( "#define " + InDefine + "\n" ) != std::string::npos; };
    CHECK( has( "CLUSTER_COUNT " + std::to_string( ClusterBuilder::kClusterCount ) + "u" ) );
    CHECK( has( "CLUSTER_MAX_LIGHTS " + std::to_string( ClusterBuilder::kMaxLightsPerCluster ) + "u" ) );
    CHECK( has( "CLUSTER_INDEX_WIDTH " + std::to_string( ClusterBuilder::kIndexWidth ) + "u" ) );
    CHECK( has( "CLUSTER_MAX_INDICES " + std::to_string( ClusterBuilder::kMaxIndices ) + "u" ) );
    CHECK( has( "CLUSTER_CORNERS_X " + std::to_string( ClusterBuilder::kCornersX ) + "u" ) );
    CHECK( has( "CLUSTER_INPUT_WIDTH " + std::to_string( ClusterBuilder::kGpuInputWidth ) + "u" ) );
    CHECK( has( "CLUSTER_INPUT_HEIGHT " + std::to_string( Moonlight::GpuClusterBuilder::kInputRows ) + ".0" ) );
    CHECK( has( "CLUSTER_SLICE_TEXEL " + std::to_string( ClusterBuilder::kGpuSliceTexel ) + "u" ) );
    CHECK( has( "CLUSTER_LIGHT_TEXEL " + std::to_string( ClusterBuilder::kGpuLightTexel ) + "u" ) );
    CHECK( has( "CLUSTER_LIGHT_TEXELS " + std::to_string( ClusterBuilder::kGpuLightTexels ) + "u" ) );
}

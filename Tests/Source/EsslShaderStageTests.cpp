#include <doctest/doctest.h>
#include "ShaderTestSupport.h"
#include "Graphics/ShaderCompiler.h"
#include "Path.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// Every graphics stage the engine ships (Assets/Shaders/**/*.vert and *.frag) must build for GLSL ES
// 3.00, the profile WebGL2 runs (ShaderCompiler::GetWebProfile). A stage that cannot be ES 3.00 is
// listed in EsslExclusions with the reason; the list is checked both ways, so a new failure cannot
// hide behind it and an entry that starts compiling has to be removed. Compute stages are out by
// design: ES 3.00 has no compute, and the renderer has a non-compute fallback for each of them.
namespace
{
    // Path relative to Assets/Shaders -> why it cannot be GLSL ES 3.00. Reviewed: empty, because every
    // vertex and fragment stage builds (WEB-S1 found the same, 84 of 84).
    const std::map<std::string, std::string> EsslExclusions = {};


    struct EsslStage
    {
        std::string Relative;
        std::string Source;
        Moonlight::ShaderCompiler::Stage ShaderStage = Moonlight::ShaderCompiler::Stage::Fragment;
    };


    std::vector<EsslStage> FindGraphicsStages( const std::filesystem::path& InRoot )
    {
        std::vector<EsslStage> stages;
        for( const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator( InRoot ) )
        {
            if( !entry.is_regular_file() )
            {
                continue;
            }
            const std::string extension = entry.path().extension().string();
            if( extension != ".vert" && extension != ".frag" )
            {
                continue;
            }
            EsslStage stage;
            stage.Source = entry.path().string();
            stage.Relative = std::filesystem::relative( entry.path(), InRoot ).generic_string();
            stage.ShaderStage = Moonlight::ShaderCompiler::StageFromPath( stage.Source );
            stages.push_back( stage );
        }
        std::sort( stages.begin(), stages.end(), []( const EsslStage& InA, const EsslStage& InB ) { return InA.Relative < InB.Relative; } );
        return stages;
    }
}


TEST_CASE( "shader compiler: the web profile is GLSL ES 3.00 and only graphics stages get it" )
{
    const Moonlight::ShaderCompiler::Profile web = Moonlight::ShaderCompiler::GetWebProfile();
    CHECK( web.Platform == "asm.js" );
    CHECK( web.Name == "300_es" );

    auto hasWeb = []( const std::vector<Moonlight::ShaderCompiler::Profile>& InProfiles ) {
        return std::any_of( InProfiles.begin(), InProfiles.end(), []( const Moonlight::ShaderCompiler::Profile& InProfile ) { return InProfile.Name == "300_es"; } );
    };
    CHECK( hasWeb( Moonlight::ShaderCompiler::GetPortableProfiles( Moonlight::ShaderCompiler::Stage::Vertex ) ) );
    CHECK( hasWeb( Moonlight::ShaderCompiler::GetPortableProfiles( Moonlight::ShaderCompiler::Stage::Fragment ) ) );
    CHECK_FALSE( hasWeb( Moonlight::ShaderCompiler::GetPortableProfiles( Moonlight::ShaderCompiler::Stage::Compute ) ) );
    CHECK_FALSE( hasWeb( Moonlight::ShaderCompiler::GetPortableProfiles() ) );
}


TEST_CASE( "shader compiler: every engine vertex and fragment stage compiles for GLSL ES 3.00" )
{
    if( ShaderTestSupport::SkipWithoutShaderc() )
    {
        return;
    }
    const std::filesystem::path root = std::filesystem::path( Path( "Assets/Shaders/Standard.frag" ).FullPath ).parent_path();
    REQUIRE( std::filesystem::is_directory( root ) );
    const std::filesystem::path directory = std::filesystem::path( Path( ".tmp/EsslShaderStageTests" ).FullPath );
    std::filesystem::remove_all( directory );
    std::filesystem::create_directories( directory );

    const std::vector<EsslStage> stages = FindGraphicsStages( root );
    // Guards the walk itself: the engine ships 84 graphics stages (2026-12-09).
    CHECK( stages.size() >= 80 );

    const Moonlight::ShaderCompiler::Profile web = Moonlight::ShaderCompiler::GetWebProfile();
    std::string failures;
    std::string staleExclusions;
    size_t compiled = 0;
    for( const EsslStage& stage : stages )
    {
        Moonlight::ShaderCompiler::Request request;
        request.SourcePath = stage.Source;
        std::string flatName = stage.Relative;
        std::replace( flatName.begin(), flatName.end(), '/', '_' );
        request.OutputPath = ( directory / ( flatName + "." + web.Name + ".bin" ) ).string();
        request.ShaderStage = stage.ShaderStage;
        request.TargetProfile = web;
        const Moonlight::ShaderCompiler::Result result = Moonlight::ShaderCompiler::Compile( request );
        const bool built = result.Success && std::filesystem::exists( request.OutputPath ) && std::filesystem::file_size( request.OutputPath ) > 0;
        const bool excluded = EsslExclusions.count( stage.Relative ) != 0;
        if( built )
        {
            ++compiled;
            if( excluded )
            {
                staleExclusions += stage.Relative + " compiles now: remove it from EsslExclusions\n";
            }
        }
        else if( !excluded )
        {
            failures += stage.Relative + " [" + web.Platform + " " + web.Name + "]\n" + result.Log + "\n";
        }
    }
    for( const auto& exclusion : EsslExclusions )
    {
        const bool found = std::any_of( stages.begin(), stages.end(), [&exclusion]( const EsslStage& InStage ) { return InStage.Relative == exclusion.first; } );
        if( !found )
        {
            staleExclusions += exclusion.first + " is excluded but no longer exists\n";
        }
    }
    MESSAGE( "GLSL ES 3.00: " << compiled << " of " << stages.size() << " graphics stages compiled, " << EsslExclusions.size() << " excluded" );
    CHECK_MESSAGE( failures.empty(), failures );
    CHECK_MESSAGE( staleExclusions.empty(), staleExclusions );
    if( failures.empty() )
    {
        std::filesystem::remove_all( directory );
    }
}

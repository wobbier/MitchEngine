#include <doctest/doctest.h>
#include "ShaderTestSupport.h"
#include "Engine/HardwareBudget.h"
#include "Graphics/ShaderCompiler.h"
#include "Path.h"
#include "ShaderGraph/Compiler.h"
#include "ShaderGraph/Graph.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// ME-463 (WEB-24): every engine vertex and fragment stage, built for GLSL ES 3.00 (the web
// profile), stays within the Web hardware profile's ShaderLimits: the WebGL2 minimums of 16
// samplers per stage and 256 vertex / 224 fragment uniform vectors. Skinned stages count their bone
// palette (u_bones) as built with MAX_BONES at the profile's MaxSkinBones, the define the web cook
// passes (Cook::ShaderDefines; Skinning.sh defaults to 128, 512 vectors).
namespace ShaderLimitTests
{
    using Moonlight::ShaderCompiler::Stage;

    struct RestoreLimitBudget
    {
        ~RestoreLimitBudget()
        {
            HardwareBudget::Get().ReloadProfiles();
        }
    };


    HardwareProfile::ShaderLimits WebLimits()
    {
        HardwareBudget::Get().ReloadProfiles();
        for( const HardwareProfile& profile : HardwareBudget::Get().GetProfiles() )
        {
            if( profile.Name == "Web" )
            {
                return profile.Shader;
            }
        }
        return {};
    }


    struct StageCounts
    {
        int Samplers = 0;
        int Vectors = 0;
    };


    // The stage's samplers and uniform vectors, as built (the bone palette included).
    StageCounts Count( const ShaderTestSupport::ShaderBinaryInfo& InInfo )
    {
        StageCounts counts;
        counts.Samplers = InInfo.CountSamplers();
        counts.Vectors = InInfo.CountUniformVectors();
        return counts;
    }


    // "" when the stage fits, else one line per limit it breaks.
    std::string CheckStage( const std::string& InName, Stage InStage, const StageCounts& InCounts, const HardwareProfile::ShaderLimits& InLimits )
    {
        const bool vertex = InStage == Stage::Vertex;
        const int samplerLimit = vertex ? InLimits.MaxVertexSamplers : InLimits.MaxFragmentSamplers;
        const int vectorLimit = vertex ? InLimits.MaxVertexUniformVectors : InLimits.MaxFragmentUniformVectors;
        std::string failures;
        if( samplerLimit > 0 && InCounts.Samplers > samplerLimit )
        {
            failures += InName + ": " + std::to_string( InCounts.Samplers ) + " samplers, the Web profile allows " + std::to_string( samplerLimit ) + "\n";
        }
        if( vectorLimit > 0 && InCounts.Vectors > vectorLimit )
        {
            failures += InName + ": " + std::to_string( InCounts.Vectors ) + " uniform vectors, the Web profile allows " + std::to_string( vectorLimit ) + "\n";
        }
        return failures;
    }


    struct StageResult
    {
        bool Compiled = false;
        std::string Log;
        StageCounts Counts;
    };


    StageResult CompileForWeb( const std::filesystem::path& InSource, const std::filesystem::path& InOutput, Stage InStage, const HardwareProfile::ShaderLimits& InLimits )
    {
        StageResult result;
        std::filesystem::create_directories( InOutput.parent_path() );
        Moonlight::ShaderCompiler::Request request;
        request.SourcePath = InSource.string();
        request.OutputPath = InOutput.string();
        request.ShaderStage = InStage;
        request.TargetProfile = Moonlight::ShaderCompiler::GetWebProfile();
        // The skinning palette the web cook builds with (Cook::ShaderDefines).
        request.Defines = { "MAX_BONES=" + std::to_string( InLimits.MaxSkinBones ) };
        const Moonlight::ShaderCompiler::Result compiled = Moonlight::ShaderCompiler::Compile( request );
        result.Log = compiled.Log;
        const ShaderTestSupport::ShaderBinaryInfo info = ShaderTestSupport::ReadShaderBinary( request.OutputPath );
        result.Compiled = compiled.Success && info.Valid;
        result.Counts = Count( info );
        return result;
    }


    std::filesystem::path OutputRoot( const std::string& InName )
    {
        const std::filesystem::path root = std::filesystem::path( Path( ".tmp/ShaderLimitTests" ).FullPath ) / InName;
        std::filesystem::remove_all( root );
        std::filesystem::create_directories( root );
        return root;
    }


    void WriteText( const std::filesystem::path& InPath, const std::string& InText )
    {
        std::ofstream( InPath, std::ios::binary ) << InText;
    }
}

using namespace ShaderLimitTests;

TEST_CASE( "Shader limits: every engine vertex and fragment stage fits the Web profile's samplers and uniform vectors (ME-463)" )
{
    if( ShaderTestSupport::SkipWithoutShaderc() )
    {
        return;
    }
    RestoreLimitBudget restore;
    const HardwareProfile::ShaderLimits limits = WebLimits();
    REQUIRE( limits.MaxFragmentSamplers == 16 );
    REQUIRE( limits.MaxVertexUniformVectors == 256 );
    REQUIRE( limits.MaxFragmentUniformVectors > 0 );
    REQUIRE( limits.MaxSkinBones > 0 );

    // Resolved through a stage only the engine ships, so a game's Assets/Shaders can't shadow it.
    const std::filesystem::path shaders = std::filesystem::path( Path( "Engine/Assets/Shaders/Standard.vert" ).FullPath ).parent_path();
    REQUIRE( std::filesystem::exists( shaders / "Standard.frag" ) );
    std::vector<std::filesystem::path> sources;
    for( const auto& entry : std::filesystem::recursive_directory_iterator( shaders ) )
    {
        const std::string extension = entry.path().extension().string();
        if( entry.is_regular_file() && ( extension == ".vert" || extension == ".frag" ) )
        {
            sources.push_back( entry.path() );
        }
    }
    std::sort( sources.begin(), sources.end() );
    REQUIRE( sources.size() >= 80 );

    const std::filesystem::path out = OutputRoot( "Engine" );
    std::string failures;
    std::string compileFailures;
    int maxSamplers = 0;
    int maxVertexVectors = 0;
    int maxFragmentVectors = 0;
    int standardSamplers = -1;
    int skinnedStages = 0;
    for( const std::filesystem::path& source : sources )
    {
        const std::string name = std::filesystem::relative( source, shaders ).generic_string();
        const Stage stage = Moonlight::ShaderCompiler::StageFromPath( name );
        const StageResult result = CompileForWeb( source, out / ( name + ".bin" ), stage, limits );
        if( !result.Compiled )
        {
            compileFailures += name + "\n" + result.Log + "\n";
            continue;
        }
        failures += CheckStage( name, stage, result.Counts, limits );
        maxSamplers = std::max( maxSamplers, result.Counts.Samplers );
        ( stage == Stage::Vertex ? maxVertexVectors : maxFragmentVectors ) = std::max( stage == Stage::Vertex ? maxVertexVectors : maxFragmentVectors, result.Counts.Vectors );
        standardSamplers = name == "Standard.frag" ? result.Counts.Samplers : standardSamplers;
        skinnedStages += ShaderTestSupport::ReadShaderBinary( ( out / ( name + ".bin" ) ).string() ).Find( "u_bones" ) ? 1 : 0;
    }
    MESSAGE( "Web limits: " << sources.size() << " stages, most samplers " << maxSamplers << " of " << limits.MaxFragmentSamplers
        << ", most vertex vectors " << maxVertexVectors << " of " << limits.MaxVertexUniformVectors << " (bones at " << limits.MaxSkinBones
        << "), most fragment vectors " << maxFragmentVectors << " of " << limits.MaxFragmentUniformVectors );
    CHECK_MESSAGE( compileFailures.empty(), compileFailures );
    CHECK_MESSAGE( failures.empty(), failures );
    // The table was read: the lit surface samples its textures, and the skinned stages were seen.
    CHECK( standardSamplers > 0 );
    CHECK( skinnedStages >= 3 );
}


TEST_CASE( "Shader limits: the shader graph targets' stages fit the Web profile too (ME-463)" )
{
    if( ShaderTestSupport::SkipWithoutShaderc() )
    {
        return;
    }
    RestoreLimitBudget restore;
    const HardwareProfile::ShaderLimits limits = WebLimits();
    REQUIRE( limits.MaxFragmentSamplers > 0 );

    std::string failures;
    std::string compileFailures;
    int files = 0;
    for( int target = 0; target < static_cast<int>( ShaderGraph::Target::Count ); ++target )
    {
        const ShaderGraph::Target graphTarget = static_cast<ShaderGraph::Target>( target );
        const std::string targetName = ShaderGraph::GetTargetName( graphTarget );
        const ShaderGraph::Graph graph = ShaderGraph::Graph::CreateDefault( graphTarget );
        const ShaderGraph::CompileResult result = ShaderGraph::Compile( graph, { "Assets/ShaderLimitProbe.shadergraph" } );
        const std::filesystem::path out = OutputRoot( "Graph" + targetName );
        std::string error;
        REQUIRE_MESSAGE( ShaderGraph::WriteGeneratedFiles( result, out.string(), &error ), error );
        for( const ShaderGraph::GeneratedFile& file : result.Files )
        {
            if( file.Kind != "vertex" && file.Kind != "fragment" )
            {
                continue;
            }
            const Stage stage = file.Kind == "vertex" ? Stage::Vertex : Stage::Fragment;
            const std::string name = targetName + "/" + file.Name;
            const StageResult compiled = CompileForWeb( out / file.Name, out / ( file.Name + ".bin" ), stage, limits );
            ++files;
            if( !compiled.Compiled )
            {
                compileFailures += name + "\n" + compiled.Log + "\n";
                continue;
            }
            failures += CheckStage( name, stage, compiled.Counts, limits );
        }
    }
    CHECK( files > 0 );
    CHECK_MESSAGE( compileFailures.empty(), compileFailures );
    CHECK_MESSAGE( failures.empty(), failures );
}


TEST_CASE( "Shader limits: a Lit graph sampling every texture a graph may have still fits the Web profile (ME-463)" )
{
    if( ShaderTestSupport::SkipWithoutShaderc() )
    {
        return;
    }
    RestoreLimitBudget restore;
    const HardwareProfile::ShaderLimits limits = WebLimits();
    REQUIRE( limits.MaxFragmentSamplers > 0 );

    // kMaxTextures texture properties, each sampled and summed into the base colour.
    ShaderGraph::Graph graph = ShaderGraph::Graph::CreateDefault( ShaderGraph::Target::Lit );
    uint32_t sumNode = 0;
    std::string sumPin;
    for( int i = 0; i < ShaderGraph::kMaxTextures; ++i )
    {
        const std::string id = graph.AddProperty( "Texture " + std::to_string( i ), ShaderGraph::ValueType::Texture2D ).Id;
        const uint32_t property = graph.AddNode( "Property" ).Id;
        graph.FindNode( property )->Settings["Property"] = id;
        const uint32_t sample = graph.AddNode( "SampleTexture2D" ).Id;
        graph.Connect( property, "Out", sample, "Texture" );
        if( sumNode == 0 )
        {
            sumNode = sample;
            sumPin = "RGB";
            continue;
        }
        const uint32_t add = graph.AddNode( "Add" ).Id;
        graph.Connect( sumNode, sumPin, add, "A" );
        graph.Connect( sample, "RGB", add, "B" );
        sumNode = add;
        sumPin = "Out";
    }
    graph.Connect( sumNode, sumPin, graph.FindOutputNode()->Id, "Base Color" );
    const ShaderGraph::CompileResult result = ShaderGraph::Compile( graph, { "Assets/ShaderLimitTextures.shadergraph" } );
    REQUIRE_MESSAGE( result.Success, result.FormatDiagnostics( graph ) );
    CHECK( static_cast<int>( result.Textures.size() ) == ShaderGraph::kMaxTextures );

    const std::filesystem::path out = OutputRoot( "GraphLitTextures" );
    std::string error;
    REQUIRE_MESSAGE( ShaderGraph::WriteGeneratedFiles( result, out.string(), &error ), error );
    std::string failures;
    int mostSamplers = 0;
    for( const ShaderGraph::GeneratedFile& file : result.Files )
    {
        if( file.Kind != "fragment" )
        {
            continue;
        }
        const StageResult compiled = CompileForWeb( out / file.Name, out / ( file.Name + ".bin" ), Stage::Fragment, limits );
        REQUIRE_MESSAGE( compiled.Compiled, compiled.Log );
        mostSamplers = std::max( mostSamplers, compiled.Counts.Samplers );
        failures += CheckStage( "Lit/" + file.Name, Stage::Fragment, compiled.Counts, limits );
    }
    MESSAGE( "A Lit graph with " << ShaderGraph::kMaxTextures << " textures: most samplers in a fragment stage " << mostSamplers << " of " << limits.MaxFragmentSamplers );
    CHECK_MESSAGE( failures.empty(), failures );
}


TEST_CASE( "Shader limits: a 17th sampler or a 257th vertex uniform vector fails the check (ME-463)" )
{
    if( ShaderTestSupport::SkipWithoutShaderc() )
    {
        return;
    }
    RestoreLimitBudget restore;
    const HardwareProfile::ShaderLimits limits = WebLimits();
    REQUIRE( limits.MaxFragmentSamplers == 16 );
    REQUIRE( limits.MaxVertexUniformVectors == 256 );
    const std::filesystem::path out = OutputRoot( "Probe" );

    // A fragment stage that samples one more texture than the limit, and one at the limit.
    const auto writeSamplers = [&]( const std::string& InName, int InCount ) {
        std::string source = "$input v_texcoord0\n#include <bgfx_shader.sh>\n";
        std::string sum = "vec4_splat(0.0)";
        for( int i = 0; i < InCount; ++i )
        {
            source += "SAMPLER2D(s_probe" + std::to_string( i ) + ", " + std::to_string( i ) + ");\n";
            sum += " + texture2D(s_probe" + std::to_string( i ) + ", v_texcoord0.xy)";
        }
        source += "void main()\n{\n    gl_FragColor = " + sum + ";\n}\n";
        WriteText( out / ( InName + ".frag" ), source );
        WriteText( out / ( InName + ".var" ), "vec2 v_texcoord0 : TEXCOORD0 = vec2(0.0, 0.0);\n" );
    };
    writeSamplers( "Samplers16", 16 );
    writeSamplers( "Samplers17", 17 );
    const StageResult at = CompileForWeb( out / "Samplers16.frag", out / "Samplers16.frag.bin", Stage::Fragment, limits );
    const StageResult over = CompileForWeb( out / "Samplers17.frag", out / "Samplers17.frag.bin", Stage::Fragment, limits );
    REQUIRE_MESSAGE( at.Compiled, at.Log );
    REQUIRE_MESSAGE( over.Compiled, over.Log );
    CHECK( at.Counts.Samplers == 16 );
    CHECK( over.Counts.Samplers == 17 );
    CHECK( CheckStage( "Samplers16.frag", Stage::Fragment, at.Counts, limits ).empty() );
    CHECK_FALSE( CheckStage( "Samplers17.frag", Stage::Fragment, over.Counts, limits ).empty() );

    // A vertex stage whose uniforms take 64 and 65 mat4s (256 and 260 vectors).
    const auto writeMatrices = [&]( const std::string& InName, int InCount ) {
        WriteText( out / ( InName + ".vert" ), "$input a_position\n#include <bgfx_shader.sh>\nuniform mat4 u_probe[" + std::to_string( InCount )
            + "];\nvoid main()\n{\n    gl_Position = mul(u_probe[int(a_position.x)], vec4(a_position, 1.0));\n}\n" );
        WriteText( out / ( InName + ".var" ), "vec3 a_position : POSITION;\n" );
    };
    writeMatrices( "Matrices64", 64 );
    writeMatrices( "Matrices65", 65 );
    const StageResult fits = CompileForWeb( out / "Matrices64.vert", out / "Matrices64.vert.bin", Stage::Vertex, limits );
    const StageResult spills = CompileForWeb( out / "Matrices65.vert", out / "Matrices65.vert.bin", Stage::Vertex, limits );
    REQUIRE_MESSAGE( fits.Compiled, fits.Log );
    REQUIRE_MESSAGE( spills.Compiled, spills.Log );
    CHECK( fits.Counts.Vectors == 256 );
    CHECK( spills.Counts.Vectors == 260 );
    CHECK( CheckStage( "Matrices64.vert", Stage::Vertex, fits.Counts, limits ).empty() );
    CHECK_FALSE( CheckStage( "Matrices65.vert", Stage::Vertex, spills.Counts, limits ).empty() );
}

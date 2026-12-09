#include "PCH.h"
#include <doctest/doctest.h>
#include "Utils/PlatformUtils.h"
#include "Graphics/ShaderCompiler.h"
#include <string>

// WEB-16: PlatformUtils starts child processes only with ME_PROCESSES; the Lean flavor starts none.
#if USING( ME_PROCESSES ) && ( USING( ME_PLATFORM_LINUX ) || USING( ME_PLATFORM_MACOS ) )
TEST_CASE( "PlatformUtils: RunCommand runs a shell command and returns its exit code and output" )
{
    std::string output;
    CHECK( PlatformUtils::RunCommand( "echo hello; exit 3", output ) == 3 );
    CHECK( output == "hello\n" );
}
#elif !USING( ME_PROCESSES )
TEST_CASE( "PlatformUtils: a build without processes runs no command" )
{
    std::string output = "stale";
    CHECK( PlatformUtils::RunCommand( "echo hello", output ) == -1 );
    CHECK( output.empty() );
}


TEST_CASE( "Shader compiler: a build without processes refuses to compile and says why" )
{
    CHECK_FALSE( Moonlight::ShaderCompiler::IsAvailable() );
    Moonlight::ShaderCompiler::Request request;
    request.SourcePath = "Missing.frag";
    const Moonlight::ShaderCompiler::Result result = Moonlight::ShaderCompiler::Compile( request );
    CHECK_FALSE( result.Success );
    CHECK( result.Log.find( "ME_PROCESSES" ) != std::string::npos );
}
#endif

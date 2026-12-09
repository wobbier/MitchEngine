#include <doctest/doctest.h>
#include "Tools/Cook/Cooker.h"
#include "Engine/HardwareBudget.h"

#include <string>
#include <vector>

// WEB-25: the web platform cooks GLSL ES 3.00 shader binaries (.essl.bin, what bgfx's GLES backend
// loads) and ships no compute stage, since WebGL2 has no compute.
TEST_CASE( "cook web: the platform parses and names itself" )
{
    Cook::Platform parsed = Cook::Platform::Linux;
    CHECK( Cook::ParsePlatform( "web", parsed ) );
    CHECK( parsed == Cook::Platform::Web );
    CHECK( Cook::PlatformName( Cook::Platform::Web ) == "web" );
}


TEST_CASE( "cook web: graphics stages ship as GLSL ES 3.00 binaries" )
{
    const Cook::ShaderProfile profile = Cook::GetShaderProfile( Cook::Platform::Web );
    CHECK( profile.CompilerPlatform == "asm.js" );
    CHECK( profile.Profile == "300_es" );
    CHECK( profile.Binary == "essl" );
    CHECK( Cook::ShippedFiles( "Assets/Shaders/Standard.vert", Cook::Platform::Web ) == std::vector<std::string>{ "Assets/Shaders/Standard.vert.essl.bin" } );
    CHECK( Cook::ShippedFiles( "Assets/Shaders/Post/Tonemap.frag", Cook::Platform::Web ) == std::vector<std::string>{ "Assets/Shaders/Post/Tonemap.frag.essl.bin" } );
    // A recorded read of the binary stands for its stage, as on the other platforms.
    CHECK( Cook::OwningAsset( "Assets/Shaders/Post/Tonemap.frag.essl.bin" ) == "Assets/Shaders/Post/Tonemap.frag" );
}


TEST_CASE( "cook web: compute stages don't ship" )
{
    CHECK_FALSE( Cook::ShipsShaderStage( "Assets/Shaders/Particles/ParticleSim.comp", Cook::Platform::Web ) );
    CHECK( Cook::ShippedFiles( "Assets/Shaders/Particles/ParticleSim.comp", Cook::Platform::Web ).empty() );
    CHECK( Cook::ShipsShaderStage( "Assets/Shaders/Standard.frag", Cook::Platform::Web ) );
    // The desktop platforms keep their compute binaries.
    for( Cook::Platform platform : { Cook::Platform::Linux, Cook::Platform::Windows, Cook::Platform::MacOS } )
    {
        CHECK( Cook::ShipsShaderStage( "Assets/Shaders/Particles/ParticleSim.comp", platform ) );
        CHECK( Cook::ShippedFiles( "Assets/Shaders/Particles/ParticleSim.comp", platform ).size() == 1 );
    }
}


TEST_CASE( "cook web: shader stages build with the Web profile's skinning palette" )
{
    HardwareBudget::Get().ReloadProfiles();
    int bones = 0;
    for( const HardwareProfile& profile : HardwareBudget::Get().GetProfiles() )
    {
        bones = profile.Name == "Web" ? profile.Shader.MaxSkinBones : bones;
    }
    REQUIRE( bones > 0 );
    CHECK( Cook::ShaderDefines( Cook::Platform::Web ) == std::vector<std::string>{ "MAX_BONES=" + std::to_string( bones ) } );
    // The desktop platforms keep Skinning.sh's own palette (128).
    CHECK( Cook::ShaderDefines( Cook::Platform::Linux ).empty() );
    CHECK( Cook::ShaderDefines( Cook::Platform::Windows ).empty() );
}

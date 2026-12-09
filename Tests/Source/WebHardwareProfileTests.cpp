#include <doctest/doctest.h>
#include "Engine/HardwareBudget.h"
#include "JSON.h"

// ME-460 (WEB-21): the engine's "Web" hardware profile, a WebGL2 browser tab.
namespace WebHardwareProfileTests
{
    struct RestoreWebBudget
    {
        ~RestoreWebBudget()
        {
            HardwareBudget& budget = HardwareBudget::Get();
            budget.SetQualityPreset( "" );
            budget.SetEnforced( false );
            budget.SetActiveProfile( "" );
            budget.ReloadProfiles();
        }
    };


    const HardwareProfile* FindProfile( const std::string& InName )
    {
        for( const HardwareProfile& profile : HardwareBudget::Get().GetProfiles() )
        {
            if( profile.Name == InName )
            {
                return &profile;
            }
        }
        return nullptr;
    }
}

using namespace WebHardwareProfileTests;

TEST_CASE( "Web profile: the engine ships it, extending the Xbox 360, with compute off and the WebGL2 minimums" )
{
    RestoreWebBudget restore;
    HardwareBudget& budget = HardwareBudget::Get();
    budget.ReloadProfiles();

    const HardwareProfile* web = FindProfile( "Web" );
    const HardwareProfile* x360 = FindProfile( "Xbox 360" );
    REQUIRE( web != nullptr );
    REQUIRE( x360 != nullptr );

    // Started from the Xbox 360 ("Extends"): what it doesn't set comes from there.
    CHECK( web->Width == x360->Width );
    CHECK( web->Height == x360->Height );
    CHECK( web->MaxDrawCalls == x360->MaxDrawCalls );
    CHECK( web->MaxTriangles == x360->MaxTriangles );
    CHECK( web->MeshMiB == x360->MeshMiB );
    CHECK( web->Caps.AmbientOcclusion == x360->Caps.AmbientOcclusion );
    // Its own: a 32-bit WebAssembly heap apart from the GPU's memory.
    CHECK_FALSE( web->UnifiedMemory );
    CHECK( web->RamMiB == 2048 );
    CHECK( web->TargetFps == doctest::Approx( 60.f ) );

    // WebGL2 has no compute; ES 3.0 guarantees 2048 texels a side.
    CHECK_FALSE( web->Caps.Compute );
    CHECK( web->Caps.MaxTextureSize == 2048 );
    CHECK_FALSE( web->Caps.VolumetricFog );
    CHECK( web->Caps.MaxVolumetricSteps == 16 );
    CHECK( web->Caps.MaxVolumetricLightSamples == 4 );
    CHECK( web->Caps.MaxFroxelRows == 60 );
    CHECK_FALSE( web->Caps.TemporalAA );
    CHECK( web->Caps.Instancing );

    // The OpenGL ES 3.0 minimums WebGL 2.0 guarantees (ES 3.0.6 spec, table 6.33ff).
    CHECK( web->Shader.MaxFragmentSamplers == 16 );
    CHECK( web->Shader.MaxVertexSamplers == 16 );
    CHECK( web->Shader.MaxVertexUniformVectors == 256 );
    CHECK( web->Shader.MaxFragmentUniformVectors == 224 );
    CHECK( web->Shader.MaxColorAttachments == 4 );
    // The bone palette fits the vertex uniforms with room for a stage's other uniforms.
    REQUIRE( web->Shader.MaxSkinBones > 0 );
    CHECK( web->Shader.MaxSkinBones * 4 < web->Shader.MaxVertexUniformVectors );

    // The other built-in profiles set no shader limits.
    CHECK( x360->Shader.MaxFragmentSamplers == 0 );
    CHECK( x360->Shader.MaxVertexUniformVectors == 0 );
}


TEST_CASE( "Web profile: enforced, the renderer's caps turn compute off" )
{
    RestoreWebBudget restore;
    HardwareBudget& budget = HardwareBudget::Get();
    budget.ReloadProfiles();
    budget.SetActiveProfile( "Web" );
    REQUIRE( budget.GetActiveProfile() != nullptr );

    // Not enforced: nothing is capped.
    CHECK( budget.GetEffectiveCaps().Compute );
    CHECK( budget.GetEffectiveCaps().MaxTextureSize == 0 );

    budget.SetEnforced( true );
    const HardwareProfile::FeatureCaps caps = budget.GetEffectiveCaps();
    CHECK_FALSE( caps.Compute );
    CHECK_FALSE( caps.VolumetricFog );
    CHECK( caps.MaxTextureSize == 2048 );
    CHECK( caps.MaxShadowResolution == 1024 );
}


TEST_CASE( "Web profile: ShaderLimits read like the other keys, and a profile extending Web keeps them" )
{
    RestoreWebBudget restore;
    HardwareBudget& budget = HardwareBudget::Get();
    budget.ReloadProfiles();
    REQUIRE( budget.AddProfiles( json::parse( R"({ "Profiles": [
        { "Name": "Web Probe Phone", "Extends": "Web", "ShaderLimits": { "MaxSkinBones": 32 } },
        { "Name": "Web Probe Bad", "ShaderLimits": { "MaxFragmentSamplers": -4, "MaxColorAttachments": "eight" } } ] })" ), "test" ) );

    const HardwareProfile* phone = FindProfile( "Web Probe Phone" );
    REQUIRE( phone != nullptr );
    CHECK( phone->Shader.MaxSkinBones == 32 );
    CHECK( phone->Shader.MaxFragmentSamplers == 16 );
    CHECK( phone->Shader.MaxVertexUniformVectors == 256 );
    CHECK_FALSE( phone->Caps.Compute );

    // Negative numbers clamp to 0 (no limit) and other types are ignored.
    const HardwareProfile* bad = FindProfile( "Web Probe Bad" );
    REQUIRE( bad != nullptr );
    CHECK( bad->Shader.MaxFragmentSamplers == 0 );
    CHECK( bad->Shader.MaxColorAttachments == 0 );
}

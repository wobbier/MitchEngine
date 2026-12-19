#include <doctest/doctest.h>
#include "Engine/HardwareBudget.h"
#include "JSON.h"
#include "RenderPasses/PostProcess.h"

namespace FogCapTests
{
    // Leaves the shared budget the way a fresh run finds it.
    struct RestoreFogBudget
    {
        ~RestoreFogBudget()
        {
            HardwareBudget& budget = HardwareBudget::Get();
            budget.SetQualityPreset( "" );
            budget.SetEnforced( false );
            budget.SetActiveProfile( "" );
            budget.ReloadProfiles();
        }
    };
}

using namespace FogCapTests;

TEST_CASE( "Fog caps: the light-sample cap lowers a camera's samples and never changes its path (ME-372)" )
{
    using Moonlight::PostProcess;
    // No cap: what the camera asks for.
    CHECK( PostProcess::CapVolumetricLightSamples( 8, 0 ) == 8 );
    CHECK( PostProcess::CapVolumetricLightSamples( 32, 0 ) == 32 );
    // A cap lowers the samples, and leaves fewer alone.
    CHECK( PostProcess::CapVolumetricLightSamples( 8, 4 ) == 4 );
    CHECK( PostProcess::CapVolumetricLightSamples( 3, 4 ) == 3 );
    CHECK( PostProcess::CapVolumetricLightSamples( 8, 8 ) == 8 );
    // 0 is the per-step path: a cap never switches a camera to the per-light one.
    CHECK( PostProcess::CapVolumetricLightSamples( 0, 4 ) == 0 );
    CHECK( PostProcess::CapVolumetricLightSamples( 8, -1 ) == 8 );
}


TEST_CASE( "Fog caps: the froxel row cap lowers the grid's rows down to its 16-row floor (ME-396)" )
{
    using Moonlight::PostProcess;
    CHECK( PostProcess::CapFroxelRows( PostProcess::kFroxelGridRows, 0 ) == PostProcess::kFroxelGridRows );
    CHECK( PostProcess::CapFroxelRows( 90, 60 ) == 60 );
    CHECK( PostProcess::CapFroxelRows( 48, 60 ) == 48 );
    CHECK( PostProcess::CapFroxelRows( 90, 4 ) == PostProcess::kFroxelMinRows );
    CHECK( PostProcess::CapFroxelRows( 90, -3 ) == 90 );
}


TEST_CASE( "Fog caps: profiles and quality presets carry MaxVolumetricLightSamples and MaxFroxelRows to the effective caps" )
{
    RestoreFogBudget restore;
    HardwareBudget& budget = HardwareBudget::Get();
    budget.ReloadProfiles();

    // The engine's own data: the Steam Deck and Medium set both, Ultra neither.
    const HardwareProfile* deck = nullptr;
    for( const HardwareProfile& profile : budget.GetProfiles() )
    {
        deck = profile.Name == "Steam Deck" ? &profile : deck;
    }
    REQUIRE( deck != nullptr );
    CHECK( deck->Caps.MaxVolumetricLightSamples == 4 );
    CHECK( deck->Caps.MaxFroxelRows == 60 );
    REQUIRE( budget.FindQualityPreset( "Medium" ) != nullptr );
    CHECK( budget.FindQualityPreset( "Medium" )->Caps.MaxVolumetricLightSamples == 4 );
    CHECK( budget.FindQualityPreset( "Medium" )->Caps.MaxFroxelRows == 60 );
    REQUIRE( budget.FindQualityPreset( "Ultra" ) != nullptr );
    CHECK( budget.FindQualityPreset( "Ultra" )->Caps.MaxVolumetricLightSamples == 0 );
    CHECK( budget.FindQualityPreset( "Ultra" )->Caps.MaxFroxelRows == 0 );

    REQUIRE( budget.AddProfiles( json::parse( R"({
        "Profiles": [ { "Name": "Fog Probe Target", "Caps": { "MaxVolumetricLightSamples": 6, "MaxFroxelRows": 72 } } ],
        "QualityPresets": [ { "Name": "Fog Probe Preset", "Caps": { "MaxVolumetricLightSamples": 2, "MaxFroxelRows": 80 } } ] })" ), "test" ) );

    // Nothing picked: no caps, so a camera keeps its samples and the grid its rows.
    CHECK( budget.GetEffectiveCaps().MaxVolumetricLightSamples == 0 );
    CHECK( budget.GetEffectiveCaps().MaxFroxelRows == 0 );
    CHECK( Moonlight::PostProcess::CapVolumetricLightSamples( 8, budget.GetEffectiveCaps().MaxVolumetricLightSamples ) == 8 );
    CHECK( Moonlight::PostProcess::CapFroxelRows( 90, budget.GetEffectiveCaps().MaxFroxelRows ) == 90 );

    // An enforced profile alone.
    budget.SetActiveProfile( "Fog Probe Target" );
    budget.SetEnforced( true );
    CHECK( budget.GetEffectiveCaps().MaxVolumetricLightSamples == 6 );
    CHECK( budget.GetEffectiveCaps().MaxFroxelRows == 72 );
    CHECK( Moonlight::PostProcess::CapVolumetricLightSamples( 8, budget.GetEffectiveCaps().MaxVolumetricLightSamples ) == 6 );
    CHECK( Moonlight::PostProcess::CapFroxelRows( 90, budget.GetEffectiveCaps().MaxFroxelRows ) == 72 );

    // With a preset too, each takes the stricter side.
    CHECK( budget.SetQualityPreset( "Fog Probe Preset" ) );
    CHECK( budget.GetEffectiveCaps().MaxVolumetricLightSamples == 2 );
    CHECK( budget.GetEffectiveCaps().MaxFroxelRows == 72 );

    // Not enforced: only the preset's caps.
    budget.SetEnforced( false );
    CHECK( budget.GetEffectiveCaps().MaxVolumetricLightSamples == 2 );
    CHECK( budget.GetEffectiveCaps().MaxFroxelRows == 80 );
}


TEST_CASE( "Sky cloud quality cap: profiles and quality presets carry MaxCloudQuality to the effective caps" )
{
    RestoreFogBudget restore;
    HardwareBudget& budget = HardwareBudget::Get();
    budget.ReloadProfiles();

    // The engine's own data: half the standard on the Steam Deck and Low, the standard on
    // Medium, twice it on High, and whatever a sky asks for on Ultra.
    const HardwareProfile* deck = nullptr;
    for( const HardwareProfile& profile : budget.GetProfiles() )
    {
        deck = profile.Name == "Steam Deck" ? &profile : deck;
    }
    REQUIRE( deck != nullptr );
    CHECK( deck->Caps.MaxCloudQuality == doctest::Approx( 0.5f ) );
    REQUIRE( budget.FindQualityPreset( "Low" ) != nullptr );
    CHECK( budget.FindQualityPreset( "Low" )->Caps.MaxCloudQuality == doctest::Approx( 0.5f ) );
    REQUIRE( budget.FindQualityPreset( "Medium" ) != nullptr );
    CHECK( budget.FindQualityPreset( "Medium" )->Caps.MaxCloudQuality == doctest::Approx( 1.f ) );
    REQUIRE( budget.FindQualityPreset( "High" ) != nullptr );
    CHECK( budget.FindQualityPreset( "High" )->Caps.MaxCloudQuality == doctest::Approx( 2.f ) );
    REQUIRE( budget.FindQualityPreset( "Ultra" ) != nullptr );
    CHECK( budget.FindQualityPreset( "Ultra" )->Caps.MaxCloudQuality == 0.f );

    REQUIRE( budget.AddProfiles( json::parse( R"({
        "Profiles": [ { "Name": "Cloud Probe Target", "Caps": { "MaxCloudQuality": 1.5 } } ],
        "QualityPresets": [ { "Name": "Cloud Probe Preset", "Caps": { "MaxCloudQuality": 3 } }, { "Name": "Cloud Probe Open" } ] })" ), "test" ) );

    // Nothing picked: no cap.
    CHECK( budget.GetEffectiveCaps().MaxCloudQuality == 0.f );
    // An enforced profile alone, then with a looser preset (the stricter wins), then with one
    // that has no cap of its own.
    budget.SetActiveProfile( "Cloud Probe Target" );
    budget.SetEnforced( true );
    CHECK( budget.GetEffectiveCaps().MaxCloudQuality == doctest::Approx( 1.5f ) );
    CHECK( budget.SetQualityPreset( "Cloud Probe Preset" ) );
    CHECK( budget.GetEffectiveCaps().MaxCloudQuality == doctest::Approx( 1.5f ) );
    CHECK( budget.SetQualityPreset( "Cloud Probe Open" ) );
    CHECK( budget.GetEffectiveCaps().MaxCloudQuality == doctest::Approx( 1.5f ) );
    // Not enforced: only the preset's.
    budget.SetEnforced( false );
    CHECK( budget.GetEffectiveCaps().MaxCloudQuality == 0.f );
    CHECK( budget.SetQualityPreset( "Cloud Probe Preset" ) );
    CHECK( budget.GetEffectiveCaps().MaxCloudQuality == doctest::Approx( 3.f ) );
}

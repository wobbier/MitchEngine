#include <doctest/doctest.h>
#include "Components/Lighting/Light.h"
#include "Components/Transform.h"
#include "Engine/World.h"
#include "Lighting/DirectionalLighting.h"
#include "Graphics/DynamicSky.h"
#include "Device/FrameBuffer.h"
#include <cmath>
#include <limits>

TEST_CASE( "Directional lights: each camera resolves sky direction, radiance and authored shadows independently" )
{
    Moonlight::SkyDirectionalLights sky;
    sky.Sun = { Vector3( 0.6f, 0.8f, 0.f ), Vector3( 3.f, 2.f, 1.f ) };
    sky.Moon = { Vector3( -0.8f, 0.6f, 0.f ), Vector3( 0.02f, 0.03f, 0.04f ) };
    Moonlight::LightCommand authored;
    authored.Type = Moonlight::LightType::Directional;
    authored.Direction = Vector3( 0.f, 0.f, 1.f );
    authored.Color = Vector3( 0.5f, 0.75f, 1.f );
    authored.CastShadows = true;
    authored.ShadowDistance = 213.f;
    authored.ShadowBias = 0.25f;
    authored.ShadowNormalBias = 1.25f;
    std::vector<Moonlight::LightCommand> lights { authored };
    auto day = Moonlight::ResolveDirectionalLighting( lights, &sky );
    CHECK( day.Count == 2 );
    CHECK( ( day.Lights[0].Direction == sky.Sun.Direction * -1.f ) );
    CHECK( ( day.Lights[0].Color == Vector3( 1.5f, 1.5f, 1.f ) ) );
    CHECK( day.Lights[0].SkySun );
    CHECK( day.Lights[0].CastShadows );
    CHECK( day.Lights[0].ShadowDistance == 213.f );
    CHECK( day.Lights[0].ShadowBias == 0.25f );
    CHECK( day.Lights[0].ShadowNormalBias == 1.25f );
    CHECK( ( day.Lights[1].Direction == sky.Moon.Direction * -1.f ) );
    CHECK( day.Lights[1].Color.x == doctest::Approx( 0.01f ) );
    CHECK( day.Lights[1].Color.y == doctest::Approx( 0.0225f ) );
    CHECK( day.Lights[1].Color.z == doctest::Approx( 0.04f ) );

    sky.Sun.Color = Vector3();
    auto night = Moonlight::ResolveDirectionalLighting( lights, &sky );
    CHECK( ( night.Lights[0].Direction == sky.Moon.Direction * -1.f ) );
    CHECK( night.Lights[0].CastShadows );
    CHECK_FALSE( night.Lights[0].SkySun );
    auto solid = Moonlight::ResolveDirectionalLighting( lights, nullptr );
    CHECK( ( solid.Lights[0].Direction == authored.Direction ) );
    CHECK( ( solid.Lights[0].Color == authored.Color ) );
    CHECK( ( lights[0].Direction == authored.Direction ) );
    CHECK( ( lights[0].Color == authored.Color ) );
    CHECK_FALSE( solid.Lights[0].SkySun );
}

TEST_CASE( "Directional lights: every source follows the procedural sky and shares the CSM path" )
{
    Moonlight::SkyDirectionalLights sky;
    sky.Sun = { Vector3( 1.f, 0.f, 0.f ), Vector3( 3.f, 3.f, 3.f ) };
    sky.Moon = { Vector3( 0.f, 1.f, 0.f ), Vector3( 0.1f, 0.1f, 0.1f ) };
    std::vector<Moonlight::LightCommand> lights( 3 );
    for( auto& light : lights ) light.Type = Moonlight::LightType::Directional;
    lights[1].CastShadows = true;
    lights[1].Source = Moonlight::DirectionalSource::Moon;
    lights[2].Source = Moonlight::DirectionalSource::Sun;
    auto resolved = Moonlight::ResolveDirectionalLighting( lights, &sky );
    CHECK( resolved.Count == 3 );
    CHECK( ( resolved.Lights[0].Direction == sky.Moon.Direction * -1.f ) );
    CHECK( ( resolved.Lights[1].Direction == sky.Sun.Direction * -1.f ) );
    CHECK( resolved.Lights[2].SkySun );
    lights[1].Source = Moonlight::DirectionalSource::Transform;
    resolved = Moonlight::ResolveDirectionalLighting( lights, &sky );
    REQUIRE( resolved.Count == 4 );
    CHECK( ( resolved.Lights[0].Direction == sky.Sun.Direction * -1.f ) );
    CHECK( resolved.Lights[0].CastShadows );
    CHECK( ( resolved.Lights[1].Direction == sky.Sun.Direction * -1.f ) );
    CHECK( ( resolved.Lights[3].Direction == sky.Moon.Direction * -1.f ) );
    // The same sources retain authored lighting for a camera without a procedural sky.
    auto manual = Moonlight::ResolveDirectionalLighting( lights, nullptr );
    REQUIRE( manual.Count == 3 );
    CHECK( ( manual.Lights[0].Direction == lights[1].Direction ) );
    CHECK( ( manual.Lights[0].Color == lights[1].Color ) );

    auto fallback = Moonlight::ResolveDirectionalLighting( {}, &sky );
    CHECK( fallback.Count == 2 );
    CHECK( fallback.Lights[0].CastShadows );
    CHECK( fallback.Lights[0].SkySun );
    sky.SunVisibility = 0.f;
    resolved = Moonlight::ResolveDirectionalLighting( {}, &sky );
    CHECK( resolved.Lights[1].SkySun ); // sunlit receivers outside the camera's umbra still need sunlight
    CHECK( ( resolved.Lights[1].Direction == sky.Sun.Direction * -1.f ) );
    CHECK( Moonlight::ResolveDirectionalLighting( {}, nullptr ).Count == 0 );
}

TEST_CASE( "Directional lights: sunset keeps solar shafts as moonlight becomes brighter" )
{
    Moonlight::SkyDirectionalLights sky;
    sky.Sun.Direction = Vector3( 1.f, 0.01f, 0.f ).Normalized();
    sky.Moon.Direction = Vector3( -1.f, 0.5f, 0.f ).Normalized();
    sky.Moon.Color = Vector3( 0.1f );
    Moonlight::LightCommand authored;
    authored.Type = Moonlight::LightType::Directional;
    authored.CastShadows = true;
    for( float sunlight : { 0.11f, 0.1f, 0.09f, 0.01f } )
    {
        sky.Sun.Color = Vector3( sunlight );
        auto dusk = Moonlight::ResolveDirectionalLighting( { authored }, &sky );
        REQUIRE( dusk.Count == 2 );
        CHECK( dusk.Lights[0].SkySun );
        CHECK( ( dusk.Lights[0].Direction == sky.Sun.Direction * -1.f ) );
        CHECK( dusk.Lights[0].Color.x == doctest::Approx( sunlight ) );
        CHECK( dusk.Lights[1].Color.x == doctest::Approx( 0.1f ) );
    }
    sky.Sun.Color = Vector3();
    auto night = Moonlight::ResolveDirectionalLighting( { authored }, &sky );
    CHECK_FALSE( night.Lights[0].SkySun );
    CHECK( ( night.Lights[0].Direction == sky.Moon.Direction * -1.f ) );
    // The full uniform budget must still leave a slot for moonlight.
    std::vector<Moonlight::LightCommand> full( 4, authored );
    CHECK( Moonlight::ResolveDirectionalLighting( full, &sky ).Count == 4 );
    // An explicitly authored moon already supplies lunar light; do not add another copy.
    sky.Sun.Color = Vector3( 1.f );
    Moonlight::LightCommand explicitMoon = authored;
    explicitMoon.Source = Moonlight::DirectionalSource::Moon;
    explicitMoon.Color = Vector3( 0.5f );
    auto explicitNight = Moonlight::ResolveDirectionalLighting( { authored, explicitMoon }, &sky );
    REQUIRE( explicitNight.Count == 2 );
    CHECK( explicitNight.Lights[1].Color.x == doctest::Approx( 0.05f ) );
}

TEST_CASE( "Directional lights: automatic moonlight survives a full budget and arbitrary entity rotations" )
{
    Moonlight::SkyDirectionalLights sky;
    sky.Sun = { Vector3( 0.6f, 0.8f, 0.f ), Vector3( 2.f ) };
    sky.Moon = { Vector3( -0.8f, 0.6f, 0.f ), Vector3( 0.1f ) };
    for( size_t caster = 0; caster < 4; ++caster )
    {
        std::vector<Moonlight::LightCommand> lights( 4 );
        for( auto& light : lights )
        {
            light.Type = Moonlight::LightType::Directional;
            light.Direction = Vector3( 0.f, 0.f, 1.f );
        }
        lights[caster].CastShadows = true;
        lights[caster].ShadowDistance = 213.f;
        auto day = Moonlight::ResolveDirectionalLighting( lights, &sky );
        REQUIRE( day.Count == 4 );
        CHECK( day.Lights[0].SkySun );
        CHECK( day.Lights[0].CastShadows );
        CHECK( day.Lights[0].ShadowDistance == 213.f );
        size_t moons = 0;
        for( size_t i = 0; i < day.Count; ++i )
        {
            auto& light = day.Lights[i];
            CHECK( ( light.Direction == ( light.SkySun ? sky.Sun.Direction : sky.Moon.Direction ) * -1.f ) );
            if( !light.SkySun ) ++moons;
        }
        CHECK( moons == 1 );
        const auto sunlight = sky.Sun.Color;
        sky.Sun.Color = Vector3();
        auto night = Moonlight::ResolveDirectionalLighting( lights, &sky );
        REQUIRE( night.Count == 4 );
        CHECK_FALSE( night.Lights[0].SkySun );
        CHECK( ( night.Lights[0].Direction == sky.Moon.Direction * -1.f ) );
        CHECK( night.Lights[0].CastShadows );
        CHECK( night.Lights[0].ShadowDistance == 213.f );
        sky.Sun.Color = sunlight;
        for( const auto& light : lights ) CHECK( ( Vector3( 0.f, 0.f, 1.f ) == light.Direction ) );
    }
}

TEST_CASE( "Directional lights: celestial source survives component serialization" )
{
    Light source;
    source.LightType = Moonlight::LightType::Directional;
    source.DirectionalSource = Moonlight::DirectionalSource::Moon;
    json saved;
    source.Serialize( saved );
    CHECK( saved["DirectionalSource"] == "Moon" );
    Light restored;
    restored.Deserialize( saved );
    CHECK( restored.BuildCommand( Transform() ).Source == Moonlight::DirectionalSource::Moon );
    Light legacy;
    legacy.Deserialize( json { { "LightType", "Directional" } } );
    CHECK( legacy.DirectionalSource == Moonlight::DirectionalSource::Automatic );
    for( const json oldSource : { json( "Transform" ), json( 1 ) } )
    {
        restored.Deserialize( json{ { "LightType", "Directional" }, { "DirectionalSource", oldSource } } );
        CHECK( restored.DirectionalSource == Moonlight::DirectionalSource::Automatic );
        restored.Serialize( saved );
        CHECK( saved["DirectionalSource"] == "Automatic" );
    }
}

TEST_CASE( "Directional lights: Manual keeps its authored aim and colour alongside the sky" )
{
    Moonlight::SkyDirectionalLights sky;
    sky.Sun = { Vector3( 0.6f, 0.8f, 0.f ), Vector3( 2.f, 2.f, 2.f ) };
    sky.Moon = { Vector3( -0.8f, 0.6f, 0.f ), Vector3( 0.1f, 0.1f, 0.1f ) };
    Moonlight::LightCommand manual;
    manual.Type = Moonlight::LightType::Directional;
    manual.Source = Moonlight::DirectionalSource::Manual;
    manual.Direction = Vector3( 0.f, 0.f, 1.f );
    manual.Color = Vector3( 2.f, 0.f, 0.f );
    Moonlight::LightCommand automatic;
    automatic.Type = Moonlight::LightType::Directional;
    automatic.CastShadows = true;

    // Alongside an Automatic sun: the sun and its duplicated moon follow the sky, Manual doesn't.
    auto both = Moonlight::ResolveDirectionalLighting( { automatic, manual }, &sky );
    REQUIRE( both.Count == 3 );
    size_t suns = 0, moons = 0, manuals = 0;
    for( size_t i = 0; i < both.Count; ++i )
    {
        auto& light = both.Lights[i];
        if( light.Source == Moonlight::DirectionalSource::Manual )
        {
            ++manuals;
            CHECK( ( light.Direction == manual.Direction ) );
            CHECK( ( light.Color == manual.Color ) );
            CHECK_FALSE( light.SkySun );
        }
        else if( light.SkySun ) { ++suns; CHECK( ( light.Direction == sky.Sun.Direction * -1.f ) ); }
        else { ++moons; CHECK( ( light.Direction == sky.Moon.Direction * -1.f ) ); }
    }
    CHECK( suns == 1 );
    CHECK( moons == 1 );
    CHECK( manuals == 1 );

    // A full budget never sacrifices a Manual light for the duplicated moon.
    auto full = Moonlight::ResolveDirectionalLighting( { manual, manual, manual, automatic }, &sky );
    REQUIRE( full.Count == 4 );
    manuals = 0;
    for( size_t i = 0; i < full.Count; ++i )
    {
        if( full.Lights[i].Source == Moonlight::DirectionalSource::Manual )
        {
            ++manuals;
            CHECK( ( full.Lights[i].Direction == manual.Direction ) );
        }
        else
        {
            CHECK( full.Lights[i].SkySun ); // no slot was free for a moon copy
        }
    }
    CHECK( manuals == 3 );

    // An all-Manual scene under the sky still gets the automatic sun (and its moon).
    auto lone = Moonlight::ResolveDirectionalLighting( { manual }, &sky );
    REQUIRE( lone.Count == 3 );
    CHECK( lone.Lights[0].SkySun ); // the fabricated caster takes the cascades
    CHECK( lone.Lights[0].CastShadows );
    size_t kept = 0;
    for( size_t i = 0; i < lone.Count; ++i )
    {
        if( lone.Lights[i].Source == Moonlight::DirectionalSource::Manual )
        {
            ++kept;
            CHECK( ( lone.Lights[i].Direction == manual.Direction ) );
            CHECK( ( lone.Lights[i].Color == manual.Color ) );
        }
    }
    CHECK( kept == 1 );

    // Without a sky, Manual behaves like any authored directional.
    auto solid = Moonlight::ResolveDirectionalLighting( { manual }, nullptr );
    REQUIRE( solid.Count == 1 );
    CHECK( ( solid.Lights[0].Direction == manual.Direction ) );
    CHECK( ( solid.Lights[0].Color == manual.Color ) );

    // The component value round-trips by name.
    Light source;
    source.LightType = Moonlight::LightType::Directional;
    source.DirectionalSource = Moonlight::DirectionalSource::Manual;
    json saved;
    source.Serialize( saved );
    CHECK( saved["DirectionalSource"] == "Manual" );
    Light restored;
    restored.Deserialize( saved );
    CHECK( restored.BuildCommand( Transform() ).Source == Moonlight::DirectionalSource::Manual );
}

TEST_CASE( "Solar eclipse: disc overlap covers clear, partial, annular and total contacts" )
{
    using Moonlight::ComputeDiscVisibility;
    CHECK( ComputeDiscVisibility( 1.f, 1.f, 2.f ) == 1.f );
    CHECK( ComputeDiscVisibility( 1.f, 0.f, 0.f ) == 1.f );
    CHECK( ComputeDiscVisibility( 1.f, 1.f, 0.f ) == 0.f );
    CHECK( ComputeDiscVisibility( 1.f, 1.2f, 0.1f ) == 0.f );
    CHECK( ComputeDiscVisibility( 1.f, 0.5f, 0.f ) == doctest::Approx( 0.75f ) );
    CHECK( ComputeDiscVisibility( 1.f, 1.f, 1.f ) == doctest::Approx( 0.6089978f ) );
    float previous = 0.f;
    for( int i = 0; i <= 1000; ++i )
    {
        float visibility = ComputeDiscVisibility( 0.004654f, 0.004520f, i * 0.00001f );
        CHECK( std::isfinite( visibility ) );
        CHECK( visibility >= previous - 1e-6f );
        CHECK( visibility >= 0.f );
        CHECK( visibility <= 1.f );
        previous = visibility;
    }
}

TEST_CASE( "Solar eclipse: lunar parallax casts an umbra and penumbra across world positions" )
{
    Moonlight::SolarEclipse eclipse;
    eclipse.Sun = eclipse.Moon = { 0.f, 1.f, 0.f };
    eclipse.SunRadius = 0.004654f;
    eclipse.MoonRadius = 0.005f;
    CHECK( eclipse.Visibility( { 0.f, 0.f, 0.f } ) == 0.f );
    const float penumbra = eclipse.Visibility( { 1000000.f, 0.f, 0.f } );
    CHECK( penumbra > 0.f );
    CHECK( penumbra < 1.f );
    CHECK( eclipse.Visibility( { 4000000.f, 0.f, 0.f } ) == 1.f );
    CHECK( eclipse.Visibility( { -1000000.f, 0.f, 0.f } ) == doctest::Approx( penumbra ) );
}

TEST_CASE( "Solar eclipse: a tilted lunar orbit avoids an eclipse every new moon" )
{
    Moonlight::ProceduralSkySettings settings;
    settings.Time = 12.f;
    settings.MoonPhase = 0.f;
    const auto tilted = Moonlight::ComputeSkyCelestial( settings );
    Moonlight::SolarEclipse eclipse;
    eclipse.Sun = tilted.Sun;
    eclipse.Moon = tilted.Moon;
    CHECK( eclipse.Visibility( { 0.f, 0.f, 0.f } ) == 1.f );
    settings.MoonOrbitInclination = 0.f;
    const auto aligned = Moonlight::ComputeSkyCelestial( settings );
    eclipse.Sun = aligned.Sun;
    eclipse.Moon = aligned.Moon;
    eclipse.MoonRadius = eclipse.SunRadius * 1.1f;
    CHECK( eclipse.Visibility( { 0.f, 0.f, 0.f } ) == 0.f );
}

TEST_CASE( "Procedural sky: the north offset turns the sun and the moon round the scene" )
{
    Moonlight::ProceduralSkySettings settings;
    settings.Time = 8.f;
    const auto plain = Moonlight::ComputeSkyCelestial( settings );
    // Clockwise from +Z seen from above: what was north (+Z) lies east (+X) at 90 degrees.
    settings.NorthOffset = 90.f;
    const auto turned = Moonlight::ComputeSkyCelestial( settings );
    CHECK( turned.Sun.y == doctest::Approx( plain.Sun.y ) );
    CHECK( turned.Sun.x == doctest::Approx( plain.Sun.z ).epsilon( 0.001 ) );
    CHECK( turned.Sun.z == doctest::Approx( -plain.Sun.x ).epsilon( 0.001 ) );
    CHECK( turned.Moon.y == doctest::Approx( plain.Moon.y ) );
    CHECK( turned.Moon.x == doctest::Approx( plain.Moon.z ).epsilon( 0.001 ) );
    // The stars turn with them: the celestial pole stays as far up as the latitude puts it.
    CHECK( turned.Equatorial[2].y == doctest::Approx( plain.Equatorial[2].y ) );
    CHECK( turned.Equatorial[2].x == doctest::Approx( plain.Equatorial[2].z ).epsilon( 0.001 ) );
    // A full turn is no turn.
    settings.NorthOffset = 360.f;
    const auto round = Moonlight::ComputeSkyCelestial( settings );
    CHECK( round.Sun.x == doctest::Approx( plain.Sun.x ).epsilon( 0.001 ) );
    CHECK( round.Sun.z == doctest::Approx( plain.Sun.z ).epsilon( 0.001 ) );
}

TEST_CASE( "Procedural sky: the cloud settings clamp to what the sky can draw" )
{
    Moonlight::ProceduralSkySettings settings;
    CHECK( settings.CloudHeaps == 0.f );
    CHECK( settings.HighCloud == 0.f );
    CHECK( settings.CloudShadows );
    CHECK( settings.CloudHeapClearing == 0.f );
    settings.CloudHeapClearing = 4.f;
    settings.CloudHeaps = 3.f;
    settings.CloudHeapHeight = 50.f;
    settings.HighCloud = -1.f;
    settings.HighCloudAltitude = 100000.f;
    settings.NorthOffset = 900.f;
    CHECK( settings.GroundColor.x == doctest::Approx( 0.3f ) );
    settings.GroundColor = Vector3( 2.f, -1.f, 0.5f );
    settings.Clamp();
    CHECK( settings.GroundColor.x == 1.f );
    CHECK( settings.GroundColor.y == 0.f );
    CHECK( settings.GroundColor.z == 0.5f );
    CHECK( settings.CloudHeaps == 1.f );
    CHECK( settings.CloudHeapClearing == 1.f );
    CHECK( settings.CloudHeapHeight == 200.f );
    CHECK( settings.HighCloud == 0.f );
    CHECK( settings.HighCloudAltitude == 14000.f );
    CHECK( settings.NorthOffset == 360.f );
    // The cloud quality: the standard by default, between a quarter and four times it.
    Moonlight::ProceduralSkySettings fine;
    CHECK( fine.CloudQuality == 1.f );
    fine.CloudQuality = 40.f;
    fine.Clamp();
    CHECK( fine.CloudQuality == 4.f );
    fine.CloudQuality = 0.f;
    fine.Clamp();
    CHECK( fine.CloudQuality == 0.25f );
}


TEST_CASE( "Procedural sky: the cloud quality buys pixels in proportion, then finer steps and lighting" )
{
    using Moonlight::CloudLevels;
    // The standard is what the clouds were drawn at before there was a setting.
    const CloudLevels standard = CloudLevels::For( 1.f );
    CHECK( standard.PictureScale == doctest::Approx( 0.5f ) );
    CHECK( standard.Steps == 128.f );
    CHECK( standard.StepLength == 1.f );
    CHECK( standard.LightSteps == 5.f );
    CHECK( standard.CarvedLightSteps == 2.f );
    CHECK( standard.LightStepGrowth == doctest::Approx( 2.3f ) );
    CHECK( standard.FineDistance == doctest::Approx( 6.f ) );

    // Below it only the picture gets smaller: a quarter of the pixels at 0.25.
    const CloudLevels least = CloudLevels::For( 0.25f );
    CHECK( least.PictureScale == doctest::Approx( 0.25f ) );
    CHECK( least.Steps == standard.Steps );
    CHECK( least.LightSteps == standard.LightSteps );
    CHECK( least.CarvedLightSteps == standard.CarvedLightSteps );

    // The pixels go by the quality: twice them at 2, the screen's own at 4.
    const CloudLevels twice = CloudLevels::For( 2.f );
    CHECK( twice.PictureScale * twice.PictureScale == doctest::Approx( 2.f * standard.PictureScale * standard.PictureScale ) );
    // All of the lighting is in by 2 (it is the cheap part).
    CHECK( twice.LightSteps == 8.f );
    CHECK( twice.CarvedLightSteps == 4.f );
    CHECK( twice.LightStepGrowth == doctest::Approx( 1.8f ) );
    const CloudLevels most = CloudLevels::For( 4.f );
    CHECK( most.PictureScale == doctest::Approx( 1.f ) );
    CHECK( most.Steps == 192.f );
    CHECK( most.StepLength == doctest::Approx( 0.75f ) );
    CHECK( most.LightSteps == twice.LightSteps );

    // Never coarser for more quality, and anything out of range is the nearest end (or the
    // standard, for a number that isn't one).
    float scale = 0.f;
    float steps = 0.f;
    float length = 10.f;
    for( float quality = 0.25f; quality <= 4.f; quality += 0.125f )
    {
        const CloudLevels levels = CloudLevels::For( quality );
        CHECK( levels.PictureScale >= scale );
        CHECK( levels.Steps >= steps );
        CHECK( levels.StepLength <= length );
        // (The shader's own ceilings: Clouds.sh CLOUD_MOST_STEPS, CLOUD_MOST_LIGHT_STEPS.)
        CHECK( levels.Steps <= 256.f );
        CHECK( levels.LightSteps <= 12.f );
        CHECK( levels.CarvedLightSteps >= 1.f );
        scale = levels.PictureScale;
        steps = levels.Steps;
        length = levels.StepLength;
    }
    CHECK( CloudLevels::For( 100.f ).PictureScale == doctest::Approx( 1.f ) );
    CHECK( CloudLevels::For( -3.f ).PictureScale == doctest::Approx( 0.25f ) );
    CHECK( CloudLevels::For( std::numeric_limits<float>::quiet_NaN() ).PictureScale == doctest::Approx( 0.5f ) );
}


TEST_CASE( "Procedural sky: the clouds' picture is a whole number of 2x2 blocks at any quality" )
{
    using Moonlight::FrameBuffer;
    CHECK( FrameBuffer::CloudTargetSize( 1920, 0.5f ) == 960 );
    CHECK( FrameBuffer::CloudTargetSize( 1920, 1.f ) == 1920 );
    CHECK( FrameBuffer::CloudTargetSize( 5120, 0.25f ) == 1280 );
    // Rounded to an even size, never larger than the buffer nor smaller than one block.
    CHECK( FrameBuffer::CloudTargetSize( 1921, 0.5f ) % 2 == 0 );
    CHECK( FrameBuffer::CloudTargetSize( 1080, 0.7071f ) % 2 == 0 );
    CHECK( FrameBuffer::CloudTargetSize( 1080, 4.f ) == 1080 );
    CHECK( FrameBuffer::CloudTargetSize( 1, 0.5f ) == 2 );
    CHECK( FrameBuffer::CloudTargetSize( 1000, 0.f ) >= 2 );
}

TEST_CASE( "Light: extended emitter properties round-trip through component serialization" )
{
    for( Moonlight::LightType type : { Moonlight::LightType::Bar, Moonlight::LightType::Box, Moonlight::LightType::Rectangle } )
    {
        Light source;
        source.LightType = type;
        source.Length = 2.4f;
        source.Radius = 0.018f;
        source.Size = Vector3( 3.f, 2.f, 1.f );
        source.RectangleWidth = 2.5f;
        source.RectangleHeight = 0.75f;
        source.InnerConeAngle = 6.f;
        source.OuterConeAngle = 11.f;
        json saved;
        source.Serialize( saved );
        const char* name = type == Moonlight::LightType::Bar ? "Bar" : type == Moonlight::LightType::Box ? "Box" : "Rectangle";
        CHECK( saved["LightType"] == name );

        Light restored;
        restored.Deserialize( saved );
        CHECK( restored.LightType == type );
        CHECK( restored.Length == doctest::Approx( 2.4f ) );
        CHECK( restored.Radius == doctest::Approx( 0.018f ) );
        CHECK( ( restored.Size == source.Size ) );
        CHECK( restored.RectangleWidth == doctest::Approx( 2.5f ) );
        CHECK( restored.RectangleHeight == doctest::Approx( 0.75f ) );
        CHECK( restored.InnerConeAngle == doctest::Approx( 6.f ) );
        CHECK( restored.OuterConeAngle == doctest::Approx( 11.f ) );
    }
}

TEST_CASE( "Light: rectangle beams take their cone from the spot cone angles" )
{
    constexpr float kDegrees = 3.14159265f / 180.f;
    Transform transform;
    Light light;
    light.LightType = Moonlight::LightType::Rectangle;
    light.RectangleWidth = 0.8f;
    light.RectangleHeight = 0.5f;
    light.InnerConeAngle = 4.f;
    light.OuterConeAngle = 9.f;
    Moonlight::LightCommand command = light.BuildCommand( transform );
    // The same cosines a spot light packs, so the shader's shared cone test applies unchanged.
    CHECK( command.CosOuter == doctest::Approx( std::cos( 9.f * kDegrees ) ) );
    CHECK( command.CosInner == doctest::Approx( std::cos( 4.f * kDegrees ) ) );
    CHECK( command.OuterConeAngle == doctest::Approx( 9.f ) );
    CHECK( command.HalfSize.x == doctest::Approx( 0.4f ) );
    CHECK( command.HalfSize.y == doctest::Approx( 0.25f ) );

    // The inner angle never reaches the outer one (the ramp keeps a finite width), and the outer
    // angle stops short of the face plane: 89 is the near-hemisphere panel.
    light.InnerConeAngle = 40.f;
    light.OuterConeAngle = 30.f;
    command = light.BuildCommand( transform );
    CHECK( command.CosInner > command.CosOuter );
    light.OuterConeAngle = 180.f;
    command = light.BuildCommand( transform );
    CHECK( command.CosOuter == doctest::Approx( std::cos( 89.f * kDegrees ) ) );
    CHECK( command.OuterConeAngle == doctest::Approx( 89.f ) );
}

TEST_CASE( "Light: legacy scenes keep their type and default emitter dimensions" )
{
    Light light;
    light.Deserialize( json { { "LightType", "Spot" }, { "Range", 5.f }, { "Intensity", 8.f } } );
    CHECK( light.LightType == Moonlight::LightType::Spot );
    CHECK( light.Range == 5.f );
    CHECK( light.Length == doctest::Approx( 1.2f ) );
    CHECK( light.Radius == doctest::Approx( 0.025f ) );
    CHECK( light.RectangleWidth == doctest::Approx( 2.f ) );
    CHECK( light.RectangleHeight == doctest::Approx( 1.f ) );

    light.Deserialize( json { { "Colour", { 0.2f, 0.4f, 0.6f } } } );
    CHECK( ( light.Color == Vector3( 0.2f, 0.4f, 0.6f ) ) );
}

TEST_CASE( "Light: saved square emitters migrate to rectangle dimensions" )
{
    Light light;
    light.Deserialize( json { { "LightType", "Square" }, { "SquareSize", 2.5f } } );
    CHECK( light.LightType == Moonlight::LightType::Rectangle );
    CHECK( light.RectangleWidth == doctest::Approx( 2.5f ) );
    CHECK( light.RectangleHeight == doctest::Approx( 2.5f ) );
    json saved;
    light.Serialize( saved );
    CHECK( saved["LightType"] == "Rectangle" );
    CHECK_FALSE( saved.contains( "SquareSize" ) );

    light.Deserialize( json { { "LightType", "Square" } } );
    CHECK( light.RectangleWidth == doctest::Approx( 1.f ) );
    CHECK( light.RectangleHeight == doctest::Approx( 1.f ) );

    light.Deserialize( json { { "LightType", "Square" }, { "SquareSize", 3.f }, { "RectangleWidth", 4.f }, { "RectangleHeight", 2.f } } );
    CHECK( light.RectangleWidth == doctest::Approx( 4.f ) );
    CHECK( light.RectangleHeight == doctest::Approx( 2.f ) );
}

TEST_CASE( "Light: extended emitters follow parent position rotation and scale" )
{
    World world;
    world.IsLoading = false;
    EntityHandle parent = world.CreateEntity();
    Transform& parentTransform = parent->AddComponent<Transform>();
    parentTransform.SetPosition( Vector3( 4.f, 5.f, 6.f ) );
    parentTransform.SetRotation( Vector3( 0.f, 0.f, 90.f ) );
    parentTransform.SetScale( Vector3( 2.f, 3.f, 4.f ) );

    EntityHandle child = world.CreateEntity();
    Transform& transform = child->AddComponent<Transform>();
    transform.SetParent( parentTransform );
    transform.SetScale( Vector3( -2.f, 1.f, 0.5f ) );

    Light light;
    light.LightType = Moonlight::LightType::Bar;
    light.Length = 2.f;
    light.Radius = 0.1f;
    light.Range = 7.f;
    light.CastShadows = true;
    Moonlight::LightCommand bar = light.BuildCommand( transform );
    CHECK( ( bar.Position == Vector3( 4.f, 5.f, 6.f ) ) );
    CHECK( bar.AxisX.x == doctest::Approx( 0.f ).epsilon( 1e-5 ) );
    CHECK( bar.AxisX.y == doctest::Approx( 1.f ) );
    CHECK( bar.HalfSize.x == doctest::Approx( 4.f ) );
    CHECK( bar.HalfSize.y == doctest::Approx( 0.3f ) );
    CHECK( bar.Range == 7.f );
    CHECK_FALSE( bar.CastShadows );

    light.LightType = Moonlight::LightType::Box;
    light.Size = Vector3( 2.f, 4.f, 6.f );
    Moonlight::LightCommand box = light.BuildCommand( transform );
    CHECK( box.HalfSize.x == doctest::Approx( 4.f ) );
    CHECK( box.HalfSize.y == doctest::Approx( 6.f ) );
    CHECK( box.HalfSize.z == doctest::Approx( 6.f ) );
    CHECK( box.AxisX.Dot( box.AxisY ) == doctest::Approx( 0.f ).epsilon( 1e-5 ) );
    CHECK( box.AxisZ.Length() == doctest::Approx( 1.f ) );
    CHECK_FALSE( box.CastShadows );

    light.LightType = Moonlight::LightType::Rectangle;
    light.RectangleWidth = 2.f;
    light.RectangleHeight = 4.f;
    Moonlight::LightCommand rectangle = light.BuildCommand( transform );
    CHECK( ( rectangle.Position == bar.Position ) );
    CHECK( rectangle.HalfSize.x == doctest::Approx( 4.f ) );
    CHECK( rectangle.HalfSize.y == doctest::Approx( 6.f ) );
    CHECK( rectangle.HalfSize.z == 0.f );
    CHECK( rectangle.AxisX.y == doctest::Approx( 1.f ) );
    CHECK( rectangle.AxisY.x == doctest::Approx( -1.f ) );
    CHECK( rectangle.Direction.z == doctest::Approx( 1.f ) );
    CHECK( rectangle.Direction.Dot( rectangle.AxisX ) == doctest::Approx( 0.f ).epsilon( 1e-5 ) );
    CHECK( rectangle.Direction.Dot( rectangle.AxisY ) == doctest::Approx( 0.f ).epsilon( 1e-5 ) );
    CHECK( rectangle.GetBoundingRadius() == doctest::Approx( 7.f + std::sqrt( 52.f ) ) );
    CHECK_FALSE( rectangle.CastShadows );
}

TEST_CASE( "Light: rectangle emission direction follows world rotation and ignores depth scale" )
{
    Transform transform;
    transform.SetRotation( Vector3( 90.f, 0.f, 0.f ) );
    transform.SetScale( Vector3( 2.f, 2.f, -10.f ) );
    Light light;
    light.LightType = Moonlight::LightType::Rectangle;
    light.RectangleWidth = 3.f;
    light.RectangleHeight = 1.5f;
    const Moonlight::LightCommand rectangle = light.BuildCommand( transform );
    CHECK( rectangle.Direction.x == doctest::Approx( 0.f ).epsilon( 1e-5 ) );
    CHECK( rectangle.Direction.y == doctest::Approx( -1.f ) );
    CHECK( rectangle.Direction.z == doctest::Approx( 0.f ).epsilon( 1e-5 ) );
    CHECK( rectangle.HalfSize.x == doctest::Approx( 3.f ) );
    CHECK( rectangle.HalfSize.y == doctest::Approx( 1.5f ) );
    CHECK( rectangle.HalfSize.z == 0.f );
}

TEST_CASE( "Light: extended emitters soften their falloff by their projected area" )
{
    constexpr float kPi = 3.14159265f;
    Transform transform;
    Light light;
    light.LightType = Moonlight::LightType::Rectangle;
    light.RectangleWidth = 2.f;
    light.RectangleHeight = 1.5f;
    CHECK( light.BuildCommand( transform ).GetNearFieldArea() == doctest::Approx( 3.f / kPi ) );

    // A unit cube: surface area 6, mean projected area 1.5.
    light.LightType = Moonlight::LightType::Box;
    light.Size = Vector3( 1.f, 1.f, 1.f );
    CHECK( light.BuildCommand( transform ).GetNearFieldArea() == doctest::Approx( 1.5f / kPi ) );

    light.LightType = Moonlight::LightType::Bar;
    light.Length = 1.f;
    light.Radius = 0.1f;
    CHECK( light.BuildCommand( transform ).GetNearFieldArea() == doctest::Approx( ( 0.2f + kPi * 0.01f ) / kPi ) );

    // Scale stretches the emitter, and with it the area.
    transform.SetScale( Vector3( 2.f, 3.f, 1.f ) );
    light.LightType = Moonlight::LightType::Rectangle;
    CHECK( light.BuildCommand( transform ).GetNearFieldArea() == doctest::Approx( 18.f / kPi ) );

    for( Moonlight::LightType type : { Moonlight::LightType::Point, Moonlight::LightType::Spot } )
    {
        light.LightType = type;
        CHECK( light.BuildCommand( transform ).GetNearFieldArea() == 0.f );
    }
}

TEST_CASE( "Light: invalid dimensions stay finite and point spot shadows remain available" )
{
    Transform transform;
    Light light;
    light.LightType = Moonlight::LightType::Bar;
    light.Length = -2.f;
    light.Radius = -1.f;
    light.Range = 0.f;
    light.CastShadows = true;
    Moonlight::LightCommand command = light.BuildCommand( transform );
    CHECK( command.HalfSize.x == 0.f );
    CHECK( command.HalfSize.y > 0.f );
    CHECK( command.Range > 0.f );
    CHECK( std::isfinite( command.GetBoundingRadius() ) );

    light.LightType = Moonlight::LightType::Box;
    light.Size = Vector3( -1.f, 0.f, 2.f );
    command = light.BuildCommand( transform );
    CHECK( command.HalfSize.x > 0.f );
    CHECK( command.HalfSize.y > 0.f );
    CHECK( command.HalfSize.z == 1.f );

    light.LightType = Moonlight::LightType::Rectangle;
    light.RectangleWidth = -1.f;
    light.RectangleHeight = 0.f;
    command = light.BuildCommand( transform );
    CHECK( command.HalfSize.x > 0.f );
    CHECK( command.HalfSize.y > 0.f );
    CHECK( command.HalfSize.z == 0.f );
    CHECK( std::isfinite( command.GetBoundingRadius() ) );
    CHECK_FALSE( command.CastShadows );

    for( Moonlight::LightType type : { Moonlight::LightType::Point, Moonlight::LightType::Spot, Moonlight::LightType::Directional } )
    {
        light.LightType = type;
        CHECK( light.BuildCommand( transform ).CastShadows );
    }
}


TEST_CASE( "Light: the volumetric multiplier round-trips and reaches the command (ME-409)" )
{
    Light light;
    CHECK( light.VolumetricMultiplier == doctest::Approx( 1.f ) );
    Transform transform;
    CHECK( light.BuildCommand( transform ).Volumetric == doctest::Approx( 1.f ) );

    light.VolumetricMultiplier = 0.f;
    json saved;
    light.Serialize( saved );
    Light restored;
    restored.Deserialize( saved );
    CHECK( restored.VolumetricMultiplier == doctest::Approx( 0.f ) );
    CHECK( restored.BuildCommand( transform ).Volumetric == doctest::Approx( 0.f ) );

    // Old scenes have no field: the fog keeps showing their lights.
    Light old;
    old.Deserialize( json{ { "LightType", "Point" }, { "Range", 4.f } } );
    CHECK( old.VolumetricMultiplier == doctest::Approx( 1.f ) );

    // Never negative in the command.
    light.VolumetricMultiplier = -2.f;
    CHECK( light.BuildCommand( transform ).Volumetric == doctest::Approx( 0.f ) );
    light.VolumetricMultiplier = 2.5f;
    CHECK( light.BuildCommand( transform ).Volumetric == doctest::Approx( 2.5f ) );
}

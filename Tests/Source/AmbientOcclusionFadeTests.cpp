#include <doctest/doctest.h>
#include "Camera/AmbientOcclusionFade.h"
#include <cmath>

namespace
{
    // One step of the depth buffer in metres at view depth InZ, from the window depth mapping.
    float StepMetres( float InNear, float InFar, float InZ, float InStep )
    {
        return InStep * InZ * InZ / Moonlight::PerspectiveDepthSlope( InNear, InFar );
    }
}


TEST_CASE( "Ambient occlusion fade: begins and ends where a depth step is a set fraction of the radius" )
{
    const float step = Moonlight::DepthBufferStep( bgfx::TextureFormat::D32F );
    const Moonlight::AmbientOcclusionFade fade = Moonlight::MakeAmbientOcclusionFade( 0.5f, step, Moonlight::PerspectiveDepthSlope( 0.1f, 4500.f ), false );
    CHECK( StepMetres( 0.1f, 4500.f, fade.Start, step ) == doctest::Approx( 0.5f * Moonlight::AmbientOcclusionFade::kFadeStartFraction ).epsilon( 1e-4 ) );
    CHECK( StepMetres( 0.1f, 4500.f, fade.End, step ) == doctest::Approx( 0.5f * Moonlight::AmbientOcclusionFade::kFadeEndFraction ).epsilon( 1e-4 ) );
    // A 0.5 m radius on a 0.1 m near plane: full occlusion to about 230 m, none past about 460 m.
    CHECK( fade.Start == doctest::Approx( 229.f ).epsilon( 0.01 ) );
    CHECK( fade.End == doctest::Approx( 458.f ).epsilon( 0.01 ) );
    CHECK( fade.At( 100.f ) == 1.f );
    CHECK( fade.At( fade.Start ) == 1.f );
    CHECK( fade.At( 0.5f * ( fade.Start + fade.End ) ) == doctest::Approx( 0.5f ) );
    CHECK( fade.At( fade.End ) == 0.f );
    CHECK( fade.At( 2600.f ) == 0.f );
    // The filters' depth allowance: about a metre of step at 1.3 km, a millimetre at 40 m.
    CHECK( fade.StepScale * 1300.f * 1300.f == doctest::Approx( StepMetres( 0.1f, 4500.f, 1300.f, step ) ) );
    CHECK( fade.StepScale * 1300.f * 1300.f == doctest::Approx( 1.007f ).epsilon( 0.01 ) );
    CHECK( fade.StepScale * 40.f * 40.f < 0.001f );
}


TEST_CASE( "Ambient occlusion fade: follows the near plane, the radius and the depth format" )
{
    const float d32 = Moonlight::DepthBufferStep( bgfx::TextureFormat::D32F );
    const auto base = Moonlight::MakeAmbientOcclusionFade( 0.5f, d32, Moonlight::PerspectiveDepthSlope( 0.1f, 4500.f ), false );
    // A nearer near plane spends precision up close: the fade comes in sooner (sqrt of the ratio).
    const auto closeNear = Moonlight::MakeAmbientOcclusionFade( 0.5f, d32, Moonlight::PerspectiveDepthSlope( 0.025f, 4500.f ), false );
    CHECK( closeNear.End == doctest::Approx( base.End * 0.5f ).epsilon( 1e-3 ) );
    // A larger radius tolerates coarser steps.
    const auto wide = Moonlight::MakeAmbientOcclusionFade( 2.f, d32, Moonlight::PerspectiveDepthSlope( 0.1f, 4500.f ), false );
    CHECK( wide.End == doctest::Approx( base.End * 2.f ).epsilon( 1e-3 ) );
    // The far plane barely matters once it is far beyond the near plane.
    const auto farther = Moonlight::MakeAmbientOcclusionFade( 0.5f, d32, Moonlight::PerspectiveDepthSlope( 0.1f, 100000.f ), false );
    CHECK( farther.End == doctest::Approx( base.End ).epsilon( 1e-3 ) );
    // A 16-bit buffer is 256 times coarser: the fade comes 16 times nearer.
    const auto d16 = Moonlight::MakeAmbientOcclusionFade( 0.5f, Moonlight::DepthBufferStep( bgfx::TextureFormat::D16 ), Moonlight::PerspectiveDepthSlope( 0.1f, 4500.f ), false );
    CHECK( d16.End == doctest::Approx( base.End / 16.f ).epsilon( 1e-3 ) );
    CHECK( Moonlight::DepthBufferStep( bgfx::TextureFormat::D24S8 ) == doctest::Approx( d32 ).epsilon( 1e-6 ) );
}


TEST_CASE( "Ambient occlusion fade: orthographic cameras are all in or all out" )
{
    const float step = Moonlight::DepthBufferStep( bgfx::TextureFormat::D32F );
    // 100 m of depth: steps of 6 micrometres, far finer than the radius.
    const auto fine = Moonlight::MakeAmbientOcclusionFade( 0.5f, step, Moonlight::OrthographicDepthSlope( 0.f, 100.f ), true );
    CHECK( fine.Constant == 1.f );
    CHECK( fine.At( 1e6f ) == 1.f );
    // A 16-bit buffer over 10 km: steps of 15 cm, more than a quarter of a 0.5 m radius.
    const auto coarse = Moonlight::MakeAmbientOcclusionFade( 0.5f, Moonlight::DepthBufferStep( bgfx::TextureFormat::D16 ), Moonlight::OrthographicDepthSlope( 0.f, 10000.f ), true );
    CHECK( coarse.Constant == 0.f );
    CHECK( coarse.At( 1.f ) == 0.f );
}


TEST_CASE( "Ambient occlusion fade: degenerate input stays finite" )
{
    const auto fade = Moonlight::MakeAmbientOcclusionFade( 0.f, 0.f, 0.f, false );
    CHECK( std::isfinite( fade.Start ) );
    CHECK( std::isfinite( fade.End ) );
    CHECK( std::isfinite( fade.At( 10.f ) ) );
    CHECK( std::isfinite( Moonlight::PerspectiveDepthSlope( 1.f, 1.f ) ) );
}

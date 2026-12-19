#pragma once
#include <bgfx/bgfx.h>
#include <algorithm>
#include <cmath>

namespace Moonlight
{
    // Where screen-space ambient occlusion fades out because the depth buffer can no longer resolve
    // its radius (ME-491). Window depth d (0..1) of a perspective camera changes by Slope / z² per
    // metre of view depth z, with Slope = near · far / (far − near): the same in a [0, 1] (Vulkan,
    // D3D, Metal) and a [-1, 1] (OpenGL) clip range, because the latter is halved into the window
    // range. One step of the depth buffer (DepthBufferStep) therefore spans Step · z² / Slope metres,
    // which grows with the square of the distance: on a 0.1 m near plane a 32-bit float buffer
    // resolves millimetres at 10 m and metres at 1.3 km. Once a step is a sizeable fraction of the
    // occlusion radius, the reconstructed positions are staircases and the pass reads their risers as
    // horizons (thin dark rows on far ground). An orthographic camera's depth is linear (Slope =
    // 1 / (far − near)), so its step is the same at every distance.
    struct AmbientOcclusionFade
    {
        // Full occlusion where one depth step is at most this fraction of the radius, none from
        // where it is FadeEndFraction of it.
        static constexpr float kFadeStartFraction = 1.f / 16.f;
        static constexpr float kFadeEndFraction = 1.f / 4.f;

        float Start = 1e30f;       // view depth (metres) where the fade begins
        float End = 1e30f;         // view depth (metres) where the occlusion is gone
        float Constant = 1.f;      // the whole picture's factor (orthographic cameras)
        // One depth step in metres is StepScale · z² at view depth z (orthographic: StepScale). The
        // filters widen their depth tolerance to it, so far ground does not reject its own neighbours.
        float StepScale = 0.f;

        // 1 = the full occlusion, 0 = none, at view depth InViewDepth (metres).
        float At( float InViewDepth ) const
        {
            if( End <= Start )
            {
                return InViewDepth < Start ? Constant : 0.f;
            }
            return Constant * ( 1.f - std::clamp( ( InViewDepth - Start ) / ( End - Start ), 0.f, 1.f ) );
        }
    };

    // The smallest change a depth format stores near the far end of the window range, where distant
    // geometry lies. A 32-bit float is no finer than 24-bit fixed point there (2^-24 below 1).
    inline float DepthBufferStep( bgfx::TextureFormat::Enum InFormat )
    {
        switch( InFormat )
        {
        case bgfx::TextureFormat::D16:
            return 1.f / 65535.f;
        case bgfx::TextureFormat::D16F:
            return 1.f / 2048.f;        // a half float's spacing below 1
        case bgfx::TextureFormat::D24F:
            return 1.f / 131072.f;      // 16 mantissa bits
        case bgfx::TextureFormat::D24:
        case bgfx::TextureFormat::D24S8:
            return 1.f / 16777215.f;
        default:
            return 1.f / 16777216.f;
        }
    }

    // The window depth slope constant (above) of a perspective camera from its near and far planes.
    inline float PerspectiveDepthSlope( float InNear, float InFar )
    {
        const float near = std::max( InNear, 1e-6f );
        const float far = std::max( InFar, near * ( 1.f + 1e-6f ) );
        return near * far / ( far - near );
    }

    // The window depth slope of an orthographic camera.
    inline float OrthographicDepthSlope( float InNear, float InFar )
    {
        return 1.f / std::max( InFar - InNear, 1e-6f );
    }

    // InDepthSlope: PerspectiveDepthSlope or OrthographicDepthSlope (or the projection matrix's own
    // coefficient, see PostProcess::RenderAmbientOcclusion). InDepthStep: DepthBufferStep.
    inline AmbientOcclusionFade MakeAmbientOcclusionFade( float InRadius, float InDepthStep, float InDepthSlope, bool InOrthographic )
    {
        AmbientOcclusionFade fade;
        const float radius = std::max( InRadius, 0.f );
        const float step = std::max( InDepthStep, 1e-12f );
        const float slope = std::max( InDepthSlope, 1e-12f );
        fade.StepScale = step / slope;
        if( InOrthographic )
        {
            // One step in metres, everywhere: the whole picture is in or out (or part way).
            const float metres = step / slope;
            const float start = AmbientOcclusionFade::kFadeStartFraction * radius;
            const float end = AmbientOcclusionFade::kFadeEndFraction * radius;
            fade.Constant = 1.f - std::clamp( ( metres - start ) / std::max( end - start, 1e-12f ), 0.f, 1.f );
            return fade;
        }
        // Step · z² / Slope = fraction · radius.
        fade.Start = std::sqrt( AmbientOcclusionFade::kFadeStartFraction * radius * slope / step );
        fade.End = std::sqrt( AmbientOcclusionFade::kFadeEndFraction * radius * slope / step );
        return fade;
    }
}

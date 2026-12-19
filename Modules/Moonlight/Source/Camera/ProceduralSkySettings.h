#pragma once
#include "Reflection/Reflection.h"
#include "Math/Vector3.h"
#include <algorithm>

namespace Moonlight
{
    // Authored per-camera values. The animated clock is kept separately by Camera.
    struct ProceduralSkySettings
    {
        ME_REFLECTABLE( ProceduralSkySettings )
    public:
        float Time = 15.f;
        float TimeScale = 0.f; // sky hours per game second in Play; zero holds the time of day
        // Evaluated runtime state, excluded from reflection and scene serialization.
        float AnimationTime = 0.f;
        float Latitude = -6.f;
        float Turbidity = 1.9f;
        int Month = 5; // January = 0
        // Degrees clockwise from +Z that north lies: turns the sun, the moon, the stars and the
        // wind round the scene, so a set can be lit from the side its shots want.
        float NorthOffset = 0.f;
        // The colour of the planet's ground (how much of the light on it it sends back): what the
        // sky shows below the horizon, seen from up high down through its air and under its
        // clouds' shade, and what lights the clouds' undersides. Grey by default; a sky over
        // farmland, sea or sand wants its own.
        Vector3 GroundColor = Vector3( 0.3f, 0.3f, 0.3f );

        // Sun, moon and stars
        float MoonPhase = 0.4f;         // 0 new, 0.25 first quarter, 0.5 full, 0.75 last quarter
        float MoonOrbitInclination = 5.145f; // degrees relative to the ecliptic; zero aligns a new moon for an eclipse
        float MoonAscendingNode = 125.08f;   // degrees along the ecliptic where the moon crosses north
        float SunSize = 1.5f;           // angular size relative to the real sun
        float MoonSize = 3.f;           // angular size relative to the real moon
        float MoonBrightness = 1.f;     // scales moonlight on the scene and in the sky
        float StarBrightness = 1.f;

        // Clouds
        float CloudCoverage = 0.4f;     // 0 clear .. 1 overcast
        float CloudDensity = 1.f;
        float CloudAltitude = 1500.f;   // metres to the cloud base
        float CloudThickness = 2500.f;  // metres from base to top
        float WindSpeed = 8.f;          // metres per second
        float WindDirection = 60.f;     // degrees clockwise from north (+Z) the wind blows towards

        // Metres added to the camera's own height for the sky alone: the sky and its clouds as seen
        // from up there, for a scene that fakes a climb (the set stays put and the sky goes by).
        float ViewerAltitude = 0.f;

        // A convective sky (0 off .. 1): the layer's clouds heap up, each with its own top, and
        // cumulonimbus towers (most with anvils) stand up out of it far off, toward the horizon.
        float Convection = 0.f;
        // A clearing in the layer round the viewer (0 none .. 1): the cover thins out within about
        // CloudClearingRadius of the camera, so a climb through the layer goes up a gap in it.
        // (The heaps have their own: CloudHeapClearing.)
        float CloudClearing = 0.f;
        float CloudClearingRadius = 400.f;  // metres

        // Cumulus congestus (0 none .. 1): heaps a kilometre or three across standing up from the
        // cloud base, near the viewer as well as far off, where the weather is thickest. They need
        // no layer under them (CloudCoverage 0 leaves them standing alone in a clear sky).
        float CloudHeaps = 0.f;
        float CloudHeapHeight = 3500.f;     // metres from the cloud base to the tallest heap's top
        // Keeps the heaps off the viewer (0 no .. 1): none stands with any of it within
        // CloudClearingRadius of the camera. Each is there whole or not at all, by where it
        // stands (a heap is never cut through), and fewer of them stand just outside.
        float CloudHeapClearing = 0.f;
        // A thin high deck (0 none .. 1): cirrus streaks drawn out along the wind and ripples of
        // altocumulus, in patches, at HighCloudAltitude.
        float HighCloud = 0.f;
        float HighCloudAltitude = 9000.f;   // metres
        // The sun's light is shaded by the clouds where their shadows fall (patches moving over
        // the ground, shafts standing in the fog) instead of dimming over the whole scene at once
        // when a cloud covers the sun as seen from the camera.
        bool CloudShadows = true;
        // How finely the clouds are drawn (1 standard), for a sky that is the whole picture: the
        // cloud pass costs about in proportion. Below 1 their picture has fewer pixels (0.25: a
        // quarter of the standard's). Above it more, up to the screen's own at 4, and their
        // rays are marched in finer steps and lit by more samples, so their billows are sharp
        // and shade one another. A hardware profile or quality preset caps it (MaxCloudQuality).
        float CloudQuality = 1.f;

        // Runtime only (not reflected): the scene below world height SceneUnderCloudsBelow lies
        // under the cloud layer, so the sky's clouds are laid over it where it shows (a faked
        // climb's ground, seen down through the gaps). Only while the camera is above that height.
        bool SceneUnderClouds = false;
        float SceneUnderCloudsBelow = 0.f;
        // And the scene further than this from the camera (metres, level; 0: none), at any height:
        // a set's far hills stand taller than its ground lies deep, and would show over the cloud.
        float SceneUnderCloudsBeyond = 0.f;

        void Clamp()
        {
            Time = std::clamp( Time, 0.f, 24.f );
            TimeScale = std::clamp( TimeScale, 0.f, 1.f );
            Latitude = std::clamp( Latitude, -90.f, 90.f );
            Turbidity = std::clamp( Turbidity, 1.f, 10.f );
            Month = std::clamp( Month, 0, 11 );
            NorthOffset = std::clamp( NorthOffset, -360.f, 360.f );
            GroundColor = Vector3( std::clamp( GroundColor.x, 0.f, 1.f ), std::clamp( GroundColor.y, 0.f, 1.f ), std::clamp( GroundColor.z, 0.f, 1.f ) );
            MoonPhase = std::clamp( MoonPhase, 0.f, 1.f );
            MoonOrbitInclination = std::clamp( MoonOrbitInclination, 0.f, 10.f );
            MoonAscendingNode = std::clamp( MoonAscendingNode, 0.f, 360.f );
            SunSize = std::clamp( SunSize, 0.1f, 10.f );
            MoonSize = std::clamp( MoonSize, 0.1f, 10.f );
            MoonBrightness = std::clamp( MoonBrightness, 0.f, 10.f );
            StarBrightness = std::clamp( StarBrightness, 0.f, 10.f );
            CloudCoverage = std::clamp( CloudCoverage, 0.f, 1.f );
            CloudDensity = std::clamp( CloudDensity, 0.f, 4.f );
            CloudAltitude = std::clamp( CloudAltitude, 100.f, 10000.f );
            CloudThickness = std::clamp( CloudThickness, 100.f, 8000.f );
            WindSpeed = std::clamp( WindSpeed, 0.f, 100.f );
            WindDirection = std::clamp( WindDirection, 0.f, 360.f );
            ViewerAltitude = std::clamp( ViewerAltitude, 0.f, 20000.f );
            Convection = std::clamp( Convection, 0.f, 1.f );
            CloudClearing = std::clamp( CloudClearing, 0.f, 1.f );
            CloudClearingRadius = std::clamp( CloudClearingRadius, 10.f, 20000.f );
            CloudHeaps = std::clamp( CloudHeaps, 0.f, 1.f );
            CloudHeapHeight = std::clamp( CloudHeapHeight, 200.f, 9000.f );
            CloudHeapClearing = std::clamp( CloudHeapClearing, 0.f, 1.f );
            HighCloud = std::clamp( HighCloud, 0.f, 1.f );
            HighCloudAltitude = std::clamp( HighCloudAltitude, 3000.f, 14000.f );
            CloudQuality = std::clamp( CloudQuality, 0.25f, 4.f );
        }
    };
}

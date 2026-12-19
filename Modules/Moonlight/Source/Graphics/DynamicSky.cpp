#include "DynamicSky.h"
#include "Camera/CameraData.h"
#include "Device/FrameBuffer.h"
#include "Primitives/Cube.h"
#include "RenderViews.h"
#include "Utils/BGFXUtils.h"
#include "optick.h"
#include "Jobs/BackgroundLane.h"
#include "CLog.h"
#include "Core/CommandLine.h"
#include <chrono>
#include <glm/glm.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

namespace Moonlight
{
    namespace
    {
        constexpr float kPi = 3.14159265358979f;
        constexpr float kDegrees = kPi / 180.f;
        constexpr float kBottomRadius = 6360.f;    // km, match Atmosphere.sh
        constexpr float kTopRadius = 6460.f;

        constexpr uint16_t kTransmittanceWidth = 256;
        constexpr uint16_t kTransmittanceHeight = 64;
        constexpr uint16_t kMultiScatterSize = 32;
        constexpr uint16_t kSkyViewWidth = 256;
        constexpr uint16_t kSkyViewHeight = 128;

        constexpr int kShapeSize = 128;
        constexpr int kDetailSize = 64;
        constexpr int kWeatherSize = 512;
        constexpr float kWeatherTile = 60.f;        // km, match Clouds.sh (CLOUD_WEATHER_TILE)
        // The cloud forms (Noise::Field; match Clouds.sh CLOUD_FIELD_*): a tiling volume, each
        // channel's clouds standing on the cloud base in units of the tallest of them (the layer's
        // thickness, the heap height). A texel holds how deep inside a cloud it lies, in units
        // (negative outside: how far out). Noise::Rank holds, over the ground, how late the cloud
        // there comes up as the cover rises (times kFieldGrowth: how much it has shrunk at none).
        constexpr int kFieldSize = 384;             // texels across
        constexpr int kFieldHeight = 64;            // and up
        constexpr float kFieldLayerWidth = 8.f;     // units across the tile, the layer's channel
        constexpr float kFieldHeapWidth = 4.f;      // the heaps'
        constexpr float kFieldBottom = -0.125f;     // units above the cloud base at the volume's floor
        constexpr float kFieldSpan = 1.25f;         // units from its floor to its top
        constexpr float kFieldTallest = 0.9f;       // the tallest cloud, as grown
        constexpr float kFieldSwellWhole = 0.f;     // of the layer's height: an overcast's swell reaches the forms whole below this,
        constexpr float kFieldSwellNone = 0.6f;     // and not at all above this (match Clouds.sh CLOUD_SWELL_WHOLE / CLOUD_SWELL_NONE)
        constexpr float kFieldTop = 1.1f;           // none stands taller than this, however the cover swells it (match Clouds.sh CLOUD_FIELD_TOP)
        constexpr float kFieldLow = -1.5f;          // the depth a texel of 0 holds
        constexpr float kFieldRange = 2.1f;         // and how much more one of 65535 does
        constexpr float kFieldGrowth = 0.35f;
        // The rank map is smoothed over this many units, so the depth it takes off the forms
        // changes no faster over the ground than the forms' own depth does (a march steps by it).
        constexpr float kFieldRankBlur = 0.35f;
        // The heaps come up faster than the layer's clouds (kHeapSteep times: whole or not at
        // all, where a slower one would stand thin as a pin), so their ranks are smoothed wider.
        constexpr float kHeapSteep = 8.f;           // match Clouds.sh CLOUD_FIELD_HEAP_STEEP
        constexpr float kHeapRankBlur = 1.f;
        // The rank map's cloud centres: this many units from one end of a texel's range to the
        // other (match Clouds.sh CLOUD_FIELD_CENTRE).
        constexpr float kFieldCentreRange = 4.f;
        // Noise::Apart: this many units from none to the most it holds (match Clouds.sh
        // CLOUD_FIELD_APART).
        constexpr float kFieldApartRange = 1.f;
        constexpr int kFieldOffsets = 33;           // Noise::LayerOffsets, HeapOffsets
        // The high deck's picture (Noise::High): cirrus fibres drawn out along +x, and ripples.
        constexpr int kHighSize = 1024;
        constexpr float kHighTile = 48.f;           // km it covers as the deck's broad fibres (match Clouds.sh CLOUD_HIGH_TILE)
        // The weather map moves the offset this much either way (units), and the clearing round
        // the viewer takes this much off it.
        constexpr float kFieldVariation = 0.22f;
        constexpr float kFieldClearing = 1.2f;
        constexpr float kFieldClearingReach = 1.6f; // match Clouds.sh CLOUD_FIELD_CLEARING_REACH
        // The heaps' clearing (match Clouds.sh CLOUD_HEAP_*): units from where a heap stands to
        // the furthest of it, units past the clearing over which they come back, and what is
        // added to the ranks of those inside.
        constexpr float kHeapSpread = 0.8f;
        constexpr float kHeapClearingFade = 1.2f;
        constexpr float kHeapClearingRank = 1.5f;
        // The weather map's warp: clouds are read up to this far (km) from where they stand.
        constexpr float kFieldWarp = 0.9f;
        // The erosion that carves the forms (Clouds.sh cloudDensity), on average, and the depth
        // over which a cloud thickens from its surface in (km).
        constexpr float kCloudErosion = 0.03f;
        constexpr float kCloudSoftness = 0.03f;
        constexpr float kHighCloudOpacity = 0.85f;  // match Clouds.sh (CLOUD_HIGH_OPACITY)
        // How much of the sun's light on the scene the high deck takes at its thickest.
        constexpr float kHighCloudShade = 0.6f;

        // Real angular radii (radians); the settings scale them.
        constexpr float kSunRadius = 0.004654f;
        constexpr float kMoonRadius = 0.004520f;
        // Sunlight outside the atmosphere in engine units: about 3 at noon on the ground, what the
        // scene lighting is balanced for.
        constexpr float kSunIlluminance = 3.4f;
        // Sun disc luminance per unit illuminance (a real disc is ~10^4 times brighter still).
        constexpr float kSunDiscLuminance = 12.f;
        // A full moon's light relative to the sun's, and its disc luminance. Art directed: real
        // moonlight is ~1/400000 of sunlight, which no fixed exposure could show next to daylight.
        constexpr float kMoonIlluminance = 0.06f;
        constexpr float kMoonDiscLuminance = 1.6f;
        // Scene moonlight is lifted for a fixed exposure. Scattering keeps a much lower level so
        // that the moon doesn't turn surrounding clouds and haze into a second daylight sky.
        constexpr float kMoonScattering = 0.06f;
        constexpr float kMoonTint[3] = { 0.62f, 0.78f, 1.f };
        // Art scales on the light the air and the clouds scatter. A clean-air model (and the octave
        // approximation of the clouds' multiple scattering) comes out darker than real skies next to
        // sunlit ground: real air carries more aerosols and clouds scatter many more times.
        constexpr float kSkyBrightness = 2.5f;
        constexpr float kCloudBrightness = 2.6f;
        // The sun's light is lifted as it sets, standing in for the eye adapting at dusk: at a fixed
        // exposure the twilight sky would be black within minutes of sunset.
        constexpr float kTwilightLift = 6.f;
        constexpr float kGroundAlbedo = 0.3f;      // for the light the air scatters more than once (the ground's own colour is the settings')
        // How much of the sun's light an overcast takes off the ground under it.
        constexpr float kGroundCloudShade = 0.75f;
        // Night sky levels sit just above the tonemapper's toe (ACES clips below ~0.0035).
        constexpr float kNightGlow = 0.005f;
        constexpr float kMilkyWayBrightness = 0.1f;

        constexpr float kCloudExtinction = 60.f;   // per km at full density
        constexpr float kCloudEvolution = 0.0015f; // km of shape drift per second
        constexpr float kCloudAmbient = 2.f;
        // The camera's clouds at the standard quality are CloudLevels' own defaults: 128
        // iterations at most (Clouds.sh CLOUD_FULL_STEPS: fewer march coarser) and 5 samples
        // toward a light. An environment probe's are coarser:
        constexpr float kCloudCaptureSteps = 40.f;
        constexpr float kCloudCaptureLightSteps = 4.f;
        // And at the most quality (CloudLevels::For; ProceduralSkySettings::CloudQuality 4).
        // Finer steps are the dear part and show the least (in an RTX 4090's 5120x1440 frame
        // over a cloud sea, steps half as long cost 2 ms more than these and looked the same in
        // a still), so the steps only come down a quarter; the iterations go up by more than
        // that makes up for, because a ray along a cloud sea's tops runs out of the standard's
        // and shows the sky through the cloud where it stopped.
        constexpr float kCloudMostQuality = 4.f;
        constexpr float kCloudFinestSteps = 192.f;         // (Clouds.sh CLOUD_MOST_STEPS is the shader's ceiling)
        constexpr float kCloudFinestStepLength = 0.75f;
        // The lighting is the cheap part (all of it, at the standard's resolution, added 4% to
        // the pass) and shows the most: every billow shaded by the ones beside it. All of it
        // by kCloudLitQuality.
        constexpr float kCloudLitQuality = 2.f;
        constexpr float kCloudFinestLightSteps = 8.f;      // (CLOUD_MOST_LIGHT_STEPS)
        constexpr float kCloudFinestCarvedLightSteps = 4.f;
        constexpr float kCloudFinestLightStepGrowth = 1.8f;
        constexpr float kCloudFinestDistance = 14.f;
        constexpr float kCloudMaxDistance = 120.f; // km marched at most
        // Cumulonimbus (Convection): the heaps' forms this tall (km from the cloud base to the
        // tallest tower's top), none nearer the viewer than kTowerNearest.
        constexpr float kTowerHeight = 10.f;
        constexpr float kTowerNearest = 14.f;
        // How much air far clouds stand in (Clouds.sh cloudFinish): more than there is, as the
        // sky's own brightness is more than clean air's, and for the depth it gives a cloudscape.
        constexpr float kCloudHaze = 1.6f;
        // A newly marched sample's share of its pixel (each pixel is marched one frame in four).
        constexpr float kCloudHistoryWeight = 0.3f;
        // A sky that jumps (other weather, the viewer somewhere else) has its history dropped
        // as at a camera cut: a jump is a 0..1 setting or a height (km) further than this from
        // last frame's.
        constexpr float kCloudJumpSetting = 0.05f;
        constexpr float kCloudJumpHeight = 0.05f;
        constexpr float kCloudJumpTravel = 1.f;    // km over the ground
        // The pixels between a frame's marched samples take this share of what the samples
        // have changed by (CloudResolve.frag), and up to kCloudChangeShare while the sky is
        // changing fast under the picture (RenderClouds): at its fastest with a light turning
        // this far in a frame (radians), a 0..1 setting moving this much, or the viewer
        // travelling through this angle (radians) across cloud no nearer than
        // kCloudChangeNearest (km).
        constexpr float kCloudHistoryShare = 0.1f;
        constexpr float kCloudChangeShare = 0.25f;
        constexpr float kCloudChangeLight = 0.009f;
        constexpr float kCloudChangeSetting = 0.01f;
        constexpr float kCloudChangeTravel = 0.006f;
        constexpr float kCloudChangeNearest = 0.25f;
        // A camera cut, for the clouds' history (RenderClouds): this much further in a frame
        // (metres) than it was already travelling, and that share of its speed again (a frame
        // is never as long as the last), or turned more than this (cosine: 12 degrees).
        constexpr float kCloudCutTravel = 2.f;
        constexpr float kCloudCutSwerve = 0.5f;
        // After one, a marched sample's share of its pixel, and for how many frames.
        constexpr float kCloudCutWeight = 0.6f;
        constexpr uint32_t kCloudCutFrames = 8;
        constexpr float kCloudCutTurn = 0.978f;
        // The sun's cloud shadow map: how much ground it covers round the camera (km), and how
        // high the sun has to stand for it (lower, a cloud's shadow falls further off than the
        // map reaches, and the sun's light is shaded the same everywhere instead).
        constexpr float kCloudShadowWidth = 8.f;
        constexpr float kCloudShadowSunRise = 0.1f;

        constexpr uint64_t kClamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

        float Smoothstep( float InEdge0, float InEdge1, float InValue )
        {
            const float t = std::clamp( ( InValue - InEdge0 ) / ( InEdge1 - InEdge0 ), 0.f, 1.f );
            return t * t * ( 3.f - 2.f * t );
        }

        float Luminance( const bx::Vec3& InColor )
        {
            return InColor.x * 0.2126f + InColor.y * 0.7152f + InColor.z * 0.0722f;
        }

        bx::Vec3 Scale( const bx::Vec3& InA, const bx::Vec3& InB )
        {
            return { InA.x * InB.x, InA.y * InB.y, InA.z * InB.z };
        }

        uint64_t Mix( uint64_t InHash, uint64_t InValue )
        {
            return InHash ^ ( InValue + 0x9e3779b97f4a7c15ULL + ( InHash << 6 ) + ( InHash >> 2 ) );
        }

        uint64_t Quantize( float InValue, float InSteps )
        {
            return static_cast<uint64_t>( static_cast<int64_t>( std::lround( InValue * InSteps ) ) );
        }

        void DestroyIfValid( bgfx::TextureHandle& InHandle )
        {
            if( bgfx::isValid( InHandle ) )
            {
                bgfx::destroy( InHandle );
            }
            InHandle = BGFX_INVALID_HANDLE;
        }

        void DestroyIfValid( bgfx::FrameBufferHandle& InHandle )
        {
            if( bgfx::isValid( InHandle ) )
            {
                bgfx::destroy( InHandle );
            }
            InHandle = BGFX_INVALID_HANDLE;
        }

        void DestroyIfValid( bgfx::UniformHandle& InHandle )
        {
            if( bgfx::isValid( InHandle ) )
            {
                bgfx::destroy( InHandle );
            }
            InHandle = BGFX_INVALID_HANDLE;
        }

        void SetupFullscreenView( bgfx::ViewId InView, bgfx::FrameBufferHandle InTarget, uint16_t InWidth, uint16_t InHeight )
        {
            float ortho[16];
            bx::mtxOrtho( ortho, 0.f, 1.f, 1.f, 0.f, 0.f, 100.f, 0.f, bgfx::getCaps()->homogeneousDepth );
            bgfx::setViewFrameBuffer( InView, InTarget );
            bgfx::setViewRect( InView, 0, 0, InWidth, InHeight );
            bgfx::setViewTransform( InView, nullptr, ortho );
            bgfx::touch( InView );
        }

        void SubmitFullscreen( bgfx::ViewId InView, const ShaderCommand& InProgram )
        {
            bgfx::setState( BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A );
            screenSpaceQuad( 1.f, 1.f, 0.f, bgfx::getCaps()->originBottomLeft );
            bgfx::submit( InView, InProgram.GetProgram() );
        }

        // --- Atmosphere on the CPU (the light the sun and moon cast on the scene) ---------------

        void AtmosphereExtinction( float InAltitude, float InAerosol, float OutExtinction[3] )
        {
            const float h = std::max( InAltitude, 0.f );
            const float rayleigh = std::exp( -h / 8.f );
            const float mie = std::exp( -h / 1.2f ) * InAerosol;
            const float ozone = std::max( 0.f, 1.f - std::abs( h - 25.f ) / 15.f );
            OutExtinction[0] = 5.802e-3f * rayleigh + 4.44e-3f * mie + 0.650e-3f * ozone;
            OutExtinction[1] = 13.558e-3f * rayleigh + 4.44e-3f * mie + 1.881e-3f * ozone;
            OutExtinction[2] = 33.1e-3f * rayleigh + 4.44e-3f * mie + 0.085e-3f * ozone;
        }

        // --- Celestial positions ---------------------------------------------------------------

        bx::Vec3 Equatorial( float InRightAscension, float InDeclination )
        {
            return { std::cos( InDeclination ) * std::cos( InRightAscension ), std::cos( InDeclination ) * std::sin( InRightAscension ), std::sin( InDeclination ) };
        }

        // A point on the ecliptic (latitude 0) to right ascension and declination.
        void EclipticToEquatorial( float InLongitude, float& OutRightAscension, float& OutDeclination )
        {
            constexpr float kObliquity = 23.44f * kDegrees;
            OutRightAscension = std::atan2( std::cos( kObliquity ) * std::sin( InLongitude ), std::cos( InLongitude ) );
            OutDeclination = std::asin( std::sin( kObliquity ) * std::sin( InLongitude ) );
        }

        // --- Cloud noise ---------------------------------------------------------------------

        uint32_t Hash( uint32_t x )
        {
            x ^= x >> 16;
            x *= 0x7feb352dU;
            x ^= x >> 15;
            x *= 0x846ca68bU;
            x ^= x >> 16;
            return x;
        }

        uint32_t Hash( int x, int y, int z, uint32_t InSeed )
        {
            return Hash( static_cast<uint32_t>( x ) * 73856093U ^ Hash( static_cast<uint32_t>( y ) * 19349663U ^ Hash( static_cast<uint32_t>( z ) * 83492791U ^ InSeed ) ) );
        }

        float HashFloat( int x, int y, int z, uint32_t InSeed )
        {
            return static_cast<float>( Hash( x, y, z, InSeed ) >> 8 ) * ( 1.f / 16777216.f );
        }

        int Wrap( int InValue, int InPeriod )
        {
            return ( ( InValue % InPeriod ) + InPeriod ) % InPeriod;
        }

        float Remap( float InValue, float InLow, float InHigh )
        {
            return ( InValue - InLow ) / std::max( InHigh - InLow, 1e-4f );
        }

        // Tiling Worley (cellular) noise: one feature point per cell of a period^3 grid; 1 on a point,
        // 0 a cell or more away. Coordinates are 0..1 per tile.
        class Worley
        {
        public:
            Worley( int InPeriod, uint32_t InSeed )
                : m_period( InPeriod )
                , m_points( static_cast<size_t>( InPeriod ) * InPeriod * InPeriod * 3 )
            {
                for( int z = 0; z < InPeriod; ++z )
                {
                    for( int y = 0; y < InPeriod; ++y )
                    {
                        for( int x = 0; x < InPeriod; ++x )
                        {
                            float* point = &m_points[( ( static_cast<size_t>( z ) * InPeriod + y ) * InPeriod + x ) * 3];
                            point[0] = HashFloat( x, y, z, InSeed );
                            point[1] = HashFloat( x, y, z, InSeed + 1 );
                            point[2] = HashFloat( x, y, z, InSeed + 2 );
                        }
                    }
                }
            }

            // InRound: domes instead of cones (the squared distance), which is what a billow is.
            float Sample( float u, float v, float w, bool InRound = false ) const
            {
                const float px = u * m_period;
                const float py = v * m_period;
                const float pz = w * m_period;
                const int cx = static_cast<int>( std::floor( px ) );
                const int cy = static_cast<int>( std::floor( py ) );
                const int cz = static_cast<int>( std::floor( pz ) );
                float nearest = 1e9f;
                for( int dz = -1; dz <= 1; ++dz )
                {
                    for( int dy = -1; dy <= 1; ++dy )
                    {
                        for( int dx = -1; dx <= 1; ++dx )
                        {
                            const int x = cx + dx;
                            const int y = cy + dy;
                            const int z = cz + dz;
                            const float* point = &m_points[( ( static_cast<size_t>( Wrap( z, m_period ) ) * m_period + Wrap( y, m_period ) ) * m_period + Wrap( x, m_period ) ) * 3];
                            const float ex = static_cast<float>( x ) + point[0] - px;
                            const float ey = static_cast<float>( y ) + point[1] - py;
                            const float ez = static_cast<float>( z ) + point[2] - pz;
                            nearest = std::min( nearest, ex * ex + ey * ey + ez * ez );
                        }
                    }
                }
                return InRound ? std::max( 1.f - nearest * 1.2f, 0.f ) : 1.f - std::min( std::sqrt( nearest ), 1.f );
            }

        private:
            int m_period;
            std::vector<float> m_points;
        };

        float Fade( float t )
        {
            return t * t * t * ( t * ( t * 6.f - 15.f ) + 10.f );
        }

        float Gradient( uint32_t InHash, float x, float y, float z )
        {
            switch( InHash & 15 )
            {
            case 0: return x + y;
            case 1: return -x + y;
            case 2: return x - y;
            case 3: return -x - y;
            case 4: return x + z;
            case 5: return -x + z;
            case 6: return x - z;
            case 7: return -x - z;
            case 8: return y + z;
            case 9: return -y + z;
            case 10: return y - z;
            case 11: return -y - z;
            case 12: return x + y;
            case 13: return -x + y;
            case 14: return -y + z;
            default: return -y - z;
            }
        }

        // Tiling gradient (Perlin) noise, about -1..1, InPeriod lattice cells per tile.
        float Perlin( float u, float v, float w, int InPeriod, uint32_t InSeed )
        {
            const float px = u * InPeriod;
            const float py = v * InPeriod;
            const float pz = w * InPeriod;
            const int x0 = static_cast<int>( std::floor( px ) );
            const int y0 = static_cast<int>( std::floor( py ) );
            const int z0 = static_cast<int>( std::floor( pz ) );
            const float fx = px - static_cast<float>( x0 );
            const float fy = py - static_cast<float>( y0 );
            const float fz = pz - static_cast<float>( z0 );
            float corners[8];
            for( int i = 0; i < 8; ++i )
            {
                const int dx = i & 1;
                const int dy = ( i >> 1 ) & 1;
                const int dz = i >> 2;
                const uint32_t hash = Hash( Wrap( x0 + dx, InPeriod ), Wrap( y0 + dy, InPeriod ), Wrap( z0 + dz, InPeriod ), InSeed );
                corners[i] = Gradient( hash, fx - static_cast<float>( dx ), fy - static_cast<float>( dy ), fz - static_cast<float>( dz ) );
            }
            const float sx = Fade( fx );
            const float sy = Fade( fy );
            const float sz = Fade( fz );
            const float x00 = corners[0] + sx * ( corners[1] - corners[0] );
            const float x10 = corners[2] + sx * ( corners[3] - corners[2] );
            const float x01 = corners[4] + sx * ( corners[5] - corners[4] );
            const float x11 = corners[6] + sx * ( corners[7] - corners[6] );
            const float y0v = x00 + sy * ( x10 - x00 );
            const float y1v = x01 + sy * ( x11 - x01 );
            return y0v + sz * ( y1v - y0v );
        }

        float PerlinFbm( float u, float v, float w, int InPeriod, int InOctaves, uint32_t InSeed )
        {
            float sum = 0.f;
            float amplitude = 1.f;
            float total = 0.f;
            for( int octave = 0; octave < InOctaves; ++octave )
            {
                sum += Perlin( u, v, w, InPeriod << octave, InSeed + static_cast<uint32_t>( octave ) ) * amplitude;
                total += amplitude;
                amplitude *= 0.5f;
            }
            return sum / total;
        }

        // Remaps values so their histogram is flat: thresholding at t then keeps a fraction 1 - t,
        // which is what the cloud coverage relies on.
        void Equalize( std::vector<float>& InOutValues )
        {
            if( InOutValues.empty() )
            {
                return;
            }
            const auto range = std::minmax_element( InOutValues.begin(), InOutValues.end() );
            const float low = *range.first;
            const float scale = 1.f / std::max( *range.second - low, 1e-6f );
            constexpr int kBins = 4096;
            auto bin = [&]( float InValue ) { return std::clamp( static_cast<int>( ( InValue - low ) * scale * kBins ), 0, kBins - 1 ); };
            std::vector<uint32_t> histogram( kBins, 0 );
            for( float value : InOutValues )
            {
                ++histogram[bin( value )];
            }
            std::vector<float> cumulative( kBins );
            uint64_t running = 0;
            const double count = static_cast<double>( InOutValues.size() );
            for( int i = 0; i < kBins; ++i )
            {
                cumulative[i] = static_cast<float>( ( static_cast<double>( running ) + histogram[i] * 0.5 ) / count );
                running += histogram[i];
            }
            for( float& value : InOutValues )
            {
                value = cumulative[bin( value )];
            }
        }

        uint8_t ToByte( float InValue )
        {
            return static_cast<uint8_t>( std::clamp( InValue, 0.f, 1.f ) * 255.f + 0.5f );
        }

        uint16_t ToWord( float InValue )
        {
            return static_cast<uint16_t>( std::clamp( InValue, 0.f, 1.f ) * 65535.f + 0.5f );
        }

        // The noise slices on the background lane (ME-319): the noise task works through them while
        // free lane threads help. Never the job workers: a slice takes milliseconds and would land in
        // a frame's job waits during loading.
        template<typename Fn>
        void ParallelFor( int InCount, const Fn& InFn )
        {
            Jobs::BackgroundLane::Get().ParallelFor( "DynamicSky::NoiseSlices", static_cast<uint32_t>( InCount ), [&InFn]( uint32_t i ) { InFn( static_cast<int>( i ) ); } );
        }

        // --- Cloud forms ---------------------------------------------------------------------
        // A cumulus is bubbles of rising air: a mound of them side by side on the cloud base (their
        // undersides are cut off flat there), turrets of smaller ones climbing from the mound, and
        // smaller ones still budding from the flanks. Everything is in units of the tallest cloud.

        struct Puff
        {
            float X, Y, Z;      // centre: Y above the cloud base
            float Radius;
            float Shift;        // its cloud's rank times kFieldGrowth
            float CentreX, CentreZ;     // where its cloud stands
        };

        struct Random
        {
            uint32_t State;
            float Next()
            {
                State = Hash( State + 0x9e3779b9U );
                return static_cast<float>( State >> 8 ) * ( 1.f / 16777216.f );
            }
            float Range( float InLow, float InHigh ) { return InLow + ( InHigh - InLow ) * Next(); }
        };

        // A turret: tier on tier of bubbles round an axis that wanders as it climbs, each tier a
        // little narrower, the last a crown as broad as its tier (a dome, not a spire).
        void GrowTurret( std::vector<Puff>& OutPuffs, Random& InRandom, float InX, float InZ, float InWidth, float InHeight, float InShift )
        {
            const float taper = InRandom.Range( 0.6f, 0.9f );
            float axisX = InX;
            float axisZ = InZ;
            float level = 0.f;
            for( int tier = 0; tier < 40; ++tier )
            {
                const float width = InWidth * ( 1.f - ( 1.f - taper ) * level / InHeight );
                float size = std::min( width * InRandom.Range( 0.4f, 0.56f ), InHeight * 0.5f );
                if( level + size * 1.6f >= InHeight )
                {
                    // The crown: its top is the turret's.
                    size = std::max( std::min( width * 0.72f, InHeight - level ), InHeight * 0.1f );
                    OutPuffs.push_back( { axisX, InHeight - size, axisZ, size, InShift } );
                    break;
                }
                const int bubbles = 4 + static_cast<int>( InRandom.Next() * 3.f );
                float mean = 0.f;
                for( int i = 0; i < bubbles; ++i )
                {
                    const float radius = size * InRandom.Range( 0.75f, 1.f );
                    const float angle = InRandom.Range( 0.f, 2.f * kPi );
                    const float away = std::sqrt( InRandom.Next() ) * std::max( width - radius * 0.85f, 0.f );
                    // (The lowest sit on the base, part of them under it: it cuts them off flat.)
                    const float y = tier == 0 ? radius * InRandom.Range( -0.2f, 0.3f ) : level + radius * InRandom.Range( 0.f, 0.5f );
                    OutPuffs.push_back( { axisX + std::cos( angle ) * away, y, axisZ + std::sin( angle ) * away, radius, InShift } );
                    mean += radius / static_cast<float>( bubbles );
                }
                level += mean * InRandom.Range( 0.55f, 0.85f );
                const float drift = InRandom.Range( 0.f, 2.f * kPi );
                const float lean = width * InRandom.Range( 0.f, 0.16f );
                axisX += std::cos( drift ) * lean;
                axisZ += std::sin( drift ) * lean;
            }
        }

        // A cumulus: a low mound of bubbles over its footprint, and standing in it the turrets,
        // the tallest about its middle and lower ones about that one. A wide low cloud comes out
        // a mound with a few domes on it, a tall one a massif with more than one summit
        // (InSummits more of them than the one to three it would have: for the broadest).
        void GrowCumulus( std::vector<Puff>& OutPuffs, Random& InRandom, float InX, float InZ, float InFootprint, float InHeight, float InShift, int InSummits )
        {
            const size_t first = OutPuffs.size();
            const float heading = InRandom.Range( 0.f, 2.f * kPi );
            const float stretch = std::sqrt( InRandom.Range( 1.f, 1.7f ) );
            auto place = [&]( float InAway, float& OutX, float& OutZ ) {
                const float angle = InRandom.Range( 0.f, 2.f * kPi );
                const float along = std::cos( angle ) * InAway * stretch;
                const float across = std::sin( angle ) * InAway / stretch;
                OutX = InX + along * std::cos( heading ) - across * std::sin( heading );
                OutZ = InZ + along * std::sin( heading ) + across * std::cos( heading );
            };
            const int mound = 5 + static_cast<int>( InRandom.Next() * 4.f );
            for( int i = 0; i < mound; ++i )
            {
                float x, z;
                place( std::sqrt( InRandom.Next() ) * InFootprint * 0.7f, x, z );
                const float radius = std::min( InFootprint * InRandom.Range( 0.3f, 0.48f ), InHeight * 0.6f );
                OutPuffs.push_back( { x, radius * InRandom.Range( -0.25f, 0.25f ), z, radius, InShift } );
            }
            const int turrets = 1 + InSummits + static_cast<int>( InRandom.Next() * 3.f );
            for( int i = 0; i < turrets; ++i )
            {
                float x = InX;
                float z = InZ;
                if( i > 0 )
                {
                    place( InFootprint * InRandom.Range( 0.3f, 0.62f ), x, z );
                }
                else
                {
                    place( InFootprint * InRandom.Range( 0.f, 0.25f ), x, z );
                }
                const float height = i == 0 ? InHeight : InHeight * InRandom.Range( 0.45f, 0.85f );
                const float width = InFootprint * ( i == 0 ? InRandom.Range( 0.5f, 0.72f ) : InRandom.Range( 0.36f, 0.56f ) );
                GrowTurret( OutPuffs, InRandom, x, z, width, height, InShift );
            }
            // Buds on the flanks.
            const size_t body = OutPuffs.size() - first;
            for( size_t i = 0; i < body; ++i )
            {
                const Puff from = OutPuffs[first + static_cast<size_t>( InRandom.Next() * static_cast<float>( body ) ) % body];
                const float radius = from.Radius * InRandom.Range( 0.35f, 0.6f );
                const float angle = InRandom.Range( 0.f, 2.f * kPi );
                const float rise = InRandom.Range( -0.1f, 0.9f );
                const float length = std::sqrt( 1.f + rise * rise );
                const float reach = from.Radius * InRandom.Range( 0.7f, 0.95f ) / length;
                const float y = from.Y + rise * reach;
                if( y + radius > InHeight )
                {
                    continue;
                }
                OutPuffs.push_back( { from.X + std::cos( angle ) * reach, y, from.Z + std::sin( angle ) * reach, radius, InShift } );
            }
            for( size_t i = first; i < OutPuffs.size(); ++i )
            {
                OutPuffs[i].CentreX = InX;
                OutPuffs[i].CentreZ = InZ;
            }
        }

        // One cumulus (at most) to each cell of an InGrid x InGrid grid over a tile InWidth wide:
        // footprints (radii) and heights between the limits, ranks between InRankLow and
        // InRankHigh, a share InChance of the cells filled.
        void ScatterCumulus( std::vector<Puff>& OutPuffs, float InWidth, int InGrid, float InFootprintLow, float InFootprintHigh, float InHeightLow, float InHeightHigh,
            float InRankLow, float InRankHigh, float InChance, uint32_t InSeed, int InSummits = 0 )
        {
            const float cell = InWidth / static_cast<float>( InGrid );
            for( int j = 0; j < InGrid; ++j )
            {
                for( int i = 0; i < InGrid; ++i )
                {
                    Random random{ Hash( i, j, 0, InSeed ) };
                    if( random.Next() > InChance )
                    {
                        continue;
                    }
                    const float size = random.Next();
                    const float x = ( static_cast<float>( i ) + random.Range( 0.1f, 0.9f ) ) * cell;
                    const float z = ( static_cast<float>( j ) + random.Range( 0.1f, 0.9f ) ) * cell;
                    const float footprint = InFootprintLow + ( InFootprintHigh - InFootprintLow ) * size;
                    const float height = ( InHeightLow + ( InHeightHigh - InHeightLow ) * size ) * random.Range( 0.85f, 1.1f );
                    GrowCumulus( OutPuffs, random, x, z, footprint, std::min( height, 1.f ) * kFieldTallest, random.Range( InRankLow, InRankHigh ) * kFieldGrowth, InSummits );
                }
            }
        }

        // Which cloud each puff belongs to, with clouds grown into one another made one: such a
        // mass then has one rank and stands in one place (the puffs' Shift and Centre are set
        // to the mass's), so whatever is decided for a cloud by either, its coming up with the
        // cover or a clearing round the viewer, takes all of the mass or none. Two clouds with
        // a rank each were cut apart along the line between them when one was there and the
        // other not. (No mass wider than kMassWidth: they would join up across the sky.)
        std::vector<uint32_t> MergeClouds( std::vector<Puff>& InOutPuffs, float InWidth )
        {
            constexpr float kOverlap = 0.6f;    // of their reaches added: nearer than that, two clouds are one
            constexpr float kMassWidth = 1.8f;  // units
            struct Cloud
            {
                float X, Z, Reach, Shift;
                uint32_t Mass;
            };
            std::vector<Cloud> clouds;
            std::vector<uint32_t> of( InOutPuffs.size() );
            for( size_t i = 0; i < InOutPuffs.size(); ++i )
            {
                const Puff& puff = InOutPuffs[i];
                if( clouds.empty() || puff.CentreX != clouds.back().X || puff.CentreZ != clouds.back().Z )
                {
                    clouds.push_back( { puff.CentreX, puff.CentreZ, 0.f, puff.Shift, static_cast<uint32_t>( clouds.size() ) } );
                }
                Cloud& cloud = clouds.back();
                cloud.Reach = std::max( cloud.Reach, std::sqrt( ( puff.X - cloud.X ) * ( puff.X - cloud.X ) + ( puff.Z - cloud.Z ) * ( puff.Z - cloud.Z ) ) + puff.Radius );
                of[i] = static_cast<uint32_t>( clouds.size() - 1 );
            }
            auto apart = [InWidth]( const Cloud& InA, const Cloud& InB, float& OutX, float& OutZ ) {
                OutX = InB.X - InA.X;
                OutZ = InB.Z - InA.Z;
                OutX -= InWidth * std::round( OutX / InWidth );
                OutZ -= InWidth * std::round( OutZ / InWidth );
                return std::sqrt( OutX * OutX + OutZ * OutZ );
            };
            // How wide a mass of these clouds would be: across the two of them furthest apart.
            auto width = [&]( uint32_t InMassA, uint32_t InMassB ) {
                float widest = 0.f;
                for( const Cloud& a : clouds )
                {
                    if( a.Mass != InMassA && a.Mass != InMassB ) continue;
                    for( const Cloud& b : clouds )
                    {
                        if( b.Mass != InMassA && b.Mass != InMassB ) continue;
                        float dx, dz;
                        widest = std::max( widest, apart( a, b, dx, dz ) + a.Reach + b.Reach );
                    }
                }
                return widest;
            };
            for( size_t i = 0; i < clouds.size(); ++i )
            {
                for( size_t j = i + 1; j < clouds.size(); ++j )
                {
                    float dx, dz;
                    if( clouds[i].Mass != clouds[j].Mass && apart( clouds[i], clouds[j], dx, dz ) < ( clouds[i].Reach + clouds[j].Reach ) * kOverlap
                        && width( clouds[i].Mass, clouds[j].Mass ) <= kMassWidth )
                    {
                        const uint32_t from = clouds[j].Mass;
                        const uint32_t to = clouds[i].Mass;
                        for( Cloud& cloud : clouds )
                        {
                            if( cloud.Mass == from ) cloud.Mass = to;
                        }
                    }
                }
            }
            // Each mass stands where its clouds do on average (the big ones most), with the
            // rank of its biggest.
            std::vector<Cloud> masses( clouds.size(), Cloud{ 0.f, 0.f, 0.f, 0.f, 0 } );
            std::vector<float> weights( clouds.size(), 0.f );
            for( const Cloud& cloud : clouds )
            {
                const Cloud& first = clouds[cloud.Mass];
                float dx, dz;
                apart( first, cloud, dx, dz );
                const float weight = cloud.Reach * cloud.Reach;
                Cloud& mass = masses[cloud.Mass];
                mass.X += ( first.X + dx ) * weight;
                mass.Z += ( first.Z + dz ) * weight;
                weights[cloud.Mass] += weight;
                if( cloud.Reach > mass.Reach )
                {
                    mass.Reach = cloud.Reach;
                    mass.Shift = cloud.Shift;
                }
            }
            for( size_t i = 0; i < InOutPuffs.size(); ++i )
            {
                const uint32_t mass = clouds[of[i]].Mass;
                InOutPuffs[i].CentreX = masses[mass].X / weights[mass];
                InOutPuffs[i].CentreZ = masses[mass].Z / weights[mass];
                InOutPuffs[i].Shift = masses[mass].Shift;
                of[i] = mass;
            }
            return of;
        }

        // The puffs as a volume (kFieldSize x kFieldHeight x kFieldSize, x fastest, then height):
        // for each texel the most of radius - distance over them (units, tiling across), and in
        // OutWinner which puff that was.
        std::vector<float> BakeField( const std::vector<Puff>& InPuffs, float InWidth, std::vector<uint32_t>& OutWinner )
        {
            constexpr int kCell = 16;
            const int cellsX = kFieldSize / kCell;
            const int cellsY = kFieldHeight / kCell;
            const float texel = InWidth / static_cast<float>( kFieldSize );
            const float texelY = kFieldSpan / static_cast<float>( kFieldHeight );
            const float halfDiagonal = 0.5f * static_cast<float>( kCell ) * std::sqrt( 2.f * texel * texel + texelY * texelY );
            std::vector<float> field( static_cast<size_t>( kFieldSize ) * kFieldHeight * kFieldSize, -1e3f );
            OutWinner.assign( field.size(), 0 );
            auto value = [InWidth]( const Puff& InPuff, float x, float y, float z ) {
                float dx = x - InPuff.X;
                float dz = z - InPuff.Z;
                dx -= InWidth * std::round( dx / InWidth );
                dz -= InWidth * std::round( dz / InWidth );
                const float dy = y - InPuff.Y;
                return InPuff.Radius - std::sqrt( dx * dx + dy * dy + dz * dz );
            };
            ParallelFor( cellsX, [&]( int cz ) {
                std::vector<const Puff*> near;
                for( int cy = 0; cy < cellsY; ++cy )
                {
                    for( int cx = 0; cx < cellsX; ++cx )
                    {
                        // Only the puffs that can be the nearest somewhere in the cell.
                        const float x = ( static_cast<float>( cx ) + 0.5f ) * kCell * texel;
                        const float y = kFieldBottom + ( static_cast<float>( cy ) + 0.5f ) * kCell * texelY;
                        const float z = ( static_cast<float>( cz ) + 0.5f ) * kCell * texel;
                        float best = -1e9f;
                        for( const Puff& puff : InPuffs )
                        {
                            best = std::max( best, value( puff, x, y, z ) );
                        }
                        near.clear();
                        for( const Puff& puff : InPuffs )
                        {
                            if( value( puff, x, y, z ) >= best - 2.f * halfDiagonal )
                            {
                                near.push_back( &puff );
                            }
                        }
                        for( int k = cz * kCell; k < ( cz + 1 ) * kCell; ++k )
                        {
                            for( int j = cy * kCell; j < ( cy + 1 ) * kCell; ++j )
                            {
                                const size_t row = ( static_cast<size_t>( k ) * kFieldHeight + j ) * kFieldSize;
                                for( int i = cx * kCell; i < ( cx + 1 ) * kCell; ++i )
                                {
                                    float most = -1e9f;
                                    const Puff* winner = InPuffs.data();
                                    for( const Puff* puff : near )
                                    {
                                        const float depth = value( *puff, ( static_cast<float>( i ) + 0.5f ) * texel, kFieldBottom + ( static_cast<float>( j ) + 0.5f ) * texelY, ( static_cast<float>( k ) + 0.5f ) * texel );
                                        if( depth > most )
                                        {
                                            most = depth;
                                            winner = puff;
                                        }
                                    }
                                    field[row + i] = most;
                                    OutWinner[row + i] = static_cast<uint32_t>( winner - InPuffs.data() );
                                }
                            }
                        }
                    }
                }
            } );
            return field;
        }

        // What a cover does to a kind of cloud. The rank map (kFieldSize^2 RGBA16: OutRank's
        // channel InChannel, 0..1 of kFieldGrowth) says how much the cloud over each point has
        // shrunk with no cover at all: a cover's offset (OutOffsets, units) gives that much back,
        // at most all of it, so the clouds come up one after another and grow to the size they
        // were made (InSteep times faster than that: whole or not at all). Past the cover they
        // have at full size (InMost of the 0..1 setting reaches it; the rest, if any, goes on to
        // an overcast) the forms swell instead, by OutSwell. With InCentres the map's last two
        // channels get where the cloud over each point stands, from that point (units, over
        // kFieldCentreRange): what is decided for a cloud by where it is can then be decided the
        // same over all of it. And with InClouds (which cloud each puff belongs to: MergeClouds)
        // OutApart gets how far each point of the ground is from where another cloud's ground
        // begins (R8 over kFieldApartRange units, never more than it really is): the cover takes
        // a whole cloud away at a time, so over a cloud's own ground nothing of another is to be
        // met, and a march there can stride as far as that ground goes.
        void FieldCover( const std::vector<float>& InField, const std::vector<Puff>& InPuffs, const std::vector<uint32_t>& InWinner, float InWidth, float InMost, float InSteep, float InBlur,
            std::vector<uint16_t>& OutRank, int InChannel, bool InCentres, std::vector<float>& OutOffsets, std::vector<float>& OutSwell,
            const std::vector<uint32_t>* InClouds = nullptr, std::vector<uint8_t>* OutApart = nullptr )
        {
            const size_t count = static_cast<size_t>( kFieldSize ) * kFieldSize;
            std::vector<float> deepest( count );
            std::vector<float> rank( count );
            std::vector<uint32_t> owner( count );
            OutRank.resize( count * 4 );
            const float texelY = kFieldSpan / static_cast<float>( kFieldHeight );
            const float texel = InWidth / static_cast<float>( kFieldSize );
            for( int k = 0; k < kFieldSize; ++k )
            {
                for( int i = 0; i < kFieldSize; ++i )
                {
                    float most = -1e9f;
                    uint32_t winner = 0;
                    for( int j = 0; j < kFieldHeight; ++j )
                    {
                        const float y = kFieldBottom + ( static_cast<float>( j ) + 0.5f ) * texelY;
                        const size_t at = ( static_cast<size_t>( k ) * kFieldHeight + j ) * kFieldSize + i;
                        // (No deeper than it is above the base: the base cuts the cloud off.)
                        const float depth = std::min( InField[at], y );
                        if( y > 0.f && y < kFieldTop && depth > most )
                        {
                            most = depth;
                            winner = InWinner[at];
                        }
                    }
                    const size_t column = static_cast<size_t>( k ) * kFieldSize + i;
                    deepest[column] = most;
                    rank[column] = InPuffs.empty() ? 0.f : InPuffs[winner].Shift;
                    owner[column] = InClouds && !InPuffs.empty() ? ( *InClouds )[winner] : 0;
                    if( InCentres && !InPuffs.empty() )
                    {
                        float dx = InPuffs[winner].CentreX - ( static_cast<float>( i ) + 0.5f ) * texel;
                        float dz = InPuffs[winner].CentreZ - ( static_cast<float>( k ) + 0.5f ) * texel;
                        dx -= InWidth * std::round( dx / InWidth );
                        dz -= InWidth * std::round( dz / InWidth );
                        OutRank[column * 4 + 2] = ToWord( 0.5f + dx / kFieldCentreRange );
                        OutRank[column * 4 + 3] = ToWord( 0.5f + dz / kFieldCentreRange );
                    }
                }
            }
            // Smoothed twice over InBlur units (tiling).
            const int radius = std::max( static_cast<int>( InBlur * 0.5f / ( InWidth / static_cast<float>( kFieldSize ) ) ), 1 );
            std::vector<float> scratch( count );
            for( int pass = 0; pass < 4; ++pass )
            {
                const bool across = ( pass & 1 ) == 0;
                const std::vector<float>& from = across ? rank : scratch;
                std::vector<float>& to = across ? scratch : rank;
                for( int k = 0; k < kFieldSize; ++k )
                {
                    float sum = 0.f;
                    auto at = [&]( int InIndex ) { return across ? from[static_cast<size_t>( k ) * kFieldSize + Wrap( InIndex, kFieldSize )] : from[static_cast<size_t>( Wrap( InIndex, kFieldSize ) ) * kFieldSize + k]; };
                    for( int i = -radius; i <= radius; ++i )
                    {
                        sum += at( i );
                    }
                    for( int i = 0; i < kFieldSize; ++i )
                    {
                        ( across ? to[static_cast<size_t>( k ) * kFieldSize + i] : to[static_cast<size_t>( i ) * kFieldSize + k] ) = sum / static_cast<float>( 2 * radius + 1 );
                        sum += at( i + radius + 1 ) - at( i - radius );
                    }
                }
            }
            for( size_t i = 0; i < count; ++i )
            {
                OutRank[i * 4 + InChannel] = ToWord( rank[i] / kFieldGrowth );
            }
            if( OutApart )
            {
                // Texels to the nearest one over another cloud's ground: none at the texels
                // that have such a neighbour, and from there out by the shortest way along
                // the grid and its diagonals (swept forward and back, twice for the tiling),
                // which is never shorter than the straight one; so a little is taken off.
                constexpr float kFar = 1e6f;
                constexpr float kDiagonal = 1.41421356f;
                std::vector<float> distance( count, kFar );
                auto at = [&]( int InX, int InZ ) -> size_t { return static_cast<size_t>( Wrap( InZ, kFieldSize ) ) * kFieldSize + Wrap( InX, kFieldSize ); };
                for( int k = 0; k < kFieldSize; ++k )
                {
                    for( int i = 0; i < kFieldSize; ++i )
                    {
                        const uint32_t own = owner[at( i, k )];
                        if( owner[at( i + 1, k )] != own || owner[at( i - 1, k )] != own || owner[at( i, k + 1 )] != own || owner[at( i, k - 1 )] != own )
                        {
                            distance[at( i, k )] = 0.f;
                        }
                    }
                }
                for( int sweep = 0; sweep < 2; ++sweep )
                {
                    for( int k = 0; k < kFieldSize; ++k )
                    {
                        for( int i = 0; i < kFieldSize; ++i )
                        {
                            float& here = distance[at( i, k )];
                            here = std::min( { here, distance[at( i - 1, k )] + 1.f, distance[at( i, k - 1 )] + 1.f, distance[at( i - 1, k - 1 )] + kDiagonal, distance[at( i + 1, k - 1 )] + kDiagonal } );
                        }
                    }
                    for( int k = kFieldSize - 1; k >= 0; --k )
                    {
                        for( int i = kFieldSize - 1; i >= 0; --i )
                        {
                            float& here = distance[at( i, k )];
                            here = std::min( { here, distance[at( i + 1, k )] + 1.f, distance[at( i, k + 1 )] + 1.f, distance[at( i + 1, k + 1 )] + kDiagonal, distance[at( i - 1, k + 1 )] + kDiagonal } );
                        }
                    }
                }
                OutApart->resize( count );
                for( size_t i = 0; i < count; ++i )
                {
                    const float units = std::max( distance[i] * 0.9f - 1.f, 0.f ) * texel;
                    // (Rounded down: never further than it is.)
                    ( *OutApart )[i] = static_cast<uint8_t>( std::clamp( units / kFieldApartRange, 0.f, 1.f ) * 255.f );
                }
            }
            // A column has cloud once the offset has given back what its cloud had shrunk, less
            // how deep the full-size cloud is there (a little erosion to spare: the forms get
            // carved); a column no full-size cloud covers, once the forms have swollen that far.
            constexpr float kSpare = 0.03f;
            std::vector<float> appears;
            std::vector<float> swells;
            for( size_t i = 0; i < count; ++i )
            {
                if( deepest[i] > kSpare )
                {
                    appears.push_back( rank[i] - ( deepest[i] - kSpare ) / InSteep );
                }
                else
                {
                    swells.push_back( kSpare - deepest[i] );
                }
            }
            std::sort( appears.begin(), appears.end() );
            std::sort( swells.begin(), swells.end() );
            const float full = static_cast<float>( appears.size() ) / static_cast<float>( count );
            OutOffsets.resize( kFieldOffsets );
            OutSwell.resize( kFieldOffsets );
            for( int i = 0; i < kFieldOffsets; ++i )
            {
                const float setting = static_cast<float>( i ) / static_cast<float>( kFieldOffsets - 1 );
                const float share = setting <= InMost ? setting / InMost * full : full + ( setting - InMost ) / std::max( 1.f - InMost, 1e-4f ) * ( 1.f - full );
                if( share <= full && !appears.empty() )
                {
                    OutOffsets[i] = appears[std::min( static_cast<size_t>( share * static_cast<float>( count ) ), appears.size() - 1 )];
                    OutSwell[i] = 0.f;
                }
                else
                {
                    OutOffsets[i] = kFieldGrowth;
                    OutSwell[i] = swells.empty() ? 0.f : swells[std::min( static_cast<size_t>( ( share - full ) * static_cast<float>( count ) ), swells.size() - 1 )];
                }
            }
            OutOffsets[0] = -1.f;
        }

        // Trilinear/bilinear lookups matching the GPU's linear filtering with wrapping.
        float SampleVolume( const std::vector<uint8_t>& InData, int InSize, float u, float v, float w )
        {
            const float x = u * InSize - 0.5f;
            const float y = v * InSize - 0.5f;
            const float z = w * InSize - 0.5f;
            const int x0 = static_cast<int>( std::floor( x ) );
            const int y0 = static_cast<int>( std::floor( y ) );
            const int z0 = static_cast<int>( std::floor( z ) );
            const float fx = x - static_cast<float>( x0 );
            const float fy = y - static_cast<float>( y0 );
            const float fz = z - static_cast<float>( z0 );
            auto at = [&]( int i, int j, int k ) {
                return static_cast<float>( InData[( static_cast<size_t>( Wrap( k, InSize ) ) * InSize + Wrap( j, InSize ) ) * InSize + Wrap( i, InSize )] ) / 255.f;
            };
            auto lerp = []( float a, float b, float t ) { return a + ( b - a ) * t; };
            const float c00 = lerp( at( x0, y0, z0 ), at( x0 + 1, y0, z0 ), fx );
            const float c10 = lerp( at( x0, y0 + 1, z0 ), at( x0 + 1, y0 + 1, z0 ), fx );
            const float c01 = lerp( at( x0, y0, z0 + 1 ), at( x0 + 1, y0, z0 + 1 ), fx );
            const float c11 = lerp( at( x0, y0 + 1, z0 + 1 ), at( x0 + 1, y0 + 1, z0 + 1 ), fx );
            return lerp( lerp( c00, c10, fy ), lerp( c01, c11, fy ), fz );
        }

        // The cloud forms: a channel's depth (units) at a point, wrapping across and clamped up and
        // down, as the GPU reads them.
        float SampleField( const std::vector<uint16_t>& InData, float u, float v, float w, int InChannel )
        {
            const float x = u * kFieldSize - 0.5f;
            const float y = std::clamp( v * kFieldHeight - 0.5f, 0.f, static_cast<float>( kFieldHeight - 1 ) );
            const float z = w * kFieldSize - 0.5f;
            const int x0 = static_cast<int>( std::floor( x ) );
            const int y0 = std::min( static_cast<int>( std::floor( y ) ), kFieldHeight - 2 );
            const int z0 = static_cast<int>( std::floor( z ) );
            const float fx = x - static_cast<float>( x0 );
            const float fy = y - static_cast<float>( y0 );
            const float fz = z - static_cast<float>( z0 );
            auto at = [&]( int i, int j, int k ) {
                return static_cast<float>( InData[( ( static_cast<size_t>( Wrap( k, kFieldSize ) ) * kFieldHeight + j ) * kFieldSize + Wrap( i, kFieldSize ) ) * 2 + InChannel] ) / 65535.f;
            };
            auto lerp = []( float a, float b, float t ) { return a + ( b - a ) * t; };
            const float c00 = lerp( at( x0, y0, z0 ), at( x0 + 1, y0, z0 ), fx );
            const float c10 = lerp( at( x0, y0 + 1, z0 ), at( x0 + 1, y0 + 1, z0 ), fx );
            const float c01 = lerp( at( x0, y0, z0 + 1 ), at( x0 + 1, y0, z0 + 1 ), fx );
            const float c11 = lerp( at( x0, y0 + 1, z0 + 1 ), at( x0 + 1, y0 + 1, z0 + 1 ), fx );
            return kFieldLow + kFieldRange * lerp( lerp( c00, c10, fy ), lerp( c01, c11, fy ), fz );
        }

        // A table's value (FieldCover) for a 0..1 setting.
        float FieldTable( const std::vector<float>& InTable, float InSetting )
        {
            if( InTable.empty() )
            {
                return 0.f;
            }
            const float at = std::clamp( InSetting, 0.f, 1.f ) * static_cast<float>( InTable.size() - 1 );
            const size_t low = std::min( static_cast<size_t>( at ), InTable.size() - 2 );
            const float t = at - static_cast<float>( low );
            return InTable[low] + ( InTable[low + 1] - InTable[low] ) * t;
        }

        // The rank map (how much the cloud over a point has shrunk with no cover, units).
        float SampleRank( const std::vector<uint16_t>& InData, float u, float v, int InChannel )
        {
            const float x = u * kFieldSize - 0.5f;
            const float y = v * kFieldSize - 0.5f;
            const int x0 = static_cast<int>( std::floor( x ) );
            const int y0 = static_cast<int>( std::floor( y ) );
            const float fx = x - static_cast<float>( x0 );
            const float fy = y - static_cast<float>( y0 );
            auto at = [&]( int i, int j ) {
                return static_cast<float>( InData[( static_cast<size_t>( Wrap( j, kFieldSize ) ) * kFieldSize + Wrap( i, kFieldSize ) ) * 4 + InChannel] ) / 65535.f;
            };
            const float top = at( x0, y0 ) + ( at( x0 + 1, y0 ) - at( x0, y0 ) ) * fx;
            const float bottom = at( x0, y0 + 1 ) + ( at( x0 + 1, y0 + 1 ) - at( x0, y0 + 1 ) ) * fx;
            return ( top + ( bottom - top ) * fy ) * kFieldGrowth;
        }

        // The weather map.
        float SampleWeather( const std::vector<uint8_t>& InData, float u, float v, int InChannel )
        {
            const float x = u * kWeatherSize - 0.5f;
            const float y = v * kWeatherSize - 0.5f;
            const int x0 = static_cast<int>( std::floor( x ) );
            const int y0 = static_cast<int>( std::floor( y ) );
            const float fx = x - static_cast<float>( x0 );
            const float fy = y - static_cast<float>( y0 );
            auto at = [&]( int i, int j ) {
                return static_cast<float>( InData[( static_cast<size_t>( Wrap( j, kWeatherSize ) ) * kWeatherSize + Wrap( i, kWeatherSize ) ) * 4 + InChannel] ) / 255.f;
            };
            const float top = at( x0, y0 ) + ( at( x0 + 1, y0 ) - at( x0, y0 ) ) * fx;
            const float bottom = at( x0, y0 + 1 ) + ( at( x0 + 1, y0 + 1 ) - at( x0, y0 + 1 ) ) * fx;
            return top + ( bottom - top ) * fy;
        }
    }


    // The air in the way and the planet below the horizon, as in Atmosphere.sh.
    float ComputeDiscVisibility( float InSunRadius, float InMoonRadius, float InSeparation )
    {
        const double s = std::max<double>( InSunRadius, 1e-8 );
        const double m = std::max<double>( InMoonRadius, 0.0 );
        const double d = std::max<double>( InSeparation, 0.0 );
        if( d >= s + m ) return 1.f;
        if( d <= std::abs( s - m ) ) return static_cast<float>( std::max( 0.0, 1.0 - m * m / ( s * s ) ) );
        const double a = std::acos( std::clamp( ( d * d + s * s - m * m ) / ( 2.0 * d * s ), -1.0, 1.0 ) );
        const double b = std::acos( std::clamp( ( d * d + m * m - s * s ) / ( 2.0 * d * m ), -1.0, 1.0 ) );
        const double lens = std::sqrt( std::max( ( -d + s + m ) * ( d + s - m ) * ( d - s + m ) * ( d + s + m ), 0.0 ) );
        return static_cast<float>( std::clamp( 1.0 - ( s * s * a + m * m * b - 0.5 * lens ) / ( 3.141592653589793 * s * s ), 0.0, 1.0 ) );
    }

    float SolarEclipse::Visibility( const bx::Vec3& InWorldPosition ) const
    {
        const bx::Vec3 moon = bx::normalize( bx::sub( bx::mul( Moon, MoonDistance ), InWorldPosition ) );
        const float separation = std::atan2( bx::length( bx::cross( Sun, moon ) ), bx::dot( Sun, moon ) );
        const float radius = MoonRadius * MoonDistance / std::max( bx::length( bx::sub( bx::mul( Moon, MoonDistance ), InWorldPosition ) ), 1.f );
        return ComputeDiscVisibility( SunRadius, radius, separation );
    }

    void SolarEclipse::Uniforms( float OutSun[4], float OutMoon[4], float OutParams[4] ) const
    {
        const float sun[4] = { Sun.x, Sun.y, Sun.z, SunRadius };
        const float moon[4] = { Moon.x, Moon.y, Moon.z, MoonRadius };
        const float params[4] = { 1.f / MoonDistance, 1.f, 0.f, 0.f };
        std::copy( sun, sun + 4, OutSun );
        std::copy( moon, moon + 4, OutMoon );
        std::copy( params, params + 4, OutParams );
    }

    bx::Vec3 ComputeSkyTransmittance( float InAltitudeKm, float InMu, float InAerosol, float InRadius )
    {
        const float r = kBottomRadius + InAltitudeKm;
        const float sinHorizon = kBottomRadius / r;
        const float cosHorizon = -std::sqrt( std::max( 1.f - sinHorizon * sinHorizon, 0.f ) );
        const float radius = std::max( InRadius, 1e-4f );
        const float visible = Smoothstep( -radius, radius, InMu - cosHorizon );
        if( visible <= 0.f )
        {
            return { 0.f, 0.f, 0.f };
        }
        const float mu = std::max( InMu, cosHorizon );
        const float distance = -r * mu + std::sqrt( std::max( r * r * ( mu * mu - 1.f ) + kTopRadius * kTopRadius, 0.f ) );
        constexpr int kSteps = 40;
        const float dt = distance / kSteps;
        float depth[3] = {};
        for( int i = 0; i < kSteps; ++i )
        {
            const float t = ( static_cast<float>( i ) + 0.5f ) * dt;
            const float altitude = std::sqrt( std::max( r * r + t * t + 2.f * r * mu * t, 0.f ) ) - kBottomRadius;
            float extinction[3];
            AtmosphereExtinction( altitude, InAerosol, extinction );
            for( int c = 0; c < 3; ++c )
            {
                depth[c] += extinction[c] * dt;
            }
        }
        return { std::exp( -depth[0] ) * visible, std::exp( -depth[1] ) * visible, std::exp( -depth[2] ) * visible };
    }


    SkyCelestial ComputeSkyCelestial( const ProceduralSkySettings& InSettings )
    {
        // The sun along the ecliptic for the month; the time of day is local solar time, which sets
        // the sidereal time and so where every star is.
        SkyCelestial bodies;
        const float latitude = InSettings.Latitude * kDegrees;
        const float day = 30.44f * static_cast<float>( InSettings.Month ) + 15.f;
        const float sunLongitude = ( 280.46f + 0.9856474f * day ) * kDegrees;
        float sunRightAscension = 0.f;
        float sunDeclination = 0.f;
        EclipticToEquatorial( sunLongitude, sunRightAscension, sunDeclination );
        const float sidereal = ( InSettings.Time - 12.f ) * 15.f * kDegrees + sunRightAscension;

        // The equatorial frame's axes in the world (X east, Y up, Z north): the vernal equinox, the
        // point 90 degrees east of it on the celestial equator, and the celestial north pole.
        const float st = std::sin( sidereal );
        const float ct = std::cos( sidereal );
        const float sl = std::sin( latitude );
        const float cl = std::cos( latitude );
        bodies.Equatorial[0] = { -st, ct * cl, -ct * sl };
        bodies.Equatorial[1] = { ct, st * cl, -st * sl };
        bodies.Equatorial[2] = { 0.f, sl, cl };
        // North lies NorthOffset clockwise of +Z (seen from above): the whole sky turns with it.
        const float sn = std::sin( InSettings.NorthOffset * kDegrees );
        const float cn = std::cos( InSettings.NorthOffset * kDegrees );
        for( bx::Vec3& axis : bodies.Equatorial )
        {
            axis = { axis.x * cn + axis.z * sn, axis.y, axis.z * cn - axis.x * sn };
        }
        auto toWorld = [&bodies]( const bx::Vec3& InEquatorial ) {
            return bx::normalize( bx::add( bx::add( bx::mul( bodies.Equatorial[0], InEquatorial.x ), bx::mul( bodies.Equatorial[1], InEquatorial.y ) ), bx::mul( bodies.Equatorial[2], InEquatorial.z ) ) );
        };
        bodies.Sun = toWorld( Equatorial( sunRightAscension, sunDeclination ) );

        // The moon runs ahead of the sun along the ecliptic by its phase (full: opposite the sun).
        float moonRightAscension = 0.f;
        float moonDeclination = 0.f;
        const float moonLongitude = sunLongitude + InSettings.MoonPhase * 2.f * kPi;
        const float node = InSettings.MoonAscendingNode * kDegrees;
        const float inclination = InSettings.MoonOrbitInclination * kDegrees;
        const float argument = moonLongitude - node;
        const float x = std::cos( node ) * std::cos( argument ) - std::sin( node ) * std::sin( argument ) * std::cos( inclination );
        const float y = std::sin( node ) * std::cos( argument ) + std::cos( node ) * std::sin( argument ) * std::cos( inclination );
        const float z = std::sin( argument ) * std::sin( inclination );
        const float obliquity = 23.44f * kDegrees;
        const float eqY = y * std::cos( obliquity ) - z * std::sin( obliquity );
        const float eqZ = y * std::sin( obliquity ) + z * std::cos( obliquity );
        moonRightAscension = std::atan2( eqY, x );
        moonDeclination = std::asin( std::clamp( eqZ, -1.f, 1.f ) );
        bodies.Moon = toWorld( Equatorial( moonRightAscension, moonDeclination ) );
        const bx::Vec3 up = bx::sub( bodies.Equatorial[2], bx::mul( bodies.Moon, bx::dot( bodies.Equatorial[2], bodies.Moon ) ) );
        bodies.MoonUp = bx::length( up ) > 1e-4f ? bx::normalize( up ) : bx::Vec3{ 1.f, 0.f, 0.f };
        const float phaseAngle = kPi - std::acos( std::clamp( bx::dot( bodies.Sun, bodies.Moon ), -1.f, 1.f ) );
        bodies.MoonLitFraction = 0.5f * ( 1.f + std::cos( phaseAngle ) );
        bodies.MoonBrightness = std::max( ( std::sin( phaseAngle ) + ( kPi - phaseAngle ) * std::cos( phaseAngle ) ) / kPi, 0.f );

        bodies.GalaxyPole = toWorld( Equatorial( 192.859f * kDegrees, 27.128f * kDegrees ) );
        bodies.GalaxyCentre = toWorld( Equatorial( 266.405f * kDegrees, -28.936f * kDegrees ) );
        return bodies;
    }


    void DynamicSky::GenerateNoise( Noise& OutNoise )
    {
        // Shape: Perlin-Worley (Perlin fbm dilated by Worley cells) eroded by finer Worley octaves.
        {
            const Worley w4( 4, 11 ), w8( 8, 23 ), w16( 16, 37 ), w32( 32, 53 );
            const int n = kShapeSize;
            std::vector<float> values( static_cast<size_t>( n ) * n * n );
            ParallelFor( n, [&]( int z ) {
                for( int y = 0; y < n; ++y )
                {
                    for( int x = 0; x < n; ++x )
                    {
                        const float u = ( static_cast<float>( x ) + 0.5f ) / n;
                        const float v = ( static_cast<float>( y ) + 0.5f ) / n;
                        const float w = ( static_cast<float>( z ) + 0.5f ) / n;
                        const float perlin = PerlinFbm( u, v, w, 4, 4, 7 ) * 0.5f + 0.5f;
                        const float a = w4.Sample( u, v, w );
                        const float b = w8.Sample( u, v, w );
                        const float c = w16.Sample( u, v, w );
                        const float d = w32.Sample( u, v, w );
                        const float perlinWorley = Remap( perlin, a * 0.625f + b * 0.25f + c * 0.125f - 1.f, 1.f );
                        values[( static_cast<size_t>( z ) * n + y ) * n + x] = Remap( perlinWorley, b * 0.625f + c * 0.25f + d * 0.125f - 1.f, 1.f );
                    }
                }
            } );
            Equalize( values );
            OutNoise.Shape.resize( values.size() );
            std::transform( values.begin(), values.end(), OutNoise.Shape.begin(), ToByte );
        }

        // Detail: what carves the cloud forms. Billows (domes packed side by side, smaller ones on
        // them: r, and finer: g), wisps (the ridges of a smooth noise: b) and a smooth noise (a).
        {
            const Worley w2( 2, 71 ), w4( 4, 83 ), w8( 8, 97 ), w16( 16, 101 );
            const int n = kDetailSize;
            const size_t count = static_cast<size_t>( n ) * n * n;
            std::vector<float> channels[4];
            for( std::vector<float>& channel : channels )
            {
                channel.resize( count );
            }
            ParallelFor( n, [&]( int z ) {
                for( int y = 0; y < n; ++y )
                {
                    for( int x = 0; x < n; ++x )
                    {
                        const float u = ( static_cast<float>( x ) + 0.5f ) / n;
                        const float v = ( static_cast<float>( y ) + 0.5f ) / n;
                        const float w = ( static_cast<float>( z ) + 0.5f ) / n;
                        const size_t i = ( static_cast<size_t>( z ) * n + y ) * n + x;
                        const float b = w4.Sample( u, v, w, true );
                        const float c = w8.Sample( u, v, w, true );
                        channels[0][i] = w2.Sample( u, v, w, true ) * 0.55f + b * 0.3f + c * 0.15f;
                        channels[1][i] = b * 0.5f + c * 0.3f + w16.Sample( u, v, w, true ) * 0.2f;
                        const float ridge = 1.f - std::min( std::abs( PerlinFbm( u, v, w, 3, 3, 181 ) ) * 3.f, 1.f );
                        channels[2][i] = ridge * ( 0.55f + 0.45f * ( PerlinFbm( u, v, w, 6, 2, 187 ) * 0.5f + 0.5f ) );
                        channels[3][i] = PerlinFbm( u, v, w, 2, 3, 191 );
                    }
                }
            } );
            OutNoise.Detail.resize( count * 4 );
            for( int c = 0; c < 4; ++c )
            {
                Equalize( channels[c] );
                for( size_t i = 0; i < count; ++i )
                {
                    OutNoise.Detail[i * 4 + c] = ToByte( channels[c][i] );
                }
            }
        }

        // Weather: where the layer's clouds come thicker and thinner (r) and the heaps' (g), over
        // tens of kilometres, and a warp (b, a): the cloud forms tile every few kilometres, and
        // are read pushed about by it so no two tiles of them look alike.
        {
            const int n = kWeatherSize;
            const size_t count = static_cast<size_t>( n ) * n;
            std::vector<float> channels[4];
            for( std::vector<float>& channel : channels )
            {
                channel.resize( count );
            }
            ParallelFor( n, [&]( int y ) {
                for( int x = 0; x < n; ++x )
                {
                    const float u = ( static_cast<float>( x ) + 0.5f ) / n;
                    const float v = ( static_cast<float>( y ) + 0.5f ) / n;
                    const size_t i = static_cast<size_t>( y ) * n + x;
                    channels[0][i] = PerlinFbm( u, v, 0.37f, 5, 3, 151 );
                    channels[1][i] = PerlinFbm( u, v, 0.71f, 4, 3, 173 );
                    channels[2][i] = PerlinFbm( u, v, 0.23f, 7, 2, 211 );
                    channels[3][i] = PerlinFbm( u, v, 0.57f, 7, 2, 223 );
                }
            } );
            OutNoise.Weather.resize( count * 4 );
            for( int c = 0; c < 4; ++c )
            {
                Equalize( channels[c] );
                for( size_t i = 0; i < count; ++i )
                {
                    OutNoise.Weather[i * 4 + c] = ToByte( channels[c][i] );
                }
            }
        }

        // The high deck: cirrus (r) and the ripples of cirrocumulus and altocumulus (g).
        {
            const int n = kHighSize;
            const size_t count = static_cast<size_t>( n ) * n;
            // The wind aloft: along +x, bending a little this way and that.
            constexpr int kFlowSize = 256;
            std::vector<float> flow( static_cast<size_t>( kFlowSize ) * kFlowSize );
            ParallelFor( kFlowSize, [&]( int y ) {
                for( int x = 0; x < kFlowSize; ++x )
                {
                    flow[static_cast<size_t>( y ) * kFlowSize + x] = PerlinFbm( ( static_cast<float>( x ) + 0.5f ) / kFlowSize, ( static_cast<float>( y ) + 0.5f ) / kFlowSize, 0.31f, 3, 2, 251 ) * 1.3f;
                }
            } );
            // Where ice starts to fall out: points of every strength, most of them faint, in
            // clumps; and a smoother field of them, for the veil the fibres hang in.
            std::vector<float> heads( count );
            std::vector<float> veil( count );
            ParallelFor( n, [&]( int y ) {
                for( int x = 0; x < n; ++x )
                {
                    const float u = ( static_cast<float>( x ) + 0.5f ) / n;
                    const float v = ( static_cast<float>( y ) + 0.5f ) / n;
                    const float clump = Smoothstep( -0.15f, 0.3f, PerlinFbm( u, v, 0.67f, 7, 3, 269 ) );
                    const float point = HashFloat( x, y, 0, 263 );
                    heads[static_cast<size_t>( y ) * n + x] = std::pow( point, 10.f ) * clump;
                    veil[static_cast<size_t>( y ) * n + x] = std::max( PerlinFbm( u, v, 0.11f, 24, 3, 277 ) + 0.1f, 0.f ) * clump;
                }
            } );
            // (Spread over the texels round each: a fibre one texel wide shows the texels.)
            {
                std::vector<float> spread( count );
                for( int pass = 0; pass < 2; ++pass )
                {
                    ParallelFor( n, [&]( int y ) {
                        for( int x = 0; x < n; ++x )
                        {
                            float sum = 0.f;
                            for( int dy = -1; dy <= 1; ++dy )
                            {
                                for( int dx = -1; dx <= 1; ++dx )
                                {
                                    sum += heads[static_cast<size_t>( Wrap( y + dy, n ) ) * n + Wrap( x + dx, n )] * static_cast<float>( ( 2 - std::abs( dx ) ) * ( 2 - std::abs( dy ) ) );
                                }
                            }
                            spread[static_cast<size_t>( y ) * n + x] = sum / 16.f;
                        }
                    } );
                    heads.swap( spread );
                }
            }
            auto bilinear = []( const std::vector<float>& InData, int InSize, float x, float y ) {
                const float fx = x - std::floor( x );
                const float fy = y - std::floor( y );
                const int x0 = Wrap( static_cast<int>( std::floor( x ) ), InSize );
                const int y0 = Wrap( static_cast<int>( std::floor( y ) ), InSize );
                const int x1 = ( x0 + 1 ) % InSize;
                const int y1 = ( y0 + 1 ) % InSize;
                const float top = InData[static_cast<size_t>( y0 ) * InSize + x0] * ( 1.f - fx ) + InData[static_cast<size_t>( y0 ) * InSize + x1] * fx;
                const float bottom = InData[static_cast<size_t>( y1 ) * InSize + x0] * ( 1.f - fx ) + InData[static_cast<size_t>( y1 ) * InSize + x1] * fx;
                return top * ( 1.f - fy ) + bottom * fy;
            };
            // Each texel gathers the heads upwind of it, the near ones most: a head trails a
            // fibre downwind that thins out as it goes, bent the way the wind bends (a mare's
            // tail). The veil is drawn out the same way, further and evenly.
            std::vector<float> cirrus( count );
            constexpr int kTrail = 150;
            ParallelFor( n, [&]( int y ) {
                for( int x = 0; x < n; ++x )
                {
                    float px = static_cast<float>( x );
                    float py = static_cast<float>( y );
                    float fibres = 0.f;
                    float sheet = 0.f;
                    for( int k = 0; k < kTrail; ++k )
                    {
                        const float fall = static_cast<float>( k ) / kTrail;
                        fibres += bilinear( heads, n, px, py ) * ( 1.f - fall ) * ( 1.f - fall );
                        if( ( k & 3 ) == 0 )
                        {
                            sheet += bilinear( veil, n, px, py );
                        }
                        const float angle = bilinear( flow, kFlowSize, px * ( static_cast<float>( kFlowSize ) / n ), py * ( static_cast<float>( kFlowSize ) / n ) );
                        px -= std::cos( angle );
                        py -= std::sin( angle );
                    }
                    cirrus[static_cast<size_t>( y ) * n + x] = fibres * 9.f + sheet * ( 4.f / kTrail ) * 0.6f;
                }
            } );
            // Ripples: small cells in rows across the wind, smaller ones on them.
            auto cells = []( float u, float v, int InPeriod, uint32_t InSeed ) {
                const float px = u * InPeriod;
                const float py = v * InPeriod;
                const int cx = static_cast<int>( std::floor( px ) );
                const int cy = static_cast<int>( std::floor( py ) );
                float nearest = 1e9f;
                for( int dy = -1; dy <= 1; ++dy )
                {
                    for( int dx = -1; dx <= 1; ++dx )
                    {
                        const int x = cx + dx;
                        const int y = cy + dy;
                        const float ex = static_cast<float>( x ) + HashFloat( Wrap( x, InPeriod ), Wrap( y, InPeriod ), 0, InSeed ) - px;
                        const float ey = static_cast<float>( y ) + HashFloat( Wrap( x, InPeriod ), Wrap( y, InPeriod ), 1, InSeed ) - py;
                        nearest = std::min( nearest, ex * ex + ey * ey );
                    }
                }
                return std::max( 1.f - nearest * 1.4f, 0.f );
            };
            std::vector<float> ripples( count );
            ParallelFor( n, [&]( int y ) {
                for( int x = 0; x < n; ++x )
                {
                    const float u = ( static_cast<float>( x ) + 0.5f ) / n;
                    const float v = ( static_cast<float>( y ) + 0.5f ) / n;
                    const float rows = 0.5f + 0.5f * std::sin( 2.f * kPi * ( u * 22.f + PerlinFbm( u, v, 0.43f, 5, 2, 283 ) * 1.6f ) );
                    ripples[static_cast<size_t>( y ) * n + x] = ( cells( u, v, 64, 293 ) * 0.6f + cells( u, v, 150, 307 ) * 0.4f ) * ( 0.45f + 0.55f * rows );
                }
            } );
            // The fibres against clear sky: scaled to their brightest (all but a few texels), the
            // faint ones lifted. (Not spread evenly from none to most, as the cumulus noise is:
            // that makes cloud of the faintest of it, in blots.)
            {
                std::vector<float> sorted = cirrus;
                const size_t high = sorted.size() - sorted.size() / 250;
                std::nth_element( sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>( high ), sorted.end() );
                const float most = std::max( sorted[high], 1e-6f );
                for( float& value : cirrus )
                {
                    value = std::pow( std::min( value / most, 1.f ), 0.7f );
                }
            }
            Equalize( ripples );
            OutNoise.High.resize( count * 2 );
            for( size_t i = 0; i < count; ++i )
            {
                OutNoise.High[i * 2] = ToByte( cirrus[i] );
                OutNoise.High[i * 2 + 1] = ToByte( ripples[i] );
            }
        }

        // The cloud forms.
        {
            std::vector<Puff> layer;
            std::vector<Puff> heaps;
            ScatterCumulus( layer, kFieldLayerWidth, 6, 0.4f, 0.75f, 0.6f, 1.f, 0.f, 0.8f, 1.f, 401 );
            ScatterCumulus( layer, kFieldLayerWidth, 11, 0.17f, 0.36f, 0.28f, 0.6f, 0.2f, 1.f, 0.75f, 419 );
            ScatterCumulus( layer, kFieldLayerWidth, 22, 0.08f, 0.16f, 0.12f, 0.28f, 0.6f, 1.f, 0.2f, 431 );
            // The heaps, as a sky has them: a few broad massifs with more than one summit, more
            // of middling size that are wider than they are tall, and small ones between; with
            // cells left empty, so they stand in groups with open sky between. (Nine of a size
            // on a grid, each taller than wide, was a stand of pillars.)
            ScatterCumulus( heaps, kFieldHeapWidth, 2, 0.4f, 0.55f, 0.75f, 1.f, 0.1f, 0.8f, 0.75f, 503, 2 );
            ScatterCumulus( heaps, kFieldHeapWidth, 4, 0.2f, 0.36f, 0.3f, 0.62f, 0.f, 1.f, 0.55f, 521 );
            ScatterCumulus( heaps, kFieldHeapWidth, 8, 0.08f, 0.16f, 0.1f, 0.26f, 0.3f, 1.f, 0.35f, 541 );
            const std::vector<uint32_t> heapClouds = MergeClouds( heaps, kFieldHeapWidth );
            std::vector<uint32_t> layerWinner;
            std::vector<uint32_t> heapWinner;
            const std::vector<float> layerField = BakeField( layer, kFieldLayerWidth, layerWinner );
            const std::vector<float> heapField = BakeField( heaps, kFieldHeapWidth, heapWinner );
            // The layer's setting runs on to an overcast; the heaps' stops at all of them, full size.
            FieldCover( layerField, layer, layerWinner, kFieldLayerWidth, 0.85f, 1.f, kFieldRankBlur, OutNoise.Rank, 0, false, OutNoise.LayerOffsets, OutNoise.LayerSwell );
            FieldCover( heapField, heaps, heapWinner, kFieldHeapWidth, 1.f, kHeapSteep, kHeapRankBlur, OutNoise.Rank, 1, true, OutNoise.HeapOffsets, OutNoise.HeapSwell, &heapClouds, &OutNoise.Apart );
            OutNoise.Field.resize( layerField.size() * 2 );
            for( size_t i = 0; i < layerField.size(); ++i )
            {
                OutNoise.Field[i * 2] = static_cast<uint16_t>( std::clamp( ( layerField[i] - kFieldLow ) / kFieldRange, 0.f, 1.f ) * 65535.f + 0.5f );
                OutNoise.Field[i * 2 + 1] = static_cast<uint16_t>( std::clamp( ( heapField[i] - kFieldLow ) / kFieldRange, 0.f, 1.f ) * 65535.f + 0.5f );
            }
            // Every smaller level after it, each texel the average of those it covers: a march
            // crosses clear air by a small one (it stays in the GPU's cache, where the full
            // volume, read at a different place every step, does not) and reads the full one
            // only near a cloud.
            int width = kFieldSize;
            int height = kFieldHeight;
            size_t from = 0;
            while( width > 1 || height > 1 )
            {
                const int nextWidth = std::max( width / 2, 1 );
                const int nextHeight = std::max( height / 2, 1 );
                const size_t to = OutNoise.Field.size();
                OutNoise.Field.resize( to + static_cast<size_t>( nextWidth ) * nextHeight * nextWidth * 2 );
                for( int z = 0; z < nextWidth; ++z )
                {
                    const int z0 = z * width / nextWidth;
                    const int z1 = std::max( ( z + 1 ) * width / nextWidth, z0 + 1 );
                    for( int y = 0; y < nextHeight; ++y )
                    {
                        const int y0 = y * height / nextHeight;
                        const int y1 = std::max( ( y + 1 ) * height / nextHeight, y0 + 1 );
                        for( int x = 0; x < nextWidth; ++x )
                        {
                            const int x0 = x * width / nextWidth;
                            const int x1 = std::max( ( x + 1 ) * width / nextWidth, x0 + 1 );
                            uint32_t sum[2] = { 0, 0 };
                            for( int k = z0; k < z1; ++k )
                            {
                                for( int j = y0; j < y1; ++j )
                                {
                                    for( int i = x0; i < x1; ++i )
                                    {
                                        const uint16_t* texel = &OutNoise.Field[from + ( ( static_cast<size_t>( k ) * height + j ) * width + i ) * 2];
                                        sum[0] += texel[0];
                                        sum[1] += texel[1];
                                    }
                                }
                            }
                            const uint32_t count = static_cast<uint32_t>( ( z1 - z0 ) * ( y1 - y0 ) * ( x1 - x0 ) );
                            uint16_t* out = &OutNoise.Field[to + ( ( static_cast<size_t>( z ) * nextHeight + y ) * nextWidth + x ) * 2];
                            out[0] = static_cast<uint16_t>( ( sum[0] + count / 2 ) / count );
                            out[1] = static_cast<uint16_t>( ( sum[1] + count / 2 ) / count );
                        }
                    }
                }
                from = to;
                width = nextWidth;
                height = nextHeight;
            }
        }
    }


    DynamicSky::DynamicSky()
    {
        m_skyProgram = ShaderCommand( "Assets/Shaders/Sky/ProceduralSky" );
        m_transmittanceProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/TransmittanceLut" );
        m_multiScatterProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/MultiScatterLut" );
        m_skyViewProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/SkyViewLut" );
        m_cloudProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/Clouds" );
        m_cloudResolveProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/CloudResolve" );
        m_captureProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/SkyCapture" );
        m_veilProgram = ShaderCommand( "Assets/Shaders/Sky/CloudVeil" );
        m_shadowProgram = ShaderCommand( "Assets/Shaders/Post/Fullscreen", "Assets/Shaders/Sky/CloudShadow" );

        const std::pair<bgfx::UniformHandle*, const char*> vectors[] = {
            { &u_skySun, "u_skySun" }, { &u_skySunColor, "u_skySunColor" }, { &u_skyMoon, "u_skyMoon" }, { &u_skyMoonColor, "u_skyMoonColor" },
            { &u_skyAtmosphere, "u_skyAtmosphere" }, { &u_skyGround, "u_skyGround" }, { &u_skyCamera, "u_skyCamera" }, { &u_skyScattering, "u_skyScattering" }, { &u_skyBasisRight, "u_skyBasisRight" },
            { &u_skyBasisUp, "u_skyBasisUp" }, { &u_skyBasisForward, "u_skyBasisForward" }, { &u_skyStarsX, "u_skyStarsX" },
            { &u_skyStarsY, "u_skyStarsY" }, { &u_skyStarsZ, "u_skyStarsZ" }, { &u_skyGalaxy, "u_skyGalaxy" },
            { &u_eclipseSun, "u_eclipseSun" }, { &u_eclipseMoon, "u_eclipseMoon" }, { &u_eclipseParams, "u_eclipseParams" },
            { &u_skyGalaxyCentre, "u_skyGalaxyCentre" }, { &u_skyMoonUp, "u_skyMoonUp" }, { &u_cloudLayer, "u_cloudLayer" },
            { &u_cloudWind, "u_cloudWind" }, { &u_cloudMarch, "u_cloudMarch" }, { &u_cloudQuality, "u_cloudQuality" }, { &u_cloudHistoryRight, "u_cloudHistoryRight" },
            { &u_cloudHistoryUp, "u_cloudHistoryUp" }, { &u_cloudHistoryForward, "u_cloudHistoryForward" }, { &u_cloudFrame, "u_cloudFrame" }, { &u_cloudConvection, "u_cloudConvection" },
            { &u_cloudHeaps, "u_cloudHeaps" }, { &u_cloudMotion, "u_cloudMotion" }, { &u_cloudShadowMap, "u_cloudShadowMap" }, { &u_cloudField, "u_cloudField" }, { &u_cloudTowers, "u_cloudTowers" },
            { &u_cloudTarget, "u_cloudTarget" } };
        for( const auto& [handle, name] : vectors )
        {
            *handle = bgfx::createUniform( name, bgfx::UniformType::Vec4 );
        }
        const std::pair<bgfx::UniformHandle*, const char*> samplers[] = {
            { &s_skyTransmittance, "s_skyTransmittance" }, { &s_skyMultiScatter, "s_skyMultiScatter" }, { &s_skyView, "s_skyView" },
            { &s_skyClouds, "s_skyClouds" }, { &s_cloudHistory, "s_cloudHistory" }, { &s_cloudShape, "s_cloudShape" },
            { &s_cloudDetail, "s_cloudDetail" }, { &s_cloudWeather, "s_cloudWeather" }, { &s_cloudField, "s_cloudField" }, { &s_cloudRank, "s_cloudRank" }, { &s_cloudHigh, "s_cloudHigh" }, { &s_cloudHistoryDistance, "s_cloudHistoryDistance" },
            { &s_cloudMarched, "s_cloudMarched" }, { &s_cloudMarchedDistance, "s_cloudMarchedDistance" }, { &s_cloudApart, "s_cloudApart" } };
        for( const auto& [handle, name] : samplers )
        {
            *handle = bgfx::createUniform( name, bgfx::UniformType::Sampler );
        }

        m_transmittanceLut = bgfx::createTexture2D( kTransmittanceWidth, kTransmittanceHeight, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT | kClamp );
        bgfx::setName( m_transmittanceLut, "Sky Transmittance" );
        m_transmittanceBuffer = bgfx::createFrameBuffer( 1, &m_transmittanceLut, false );
        m_multiScatterLut = bgfx::createTexture2D( kMultiScatterSize, kMultiScatterSize, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT | kClamp );
        bgfx::setName( m_multiScatterLut, "Sky Multiple Scattering" );
        m_multiScatterBuffer = bgfx::createFrameBuffer( 1, &m_multiScatterLut, false );
        // The azimuth wraps around.
        m_skyViewLut = bgfx::createTexture2D( kSkyViewWidth, kSkyViewHeight, false, 1, bgfx::TextureFormat::RGBA16F, BGFX_TEXTURE_RT | BGFX_SAMPLER_V_CLAMP );
        bgfx::setName( m_skyViewLut, "Sky View" );
        m_skyViewBuffer = bgfx::createFrameBuffer( 1, &m_skyViewLut, false );

        const uint32_t black = 0;
        m_blackTexture = bgfx::createTexture2D( 1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE, bgfx::copy( &black, sizeof( black ) ) );
        m_blackVolume = bgfx::createTexture3D( 1, 1, 1, false, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE, bgfx::copy( &black, sizeof( black ) ) );

        // The noise takes a moment; it runs while the scene loads. Low priority: the sky draws
        // without clouds until it's ready (only --frame-time runs wait for it), so it must not hold
        // up the scene read or a terrain page queued behind it (ME-319).
        m_noiseTask = Jobs::BackgroundLane::Get().Submit( "Sky Noise", [this]() {
            OPTICK_EVENT( "DynamicSky::GenerateNoise" );
            const auto start = std::chrono::steady_clock::now();
            GenerateNoise( m_noise );
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count();
            CLog::Log( CLog::LogType::Debug, "DynamicSky: cloud noise generated in " + std::to_string( static_cast<int>( ms ) ) + " ms" );
            if( CommandLine::Has( "--sky-log" ) )
            {
                std::string offsets = "DynamicSky: layer offsets";
                for( float offset : m_noise.LayerOffsets ) offsets += " " + std::to_string( offset ).substr( 0, 6 );
                offsets += "; layer swell";
                for( float offset : m_noise.LayerSwell ) offsets += " " + std::to_string( offset ).substr( 0, 6 );
                offsets += "; heap offsets";
                for( float offset : m_noise.HeapOffsets ) offsets += " " + std::to_string( offset ).substr( 0, 6 );
                CLog::Log( CLog::LogType::Info, offsets );
            }
        }, Jobs::BackgroundPriority::Low );
    }


    DynamicSky::~DynamicSky()
    {
        // The task writes m_noise: it must finish before the sky goes.
        if( m_noiseTask.valid() )
        {
            m_noiseTask.wait();
        }
        if( !IsGpuAlive() )
        {
            return;
        }
        for( bgfx::TextureHandle* texture : { &m_transmittanceLut, &m_multiScatterLut, &m_skyViewLut, &m_shapeTexture, &m_detailTexture, &m_weatherTexture, &m_fieldTexture, &m_rankTexture, &m_apartTexture, &m_highTexture, &m_blackTexture, &m_blackVolume } )
        {
            DestroyIfValid( *texture );
        }
        for( bgfx::FrameBufferHandle* buffer : { &m_transmittanceBuffer, &m_multiScatterBuffer, &m_skyViewBuffer, &m_cloudShadowBuffer } )
        {
            DestroyIfValid( *buffer );
        }
        for( bgfx::UniformHandle* uniform : { &u_skySun, &u_skySunColor, &u_skyMoon, &u_skyMoonColor, &u_skyAtmosphere, &u_skyGround, &u_skyCamera, &u_skyScattering, &u_skyBasisRight,
            &u_skyBasisUp, &u_skyBasisForward, &u_skyStarsX, &u_skyStarsY, &u_skyStarsZ, &u_skyGalaxy, &u_skyGalaxyCentre, &u_skyMoonUp, &u_eclipseSun, &u_eclipseMoon, &u_eclipseParams, &u_cloudLayer,
            &u_cloudWind, &u_cloudMarch, &u_cloudQuality, &u_cloudConvection, &u_cloudHeaps, &u_cloudMotion, &u_cloudShadowMap, &u_cloudField, &u_cloudTowers, &u_cloudHistoryRight, &u_cloudHistoryUp, &u_cloudHistoryForward, &u_cloudFrame, &u_cloudTarget, &s_skyTransmittance,
            &s_skyMultiScatter, &s_skyView, &s_skyClouds, &s_cloudHistory, &s_cloudShape, &s_cloudDetail, &s_cloudWeather, &s_cloudField, &s_cloudRank, &s_cloudHigh, &s_cloudHistoryDistance, &s_cloudMarched, &s_cloudMarchedDistance, &s_cloudApart } )
        {
            DestroyIfValid( *uniform );
        }
    }


    bool DynamicSky::EnsureNoise()
    {
        if( m_noiseReady )
        {
            return true;
        }
        if( m_noiseTask.valid() )
        {
            // Still generating (it takes ~0.25 s on the lane in Release, ~1 s in Debug): draw without
            // clouds until it's done rather than stall the frame; the environment key changes when
            // they appear, so the sky probe recaptures. Repeatable runs (--frame-time) wait, so a
            // capture after N frames always has them.
            if( m_noiseTask.wait_for( std::chrono::seconds( 0 ) ) != std::future_status::ready && CommandLine::GetFloat( "--frame-time", 0 ) <= 0 )
            {
                return false;
            }
            OPTICK_EVENT( "DynamicSky::WaitForCloudNoise" );
            try
            {
                m_noiseTask.get();
            }
            catch( const std::exception& e )
            {
                CLog::Log( CLog::LogType::Warning, std::string( "DynamicSky: cloud noise failed: " ) + e.what() );
            }
        }
        if( m_noise.Shape.empty() || m_noise.Detail.empty() || m_noise.Weather.empty() || m_noise.Field.empty() || m_noise.High.empty() )
        {
            return false;
        }
        m_shapeTexture = bgfx::createTexture3D( kShapeSize, kShapeSize, kShapeSize, false, bgfx::TextureFormat::R8, BGFX_SAMPLER_NONE, bgfx::copy( m_noise.Shape.data(), static_cast<uint32_t>( m_noise.Shape.size() ) ) );
        bgfx::setName( m_shapeTexture, "Cloud Shape Noise" );
        m_detailTexture = bgfx::createTexture3D( kDetailSize, kDetailSize, kDetailSize, false, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE, bgfx::copy( m_noise.Detail.data(), static_cast<uint32_t>( m_noise.Detail.size() ) ) );
        bgfx::setName( m_detailTexture, "Cloud Detail Noise" );
        m_weatherTexture = bgfx::createTexture2D( kWeatherSize, kWeatherSize, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_NONE, bgfx::copy( m_noise.Weather.data(), static_cast<uint32_t>( m_noise.Weather.size() ) ) );
        bgfx::setName( m_weatherTexture, "Cloud Weather" );
        // (Clamped up and down: the forms stand on the cloud base.)
        m_fieldTexture = bgfx::createTexture3D( kFieldSize, kFieldHeight, kFieldSize, true, bgfx::TextureFormat::RG16, BGFX_SAMPLER_V_CLAMP, bgfx::copy( m_noise.Field.data(), static_cast<uint32_t>( m_noise.Field.size() * sizeof( uint16_t ) ) ) );
        bgfx::setName( m_fieldTexture, "Cloud Forms" );
        m_rankTexture = bgfx::createTexture2D( kFieldSize, kFieldSize, false, 1, bgfx::TextureFormat::RGBA16, BGFX_SAMPLER_NONE, bgfx::copy( m_noise.Rank.data(), static_cast<uint32_t>( m_noise.Rank.size() * sizeof( uint16_t ) ) ) );
        bgfx::setName( m_rankTexture, "Cloud Ranks" );
        m_apartTexture = bgfx::createTexture2D( kFieldSize, kFieldSize, false, 1, bgfx::TextureFormat::R8, BGFX_SAMPLER_NONE, bgfx::copy( m_noise.Apart.data(), static_cast<uint32_t>( m_noise.Apart.size() ) ) );
        bgfx::setName( m_apartTexture, "Cloud Grounds" );
        m_highTexture = bgfx::createTexture2D( kHighSize, kHighSize, false, 1, bgfx::TextureFormat::RG8, BGFX_SAMPLER_NONE, bgfx::copy( m_noise.High.data(), static_cast<uint32_t>( m_noise.High.size() ) ) );
        bgfx::setName( m_highTexture, "Cloud High Deck" );
        m_noiseReady = true;
        return true;
    }


    bool DynamicSky::CloudsEnabled() const
    {
        const bool any = m_settings.CloudCoverage > 0.f || m_settings.Convection > 0.f || m_settings.CloudHeaps > 0.f || m_settings.HighCloud > 0.f;
        return m_showsSky && m_noiseReady && any && m_settings.CloudDensity > 0.f && m_cloudProgram.IsLoaded() && m_cloudResolveProgram.IsLoaded();
    }


    void DynamicSky::SetCloudShadowTarget( bgfx::TextureHandle InTexture, uint16_t InSize )
    {
        DestroyIfValid( m_cloudShadowBuffer );
        m_cloudShadowSize = InSize;
        if( bgfx::isValid( InTexture ) && InSize > 0 )
        {
            m_cloudShadowBuffer = bgfx::createFrameBuffer( 1, &InTexture, false );
        }
    }


    bool DynamicSky::GetCloudShadow( float OutParams[4] ) const
    {
        OutParams[0] = m_cameraWorld[0];
        OutParams[1] = m_cameraWorld[2];
        OutParams[2] = m_cloudShadowActive ? 1.f / ( kCloudShadowWidth * 1000.f ) : 0.f;
        OutParams[3] = m_cameraWorld[1];
        return m_cloudShadowActive;
    }


    CloudLevels CloudLevels::For( float InQuality )
    {
        const float quality = std::isfinite( InQuality ) ? std::clamp( InQuality, 0.25f, kCloudMostQuality ) : kStandard;
        CloudLevels levels;
        // The picture's pixels in proportion (as the pass's cost is): a quarter of the screen's
        // each way at the least, half at the standard, all of them at the most.
        levels.PictureScale = std::clamp( 0.5f * std::sqrt( quality ), 0.25f, 1.f );
        // Past the standard, finer along each ray and toward the lights too: a picture with
        // more pixels shows the steps a coarse march takes through a cloud's skin, and billows
        // lit by the form alone are smooth however sharply they are drawn.
        const float more = std::clamp( ( quality - kStandard ) / ( kCloudMostQuality - kStandard ), 0.f, 1.f );
        const float lit = std::clamp( ( quality - kStandard ) / ( kCloudLitQuality - kStandard ), 0.f, 1.f );
        const CloudLevels standard;
        levels.StepLength = standard.StepLength + ( kCloudFinestStepLength - standard.StepLength ) * more;
        levels.Steps = std::round( standard.Steps + ( kCloudFinestSteps - standard.Steps ) * more );
        levels.LightSteps = std::round( standard.LightSteps + ( kCloudFinestLightSteps - standard.LightSteps ) * lit );
        levels.CarvedLightSteps = std::round( standard.CarvedLightSteps + ( kCloudFinestCarvedLightSteps - standard.CarvedLightSteps ) * lit );
        levels.LightStepGrowth = standard.LightStepGrowth + ( kCloudFinestLightStepGrowth - standard.LightStepGrowth ) * lit;
        levels.FineDistance = standard.FineDistance + ( kCloudFinestDistance - standard.FineDistance ) * lit;
        return levels;
    }


    void DynamicSky::ApplySettings( const ProceduralSkySettings& InSettings, const CameraData& InCamera, float InTimeSeconds )
    {
        m_settings = InSettings;
        m_settings.Clamp();
        if( m_maxCloudQuality > 0.f )
        {
            m_settings.CloudQuality = std::min( m_settings.CloudQuality, std::max( m_maxCloudQuality, 0.25f ) );
        }
        m_timeSeconds = InTimeSeconds;
        m_cameraWorld[0] = InCamera.Position.x;
        m_cameraWorld[1] = InCamera.Position.y;
        m_cameraWorld[2] = InCamera.Position.z;
        // Other backgrounds still take their light from this sky (without directional lights) but
        // show no clouds, so the clouds mustn't shade them.
        m_showsSky = InCamera.ClearType == ClearColorType::Procedural;
        // The atmosphere needs the camera at least 10 m up (precision near the planet's surface).
        m_cameraKm = { InCamera.Position.x * 0.001f, std::max( ( InCamera.Position.y + m_settings.ViewerAltitude ) * 0.001f, 0.01f ), InCamera.Position.z * 0.001f };
        // Turbidity: total over clean-air optical depth (Linke). 1 is clean air, 2 a clear day.
        m_aerosol = 9.f * ( m_settings.Turbidity - 1.f );

        m_bodies = ComputeSkyCelestial( m_settings );
        m_eclipse.Sun = m_bodies.Sun;
        m_eclipse.Moon = m_bodies.Moon;
        m_eclipse.SunRadius = kSunRadius * m_settings.SunSize;
        m_eclipse.MoonRadius = kMoonRadius * m_settings.MoonSize;

        // The wind carries the cloud field towards WindDirection; the shapes slowly evolve.
        WindOffset( m_settings, InTimeSeconds, m_windOffset );
        // The clouds, the moon's surface and the Milky Way all use the noise.
        if( m_showsSky )
        {
            EnsureNoise();
        }

        // The moon can be visible in daylight too. Its sky scattering and its lifted scene lighting
        // have separate scales; lunar phase comes from the same geometry as the visible terminator.
        const float lift = 1.f + ( kTwilightLift - 1.f ) * ( 1.f - Smoothstep( -0.15f, 0.1f, m_bodies.Sun.y ) );
        m_sunIlluminance = { kSunIlluminance * lift, kSunIlluminance * lift, kSunIlluminance * lift };
        // The clouds shade the sun per receiver (the cloud shadow map) while it stands high
        // enough for the map to hold their shadows; else, and for the moon, by one visibility.
        m_cloudShadowActive = m_settings.CloudShadows && CloudsEnabled() && m_bodies.Sun.y > kCloudShadowSunRise && bgfx::isValid( m_cloudShadowBuffer ) && m_shadowProgram.IsLoaded();
        const float moon = kSunIlluminance * kMoonIlluminance * m_bodies.MoonBrightness * m_settings.MoonBrightness;
        m_moonIlluminance = { moon * kMoonTint[0], moon * kMoonTint[1], moon * kMoonTint[2] };

        UpdateSceneLight();

        uint64_t key = 0x5ca1ab1eULL;
        for( const bx::Vec3* direction : { &m_bodies.Sun, &m_bodies.Moon } )
        {
            key = Mix( Mix( Mix( key, Quantize( direction->x, 120.f ) ), Quantize( direction->y, 120.f ) ), Quantize( direction->z, 120.f ) );
        }
        key = Mix( Mix( key, Quantize( std::sqrt( Luminance( m_moonIlluminance ) ), 200.f ) ), Quantize( m_aerosol, 50.f ) );
        // Coarse camera terms: the probe lights the scene, where a kilometre of altitude or a few
        // kilometres of travel barely change the sky, and the editor and main cameras (different
        // positions) share one procedural probe, so finer steps made them re-capture it in turns.
        key = Mix( key, Quantize( m_cameraKm.y, 1.f ) );
        // Eclipse contacts move much faster than the usual quantised sky directions.
        key = Mix( key, Quantize( m_directionalLights.SunVisibility, 1000.f ) );
        key = Mix( Mix( key, Quantize( m_eclipse.SunRadius, 100000.f ) ), Quantize( m_eclipse.MoonRadius, 100000.f ) );
        if( CloudsEnabled() )
        {
            key = Mix( Mix( Mix( key, Quantize( m_settings.CloudCoverage, 100.f ) ), Quantize( m_settings.CloudDensity, 50.f ) ), Quantize( m_settings.CloudAltitude, 0.01f ) );
            key = Mix( Mix( Mix( key, Quantize( m_settings.CloudThickness, 0.01f ) ), Quantize( m_windOffset[0], 4.f ) ), Quantize( m_windOffset[1], 4.f ) );
            key = Mix( Mix( key, Quantize( m_cameraKm.x, 0.25f ) ), Quantize( m_cameraKm.z, 0.25f ) );
            key = Mix( Mix( Mix( key, Quantize( m_settings.Convection, 20.f ) ), Quantize( m_settings.CloudClearing, 20.f ) ), Quantize( m_settings.CloudClearingRadius, 0.01f ) );
            key = Mix( Mix( Mix( key, Quantize( m_settings.CloudHeaps, 20.f ) ), Quantize( m_settings.CloudHeapHeight, 0.01f ) ), Quantize( m_settings.CloudHeapClearing, 20.f ) );
            key = Mix( Mix( key, Quantize( m_settings.HighCloud, 20.f ) ), Quantize( m_settings.HighCloudAltitude, 0.005f ) );
        }
        {
            key = Mix( Mix( Mix( key, Quantize( m_settings.GroundColor.x, 50.f ) ), Quantize( m_settings.GroundColor.y, 50.f ) ), Quantize( m_settings.GroundColor.z, 50.f ) );
        }
        m_environmentKey = key;
    }


    void DynamicSky::WindOffset( const ProceduralSkySettings& InSettings, float InTimeSeconds, float OutWind[3] )
    {
        const float windAngle = ( InSettings.WindDirection + InSettings.NorthOffset ) * kDegrees;
        const float windDistance = InSettings.WindSpeed * InTimeSeconds * 0.001f;
        OutWind[0] = -std::sin( windAngle ) * windDistance;
        OutWind[1] = -std::cos( windAngle ) * windDistance;
        OutWind[2] = InTimeSeconds * kCloudEvolution;
    }


    float DynamicSky::SampleCloudDensity( const ProceduralSkySettings& InSettings, const bx::Vec3& InPosition ) const
    {
        if( !m_noiseReady )
        {
            return 0.f;
        }
        ProceduralSkySettings settings = InSettings;
        settings.Clamp();
        if( ( settings.CloudCoverage <= 0.f && settings.CloudHeaps <= 0.f ) || settings.CloudDensity <= 0.f )
        {
            return 0.f;
        }
        float wind[3];
        WindOffset( settings, settings.AnimationTime, wind );
        // The clearing is round the camera asking (it samples where it is).
        return std::min( CloudDensity( settings, wind, InPosition.x * 0.001f, ( InPosition.y + settings.ViewerAltitude ) * 0.001f, InPosition.z * 0.001f, InPosition.x * 0.001f, InPosition.z * 0.001f ), 1.f );
    }


    float DynamicSky::CloudDensity( float InX, float InAltitude, float InZ ) const
    {
        return CloudDensity( m_settings, m_windOffset, InX, InAltitude, InZ, m_cameraKm.x, m_cameraKm.z );
    }


    float DynamicSky::CloudDensity( const ProceduralSkySettings& InSettings, const float InWind[3], float InX, float InAltitude, float InZ, float InViewerX, float InViewerZ ) const
    {
        // Clouds.sh cloudForm, and cloudDensity with its erosion averaged out.
        const float base = InSettings.CloudAltitude * 0.001f;
        const float thickness = InSettings.CloudThickness * 0.001f;
        const float above = InAltitude - base;
        if( above <= 0.f )
        {
            return 0.f;
        }
        const float x = InX + InWind[0];
        const float z = InZ + InWind[1];
        // The layer's clearing round the viewer (Clouds.sh cloudClearing).
        auto clearing = [&]( float InUnit ) {
            if( InSettings.CloudClearing <= 0.f )
            {
                return 0.f;
            }
            const float dx = InX - InViewerX;
            const float dz = InZ - InViewerZ;
            const float radius = InSettings.CloudClearingRadius * 0.001f;
            return InSettings.CloudClearing * ( 1.f - Smoothstep( radius * 0.35f, radius * 0.35f + std::max( radius * 1.25f, InUnit * kFieldClearingReach ), std::sqrt( dx * dx + dz * dz ) ) ) * kFieldClearing;
        };
        const float u = x / kWeatherTile;
        const float v = z / kWeatherTile;
        const float warpX = ( SampleWeather( m_noise.Weather, u, v, 2 ) - 0.5f ) * 2.f * kFieldWarp;
        const float warpZ = ( SampleWeather( m_noise.Weather, u, v, 3 ) - 0.5f ) * 2.f * kFieldWarp;
        float form = -1e3f;
        if( InSettings.CloudCoverage > 0.f && above < thickness * kFieldTop )
        {
            const float width = kFieldLayerWidth * thickness;
            float depth = SampleField( m_noise.Field, ( x + warpX ) / width, ( above / thickness - kFieldBottom ) / kFieldSpan, ( z + warpZ ) / width, 0 );
            const float offset = FieldTable( m_noise.LayerOffsets, InSettings.CloudCoverage ) + ( SampleWeather( m_noise.Weather, u, v, 0 ) - 0.5f ) * 2.f * kFieldVariation;
            float shrink = std::max( SampleRank( m_noise.Rank, ( x + warpX ) / width, ( z + warpZ ) / width, 0 ) - offset, 0.f ) + clearing( thickness ) - FieldTable( m_noise.LayerSwell, InSettings.CloudCoverage );
            // (A swell reaches the forms' lower parts whole and their tops not at all: Clouds.sh CLOUD_SWELL_WHOLE.)
            shrink = shrink < 0.f ? shrink * ( 1.f - Smoothstep( kFieldSwellWhole, kFieldSwellNone, above / thickness ) ) : shrink;
            depth -= shrink;
            form = std::min( depth, kFieldTop - above / thickness ) * thickness;
        }
        const float tallest = InSettings.CloudHeapHeight * 0.001f;
        if( InSettings.CloudHeaps > 0.f && above < tallest * kFieldTop )
        {
            const float width = kFieldHeapWidth * tallest;
            float depth = SampleField( m_noise.Field, ( x + warpX ) / width + 0.37f, ( above / tallest - kFieldBottom ) / kFieldSpan, ( z + warpZ ) / width + 0.59f, 1 );
            const float offset = FieldTable( m_noise.HeapOffsets, InSettings.CloudHeaps ) + ( SampleWeather( m_noise.Weather, u, v, 1 ) - 0.5f ) * 2.f * kFieldVariation;
            const float rankU = ( x + warpX ) / width + 0.37f;
            const float rankV = ( z + warpZ ) / width + 0.59f;
            // Their clearing: by where the heap over the point stands.
            float near = 0.f;
            if( InSettings.CloudHeapClearing > 0.f )
            {
                const float standsX = InX + ( SampleRank( m_noise.Rank, rankU, rankV, 2 ) / kFieldGrowth - 0.5f ) * kFieldCentreRange * tallest - InViewerX;
                const float standsZ = InZ + ( SampleRank( m_noise.Rank, rankU, rankV, 3 ) / kFieldGrowth - 0.5f ) * kFieldCentreRange * tallest - InViewerZ;
                const float inside = InSettings.CloudClearingRadius * 0.001f + kHeapSpread * tallest;
                near = InSettings.CloudHeapClearing * ( 1.f - Smoothstep( inside, inside + kHeapClearingFade * tallest, std::sqrt( standsX * standsX + standsZ * standsZ ) ) ) * kHeapClearingRank;
            }
            depth += FieldTable( m_noise.HeapSwell, InSettings.CloudHeaps ) - std::max( SampleRank( m_noise.Rank, rankU, rankV, 1 ) - offset + near, 0.f ) * kHeapSteep;
            form = std::max( form, std::min( depth, kFieldTop - above / tallest ) * tallest );
        }
        form = std::min( form, above );
        return std::clamp( ( form - kCloudErosion ) / kCloudSoftness, 0.f, 1.f );
    }


    float DynamicSky::HighCloudOpacity( float InX, float InZ ) const
    {
        // Clouds.sh cloudHighDeck, its broad fibres alone (the ripples are about as thick).
        const float amount = m_settings.HighCloud;
        if( amount <= 0.f || !m_noiseReady )
        {
            return 0.f;
        }
        const float windAngle = ( m_settings.WindDirection + m_settings.NorthOffset ) * kDegrees;
        const float x = InX + m_windOffset[0] * 2.f;
        const float z = InZ + m_windOffset[1] * 2.f;
        const float across = x * std::cos( windAngle ) - z * std::sin( windAngle );
        const float along = x * std::sin( windAngle ) + z * std::cos( windAngle );
        const float sheet = Smoothstep( 1.f - amount * 1.2f, 1.5f - amount * 1.2f, SampleWeather( m_noise.Weather, across / 95.f + 0.43f, along / 95.f + 0.17f, 0 ) );
        if( sheet <= 0.f )
        {
            return 0.f;
        }
        const float u = along / kHighTile * kHighSize - 0.5f;
        const float v = across / kHighTile * kHighSize - 0.5f;
        const int x0 = static_cast<int>( std::floor( u ) );
        const int y0 = static_cast<int>( std::floor( v ) );
        const float fx = u - static_cast<float>( x0 );
        const float fy = v - static_cast<float>( y0 );
        auto at = [&]( int i, int j ) {
            return static_cast<float>( m_noise.High[( static_cast<size_t>( Wrap( j, kHighSize ) ) * kHighSize + Wrap( i, kHighSize ) ) * 2] ) / 255.f;
        };
        const float fibres = ( at( x0, y0 ) * ( 1.f - fx ) + at( x0 + 1, y0 ) * fx ) * ( 1.f - fy ) + ( at( x0, y0 + 1 ) * ( 1.f - fx ) + at( x0 + 1, y0 + 1 ) * fx ) * fy;
        // (The finer fibres on average.)
        const float cover = sheet * ( 0.3f + 0.7f * amount );
        return Smoothstep( 0.5f - cover * 0.42f, 1.f - cover * 0.35f, fibres * 0.5f + 0.25f ) * kHighCloudOpacity;
    }


    float DynamicSky::CloudVisibility( const bx::Vec3& InLightDir ) const
    {
        // How much of the light's disc the clouds leave uncovered, seen from the camera: a short march
        // through the layer with the same density the clouds are drawn with.
        // A setting body's upper limb can still illuminate the scene with its centre below the
        // horizon. Keep cloud attenuation continuous until atmospheric visibility reaches zero.
        if( !CloudsEnabled() )
        {
            return 1.f;
        }
        const float rise = std::max( InLightDir.y, 0.03f );
        // The high deck, where the light comes through it.
        float visibility = 1.f;
        const float deck = m_settings.HighCloudAltitude * 0.001f;
        if( m_settings.HighCloud > 0.f && m_cameraKm.y < deck )
        {
            const float t = ( deck - m_cameraKm.y ) / rise;
            visibility = 1.f - kHighCloudShade * HighCloudOpacity( m_cameraKm.x + InLightDir.x * t, m_cameraKm.z + InLightDir.z * t );
        }
        // The layer, and the heaps standing over it.
        const float base = m_settings.CloudAltitude * 0.001f;
        const float heaps = m_settings.CloudHeaps > 0.f ? m_settings.CloudHeapHeight * 0.001f : 0.f;
        const float top = base + std::max( m_settings.CloudCoverage > 0.f ? m_settings.CloudThickness * 0.001f : 0.f, heaps );
        if( m_cameraKm.y >= top )
        {
            return visibility;
        }
        const float start = std::max( base - m_cameraKm.y, 0.f ) / rise;
        const float end = ( top - m_cameraKm.y ) / rise;
        const int steps = heaps > 0.f ? 40 : 24;
        const float dt = ( end - start ) / static_cast<float>( steps );
        float depth = 0.f;
        for( int i = 0; i < steps; ++i )
        {
            const float t = start + ( static_cast<float>( i ) + 0.5f ) * dt;
            depth += CloudDensity( m_cameraKm.x + InLightDir.x * t, m_cameraKm.y + rise * t, m_cameraKm.z + InLightDir.z * t ) * dt;
        }
        return visibility * std::exp( -depth * kCloudExtinction * m_settings.CloudDensity );
    }


    void DynamicSky::UpdateSceneLight()
    {
        const float sunRadius = kSunRadius * m_settings.SunSize;
        const float moonRadius = kMoonRadius * m_settings.MoonSize;
        const bx::Vec3 sun = bx::mul( Scale( m_sunIlluminance, ComputeSkyTransmittance( m_cameraKm.y, m_bodies.Sun.y, m_aerosol, sunRadius ) ), m_cloudShadowActive ? 1.f : CloudVisibility( m_bodies.Sun ) );
        bx::Vec3 moon = { 0.f, 0.f, 0.f };
        if( Luminance( m_moonIlluminance ) > 0.f )
        {
            moon = bx::mul( Scale( m_moonIlluminance, ComputeSkyTransmittance( m_cameraKm.y, m_bodies.Moon.y, m_aerosol, moonRadius ) ), CloudVisibility( m_bodies.Moon ) );
        }

        m_directionalLights.Sun = { Vector3( m_bodies.Sun.x, m_bodies.Sun.y, m_bodies.Sun.z ), Vector3( sun.x, sun.y, sun.z ) };
        m_directionalLights.Moon = { Vector3( m_bodies.Moon.x, m_bodies.Moon.y, m_bodies.Moon.z ), Vector3( moon.x, moon.y, moon.z ) };
        m_directionalLights.SunVisibility = m_eclipse.Visibility( { m_cameraKm.x * 1000.f, m_cameraKm.y * 1000.f, m_cameraKm.z * 1000.f } );

        // Hemisphere ambient (only until the environment probe is ready): skylight from the sun and
        // the moon (bluer than their direct light), plus the night glow.
        const bx::Vec3 sunSky = Scale( m_sunIlluminance, ComputeSkyTransmittance( m_cameraKm.y, std::max( m_bodies.Sun.y, 0.05f ), m_aerosol, sunRadius ) );
        const bx::Vec3 moonSky = Scale( m_moonIlluminance, ComputeSkyTransmittance( m_cameraKm.y, std::max( m_bodies.Moon.y, 0.05f ), m_aerosol, moonRadius ) );
        const float sunUp = Smoothstep( -0.2f, 0.3f, m_bodies.Sun.y ) * m_directionalLights.SunVisibility;
        const float moonUp = Smoothstep( -0.2f, 0.3f, m_bodies.Moon.y ) * kMoonScattering;
        const bx::Vec3 skyTint = { 0.45f, 0.62f, 1.f };
        m_ambientSky = Scale( bx::add( bx::mul( sunSky, 0.16f * sunUp ), bx::mul( moonSky, 0.16f * moonUp ) ), skyTint );
        m_ambientSky = bx::add( m_ambientSky, bx::Vec3{ kNightGlow * 4.f, kNightGlow * 5.f, kNightGlow * 8.f } );
    }


    void DynamicSky::ComputeBasis( const CameraData& InCamera, float OutRight[4], float OutUp[4], float OutForward[4], float& OutTanX, float& OutTanY ) const
    {
        const glm::mat4 inverseView = glm::inverse( InCamera.View.GetInternalMatrix() );
        glm::vec3 right = glm::normalize( glm::vec3( inverseView[0] ) );
        glm::vec3 up = glm::normalize( glm::vec3( inverseView[1] ) );
        glm::vec3 forward = glm::normalize( glm::vec3( inverseView[2] ) );
        const glm::mat4& projection = InCamera.ProjectionMatrix.GetInternalMatrix();
        if( InCamera.Projection == ProjectionType::Orthographic )
        {
            // Orthographic views show the sky as a 60 degree perspective tilted up 25 degrees, so the
            // horizon sits near the bottom of the screen.
            OutTanY = std::tan( 30.f * kDegrees );
            OutTanX = OutTanY * std::abs( projection[1][1] / ( projection[0][0] != 0.f ? projection[0][0] : 1.f ) );
            const float pitch = 25.f * kDegrees;
            const glm::vec3 tilted = glm::normalize( forward * std::cos( pitch ) + up * std::sin( pitch ) );
            up = glm::normalize( up * std::cos( pitch ) - forward * std::sin( pitch ) );
            forward = tilted;
        }
        else
        {
            OutTanX = 1.f / ( projection[0][0] != 0.f ? projection[0][0] : 1.f );
            OutTanY = 1.f / ( projection[1][1] != 0.f ? projection[1][1] : 1.f );
        }
        OutRight[0] = right.x * OutTanX; OutRight[1] = right.y * OutTanX; OutRight[2] = right.z * OutTanX; OutRight[3] = 0.f;
        OutUp[0] = up.x * OutTanY; OutUp[1] = up.y * OutTanY; OutUp[2] = up.z * OutTanY; OutUp[3] = 0.f;
        OutForward[0] = forward.x; OutForward[1] = forward.y; OutForward[2] = forward.z;
        OutForward[3] = bgfx::getCaps()->originBottomLeft ? 1.f : 0.f;
    }


    void DynamicSky::SetCommonUniforms( bool InClouds, const CloudLevels& InLevels )
    {
        const float sun[4] = { m_bodies.Sun.x, m_bodies.Sun.y, m_bodies.Sun.z, kSunRadius * m_settings.SunSize };
        const float sunColor[4] = { m_sunIlluminance.x, m_sunIlluminance.y, m_sunIlluminance.z, kSunDiscLuminance };
        const bx::Vec3 moonPosition = bx::sub( bx::mul( m_bodies.Moon, SolarEclipse::MoonDistance ), bx::mul( m_cameraKm, 1000.f ) );
        const bx::Vec3 moonDirection = bx::normalize( moonPosition );
        const float moon[4] = { moonDirection.x, moonDirection.y, moonDirection.z, kMoonRadius * m_settings.MoonSize * SolarEclipse::MoonDistance / bx::length( moonPosition ) };
        const float moonColor[4] = { m_moonIlluminance.x * kMoonScattering, m_moonIlluminance.y * kMoonScattering, m_moonIlluminance.z * kMoonScattering, kMoonDiscLuminance * m_settings.MoonBrightness };
        const float atmosphere[4] = { m_aerosol, m_cameraKm.y, kGroundAlbedo, kNightGlow };
        const float camera[4] = { m_cameraKm.x, m_cameraKm.y, m_cameraKm.z, InClouds ? 1.f : 0.f };
        const float base = m_settings.CloudAltitude * 0.001f;
        const float layer[4] = { base, base + m_settings.CloudThickness * 0.001f, InClouds ? m_settings.CloudCoverage : 0.f, kCloudExtinction * m_settings.CloudDensity };
        const float wind[4] = { m_windOffset[0], m_windOffset[1], m_windOffset[2], kCloudAmbient };
        const float march[4] = { InLevels.Steps, InLevels.LightSteps, kCloudMaxDistance, kCloudHaze };
        const float quality[4] = { InLevels.StepLength, InLevels.FineDistance, InLevels.CarvedLightSteps, InLevels.LightStepGrowth };
        const float field[4] = { FieldTable( m_noise.LayerOffsets, m_settings.CloudCoverage ), FieldTable( m_noise.LayerSwell, m_settings.CloudCoverage ),
            FieldTable( m_noise.HeapOffsets, m_settings.CloudHeaps ), FieldTable( m_noise.HeapSwell, m_settings.CloudHeaps ) };
        const float towers[4] = { FieldTable( m_noise.HeapOffsets, m_settings.Convection ), kTowerHeight, kTowerNearest, m_settings.CloudHeapClearing };
        const float convection[4] = { m_settings.Convection, ( m_settings.WindDirection + m_settings.NorthOffset ) * kDegrees, m_settings.CloudClearing, m_settings.CloudClearingRadius * 0.001f };
        const float heaps[4] = { InClouds ? m_settings.CloudHeaps : 0.f, m_settings.CloudHeapHeight * 0.001f, InClouds ? m_settings.HighCloud : 0.f, m_settings.HighCloudAltitude * 0.001f };
        bgfx::setUniform( u_skySun, sun );
        bgfx::setUniform( u_skySunColor, sunColor );
        bgfx::setUniform( u_skyMoon, moon );
        bgfx::setUniform( u_skyMoonColor, moonColor );
        bgfx::setUniform( u_skyAtmosphere, atmosphere );
        bgfx::setUniform( u_skyCamera, camera );
        const float scattering[4] = { kSkyBrightness, kCloudBrightness, m_directionalLights.SunVisibility, 0.f };
        bgfx::setUniform( u_skyScattering, scattering );
        // The ground under the clouds has the sun's light where they leave it.
        const float shaded = CloudsEnabled() ? std::clamp( m_settings.CloudCoverage + 0.3f * m_settings.CloudHeaps, 0.f, 1.f ) * kGroundCloudShade : 0.f;
        const float ground[4] = { m_settings.GroundColor.x, m_settings.GroundColor.y, m_settings.GroundColor.z, 1.f - shaded };
        bgfx::setUniform( u_skyGround, ground );
        float eclipseSun[4], eclipseMoon[4], eclipseParams[4];
        m_eclipse.Uniforms( eclipseSun, eclipseMoon, eclipseParams );
        bgfx::setUniform( u_eclipseSun, eclipseSun );
        bgfx::setUniform( u_eclipseMoon, eclipseMoon );
        bgfx::setUniform( u_eclipseParams, eclipseParams );
        bgfx::setUniform( u_cloudLayer, layer );
        bgfx::setUniform( u_cloudWind, wind );
        bgfx::setUniform( u_cloudMarch, march );
        bgfx::setUniform( u_cloudQuality, quality );
        bgfx::setUniform( u_cloudConvection, convection );
        bgfx::setUniform( u_cloudHeaps, heaps );
        bgfx::setUniform( u_cloudField, field );
        bgfx::setUniform( u_cloudTowers, towers );
    }


    void DynamicSky::BindTextures( bool InClouds )
    {
        bgfx::setTexture( 0, s_skyTransmittance, m_transmittanceLut );
        bgfx::setTexture( 1, s_skyMultiScatter, m_multiScatterLut );
        bgfx::setTexture( 2, s_skyView, m_skyViewLut );
        const bool noise = InClouds && m_noiseReady;
        bgfx::setTexture( 4, s_cloudShape, noise ? m_shapeTexture : m_blackVolume );
        bgfx::setTexture( 5, s_cloudDetail, noise ? m_detailTexture : m_blackVolume );
        bgfx::setTexture( 6, s_cloudWeather, noise ? m_weatherTexture : m_blackTexture );
        bgfx::setTexture( 7, s_cloudField, noise ? m_fieldTexture : m_blackVolume );
        bgfx::setTexture( 8, s_cloudRank, noise ? m_rankTexture : m_blackTexture );
        bgfx::setTexture( 9, s_cloudHigh, noise ? m_highTexture : m_blackTexture );
        // (The sky's own draw puts the clouds' picture on this stage after.)
        bgfx::setTexture( 3, s_cloudApart, noise ? m_apartTexture : m_blackTexture );
    }


    void DynamicSky::Prepare( ViewAllocator& InViews, CameraData& InCamera )
    {
        OPTICK_EVENT( "DynamicSky::Prepare" );
        RenderLuts( InViews );
        RenderCloudShadow( InViews );
        RenderClouds( InViews, InCamera );
    }


    void DynamicSky::RenderCloudShadow( ViewAllocator& InViews )
    {
        if( !m_cloudShadowActive )
        {
            return;
        }
        const bgfx::ViewId view = InViews.Allocate( "Cloud Shadow" );
        if( view == UINT16_MAX )
        {
            // No shade at all this frame is worse than the wrong one: last frame's map stays.
            return;
        }
        OPTICK_EVENT( "DynamicSky::RenderCloudShadow" );
        SetupFullscreenView( view, m_cloudShadowBuffer, m_cloudShadowSize, m_cloudShadowSize );
        SetCommonUniforms( true, CloudLevels() );
        const float map[4] = { m_cameraKm.x, m_cameraKm.z, kCloudShadowWidth, kHighCloudShade };
        bgfx::setUniform( u_cloudShadowMap, map );
        BindTextures( true );
        // Only the blue channel: the rest of the texture is the environment BRDF table.
        bgfx::setState( BGFX_STATE_WRITE_B );
        screenSpaceQuad( 1.f, 1.f, 0.f, bgfx::getCaps()->originBottomLeft );
        bgfx::submit( view, m_shadowProgram.GetProgram() );
    }


    void DynamicSky::RenderLuts( ViewAllocator& InViews )
    {
        if( !m_transmittanceProgram.IsLoaded() || !m_multiScatterProgram.IsLoaded() || !m_skyViewProgram.IsLoaded() )
        {
            return;
        }
        // Transmittance and multiple scattering only change with the haze.
        if( m_lutAerosol != m_aerosol )
        {
            const bgfx::ViewId transmittanceView = InViews.Allocate( "Sky Transmittance" );
            const bgfx::ViewId multiScatterView = InViews.Allocate( "Sky Multiple Scattering" );
            if( transmittanceView != UINT16_MAX && multiScatterView != UINT16_MAX )
            {
                SetupFullscreenView( transmittanceView, m_transmittanceBuffer, kTransmittanceWidth, kTransmittanceHeight );
                SetCommonUniforms( false, CloudLevels() );
                SubmitFullscreen( transmittanceView, m_transmittanceProgram );

                SetupFullscreenView( multiScatterView, m_multiScatterBuffer, kMultiScatterSize, kMultiScatterSize );
                SetCommonUniforms( false, CloudLevels() );
                bgfx::setTexture( 0, s_skyTransmittance, m_transmittanceLut );
                SubmitFullscreen( multiScatterView, m_multiScatterProgram );
                m_lutAerosol = m_aerosol;
            }
        }

        // The sky from this camera's altitude, for this camera's sun and moon.
        const bgfx::ViewId skyView = InViews.Allocate( "Sky View" );
        if( skyView != UINT16_MAX )
        {
            SetupFullscreenView( skyView, m_skyViewBuffer, kSkyViewWidth, kSkyViewHeight );
            SetCommonUniforms( false, CloudLevels() );
            bgfx::setTexture( 0, s_skyTransmittance, m_transmittanceLut );
            bgfx::setTexture( 1, s_skyMultiScatter, m_multiScatterLut );
            SubmitFullscreen( skyView, m_skyViewProgram );
        }
    }


    void DynamicSky::RenderClouds( ViewAllocator& InViews, CameraData& InCamera )
    {
        if( !InCamera.Buffer )
        {
            return;
        }
        FrameBuffer& targets = *InCamera.Buffer;
        // The sky this frame's clouds are marched under: lights, then 0..1 settings, heights, place.
        constexpr int kSettings = 6;
        constexpr int kHeights = 13;
        constexpr int kPlace = 19;
        const float sky[FrameBuffer::kCloudSkyValues] = { m_bodies.Sun.x, m_bodies.Sun.y, m_bodies.Sun.z, m_bodies.Moon.x, m_bodies.Moon.y, m_bodies.Moon.z,
            m_settings.CloudCoverage, m_settings.CloudDensity, m_settings.Convection, m_settings.CloudClearing, m_directionalLights.SunVisibility, m_settings.CloudHeaps, m_settings.HighCloud,
            m_settings.CloudAltitude * 0.001f, m_settings.CloudThickness * 0.001f, m_settings.CloudClearingRadius * 0.001f, m_settings.CloudHeapHeight * 0.001f, m_settings.HighCloudAltitude * 0.001f, m_cameraKm.y,
            m_cameraKm.x, m_cameraKm.z };
        const float* was = targets.CloudSky;
        // How fast the sky is changing under the picture, 0 (still) .. 1: a light turning, the
        // weather, and the viewer's travel across the nearest cloud there can be (the angle it
        // moves through). The faster, the more of the samples' change the pixels between them
        // take each frame: the picture keeps up, a little noisier for it.
        float changing = 0.f;
        if( targets.CloudValid )
        {
            const float sunTurn = std::acos( std::clamp( sky[0] * was[0] + sky[1] * was[1] + sky[2] * was[2], -1.f, 1.f ) );
            const float moonTurn = std::acos( std::clamp( sky[3] * was[3] + sky[4] * was[4] + sky[5] * was[5], -1.f, 1.f ) );
            changing = std::max( sunTurn, moonTurn ) / kCloudChangeLight;
            for( int i = kSettings; i < kHeights; ++i )
            {
                changing = std::max( changing, std::abs( sky[i] - was[i] ) / kCloudChangeSetting );
            }
            const float base = m_settings.CloudAltitude * 0.001f;
            const float top = base + std::max( m_settings.CloudCoverage > 0.f ? m_settings.CloudThickness * 0.001f : 0.f, m_settings.CloudHeaps > 0.f ? m_settings.CloudHeapHeight * 0.001f : 0.f );
            const float nearest = std::max( { base - m_cameraKm.y, m_cameraKm.y - top, kCloudChangeNearest } );
            const float dx = sky[kPlace] - was[kPlace];
            const float dy = sky[kPlace - 1] - was[kPlace - 1];
            const float dz = sky[kPlace + 1] - was[kPlace + 1];
            changing = std::clamp( std::max( changing, std::sqrt( dx * dx + dy * dy + dz * dz ) / nearest / kCloudChangeTravel ), 0.f, 1.f );
        }
        // A sky that jumps (other weather, other heights, the viewer somewhere else) leaves a
        // history that is no longer the sky: it is dropped, as at a camera cut (below). Not
        // for a light that jumps: the cloud is where it was, and the picture follows its light
        // (the resolve holds it to this frame's samples). A sky whose hour turns fast jumped
        // many times a second.
        bool jumped = false;
        for( int i = kSettings; i < FrameBuffer::kCloudSkyValues; ++i )
        {
            jumped = jumped || std::abs( sky[i] - was[i] ) > ( i < kHeights ? kCloudJumpSetting : i < kPlace ? kCloudJumpHeight : kCloudJumpTravel );
        }
        // How far the camera has moved against the clouds since the history was marched: its own
        // travel (a climb's ViewerAltitude included) and the wind's.
        const float motion[4] = { sky[kPlace] - was[kPlace] + m_windOffset[0] - targets.CloudPreviousWind[0], sky[kPlace - 1] - was[kPlace - 1],
            sky[kPlace + 1] - was[kPlace + 1] + m_windOffset[1] - targets.CloudPreviousWind[1], 0.f };
        targets.CloudPreviousWind[0] = m_windOffset[0];
        targets.CloudPreviousWind[1] = m_windOffset[1];
        std::copy( sky, sky + FrameBuffer::kCloudSkyValues, targets.CloudSky );
        if( !CloudsEnabled() )
        {
            targets.CloudValid = false;
            return;
        }
        // (The sizes first: the picture this frame is drawn to may be another size from the
        // one before it, which is still what it is drawn over.)
        const CloudLevels levels = CloudLevels::For( m_settings.CloudQuality );
        targets.EnsureCloudTargets( levels.PictureScale );
        // Two passes: this frame's samples (one pixel of every 2x2 block of the picture, into a
        // target a quarter its size), then the picture, of those and of what it showed before.
        const bgfx::ViewId view = InViews.Allocate( "Clouds" );
        const bgfx::ViewId resolveView = InViews.Allocate( "Cloud Resolve" );
        if( view == UINT16_MAX || resolveView == UINT16_MAX )
        {
            targets.CloudValid = false;
            return;
        }
        OPTICK_EVENT( "DynamicSky::RenderClouds" );
        const uint32_t read = targets.CloudIndex;
        const uint32_t write = 1 - read;
        FrameBuffer::Mip& target = targets.CloudHistory[write];
        const FrameBuffer::Mip& marched = targets.CloudMarched;
        SetupFullscreenView( view, marched.Buffer, marched.Width, marched.Height );
        SetupFullscreenView( resolveView, target.Buffer, target.Width, target.Height );

        float right[4];
        float up[4];
        float forward[4];
        float tanX = 1.f;
        float tanY = 1.f;
        ComputeBasis( InCamera, right, up, forward, tanX, tanY );

        // Last frame's camera, to find where each direction was on screen.
        const float* previous = targets.CloudPreviousBasis;
        // A cut (the camera somewhere else, or looking another way, from one frame to the next):
        // what is near has moved across what is far, and the old picture has cloud where there
        // is now a gap. The picture starts again from this frame's samples, averaged (soft,
        // for want of more), and for the next few frames a marched sample counts for more of
        // its pixel, so it is sharp again in a tenth of a second. Somewhere else is further
        // than the camera was already travelling: one that falls or flies at a steady hundred
        // metres a second is no cut, however far that is in a frame.
        const float travelled[3] = { m_cameraWorld[0] - targets.CloudPreviousPosition[0], m_cameraWorld[1] - targets.CloudPreviousPosition[1], m_cameraWorld[2] - targets.CloudPreviousPosition[2] };
        const float* was3 = targets.CloudPreviousTravel;
        const float swerve = std::sqrt( ( travelled[0] - was3[0] ) * ( travelled[0] - was3[0] ) + ( travelled[1] - was3[1] ) * ( travelled[1] - was3[1] ) + ( travelled[2] - was3[2] ) * ( travelled[2] - was3[2] ) );
        const float speed = std::sqrt( was3[0] * was3[0] + was3[1] * was3[1] + was3[2] * was3[2] );
        const float turn = forward[0] * previous[6] + forward[1] * previous[7] + forward[2] * previous[8];
        if( !targets.CloudValid || jumped || swerve > kCloudCutTravel + kCloudCutSwerve * speed || turn < kCloudCutTurn )
        {
            targets.CloudRefresh = kCloudCutFrames;
            targets.CloudValid = false;
        }
        std::copy( m_cameraWorld, m_cameraWorld + 3, targets.CloudPreviousPosition );
        std::copy( travelled, travelled + 3, targets.CloudPreviousTravel );
        const float weight = targets.CloudRefresh > 0 ? kCloudCutWeight : kCloudHistoryWeight;
        const float share = targets.CloudRefresh > 0 ? kCloudChangeShare : kCloudHistoryShare + ( kCloudChangeShare - kCloudHistoryShare ) * changing;
        targets.CloudRefresh = targets.CloudRefresh > 0 ? targets.CloudRefresh - 1 : 0;
        const float historyRight[4] = { previous[0], previous[1], previous[2], targets.CloudValid ? 1.f : 0.f };
        const float historyUp[4] = { previous[3], previous[4], previous[5], weight };
        const float historyForward[4] = { previous[6], previous[7], previous[8], share };

        // Sub-pixel offsets cycle through a Halton (2, 3) sequence.
        auto halton = []( uint32_t InIndex, uint32_t InBase ) {
            float result = 0.f;
            float fraction = 1.f / static_cast<float>( InBase );
            for( uint32_t i = InIndex; i > 0; i /= InBase )
            {
                result += fraction * static_cast<float>( i % InBase );
                fraction /= static_cast<float>( InBase );
            }
            return result;
        };
        const uint32_t frame = targets.CloudFrame;
        // One pixel of every 2x2 block each frame, the diagonal ones in turn.
        constexpr float kTurns[4] = { 0.f, 3.f, 1.f, 2.f };
        // (The samples' jitter moves on every frame: each texel of the marched target is a new
        // ray each frame, and one that kept its jitter for its block's four turns put the same
        // noise into the picture four frames running.)
        const float frameParams[4] = { static_cast<float>( frame % 1024 ), halton( frame % 16 + 1, 2 ) - 0.5f, halton( frame % 16 + 1, 3 ) - 0.5f, kTurns[frame % 4] };
        const float sizes[4] = { static_cast<float>( target.Width ), static_cast<float>( target.Height ), static_cast<float>( marched.Width ), static_cast<float>( marched.Height ) };

        SetCommonUniforms( true, levels );
        bgfx::setUniform( u_skyBasisRight, right );
        bgfx::setUniform( u_skyBasisUp, up );
        bgfx::setUniform( u_skyBasisForward, forward );
        bgfx::setUniform( u_cloudFrame, frameParams );
        bgfx::setUniform( u_cloudTarget, sizes );
        BindTextures( true );
        SubmitFullscreen( view, m_cloudProgram );

        bgfx::setUniform( u_skyBasisRight, right );
        bgfx::setUniform( u_skyBasisUp, up );
        bgfx::setUniform( u_skyBasisForward, forward );
        bgfx::setUniform( u_cloudHistoryRight, historyRight );
        bgfx::setUniform( u_cloudHistoryUp, historyUp );
        bgfx::setUniform( u_cloudHistoryForward, historyForward );
        bgfx::setUniform( u_cloudFrame, frameParams );
        bgfx::setUniform( u_cloudTarget, sizes );
        bgfx::setUniform( u_cloudMotion, motion );
        bgfx::setTexture( 0, s_cloudMarched, marched.Color );
        bgfx::setTexture( 1, s_cloudMarchedDistance, targets.CloudMarchedDistance );
        bgfx::setTexture( 3, s_cloudHistory, targets.CloudValid ? targets.CloudHistory[read].Color : m_blackTexture );
        bgfx::setTexture( 10, s_cloudHistoryDistance, targets.CloudValid ? targets.CloudDistance[read] : m_blackTexture );
        SubmitFullscreen( resolveView, m_cloudResolveProgram );

        targets.CloudIndex = write;
        targets.CloudValid = true;
        ++targets.CloudFrame;
        // right / tan(half fov) projects a direction straight to NDC (right carries one tan already).
        const float scaleX = 1.f / ( tanX * tanX );
        const float scaleY = 1.f / ( tanY * tanY );
        const float basis[9] = { right[0] * scaleX, right[1] * scaleX, right[2] * scaleX, up[0] * scaleY, up[1] * scaleY, up[2] * scaleY, forward[0], forward[1], forward[2] };
        std::copy( basis, basis + 9, targets.CloudPreviousBasis );
    }


    void DynamicSky::Draw( bgfx::ViewId InView, const CameraData& InCamera )
    {
        if( !m_skyProgram.IsLoaded() )
        {
            return;
        }
        float right[4];
        float up[4];
        float forward[4];
        float tanX = 1.f;
        float tanY = 1.f;
        ComputeBasis( InCamera, right, up, forward, tanX, tanY );
        const FrameBuffer* targets = InCamera.Buffer;
        const bool clouds = CloudsEnabled() && targets && targets->CloudValid;
        SetCommonUniforms( clouds, CloudLevels() );
        bgfx::setUniform( u_skyBasisRight, right );
        bgfx::setUniform( u_skyBasisUp, up );
        bgfx::setUniform( u_skyBasisForward, forward );
        // The scene under the layer first: the sky below overwrites what the sheet drew over it.
        if( clouds && m_settings.SceneUnderClouds && InCamera.Position.y > m_settings.SceneUnderCloudsBelow + 0.5f )
        {
            DrawVeil( InView, InCamera, targets->CloudHistory[targets->CloudIndex].Color );
        }

        const float height = targets ? static_cast<float>( std::max<uint32_t>( targets->Height, 1 ) ) : 720.f;
        const float starsX[4] = { m_bodies.Equatorial[0].x, m_bodies.Equatorial[0].y, m_bodies.Equatorial[0].z, m_settings.StarBrightness };
        const float starsY[4] = { m_bodies.Equatorial[1].x, m_bodies.Equatorial[1].y, m_bodies.Equatorial[1].z, m_timeSeconds };
        const float starsZ[4] = { m_bodies.Equatorial[2].x, m_bodies.Equatorial[2].y, m_bodies.Equatorial[2].z, 2.f * tanY / height };
        const float galaxy[4] = { m_bodies.GalaxyPole.x, m_bodies.GalaxyPole.y, m_bodies.GalaxyPole.z, kMilkyWayBrightness * m_settings.StarBrightness };
        const float galaxyCentre[4] = { m_bodies.GalaxyCentre.x, m_bodies.GalaxyCentre.y, m_bodies.GalaxyCentre.z, 0.f };
        const float moonUp[4] = { m_bodies.MoonUp.x, m_bodies.MoonUp.y, m_bodies.MoonUp.z, 0.025f * ( 1.f - m_bodies.MoonLitFraction ) * ( 1.f - Smoothstep( -0.1f, 0.05f, m_bodies.Sun.y ) ) };
        bgfx::setUniform( u_skyStarsX, starsX );
        bgfx::setUniform( u_skyStarsY, starsY );
        bgfx::setUniform( u_skyStarsZ, starsZ );
        bgfx::setUniform( u_skyGalaxy, galaxy );
        bgfx::setUniform( u_skyGalaxyCentre, galaxyCentre );
        bgfx::setUniform( u_skyMoonUp, moonUp );

        bgfx::setTexture( 0, s_skyTransmittance, m_transmittanceLut );
        bgfx::setTexture( 2, s_skyView, m_skyViewLut );
        bgfx::setTexture( 3, s_skyClouds, clouds ? targets->CloudHistory[targets->CloudIndex].Color : m_blackTexture );
        // The moon's surface and the Milky Way reuse the cloud noise.
        bgfx::setTexture( 4, s_cloudShape, m_noiseReady ? m_shapeTexture : m_blackVolume );
        bgfx::setTexture( 5, s_cloudDetail, m_noiseReady ? m_detailTexture : m_blackVolume );

        // Only where nothing has been drawn: the far plane passes against the cleared depth.
        bgfx::setState( BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL );
        screenSpaceQuad( 1.f, 1.f, 0.f, bgfx::getCaps()->originBottomLeft );
        bgfx::submit( InView, m_skyProgram.GetProgram() );
    }


    void DynamicSky::DrawVeil( bgfx::ViewId InView, const CameraData& InCamera, bgfx::TextureHandle InClouds )
    {
        // A level sheet at the height, out past the far plane round the camera: wherever the scene
        // lies beyond it (under it, seen from above) the sky's clouds go over the scene, blended
        // scene * a + rgb as the sky blends them over itself, and far off the scene gives way to the
        // sky's own ground (CloudVeil.frag). With SceneUnderCloudsBeyond the sheet ends that far
        // from the camera in walls, down from it and up: what stands beyond them is veiled at any
        // height (hills on the set's horizon, taller than the sheet is deep). A ray from the camera
        // leaves the sheet and its walls once, so no pixel is veiled twice. Nothing nearer is
        // touched, and the sky drawn next replaces what they put on the background. Draw has set
        // the sky's uniforms.
        const bool walled = m_settings.SceneUnderCloudsBeyond > 0.f && m_settings.SceneUnderCloudsBeyond < InCamera.Far;
        const uint32_t count = walled ? 30 : 6;
        if( !m_veilProgram.IsLoaded() || bgfx::getAvailTransientVertexBuffer( count, PosTexCoordVertex::ms_layout ) < count )
        {
            return;
        }
        bgfx::TransientVertexBuffer vertices;
        bgfx::allocTransientVertexBuffer( &vertices, count, PosTexCoordVertex::ms_layout );
        PosTexCoordVertex* vertex = reinterpret_cast<PosTexCoordVertex*>( vertices.data );
        const float far = std::max( InCamera.Far, 1.f );
        const float reach = walled ? m_settings.SceneUnderCloudsBeyond : far * 1.5f;
        const float y = m_settings.SceneUnderCloudsBelow;
        const float corners[4][2] = { { -reach, -reach }, { reach, -reach }, { reach, reach }, { -reach, reach } };
        const int order[6] = { 0, 1, 2, 0, 2, 3 };
        auto put = [&]( float InX, float InY, float InZ ) {
            vertex->vec = Vector3( InCamera.Position.x + InX, InY, InCamera.Position.z + InZ );
            vertex->coords = Vector2( 0.f, 0.f );
            ++vertex;
        };
        for( int i = 0; i < 6; ++i )
        {
            put( corners[order[i]][0], y, corners[order[i]][1] );
        }
        if( walled )
        {
            const float low = InCamera.Position.y - far * 1.5f;
            const float high = InCamera.Position.y + far * 1.5f;
            for( int side = 0; side < 4; ++side )
            {
                const float* a = corners[side];
                const float* b = corners[( side + 1 ) % 4];
                const float quad[4][3] = { { a[0], low, a[1] }, { b[0], low, b[1] }, { b[0], high, b[1] }, { a[0], high, a[1] } };
                for( int i = 0; i < 6; ++i )
                {
                    put( quad[order[i]][0], quad[order[i]][1], quad[order[i]][2] );
                }
            }
        }
        bgfx::setVertexBuffer( 0, &vertices );
        bgfx::setTexture( 0, s_skyTransmittance, m_transmittanceLut );
        bgfx::setTexture( 2, s_skyView, m_skyViewLut );
        bgfx::setTexture( 3, s_skyClouds, InClouds );
        bgfx::setState( BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_BLEND_FUNC( BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_SRC_ALPHA ) );
        bgfx::submit( InView, m_veilProgram.GetProgram() );
    }


    const ShaderCommand& DynamicSky::BindCapture()
    {
        const bool clouds = CloudsEnabled();
        CloudLevels levels;
        levels.Steps = kCloudCaptureSteps;
        levels.LightSteps = kCloudCaptureLightSteps;
        SetCommonUniforms( clouds, levels );
        BindTextures( clouds );
        return m_captureProgram;
    }
}

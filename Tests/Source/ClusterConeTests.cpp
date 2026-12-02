#include <doctest/doctest.h>
#include "Lighting/ClusterBuilder.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <random>

// ME-367: spots are kept out of the clusters their cone misses, never out of one it reaches.

namespace
{
    using Moonlight::ClusterBuilder;

    bool Touches( const glm::vec3& InApex, const glm::vec3& InAxis, float InDegrees, float InRange, const glm::vec3& InMin, const glm::vec3& InMax )
    {
        return ClusterBuilder::ConeTouchesBox( InApex, glm::normalize( InAxis ), std::cos( glm::radians( InDegrees ) ), InRange, InMin, InMax );
    }

    // Is the point inside the spherical sector (what Lighting.sh lights, edges included)?
    bool InSector( const glm::vec3& InApex, const glm::vec3& InAxis, float InCosOuter, float InRange, const glm::vec3& InPoint )
    {
        const glm::vec3 toPoint = InPoint - InApex;
        const float distance = glm::length( toPoint );
        if( distance > InRange )
        {
            return false;
        }
        return distance < 1e-6f || glm::dot( toPoint, InAxis ) >= InCosOuter * distance;
    }

    struct ConeFixture
    {
        // Camera at the origin looking down +Z (left-handed, like the renderer's views).
        Matrix4 View = Matrix4( glm::mat4( 1.f ) );
        Matrix4 Projection = Matrix4( glm::perspectiveLH( glm::radians( 60.f ), 16.f / 9.f, 0.1f, 100.f ) );
        ClusterBuilder Builder;

        void Build( const std::vector<Moonlight::LightCommand>& InLights )
        {
            Builder.Build( InLights, View, Projection, 0.1f, 100.f, 1600.f, 900.f );
        }

        uint32_t Assignments() const
        {
            return Builder.GetStats().Assignments;
        }

        // Every point of the spot's world-space sector the camera sees falls in a cluster listing
        // light 0.
        // Returns how many points were checked.
        int CheckCoverage( const Moonlight::LightCommand& InSpot ) const
        {
            const glm::vec3 apex = InSpot.Position.InternalVector;
            const glm::vec3 axis = glm::normalize( InSpot.Direction.InternalVector );
            const glm::vec3 side = glm::normalize( glm::cross( axis, std::abs( axis.y ) < 0.9f ? glm::vec3( 0.f, 1.f, 0.f ) : glm::vec3( 1.f, 0.f, 0.f ) ) );
            const glm::vec3 up = glm::cross( side, axis );
            const float outer = std::acos( InSpot.CosOuter ) * 0.999f;
            const glm::mat4 projection = Projection.GetInternalMatrix();
            const ClusterBuilder::Params& params = Builder.GetParams();
            int checked = 0;
            for( int d = 1; d <= 40; ++d )
            {
                const float distance = InSpot.Range * d / 40.f * 0.999f;
                for( int a = 0; a <= 6; ++a )
                {
                    const float angle = outer * a / 6.f;
                    for( int r = 0; r < 16; ++r )
                    {
                        const float turn = glm::two_pi<float>() * r / 16.f;
                        const glm::vec3 world = apex + distance * ( axis * std::cos( angle ) + ( side * std::cos( turn ) + up * std::sin( turn ) ) * std::sin( angle ) );
                        const glm::vec3 point = glm::vec3( View.GetInternalMatrix() * glm::vec4( world, 1.f ) );
                        if( point.z <= 0.11f || point.z >= 99.f )
                        {
                            continue;
                        }
                        const glm::vec4 clip = projection * glm::vec4( point, 1.f );
                        const float x = clip.x / clip.w, y = clip.y / clip.w;
                        if( std::abs( x ) >= 0.999f || std::abs( y ) >= 0.999f )
                        {
                            continue;
                        }
                        const uint32_t tileX = static_cast<uint32_t>( ( x * 0.5f + 0.5f ) * ClusterBuilder::kGridX );
                        const uint32_t tileY = static_cast<uint32_t>( ( 0.5f - y * 0.5f ) * ClusterBuilder::kGridY );
                        const int rawSlice = static_cast<int>( std::floor( std::log( point.z ) * params.SliceScale + params.SliceBias ) );
                        const uint32_t slice = static_cast<uint32_t>( std::clamp( rawSlice, 0, static_cast<int>( ClusterBuilder::kGridZ ) - 1 ) );
                        const uint32_t cluster = tileX + tileY * ClusterBuilder::kGridX + slice * ClusterBuilder::kGridX * ClusterBuilder::kGridY;
                        CHECK( Builder.GetGrid()[cluster * 4 + 1] == 1.f );
                        ++checked;
                    }
                }
            }
            return checked;
        }
    };

    Moonlight::LightCommand Spot( const Vector3& InPosition, const Vector3& InDirection, float InRange, float InOuterDegrees )
    {
        Moonlight::LightCommand light;
        light.Type = Moonlight::LightType::Spot;
        light.Position = InPosition;
        light.Direction = InDirection;
        light.Range = InRange;
        light.CosOuter = std::cos( glm::radians( InOuterDegrees ) );
        light.CosInner = std::min( 1.f, light.CosOuter + 0.02f );
        return light;
    }

    // Restores the builder's switches after a test changes them.
    struct SwitchGuard
    {
        bool Boxes = ClusterBuilder::TestClusterBoxes;
        bool Cones = ClusterBuilder::TestSpotCones;
        ~SwitchGuard()
        {
            ClusterBuilder::TestClusterBoxes = Boxes;
            ClusterBuilder::TestSpotCones = Cones;
        }
    };
}

TEST_CASE( "Cluster cones: a box on the axis touches, one beside the beam doesn't" )
{
    const glm::vec3 apex( 0.f );
    const glm::vec3 axis( 0.f, 0.f, 1.f );
    // Inside: around the axis halfway down the beam.
    CHECK( Touches( apex, axis, 20.f, 10.f, { -0.5f, -0.5f, 4.5f }, { 0.5f, 0.5f, 5.5f } ) );
    // Outside: well to the side, in range.
    CHECK_FALSE( Touches( apex, axis, 20.f, 10.f, { 5.f, -0.5f, 4.5f }, { 6.f, 0.5f, 5.5f } ) );
    // Behind the apex.
    CHECK_FALSE( Touches( apex, axis, 20.f, 10.f, { -0.5f, -0.5f, -3.f }, { 0.5f, 0.5f, -2.f } ) );
    // Past the range, on the axis.
    CHECK_FALSE( Touches( apex, axis, 20.f, 10.f, { -0.5f, -0.5f, 11.f }, { 0.5f, 0.5f, 12.f } ) );
    // Just inside the range, on the axis.
    CHECK( Touches( apex, axis, 20.f, 10.f, { -0.5f, -0.5f, 9.9f }, { 0.5f, 0.5f, 10.9f } ) );
}

TEST_CASE( "Cluster cones: a box grazing the cone's surface or holding the apex touches" )
{
    const glm::vec3 apex( 1.f, 2.f, 3.f );
    const glm::vec3 axis( 0.f, 0.f, 1.f );
    const float degrees = 30.f;
    // A box whose corner sits exactly on the cone's edge, 5 m down the beam.
    const float edge = 5.f * std::tan( glm::radians( degrees ) );
    CHECK( Touches( apex, axis, degrees, 10.f, apex + glm::vec3( edge, -0.25f, 5.f ), apex + glm::vec3( edge + 0.5f, 0.25f, 5.5f ) ) );
    // The same box a hair inside the edge.
    CHECK( Touches( apex, axis, degrees, 10.f, apex + glm::vec3( edge - 0.01f, -0.25f, 5.f ), apex + glm::vec3( edge + 0.49f, 0.25f, 5.5f ) ) );
    // The apex inside a box, the beam pointing away from most of it.
    CHECK( Touches( apex, glm::vec3( 0.f, 0.f, -1.f ), 2.f, 10.f, apex - glm::vec3( 0.1f ), apex + glm::vec3( 3.f ) ) );
    CHECK( Touches( apex, axis, 1.f, 0.5f, apex - glm::vec3( 0.01f ), apex + glm::vec3( 0.01f ) ) );
}

TEST_CASE( "Cluster cones: wide and very narrow cones" )
{
    const glm::vec3 apex( 0.f );
    const glm::vec3 axis( 0.f, 0.f, 1.f );
    // 85 degrees reaches almost sideways.
    CHECK( Touches( apex, axis, 85.f, 10.f, { 6.f, -0.5f, 0.6f }, { 7.f, 0.5f, 1.6f } ) );
    CHECK_FALSE( Touches( apex, axis, 85.f, 10.f, { 6.f, -0.5f, -3.f }, { 7.f, 0.5f, -2.f } ) );
    // 90 degrees: a hemisphere.
    CHECK( Touches( apex, axis, 90.f, 10.f, { 6.f, -0.5f, -0.2f }, { 7.f, 0.5f, 0.8f } ) );
    // 0.5 degrees, 60 m long: on the axis far down, yes; a metre off it, no.
    CHECK( Touches( apex, axis, 0.5f, 60.f, { -0.2f, -0.2f, 55.f }, { 0.2f, 0.2f, 56.f } ) );
    CHECK_FALSE( Touches( apex, axis, 0.5f, 60.f, { 1.f, -0.2f, 55.f }, { 1.4f, 0.2f, 56.f } ) );
    // A beam aimed across a box's diagonal.
    CHECK( Touches( apex, glm::vec3( 1.f, 1.f, 1.f ), 0.5f, 60.f, { 19.f, 19.f, 19.f }, { 21.f, 21.f, 21.f } ) );
}

TEST_CASE( "Cluster cones: never false for a box holding a lit point (random boxes and cones)" )
{
    std::mt19937 random( 367 );
    std::uniform_real_distribution<float> unit( -1.f, 1.f );
    std::uniform_real_distribution<float> zeroOne( 0.f, 1.f );
    int lit = 0;
    int rejected = 0;
    for( int trial = 0; trial < 4000; ++trial )
    {
        const glm::vec3 apex( unit( random ) * 3.f, unit( random ) * 3.f, unit( random ) * 3.f );
        glm::vec3 axis( unit( random ), unit( random ), unit( random ) );
        if( glm::length( axis ) < 0.1f )
        {
            continue;
        }
        axis = glm::normalize( axis );
        const float degrees = 0.5f + zeroOne( random ) * 89.f;
        const float cosOuter = std::cos( glm::radians( degrees ) );
        const float range = 0.5f + zeroOne( random ) * 12.f;
        const glm::vec3 boxMin( unit( random ) * 8.f, unit( random ) * 8.f, unit( random ) * 8.f );
        const glm::vec3 boxMax = boxMin + glm::vec3( 0.05f + zeroOne( random ) * 3.f, 0.05f + zeroOne( random ) * 3.f, 0.05f + zeroOne( random ) * 3.f );
        const bool touches = ClusterBuilder::ConeTouchesBox( apex, axis, cosOuter, range, boxMin, boxMax );
        rejected += touches ? 0 : 1;
        bool anyLit = false;
        for( int i = 0; i < 6 && !anyLit; ++i )
        {
            for( int j = 0; j < 6 && !anyLit; ++j )
            {
                for( int k = 0; k < 6 && !anyLit; ++k )
                {
                    const glm::vec3 point = boxMin + ( boxMax - boxMin ) * glm::vec3( i / 5.f, j / 5.f, k / 5.f );
                    anyLit = InSector( apex, axis, cosOuter, range, point );
                }
            }
        }
        if( anyLit )
        {
            ++lit;
            CAPTURE( trial );
            CHECK( touches );
        }
    }
    // Both outcomes were exercised.
    CHECK( lit > 200 );
    CHECK( rejected > 1000 );
}

TEST_CASE( "Cluster cones: a long narrow spot lands only along its beam, and in every cluster it lights" )
{
    SwitchGuard guard;
    ConeFixture fixture;
    // A follow spot from above and behind the camera, down across the whole view and past the far
    // plane (the cone is longer than the frustum).
    const Moonlight::LightCommand longSpot = Spot( Vector3( -2.f, 6.f, -4.f ), Vector3( 0.15f, -0.08f, 1.f ), 160.f, 3.f );
    // A stage spot in front of the camera, aimed sideways.
    const Moonlight::LightCommand stageSpot = Spot( Vector3( -4.f, 3.f, 12.f ), Vector3( 1.f, -0.4f, 0.6f ), 14.f, 8.f );
    // A wide wash, and a narrow spot whose apex is inside the near clusters.
    const Moonlight::LightCommand wash = Spot( Vector3( 3.f, 4.f, 20.f ), Vector3( -0.2f, -1.f, 0.1f ), 12.f, 70.f );
    const Moonlight::LightCommand nearSpot = Spot( Vector3( 0.05f, 0.f, 0.3f ), Vector3( 0.3f, 0.1f, 1.f ), 40.f, 5.f );

    for( const Moonlight::LightCommand& spot : { longSpot, stageSpot, wash, nearSpot } )
    {
        CAPTURE( spot.Range );
        ClusterBuilder::TestSpotCones = true;
        fixture.Build( { spot } );
        CHECK( fixture.CheckCoverage( spot ) > 300 );
        const uint32_t cone = fixture.Assignments();

        ClusterBuilder::TestSpotCones = false;
        fixture.Build( { spot } );
        const uint32_t sphere = fixture.Assignments();
        CHECK( cone <= sphere );
        MESSAGE( "assignments with the cone test " << cone << ", sphere only " << sphere );
        if( spot.CosOuter > std::cos( glm::radians( 10.f ) ) )
        {
            // Narrow beams: several-fold fewer clusters.
            CHECK( cone * 3 < sphere );
        }
    }
}

TEST_CASE( "Cluster cones: never false for a box around or beside a lit point (points from the sector)" )
{
    std::mt19937 random( 3670 );
    std::uniform_real_distribution<float> unit( -1.f, 1.f );
    std::uniform_real_distribution<float> zeroOne( 0.f, 1.f );
    int checked = 0;
    for( int trial = 0; trial < 3000; ++trial )
    {
        const glm::vec3 apex( unit( random ) * 5.f, unit( random ) * 5.f, unit( random ) * 5.f );
        glm::vec3 axis( unit( random ), unit( random ), unit( random ) );
        if( glm::length( axis ) < 0.1f )
        {
            continue;
        }
        axis = glm::normalize( axis );
        const float degrees = trial % 3 == 0 ? 0.2f + zeroOne( random ) * 2.f : 0.5f + zeroOne( random ) * 89.f;
        const float cosOuter = std::cos( glm::radians( degrees ) );
        const float range = 0.5f + zeroOne( random ) * ( trial % 2 == 0 ? 15.f : 400.f );
        const glm::vec3 side = glm::normalize( glm::cross( axis, std::abs( axis.y ) < 0.9f ? glm::vec3( 0.f, 1.f, 0.f ) : glm::vec3( 1.f, 0.f, 0.f ) ) );
        const glm::vec3 up = glm::cross( side, axis );
        // A point in the sector, biased to the rim and the range shell.
        const float angle = glm::radians( degrees ) * ( zeroOne( random ) < 0.5f ? 1.f : std::sqrt( zeroOne( random ) ) );
        const float distance = range * ( zeroOne( random ) < 0.5f ? 1.f : std::cbrt( zeroOne( random ) ) );
        const float turn = glm::two_pi<float>() * zeroOne( random );
        const glm::vec3 point = apex + distance * ( axis * std::cos( angle ) + ( side * std::cos( turn ) + up * std::sin( turn ) ) * std::sin( angle ) );
        // Boxes from a centimetre to far-slice sized, long and thin too, with the point anywhere in
        // them (corners and faces included).
        const float scale = std::pow( 10.f, -2.f + zeroOne( random ) * 4.f );
        const glm::vec3 size = scale * glm::vec3( 0.05f + zeroOne( random ), 0.05f + zeroOne( random ), 0.05f + zeroOne( random ) * 6.f );
        glm::vec3 where( zeroOne( random ), zeroOne( random ), zeroOne( random ) );
        if( trial % 4 == 0 )
        {
            where = glm::round( where );
        }
        const glm::vec3 boxMin = point - size * where;
        CAPTURE( trial );
        CHECK( ClusterBuilder::ConeTouchesBox( apex, axis, cosOuter, range, boxMin, boxMin + size ) );
        ++checked;
    }
    CHECK( checked > 2500 );
}

TEST_CASE( "Cluster cones: spots stay in every cluster they light under a moved, turned camera and a jittered projection" )
{
    ConeFixture fixture;
    // Eye off the origin looking across the scene; the spots are in world space.
    fixture.View = Matrix4( glm::lookAtLH( glm::vec3( 7.f, 3.f, -6.f ), glm::vec3( -1.f, 0.5f, 14.f ), glm::vec3( 0.f, 1.f, 0.f ) ) );
    glm::mat4 jittered = glm::perspectiveLH( glm::radians( 60.f ), 16.f / 9.f, 0.1f, 100.f );
    // A sub-pixel shift (TAA style): x and y offsets in NDC.
    jittered[2][0] += 0.4f / 1600.f;
    jittered[2][1] -= 0.3f / 900.f;
    const Moonlight::LightCommand spots[] = {
        Spot( Vector3( 0.f, 8.f, 10.f ), Vector3( 0.2f, -1.f, 0.3f ), 30.f, 6.f ),
        Spot( Vector3( 7.5f, 3.2f, -5.5f ), Vector3( -0.4f, -0.05f, 1.f ), 120.f, 2.f ),
        Spot( Vector3( -6.f, 1.f, 20.f ), Vector3( 1.f, 0.1f, -0.2f ), 18.f, 35.f ),
    };
    for( const bool jitter : { false, true } )
    {
        fixture.Projection = jitter ? Matrix4( jittered ) : Matrix4( glm::perspectiveLH( glm::radians( 60.f ), 16.f / 9.f, 0.1f, 100.f ) );
        for( const Moonlight::LightCommand& spot : spots )
        {
            CAPTURE( jitter );
            CAPTURE( spot.Range );
            fixture.Build( { spot } );
            CHECK( fixture.CheckCoverage( spot ) > 100 );
        }
    }
}

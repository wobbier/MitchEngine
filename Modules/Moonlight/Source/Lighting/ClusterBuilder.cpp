#include "ClusterBuilder.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Moonlight
{
    namespace
    {
        // The sphere around everything a light can reach. A spot lights only its cone out to Range
        // (a spherical sector: Lighting.sh's localLightCone is zero past the outer angle), so it
        // gets the smallest sphere around that sector instead of the whole Range sphere: through
        // the apex and the rim up to 45 degrees, centred on the rim's circle up to 90.
        void LightBounds( const LightCommand& InLight, glm::vec3& OutCenter, float& OutRadius )
        {
            OutCenter = InLight.Position.InternalVector;
            OutRadius = InLight.GetBoundingRadius();
            const float axisLength = InLight.Direction.Length();
            const float cosOuter = std::clamp( InLight.CosOuter, -1.f, 1.f );
            if( InLight.Type != LightType::Spot || axisLength < 1e-6f || cosOuter <= 0.f )
            {
                return;
            }
            const glm::vec3 axis = InLight.Direction.InternalVector / axisLength;
            float along = 0.f;
            if( cosOuter >= 0.70710678f )
            {
                along = OutRadius = InLight.Range / ( 2.f * cosOuter );
            }
            else
            {
                along = InLight.Range * cosOuter;
                OutRadius = InLight.Range * std::sqrt( 1.f - cosOuter * cosOuter );
            }
            OutCenter += axis * along;
            OutRadius *= 1.001f;   // rounding slack: the bound stays outside the cone
        }
    }


    bool ClusterBuilder::ConeTouchesBox( const glm::vec3& InApex, const glm::vec3& InAxis, float InCosOuter, float InRange, const glm::vec3& InBoxMin, const glm::vec3& InBoxMax, float InSlack, float InSlackAbsolute )
    {
        // The box's bounding sphere against the sector ("Cull that cone", Wronski 2017): out of
        // range, wholly behind the apex, or further than its radius from the cone's surface. Each
        // test only ever keeps too much: the sphere is bigger than the box, and past 90 degrees off
        // the cone's edge the distance to the surface is underestimated.
        const glm::vec3 center = ( InBoxMin + InBoxMax ) * 0.5f;
        const float radius = glm::length( InBoxMax - InBoxMin ) * 0.5f * InSlack + InSlackAbsolute;
        const glm::vec3 toCenter = center - InApex;
        const float lengthSquared = glm::dot( toCenter, toCenter );
        const float reach = InRange + radius;
        if( lengthSquared > reach * reach )
        {
            return false;
        }
        const float along = glm::dot( toCenter, InAxis );
        if( along < -radius )
        {
            return false;
        }
        const float cosOuter = std::clamp( InCosOuter, 0.f, 1.f );
        const float sinOuter = std::sqrt( 1.f - cosOuter * cosOuter );
        const float across = glm::length( toCenter - InAxis * along );
        return cosOuter * across - along * sinOuter <= radius;
    }


    bool ClusterBuilder::BuildCornerRays( const glm::mat4& InProjection, float InNear, float InFar )
    {
        // Each tile corner's view ray as x = a.x + b.x * z, y = a.y + b.y * z, from two points the
        // inverse projection gives for that NDC x and y (oblique and orthographic projections too:
        // only the depth mapping differs).
        const glm::mat4 inverse = glm::inverse( InProjection );
        for( uint32_t gy = 0; gy < kCornersY; ++gy )
        {
            for( uint32_t gx = 0; gx < kCornersX; ++gx )
            {
                // Tile rows count from the top (NDC y up).
                const float x = -1.f + 2.f * static_cast<float>( gx ) / kGridX;
                const float y = 1.f - 2.f * static_cast<float>( gy ) / kGridY;
                const glm::vec4 h0 = inverse * glm::vec4( x, y, 0.f, 1.f );
                const glm::vec4 h1 = inverse * glm::vec4( x, y, 0.5f, 1.f );
                if( std::abs( h0.w ) < 1e-12f || std::abs( h1.w ) < 1e-12f )
                {
                    return false;
                }
                const glm::vec3 p0 = glm::vec3( h0 ) / h0.w;
                const glm::vec3 p1 = glm::vec3( h1 ) / h1.w;
                const float dz = p1.z - p0.z;
                if( !std::isfinite( dz ) || std::abs( dz ) < 1e-9f )
                {
                    return false;
                }
                const glm::vec2 slope = ( glm::vec2( p1 ) - glm::vec2( p0 ) ) / dz;
                const glm::vec2 offset = glm::vec2( p0 ) - slope * p0.z;
                m_cornerRays[gx + gy * kCornersX] = glm::vec4( offset, slope );
            }
        }
        for( uint32_t z = 0; z < kGridZ; ++z )
        {
            // The slice's depth range, the inverse of Prepare's sliceOf. Slice 0 reaches back to the
            // eye: fog marches and froxels look up clusters closer than the near plane (clamped
            // into slice 0), so its box must hold those points too.
            const float d0 = z == 0 ? std::min( InNear, 0.f ) : std::exp( ( static_cast<float>( z ) - m_params.SliceBias ) / m_params.SliceScale );
            const float d1 = z + 1 == kGridZ ? InFar : std::exp( ( static_cast<float>( z + 1 ) - m_params.SliceBias ) / m_params.SliceScale );
            m_sliceDepths[z] = glm::vec2( d0, d1 );
        }
        return true;
    }


    void ClusterBuilder::ClusterBox( uint32_t InCluster, glm::vec3& OutMin, glm::vec3& OutMax ) const
    {
        const uint32_t x = InCluster % kGridX;
        const uint32_t y = ( InCluster / kGridX ) % kGridY;
        const uint32_t z = InCluster / ( kGridX * kGridY );
        const glm::vec2 depths = m_sliceDepths[z];
        glm::vec2 lo( std::numeric_limits<float>::max() );
        glm::vec2 hi( -std::numeric_limits<float>::max() );
        for( uint32_t corner = 0; corner < 4; ++corner )
        {
            const glm::vec4 ray = m_cornerRays[( x + ( corner & 1 ) ) + ( y + ( corner >> 1 ) ) * kCornersX];
            for( const float depth : { depths.x, depths.y } )
            {
                const glm::vec2 point = glm::vec2( ray.x, ray.y ) + glm::vec2( ray.z, ray.w ) * depth;
                lo = glm::min( lo, point );
                hi = glm::max( hi, point );
            }
        }
        OutMin = glm::vec3( lo, depths.x );
        OutMax = glm::vec3( hi, depths.y );
    }


    void ClusterBuilder::BuildClusterBoxes()
    {
        for( uint32_t cluster = 0; cluster < kClusterCount; ++cluster )
        {
            ClusterBox( cluster, m_clusterMin[cluster], m_clusterMax[cluster] );
        }
    }


    bool ClusterBuilder::ClusterTakesLight( const PreparedLight& InLight, int InX, int InY, int InZ, const glm::vec3& InBoxMin, const glm::vec3& InBoxMax )
    {
        if( InX < InLight.TileMinX || InX > InLight.TileMaxX || InY < InLight.TileMinY || InY > InLight.TileMaxY || InZ < InLight.SliceMin || InZ > InLight.SliceMax )
        {
            return false;
        }
        const glm::vec3 nearest = glm::clamp( InLight.Center, InBoxMin, InBoxMax );
        const glm::vec3 delta = InLight.Center - nearest;
        if( glm::dot( delta, delta ) > InLight.RadiusSquared )
        {
            return false;
        }
        // The same slack idea: 1% of the box and a centimetre, more than a pixel of jitter at any
        // depth.
        return !InLight.TestCone || ConeTouchesBox( InLight.Apex, InLight.Axis, InLight.CosOuter, InLight.Range, InBoxMin, InBoxMax, 1.01f, 0.01f );
    }


    void ClusterBuilder::Prepare( const std::vector<LightCommand>& InLights, const Matrix4& InView, const Matrix4& InProjection, float InNear, float InFar, float InWidth, float InHeight )
    {
        const float nearPlane = std::max( InNear, 0.001f );
        const float farPlane = std::max( InFar, nearPlane + 0.01f );
        const float logRatio = std::log( farPlane / nearPlane );
        m_params.TileWidth = std::max( InWidth, 1.f ) / kGridX;
        m_params.TileHeight = std::max( InHeight, 1.f ) / kGridY;
        m_params.SliceScale = kGridZ / logRatio;
        m_params.SliceBias = -static_cast<float>( kGridZ ) * std::log( nearPlane ) / logRatio;

        const glm::mat4& view = InView.GetInternalMatrix();
        const glm::mat4& projection = InProjection.GetInternalMatrix();
        m_haveClusterBoxes = TestClusterBoxes && BuildCornerRays( projection, nearPlane, farPlane );
        auto sliceOf = [&]( float z ) {
            return static_cast<int>( std::floor( std::log( std::max( z, 1e-4f ) ) * m_params.SliceScale + m_params.SliceBias ) );
        };

        m_prepared.clear();
        for( uint32_t lightIndex = 0; lightIndex < InLights.size(); ++lightIndex )
        {
            const LightCommand& light = InLights[lightIndex];
            glm::vec3 bound;
            float radius = 0.f;
            LightBounds( light, bound, radius );
            const glm::vec4 center = view * glm::vec4( bound, 1.f );
            if( center.z + radius < nearPlane || center.z - radius > farPlane )
            {
                continue;
            }
            PreparedLight prepared;
            prepared.Light = lightIndex;
            prepared.SliceMin = std::clamp( sliceOf( std::max( center.z - radius, nearPlane ) ), 0, static_cast<int>( kGridZ ) - 1 );
            prepared.SliceMax = std::clamp( sliceOf( std::min( center.z + radius, farPlane ) ), 0, static_cast<int>( kGridZ ) - 1 );

            // Screen rectangle of the sphere's view-space box (full screen if it crosses the near plane).
            prepared.TileMaxX = kGridX - 1;
            prepared.TileMaxY = kGridY - 1;
            if( center.z - radius > nearPlane )
            {
                float minX = std::numeric_limits<float>::max(), maxX = -std::numeric_limits<float>::max();
                float minY = std::numeric_limits<float>::max(), maxY = -std::numeric_limits<float>::max();
                for( int corner = 0; corner < 8; ++corner )
                {
                    const glm::vec4 point( center.x + ( ( corner & 1 ) ? radius : -radius ), center.y + ( ( corner & 2 ) ? radius : -radius ), center.z + ( ( corner & 4 ) ? radius : -radius ), 1.f );
                    const glm::vec4 clip = projection * point;
                    const float w = std::max( clip.w, 1e-4f );
                    minX = std::min( minX, clip.x / w );
                    maxX = std::max( maxX, clip.x / w );
                    minY = std::min( minY, clip.y / w );
                    maxY = std::max( maxY, clip.y / w );
                }
                if( maxX < -1.f || minX > 1.f || maxY < -1.f || minY > 1.f )
                {
                    continue;
                }
                // NDC y up -> tile rows from the top.
                prepared.TileMinX = std::clamp( static_cast<int>( ( minX * 0.5f + 0.5f ) * kGridX ), 0, static_cast<int>( kGridX ) - 1 );
                prepared.TileMaxX = std::clamp( static_cast<int>( ( maxX * 0.5f + 0.5f ) * kGridX ), 0, static_cast<int>( kGridX ) - 1 );
                prepared.TileMinY = std::clamp( static_cast<int>( ( 0.5f - maxY * 0.5f ) * kGridY ), 0, static_cast<int>( kGridY ) - 1 );
                prepared.TileMaxY = std::clamp( static_cast<int>( ( 0.5f - minY * 0.5f ) * kGridY ), 0, static_cast<int>( kGridY ) - 1 );
            }

            // The sphere against each cluster box in that block (ME-408), and a spot's cone too
            // (ME-367): its sector's sphere still covers most of a long narrow beam's surroundings.
            // Without boxes (a degenerate projection) the whole block, as before.
            const glm::vec3 spotAxis = glm::vec3( view * glm::vec4( light.Direction.InternalVector, 0.f ) );
            const float spotAxisLength = glm::length( spotAxis );
            prepared.TestCone = m_haveClusterBoxes && TestSpotCones && light.Type == LightType::Spot && light.CosOuter > 0.f && spotAxisLength > 1e-6f;
            if( prepared.TestCone )
            {
                prepared.Apex = glm::vec3( view * glm::vec4( light.Position.InternalVector, 1.f ) );
                prepared.Axis = spotAxis / spotAxisLength;
                prepared.CosOuter = light.CosOuter;
                prepared.Range = light.Range;
            }
            prepared.Center = glm::vec3( center );
            // A hair of slack for rounding and a jittered projection's sub-pixel shift.
            const float slack = radius * 1.002f + 1e-3f;
            prepared.RadiusSquared = slack * slack;
            m_prepared.push_back( prepared );
        }
    }


    uint32_t ClusterBuilder::PackGpuInput( std::vector<float>& OutTexels ) const
    {
        const uint32_t lights = GetGpuLightCount();
        const uint32_t rows = 1 + ( lights * kGpuLightTexels + kGpuInputWidth - 1 ) / kGpuInputWidth;
        OutTexels.assign( static_cast<size_t>( rows ) * kGpuInputWidth * 4, 0.f );
        auto texel = [&]( uint32_t InTexel, float InX, float InY, float InZ, float InW ) {
            float* out = &OutTexels[static_cast<size_t>( InTexel ) * 4];
            out[0] = InX; out[1] = InY; out[2] = InZ; out[3] = InW;
        };
        for( uint32_t corner = 0; corner < kCornersX * kCornersY; ++corner )
        {
            const glm::vec4& ray = m_cornerRays[corner];
            texel( corner, ray.x, ray.y, ray.z, ray.w );
        }
        for( uint32_t z = 0; z < kGridZ; ++z )
        {
            texel( kGpuSliceTexel + z, m_sliceDepths[z].x, m_sliceDepths[z].y, 0.f, 0.f );
        }
        for( uint32_t i = 0; i < lights; ++i )
        {
            const PreparedLight& light = m_prepared[i];
            const uint32_t base = kGpuLightTexel + i * kGpuLightTexels;
            texel( base + 0, light.Center.x, light.Center.y, light.Center.z, light.RadiusSquared );
            texel( base + 1, static_cast<float>( light.TileMinX ), static_cast<float>( light.TileMaxX ), static_cast<float>( light.TileMinY ), static_cast<float>( light.TileMaxY ) );
            texel( base + 2, static_cast<float>( light.SliceMin ), static_cast<float>( light.SliceMax ), light.TestCone ? light.CosOuter : -1.f, static_cast<float>( light.Light ) );
            texel( base + 3, light.Apex.x, light.Apex.y, light.Apex.z, light.Range );
            texel( base + 4, light.Axis.x, light.Axis.y, light.Axis.z, 0.f );
        }
        return rows;
    }


    void ClusterBuilder::Build( const std::vector<LightCommand>& InLights, const Matrix4& InView, const Matrix4& InProjection, float InNear, float InFar, float InWidth, float InHeight )
    {
        Prepare( InLights, InView, InProjection, InNear, InFar, InWidth, InHeight );
        if( m_haveClusterBoxes )
        {
            BuildClusterBoxes();
        }

        m_cells.clear();
        m_lightClusters.clear();
        for( const PreparedLight& light : m_prepared )
        {
            const uint32_t first = static_cast<uint32_t>( m_lightClusters.size() );
            for( int z = light.SliceMin; z <= light.SliceMax; ++z )
            {
                for( int y = light.TileMinY; y <= light.TileMaxY; ++y )
                {
                    const uint32_t row = static_cast<uint32_t>( y ) * kGridX + static_cast<uint32_t>( z ) * kGridX * kGridY;
                    for( int x = light.TileMinX; x <= light.TileMaxX; ++x )
                    {
                        const uint32_t cluster = row + static_cast<uint32_t>( x );
                        if( m_haveClusterBoxes && !ClusterTakesLight( light, x, y, z, m_clusterMin[cluster], m_clusterMax[cluster] ) )
                        {
                            continue;
                        }
                        m_lightClusters.push_back( static_cast<uint16_t>( cluster ) );
                    }
                }
            }
            const uint32_t count = static_cast<uint32_t>( m_lightClusters.size() ) - first;
            if( count > 0 )
            {
                m_cells.push_back( { light.Light, first, count } );
            }
        }

        // Count each cluster's lights (the first kMaxLightsPerCluster by index), lay the lists out
        // back to back, then write each light's index into every cluster it touches, in light
        // order: no per-cluster lists to grow and copy.
        std::fill( m_counts.begin(), m_counts.end(), 0u );
        uint32_t* const counts = m_counts.data();
        for( const LightCells& cells : m_cells )
        {
            const uint16_t* const clusters = m_lightClusters.data() + cells.First;
            for( uint32_t i = 0; i < cells.Count; ++i )
            {
                uint32_t& count = counts[clusters[i]];
                count += count < kMaxLightsPerCluster ? 1u : 0u;
            }
        }
        uint32_t offset = 0;
        float* const grid = m_grid.data();
        m_stats = {};
        for( uint32_t cluster = 0; cluster < kClusterCount; ++cluster )
        {
            const uint32_t count = std::min( m_counts[cluster], kMaxIndices - offset );
            m_stats.NonEmptyClusters += count > 0 ? 1u : 0u;
            m_stats.MaxLights = std::max( m_stats.MaxLights, count );
            grid[cluster * 4 + 0] = static_cast<float>( offset );
            grid[cluster * 4 + 1] = static_cast<float>( count );
            m_counts[cluster] = count;   // now the room left in its list
            m_cursors[cluster] = offset;
            offset += count;
        }
        uint32_t* const room = m_counts.data();
        uint32_t* const cursors = m_cursors.data();
        float* const indices = m_indices.data();
        for( const LightCells& cells : m_cells )
        {
            const float light = static_cast<float>( cells.Light );
            const uint16_t* const clusters = m_lightClusters.data() + cells.First;
            for( uint32_t i = 0; i < cells.Count; ++i )
            {
                const uint32_t cluster = clusters[i];
                if( room[cluster] > 0 )
                {
                    --room[cluster];
                    indices[cursors[cluster]++] = light;
                }
            }
        }
        m_usedIndices = offset;
        m_stats.Assignments = offset;
    }
}

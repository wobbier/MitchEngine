#include "MeshLod.h"
#include "meshoptimizer.h"
#include <algorithm>
#include <cmath>

namespace Moonlight
{
    std::vector<MeshLod> BuildMeshLods( const float* InPositions, size_t InVertexCount, size_t InPositionStride, const std::vector<uint32_t>& InIndices, const MeshLodSettings& InSettings )
    {
        std::vector<MeshLod> lods;
        if( InSettings.Levels <= 0 || !InPositions || InVertexCount == 0 || InIndices.size() < 3 || InIndices.size() / 3 < InSettings.MinTriangles )
        {
            return lods;
        }
        const float reduction = std::clamp( InSettings.Reduction, 0.05f, 0.95f );
        const std::vector<uint32_t>* previous = &InIndices;
        float screenHeight = InSettings.TransitionHeight;
        // Each level shows at half the size of the one before, so it may deviate twice as much for
        // the same error on screen.
        float error = InSettings.MaxError;
        for( int level = 0; level < InSettings.Levels; ++level )
        {
            const size_t target = std::max<size_t>( 3, static_cast<size_t>( static_cast<float>( previous->size() / 3 ) * reduction ) * 3 );
            std::vector<uint32_t> simplified( previous->size() );
            float resultError = 0.f;
            // Simplifying the previous level (not the full mesh) keeps levels nested and is cheaper.
            // Small disconnected pieces may vanish once they're below the error.
            size_t count = meshopt_simplify( simplified.data(), previous->data(), previous->size(), InPositions, InVertexCount, InPositionStride, target, error, meshopt_SimplifyPrune, &resultError );
            if( count > previous->size() * 9 / 10 )
            {
                // Stuck on attribute seams: flat-shaded or unwelded meshes (no shared vertices) are
                // all seams. Collapse across them; at this size the borrowed normals don't show.
                count = meshopt_simplify( simplified.data(), previous->data(), previous->size(), InPositions, InVertexCount, InPositionStride, target, error, meshopt_SimplifyPrune | meshopt_SimplifyPermissive, &resultError );
            }
            // Not meaningfully smaller: the error budget or the topology won't allow more.
            if( count < 3 || count > previous->size() * 9 / 10 )
            {
                break;
            }
            simplified.resize( count );
            meshopt_optimizeVertexCache( simplified.data(), simplified.data(), count, InVertexCount );

            MeshLod lod;
            lod.Indices = std::move( simplified );
            lod.ScreenHeight = screenHeight;
            lods.push_back( std::move( lod ) );
            previous = &lods.back().Indices;
            screenHeight *= 0.5f;
            error *= 2.f;
        }
        return lods;
    }


    float RelativeScreenHeight( float InRadius, float InDistance, float InVerticalFovDegrees, bool InOrthographic, float InOrthographicSize )
    {
        if( InOrthographic )
        {
            // OrthographicSize is half the view's height.
            return InOrthographicSize > 0.f ? InRadius / InOrthographicSize : 1.f;
        }
        const float halfFov = std::tan( InVerticalFovDegrees * 0.5f * 3.14159265f / 180.f );
        const float distance = std::max( InDistance, 1e-4f );
        return halfFov > 0.f ? InRadius / ( distance * halfFov ) : 1.f;
    }


    uint8_t SelectLod( float InScreenHeight, const float* InLodHeights, size_t InLodCount, float InBias )
    {
        const float height = InScreenHeight * std::max( InBias, 0.f );
        uint8_t level = 0;
        for( size_t i = 0; i < InLodCount; ++i )
        {
            if( height < InLodHeights[i] )
            {
                level = static_cast<uint8_t>( i + 1 );
            }
        }
        return level;
    }


    void StepLodCrossfade( LodCrossfade& InOutState, uint8_t InSelected, double InNow, float InSeconds, float& OutProgress )
    {
        if( InOutState.Shown == 0xFF || InSeconds <= 0.f )
        {
            InOutState.Shown = InSelected;
            InOutState.From = 0xFF;
            OutProgress = 1.f;
            return;
        }
        if( InSelected != InOutState.Shown )
        {
            InOutState.From = InOutState.Shown;
            InOutState.Shown = InSelected;
            InOutState.Start = InNow;
        }
        if( InOutState.From == 0xFF )
        {
            OutProgress = 1.f;
            return;
        }
        OutProgress = static_cast<float>( std::clamp( ( InNow - InOutState.Start ) / InSeconds, 0.0, 1.0 ) );
        if( OutProgress >= 1.f )
        {
            InOutState.From = 0xFF;
        }
    }


    bool StepLodCamera( LodCamera& InOutState, float InX, float InY, float InZ, float InVerticalFovDegrees, bool InOrthographic, float InOrthographicSize )
    {
        const float dx = InX - InOutState.Position[0];
        const float dy = InY - InOutState.Position[1];
        const float dz = InZ - InOutState.Position[2];
        const float travel = std::sqrt( dx * dx + dy * dy + dz * dz );
        const float viewScale = InOrthographic ? InOrthographicSize : std::tan( InVerticalFovDegrees * 0.5f * 3.14159265f / 180.f );

        bool cut = false;
        if( InOutState.Valid )
        {
            const float narrow = std::min( viewScale, InOutState.ViewScale );
            const float wide = std::max( viewScale, InOutState.ViewScale );
            cut = ( travel > kLodCutDistance && travel > kLodCutTravelRatio * InOutState.Travel )
                || InOrthographic != InOutState.Orthographic
                || ( narrow > 0.f && wide > narrow * kLodCutZoom );
        }
        InOutState.Position[0] = InX;
        InOutState.Position[1] = InY;
        InOutState.Position[2] = InZ;
        InOutState.ViewScale = viewScale;
        // A cut's jump counts as travel too: a camera that starts off fast is a cut once, not on
        // every frame after.
        InOutState.Travel = travel;
        InOutState.Orthographic = InOrthographic;
        InOutState.Valid = true;
        return cut;
    }
}

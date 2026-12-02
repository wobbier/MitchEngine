#pragma once
#include "RenderCommands.h"
#include "Math/Matrix4.h"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace Moonlight
{
    // Assigns local lights to a 16x9x24 froxel grid (screen tiles x exponential depth slices)
    // for one camera. Each light's bounding sphere first gives a block of clusters (its slice range
    // and projected screen rectangle, the whole screen when it crosses the near plane), then the
    // sphere is tested against each cluster's view-space box in that block (ME-408), so a light
    // around the camera no longer lands in every tile of every slice it reaches. A spot's cone is
    // tested against each box as well (ME-367), so a long narrow beam lands only along itself.
    class ClusterBuilder
    {
    public:
        static constexpr uint32_t kGridX = 16;
        static constexpr uint32_t kGridY = 9;
        static constexpr uint32_t kGridZ = 24;
        static constexpr uint32_t kClusterCount = kGridX * kGridY * kGridZ;
        static constexpr uint32_t kMaxLightsPerCluster = 64;
        static constexpr uint32_t kIndexWidth = 1024;
        static constexpr uint32_t kIndexHeight = 128;
        static constexpr uint32_t kMaxIndices = kIndexWidth * kIndexHeight;

        struct Params
        {
            float TileWidth = 1.f;
            float TileHeight = 1.f;
            float SliceScale = 1.f;
            float SliceBias = 0.f;
        };

        // Off: every cluster of a light's block takes it, without the per-cluster box test (the
        // pre-ME-408 lists, for comparisons: --cluster-block-bounds).
        static inline bool TestClusterBoxes = true;
        // On: a spot (outer angle under 90 degrees) also needs its cone to reach a cluster's box,
        // not only its bounding sphere (ME-367). Off: the sphere alone (--cluster-spot-spheres).
        static inline bool TestSpotCones = true;

        // Conservative cone test: false only when no point of the box [InBoxMin, InBoxMax] lies
        // inside the spherical sector at InApex along the unit InAxis, of half angle acos(InCosOuter)
        // (0 to 90 degrees) and radius InRange. The box is tested by its bounding sphere grown by
        // InSlack (a scale, then InSlackAbsolute metres), so a box near the cone always passes.
        static bool ConeTouchesBox( const glm::vec3& InApex, const glm::vec3& InAxis, float InCosOuter, float InRange, const glm::vec3& InBoxMin, const glm::vec3& InBoxMax, float InSlack = 1.f, float InSlackAbsolute = 0.f );

        // This build's list totals, for measuring: light-cluster assignments, clusters with at
        // least one light, and the longest list.
        struct Stats
        {
            uint32_t Assignments = 0;
            uint32_t NonEmptyClusters = 0;
            uint32_t MaxLights = 0;
        };
        const Stats& GetStats() const { return m_stats; }

        // InLights are the frame's local lights; cluster lists store indices into it. Prepare, then
        // the per-cluster tests and the lists on the CPU.
        void Build( const std::vector<LightCommand>& InLights, const Matrix4& InView, const Matrix4& InProjection, float InNear, float InFar, float InWidth, float InHeight );

        // The per-light half of a build, which the GPU build (GpuClusterBuilder, ME-415) shares:
        // the params, each tile corner's view ray and each slice's depth range (the cluster boxes'
        // inputs), and every light that can reach the frustum with its block of clusters. Build
        // calls it first; the GPU build calls it alone and does the rest in compute.
        void Prepare( const std::vector<LightCommand>& InLights, const Matrix4& InView, const Matrix4& InProjection, float InNear, float InFar, float InWidth, float InHeight );

        static constexpr uint32_t kCornersX = kGridX + 1;
        static constexpr uint32_t kCornersY = kGridY + 1;

        // One light that passed Prepare's coarse tests, in light order.
        struct PreparedLight
        {
            glm::vec3 Center = glm::vec3( 0.f );  // view-space bound centre
            float RadiusSquared = 0.f;            // the bound's radius with its slack, squared
            int TileMinX = 0, TileMaxX = 0, TileMinY = 0, TileMaxY = 0, SliceMin = 0, SliceMax = 0;
            bool TestCone = false;                // a spot cone tested against each box (ME-367)
            glm::vec3 Apex = glm::vec3( 0.f );    // view-space spot apex and unit axis
            glm::vec3 Axis = glm::vec3( 0.f );
            float CosOuter = 0.f;
            float Range = 0.f;
            uint32_t Light = 0;                   // index into the build's lights
        };
        const std::vector<PreparedLight>& GetPreparedLights() const { return m_prepared; }
        // False for a degenerate projection, or with TestClusterBoxes off: then the lists are the
        // whole blocks and only the CPU builds them.
        bool HasClusterBoxes() const { return m_haveClusterBoxes; }
        // Tile corner gx + gy * kCornersX's view ray: x = a.x + b.x * z, y = a.y + b.y * z, as
        // (a.x, a.y, b.x, b.y).
        const glm::vec4* GetCornerRays() const { return m_cornerRays; }
        // Each slice's view depth range (near, far); slice 0 reaches back to the eye.
        const glm::vec2* GetSliceDepths() const { return m_sliceDepths; }
        // Cluster InCluster's view-space box, from the corner rays and slice depths. The GPU build
        // (ClusterBuild.sh) computes it the same way.
        void ClusterBox( uint32_t InCluster, glm::vec3& OutMin, glm::vec3& OutMax ) const;
        // Whether InLight goes into cluster (InX, InY, InZ) with box [InBoxMin, InBoxMax]: inside
        // its block, its sphere touching the box (ME-408) and its cone too (ME-367). The test both
        // builds make; ClusterBuild.sh's clusterTakesLight is the same code.
        static bool ClusterTakesLight( const PreparedLight& InLight, int InX, int InY, int InZ, const glm::vec3& InBoxMin, const glm::vec3& InBoxMax );

        // The GPU build's input, one RGBA32F texture kGpuInputWidth wide: texels [0, 170) the
        // corner rays, [kGpuSliceTexel, + kGridZ) the slice depths (near, far, 0, 0), then from
        // kGpuLightTexel kGpuLightTexels per prepared light: (centre, radius squared),
        // (tile min x, max x, min y, max y), (slice min, slice max, cos outer or -1 without the
        // cone test, light index), (apex, range), (axis, 0).
        static constexpr uint32_t kGpuInputWidth = 256;
        static constexpr uint32_t kGpuSliceTexel = kCornersX * kCornersY;
        static constexpr uint32_t kGpuLightTexel = kGpuInputWidth;
        static constexpr uint32_t kGpuLightTexels = 5;
        static constexpr uint32_t kGpuMaxLights = 256;
        static constexpr uint32_t kGpuMaxInputRows = 1 + ( kGpuMaxLights * kGpuLightTexels + kGpuInputWidth - 1 ) / kGpuInputWidth;
        // Packs this Prepare's input into OutTexels (RGBA floats, whole rows) and returns the rows
        // used; the first min(prepared lights, kGpuMaxLights) lights go in.
        uint32_t PackGpuInput( std::vector<float>& OutTexels ) const;
        uint32_t GetGpuLightCount() const { return std::min<uint32_t>( static_cast<uint32_t>( m_prepared.size() ), kGpuMaxLights ); }

        // RGBA32F: x offset into the index list, y count (per cluster, x + y * kGridX columns, z rows).
        const std::vector<float>& GetGrid() const { return m_grid; }
        // R32F: light indices.
        const std::vector<float>& GetIndices() const { return m_indices; }
        const Params& GetParams() const { return m_params; }
        // Rows of the index texture that hold data this frame.
        uint32_t GetUsedIndexRows() const { return std::max<uint32_t>( 1, ( m_usedIndices + kIndexWidth - 1 ) / kIndexWidth ); }

    private:
        std::vector<float> m_grid = std::vector<float>( kClusterCount * 4, 0.f );
        std::vector<float> m_indices = std::vector<float>( kMaxIndices, 0.f );
        // The block of clusters each light touches this build, then per cluster its (capped) light
        // count and where its next index goes: lists are written straight into m_indices.
        struct LightCells
        {
            uint32_t Light;
            // The light's clusters: m_lightClusters[First, First + Count).
            uint32_t First, Count;
        };
        std::vector<LightCells> m_cells;
        std::vector<uint16_t> m_lightClusters;
        // Each cluster's view-space bounding box for this build's projection.
        std::vector<glm::vec3> m_clusterMin = std::vector<glm::vec3>( kClusterCount );
        std::vector<glm::vec3> m_clusterMax = std::vector<glm::vec3>( kClusterCount );
        bool m_haveClusterBoxes = false;
        glm::vec4 m_cornerRays[kCornersX * kCornersY] = {};
        glm::vec2 m_sliceDepths[kGridZ] = {};
        std::vector<PreparedLight> m_prepared;
        // The corner rays and slice depths; false (no boxes) for a degenerate projection.
        bool BuildCornerRays( const glm::mat4& InProjection, float InNear, float InFar );
        void BuildClusterBoxes();
        std::vector<uint32_t> m_counts = std::vector<uint32_t>( kClusterCount, 0 );
        std::vector<uint32_t> m_cursors = std::vector<uint32_t>( kClusterCount, 0 );
        Params m_params;
        Stats m_stats;
        uint32_t m_usedIndices = 0;
    };
}

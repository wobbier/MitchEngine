#pragma once
#include <bgfx/bgfx.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "Pointers.h"
#include "RenderCommands.h"
#include <glm/glm.hpp>

// Builds a camera's light cluster lists in compute (ME-415): the same grid (144x24 RGBA32F, offset
// and count per cluster) and index list (1024x128 R32F) ClusterBuilder makes on the CPU, so every
// reader is unchanged. The CPU keeps the per-light half (ClusterBuilder::Prepare, a few dozen lights)
// and uploads it with the cluster boxes' corner rays and slice depths into one small input texture a
// frame; three dispatches in a view of the camera's own, before any of its views read the lists,
// count, scan and fill (Assets/Shaders/Clusters/ClusterBuild.sh). The renderer keeps the CPU build as
// the fallback (BGFXRenderer::EnableGpuLightClusters, IsComputeActive()).
namespace Moonlight
{
    struct ProgramRef;
    class ClusterBuilder;

    class GpuClusterBuilder
    {
    public:
        // Rows of the frame's shared input texture: each build takes 1 + ceil(5 * lights / 256)
        // rows (2 for up to 51 lights), so a frame fits 32 such cameras.
        static constexpr uint32_t kInputRows = 64;
        static constexpr uint32_t kGroupSize = 64;

        // The camera's lists: what BindLighting binds instead of the frame buffer's CPU-filled pair.
        struct Targets
        {
            bgfx::TextureHandle Grid = BGFX_INVALID_HANDLE;
            bgfx::TextureHandle Indices = BGFX_INVALID_HANDLE;
            uint64_t LastUsedFrame = 0;
        };

        GpuClusterBuilder();
        ~GpuClusterBuilder();
        GpuClusterBuilder( const GpuClusterBuilder& ) = delete;
        GpuClusterBuilder& operator=( const GpuClusterBuilder& ) = delete;

        // The backend has compute and writes RGBA32F and R32F images.
        static bool IsSupported();
        // The programs have loaded and the buffers exist.
        bool IsReady() const;

        // InKey's targets (one pair per camera frame buffer), made on first use. Pairs no build used
        // for 600 frames are dropped by Prune.
        const Targets* AcquireTargets( const void* InKey, uint64_t InFrame );
        void Prune( uint64_t InFrame );

        // Packs InBuilder's last Prepare (or Build) into this frame's input rows and dispatches the
        // three passes into InView, writing InTargets. False, with nothing dispatched, when the
        // builder has no cluster boxes, the program isn't ready or the frame's input rows are used up:
        // build on the CPU then.
        bool Dispatch( bgfx::ViewId InView, const ClusterBuilder& InBuilder, const Targets& InTargets, uint64_t InFrame );

        // Builds this frame used, for measuring.
        uint32_t GetDispatchCount() const { return m_frameBuilds; }

    private:
        SharedPtr<ProgramRef> m_countProgram;
        SharedPtr<ProgramRef> m_offsetsProgram;
        SharedPtr<ProgramRef> m_fillProgram;
        bgfx::DynamicVertexBufferHandle m_counts = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_input = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_clusterInput = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_clusterBuild = BGFX_INVALID_HANDLE;
        std::unordered_map<const void*, Targets> m_targets;
        std::vector<float> m_packed;
        uint64_t m_inputFrame = UINT64_MAX;
        uint32_t m_inputRowsUsed = 0;
        uint32_t m_frameBuilds = 0;
    };

    // --verify-gpu-light-clusters: copies a GPU build's lists back to the CPU and compares them with
    // the CPU build of the same input, cluster by cluster (offset, count and every index). Unit tests
    // run on bgfx's Noop backend, which has no compute, so this is the GPU build's check: the real
    // scene's lists, and lists for random lights around the camera (RandomLights) that never draw.
    class GpuClusterVerifier
    {
    public:
        GpuClusterVerifier();
        ~GpuClusterVerifier();
        GpuClusterVerifier( const GpuClusterVerifier& ) = delete;
        GpuClusterVerifier& operator=( const GpuClusterVerifier& ) = delete;

        // A copy is on its way back.
        bool IsBusy() const { return m_pending; }
        // Blits InTargets into readback textures in InView (a view after the build's) and keeps
        // InCpu's lists, which must have been built (ClusterBuilder::Build) from the same input.
        void Request( bgfx::ViewId InView, const GpuClusterBuilder::Targets& InTargets, const ClusterBuilder& InCpu, const std::string& InLabel );
        // Compares and logs once the copy has arrived (InSubmittedFrame: the number the last
        // bgfx::frame() returned).
        void Poll( uint32_t InSubmittedFrame );

        // Lights for a random scene in front of a camera (InCameraWorld: the view's inverse),
        // reproducible from InSeed: points, spots from 1 to 80 degrees, bars, boxes and rectangles;
        // InCrowded makes many large lights, so lists reach the per-cluster cap and the index list
        // runs out.
        static std::vector<LightCommand> RandomLights( uint32_t InSeed, const glm::mat4& InCameraWorld, float InFar, bool InCrowded );

        uint32_t GetChecked() const { return m_checked; }
        uint32_t GetFailed() const { return m_failed; }
        // A builder of its own for the random scenes, so the camera's builder keeps its lists.
        ClusterBuilder& GetScratchBuilder() { return *m_scratch; }

    private:
        UniquePtr<ClusterBuilder> m_scratch;
        bgfx::TextureHandle m_gridReadback = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_indexReadback = BGFX_INVALID_HANDLE;
        std::vector<float> m_gpuGrid;
        std::vector<float> m_gpuIndices;
        std::vector<float> m_cpuGrid;
        std::vector<float> m_cpuIndices;
        std::string m_label;
        uint32_t m_readyFrame = 0;
        bool m_pending = false;
        uint32_t m_checked = 0;
        uint32_t m_failed = 0;
    };
}

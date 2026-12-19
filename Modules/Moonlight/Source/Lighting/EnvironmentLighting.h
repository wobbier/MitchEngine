#pragma once
#include <bgfx/bgfx.h>
#include "Graphics/ShaderCommand.h"
#include "Utils/BGFXUtils.h"
#include <array>
#include <cstdint>
#include <vector>

namespace Moonlight
{
    class ViewAllocator;
    class DynamicSky;
    struct CameraData;

    // Image-based lighting from what a camera shows behind the scene: its clear colour, its skybox
    // panorama or the procedural sky. Each distinct source gets a probe: the environment captured into
    // a cube, GGX-prefiltered into a specular mip chain (roughness = mip / (kSpecularMips - 1)) and
    // convolved into diffuse irradiance, plus one shared split-sum BRDF table. Probes refresh when their
    // source changes (e.g. the sky's sun moves). With compute (UseCompute) a refresh is the capture draw
    // plus a few dispatch-only views in the same frame: the filters write the cube faces as image layers
    // and need no framebuffers. Without it the refresh is one step a frame over kRefreshSteps frames:
    // each step's six faces need a framebuffer apiece until the frame is done, and bgfx's pool is small.
    // Those framebuffers are destroyed in the next frame, never the one that drew with them (ME-490: with
    // the render thread, bgfx's backend sorts a frame while the API thread already reuses the handles
    // destroyed in it, and the reused handle's size clipped the passes, leaving the probe black).
    class EnvironmentLighting
    {
    public:
        static constexpr uint16_t kCaptureSize = 128;
        static constexpr uint16_t kIrradianceSize = 32;
        static constexpr uint8_t kSpecularMips = 5;    // 128 .. 8
        static constexpr uint8_t kSourceLevels = 4;    // 128, 64, 32, 16 (separate cubes: no read/write hazards)
        static constexpr size_t kProbeCount = 3;
        // Capture, the smaller source copies, each specular mip, then the irradiance.
        static constexpr uint8_t kRefreshSteps = kSourceLevels + kSpecularMips + 1;

        struct Probe
        {
            bgfx::TextureHandle Source[kSourceLevels] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };
            bgfx::TextureHandle Specular = BGFX_INVALID_HANDLE;
            bgfx::TextureHandle Irradiance = BGFX_INVALID_HANDLE;
            uint64_t Key = 0;
            int SourceType = -1;
            uint64_t LastUsedFrame = 0;
            uint8_t NextStep = 0;    // mid-refresh (captured, still filtering) when not 0
            bool Ready = false;      // filtered at least once
            bool Compute = false;    // textures made for the compute filters (else for the framebuffer path)
            uint64_t RefreshStartFrame = 0;
        };

        void Init();
        void Destroy();

        // The probe lighting InCamera this frame (refreshing it if its source changed), or nullptr until
        // one is ready.
        const Probe* Prepare( ViewAllocator& InViews, const CameraData& InCamera, DynamicSky* InSky, uint64_t InFrame );

        // rg the split-sum BRDF; b is lent to the procedural sky for its cloud shadow map.
        static constexpr uint16_t kBrdfLutSize = 128;
        bgfx::TextureHandle GetBrdfLut() const { return m_brdfLut; }
        bgfx::TextureHandle GetFallbackCube() const { return m_fallbackCube; }
        bool IsBrdfLutReady() const { return m_brdfReady; }

        float Intensity = 1.f;

        // Filter probes with compute dispatches when the programs are available. The renderer sets this
        // each frame from IsComputeActive(); the framebuffer path stays the fallback and the reference.
        bool UseCompute = false;

    private:
        enum SourceType : int
        {
            ColorSource = 0,
            PanoramaSource,
            ProceduralSource
        };

        struct SourceDesc
        {
            SourceType Type = ColorSource;
            float Color[4] = { 0.f, 0.f, 0.f, 1.f };
            bgfx::TextureHandle Panorama = BGFX_INVALID_HANDLE;
            uint64_t Key = 0;
        };

        SourceDesc DescribeSource( const CameraData& InCamera, DynamicSky* InSky ) const;
        void CreateProbe( Probe& OutProbe, bool InCompute );
        void LogRefresh( uint64_t InFrames, bool InCompute, uint64_t InDoneFrame );
        void DestroyProbe( Probe& InProbe );
        bool Capture( Probe& InProbe, const SourceDesc& InSource, ViewAllocator& InViews, DynamicSky* InSky, bool InCompute );
        bool RefreshStep( Probe& InProbe, uint8_t InStep, ViewAllocator& InViews );
        bool FilterCompute( Probe& InProbe, ViewAllocator& InViews );
        bool IsComputeFilterReady() const;
        bool RenderBrdfLut( ViewAllocator& InViews );
        bgfx::ViewId BeginPass( ViewAllocator& InViews, const char* InName, bgfx::TextureHandle InTarget, uint16_t InLayer, uint16_t InMip, uint16_t InSize );
        void Submit( bgfx::ViewId InView, const ShaderCommand& InProgram );
        // Destroys the framebuffers made in an earlier frame than InFrame (UINT64_MAX: all of them). Only
        // Prepare makes them, after this call, so the list never mixes frames.
        void ReleaseFrameBuffers( uint64_t InFrame );
        bool HasFrameBufferHeadroom( uint32_t InNeeded ) const;

        std::array<Probe, kProbeCount> m_probes;
        std::vector<bgfx::FrameBufferHandle> m_frameBuffers;    // made in m_frameBuffersFrame
        uint64_t m_frameBuffersFrame = 0;
        uint64_t m_lastUpdateFrame = UINT64_MAX;

        ShaderCommand m_captureProgram;
        ShaderCommand m_downsampleProgram;
        ShaderCommand m_prefilterProgram;
        ShaderCommand m_irradianceProgram;
        ShaderCommand m_brdfProgram;
        SharedPtr<ProgramRef> m_downsampleCs;
        SharedPtr<ProgramRef> m_prefilterCs;
        SharedPtr<ProgramRef> m_irradianceCs;
        uint32_t m_loggedRefreshes = 0;
        bgfx::UniformHandle u_envFace = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_envSource = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_envColor = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_envSource = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_envPanorama = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_brdfLut = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_fallbackCube = BGFX_INVALID_HANDLE;
        bool m_brdfReady = false;
        bool m_supported = false;
    };
}

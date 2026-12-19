#pragma once
#include "bgfx/bgfx.h"
#include "bx/bx.h"
#include "Math/Vector2.h"
#include <string>
#include <vector>

namespace Moonlight
{
    // A camera's render targets.
    //   SceneBuffer: HDR colour (RGBA16F) + sampleable depth; the scene renders here.
    //   PostBuffer:  LDR (RGBA8) intermediate between post passes (tonemap output before FXAA).
    //   Buffer:      the final LDR image (Texture, BGRA8), what views and editor panels sample. Colour
    //                only: nothing drawn into it depth-tests (ME-410). Render texture cameras have
    //                none: their final image goes into the texture asset (OwnsOutput false).
    // Width x Height is the internal (render) size the scene and post passes run at;
    // OutputWidth x OutputHeight is the final image's size. They differ under a render scale
    // (LOOK-S1): the post chain then ends in UpscaleInput, which the upscale pass stretches.
    //   Bloom chain: half-resolution and smaller RGBA16F mips.
    // Targets only some cameras use (bloom, ambient occlusion, volumetric fog, temporal histories,
    // depth of field...) are created on first use: bgfx has a fixed number of framebuffers.
    struct FrameBuffer
    {
        FrameBuffer( uint32_t width, uint32_t height );
        ~FrameBuffer();

        // Both sizes (the renderer applies a render scale to the internal one as it draws).
        void Resize( Vector2 newSize );
        void ReCreate( uint32_t resetFlags );

        bgfx::FrameBufferHandle Buffer = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle Texture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle DepthTexture = BGFX_INVALID_HANDLE;

        bgfx::FrameBufferHandle SceneBuffer = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle SceneColor = BGFX_INVALID_HANDLE;

        bgfx::FrameBufferHandle PostBuffer = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle PostColor = BGFX_INVALID_HANDLE;

        struct Mip
        {
            bgfx::FrameBufferHandle Buffer = BGFX_INVALID_HANDLE;
            bgfx::TextureHandle Color = BGFX_INVALID_HANDLE;
            uint16_t Width = 0;
            uint16_t Height = 0;
        };
        std::vector<Mip> BloomMips;
        void EnsureBloomTargets();

        // Half-resolution ambient occlusion (raw and blurred).
        Mip AOBuffer;
        Mip AOBlurBuffer;
        void EnsureAmbientOcclusionTargets();

        // Half-resolution volumetric fog (raymarched and blurred): rgb in-scattering, a transmittance.
        Mip FogBuffer;
        Mip FogBlurBuffer;
        void EnsureVolumetricFogTargets();
        // Volumetric fog history (created on first use): the march accumulated over frames,
        // ping-ponged with the history it was resolved against (PostProcess::RenderFog).
        Mip FogHistory[2];
        uint32_t FogHistoryIndex = 0;       // the target written last
        bool FogHistoryValid = false;       // FogHistory[FogHistoryIndex] holds last frame's resolve
        uint32_t FogFrame = 0;              // position in the march jitter sequence
        float FogPreviousViewProjection[16] = {};   // last frame's (unjittered), kept by the fog pass
        float FogPreviousOrigin[3] = {};            // last frame's camera position and forward axis
        float FogPreviousForward[3] = {};
        void EnsureFogHistoryTargets();
        // Froxel fog (the compute path, ME-376): RGBA16F 3D textures, not framebuffers, made on the
        // first froxel frame and remade (dropping the history) when the grid size changes. Raw is
        // this frame's lit cells, FroxelHistory the cells accumulated over frames (ping-pong, written
        // last at FroxelHistoryIndex), FroxelIntegrated the fog in front of each cell's far boundary.
        // False when the backend can't write RGBA16F 3D images (the march is used instead).
        bgfx::TextureHandle FroxelRaw = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle FroxelHistory[2] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };
        bgfx::TextureHandle FroxelIntegrated = BGFX_INVALID_HANDLE;
        uint32_t FroxelHistoryIndex = 0;
        uint16_t FroxelWidth = 0;
        uint16_t FroxelHeight = 0;
        uint16_t FroxelDepth = 0;
        float FogPreviousView[16] = {};             // last frame's world -> view, for the froxel reprojection
        float FogPreviousProjection[2] = {};        // last frame's P[0][0], P[1][1]: a zoom drops the froxel history
        bool FogHistoryFroxel = false;              // which path FogHistoryValid belongs to
        bool EnsureFroxelTargets( uint16_t InWidth, uint16_t InHeight, uint16_t InDepth );

        // Auto exposure (created on first use): this frame's average luminance and the adapted
        // value (ping-pong). False when they couldn't all be made.
        Mip LuminanceBuffer;
        Mip AdaptedLuminance[2];
        uint32_t AdaptedIndex = 0;
        bool EnsureAutoExposureTargets();

        // Temporal anti-aliasing (created on first use): the resolved HDR colour, ping-ponged with
        // the history it was resolved against.
        Mip TemporalHistory[2];
        uint32_t TemporalIndex = 0;         // the target written last
        bool TemporalValid = false;         // TemporalHistory[TemporalIndex] holds last frame's resolve
        uint32_t TemporalFrame = 0;         // position in the jitter sequence
        float TemporalJitter[2] = { 0.f, 0.f };             // this frame's jitter, in NDC
        float PreviousViewProjection[16] = {};              // last frame's (unjittered)
        float ViewProjection[16] = {};                      // this frame's (unjittered)
        void EnsureTemporalTargets();

        // Depth of field, allocated only when used. Full-resolution signed CoC and output;
        // half-resolution colour/CoC, conservative foreground radius, near/far gathers.
        Mip DoFCoC;
        Mip DoFPrefilter;
        Mip DoFRadius[2];
        Mip DoFNear;
        Mip DoFFar;
        Mip DoFOutput;
        Mip DoFSplitOutput; // allocated only for the second split-diopter lens
        void EnsureDepthOfFieldTargets( bool InSplit = false );

        // Procedural sky clouds (created on first use): rgb in-scattering and a transmittance at
        // a share of this buffer's resolution (half, at the standard cloud quality), accumulated
        // over frames (ping-pong with the history they blend).
        Mip CloudHistory[2];
        bgfx::TextureHandle CloudDistance[2] = { BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE };   // 1 / km to the cloud in each of their texels (their framebuffers' second attachment)
        // Each frame's marched samples, half that size again (one texel to a 2x2 block of the
        // picture), which the picture is resolved from.
        Mip CloudMarched;
        bgfx::TextureHandle CloudMarchedDistance = BGFX_INVALID_HANDLE;
        uint32_t CloudIndex = 0;            // the target written last
        bool CloudValid = false;            // CloudHistory[CloudIndex] holds last frame's clouds
        static constexpr int kCloudSkyValues = 21;
        float CloudSky[kCloudSkyValues] = {}; // the sky the history was marched under (DynamicSky::RenderClouds drops it on a jump)
        float CloudPreviousWind[2] = {};    // how far the wind had carried the clouds then (km)
        uint32_t CloudFrame = 0;            // position in the sub-pixel jitter sequence
        float CloudPreviousBasis[9] = {};   // last frame's right / tan, up / tan, forward (see DynamicSky)
        float CloudPreviousPosition[3] = {};    // and where the camera was (world metres)
        float CloudPreviousTravel[3] = {};      // and how far it had come in that frame
        uint32_t CloudRefresh = 0;          // frames left in which a marched sample counts for more of its pixel (after a camera cut)
        // Makes the target the next picture is drawn to (the one not written last) InScale of
        // this buffer's size, and the marched samples' half that. The other keeps the size it
        // has, so a picture that changes size is still drawn over the one before it.
        void EnsureCloudTargets( float InScale );
        static uint16_t CloudTargetSize( uint32_t InSize, float InScale );
        // Shader graph post-process passes (created on first use): ping-pong targets for passes on
        // the HDR scene (RGBA16F) and on the display image (RGBA8).
        Mip GraphHdr[2];
        Mip GraphLdr[2];
        void EnsureGraphTargets( bool InHdr, bool InLdr );
        // Optional filtered graph input, separate from the original scene colour.
        Mip GraphSceneMips;
        void EnsureGraphSceneMips();
        // Render scaling: the post chain's internal-size LDR result, before the upscale pass.
        Mip UpscaleInput;
        void EnsureUpscaleTarget();
        // Era image effects (LOOK-S11): the display image they read, at the render size.
        Mip EraInput;
        void EnsureEraTarget();
        // Dynamic resolution's current scale (1 = the camera's own RenderScale) and its frame count.
        float DynamicScale = 1.f;
        uint32_t DynamicFrames = 0;

        // This frame's HDR image for bloom, exposure and tonemapping: SceneColor, optionally
        // replaced by the temporal resolve, HDR shader graphs and depth of field.
        bgfx::TextureHandle PostInput = BGFX_INVALID_HANDLE;

        // HDR colour without the depth attachment: soft particles read the depth as a texture.
        bgfx::FrameBufferHandle ParticleBuffer = BGFX_INVALID_HANDLE;

        // Clustered lighting data for this camera (updated every frame).
        bgfx::TextureHandle ClusterGrid = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle ClusterIndices = BGFX_INVALID_HANDLE;

        uint32_t Width = 0;
        uint32_t Height = 0;
        // 0 = the same as Width / Height.
        uint32_t OutputWidth = 0;
        uint32_t OutputHeight = 0;
        uint32_t GetOutputWidth() const { return OutputWidth ? OutputWidth : Width; }
        uint32_t GetOutputHeight() const { return OutputHeight ? OutputHeight : Height; }
        uint32_t m_resetFlags = 0;
        bool MatchMainBufferSize = false;
        // Whether ReCreate makes the final image (Texture, Buffer): off for render texture cameras.
        bool OwnsOutput = true;

        static bgfx::TextureFormat::Enum GetDepthFormat();

        // Empty when InCaps can render to and sample the colour formats every camera needs
        // (RGBA16F for the scene, RGBA8 for the post chain); else a readable error naming them.
        // The renderer logs it once at startup.
        static std::string MissingRequiredFormats( const bgfx::Caps& InCaps );

        // True when bgfx couldn't create one of this camera's framebuffers: its fixed pool
        // (BGFX_CONFIG_MAX_FRAME_BUFFERS) ran out (ME-274). The renderer then skips the camera,
        // rather than letting the passes with no target draw into the backbuffer.
        bool IsIncomplete() const;
        // Frames skipped while incomplete (the renderer retries now and then).
        uint32_t IncompleteFrames = 0;
        bool LoggedIncomplete = false;

        // The camera being rendered, for GuardTarget.
        static void SetCurrent( FrameBuffer* InBuffer );
        // The framebuffer to bind for one of the current camera's passes: InTarget, except a
        // missing target of an incomplete camera, which gets its own scene buffer instead (an
        // invalid handle means the backbuffer to bgfx).
        static bgfx::FrameBufferHandle GuardTarget( bgfx::FrameBufferHandle InTarget );

    private:
        void Release();
    };
}

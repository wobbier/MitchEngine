#pragma once
#include <map>
#include "Pointers.h"
namespace Moonlight { class Texture; }
#include "Dementia.h"

#if USING( ME_RMLUI )

#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/Vertex.h>
#include <bgfx/bgfx.h>

#include <cstdint>
#include <string>
#include <vector>

// RmlUi on bgfx: compiled geometry in static buffers, premultiplied-alpha blending, per-draw
// scissor/transform, and stencil clip masks for rounded clipping. Draws into one sequential
// view (RenderView::RmlUi, the first of the UI band); layers and filters come later.
class RmlRenderInterface final
    : public Rml::RenderInterface
{
public:
    ~RmlRenderInterface();

    // Creates the layout, program, sampler and white texture. Needs bgfx up; safe to call once.
    // InLoadProgram = false skips the shader program (headless tests on the Noop backend);
    // geometry and texture lifecycles still work, and submits become no-ops.
    bool Init( bool InLoadProgram = true );
    void Shutdown();

    // Points the interface at its view and render target for this frame and resets per-frame
    // state. An invalid target means the backbuffer (tests). An offscreen target clears to
    // InClearRgba (0xRRGGBBAA, premultiplied; transparent by default). InFlipVertical draws the
    // page upside down, for a target sampled by a mesh whose texture coordinates run bottom-up.
    // Call it once per context per frame, each context on its own view.
    void BeginFrame( bgfx::ViewId InView, uint16_t InWidth, uint16_t InHeight, bgfx::FrameBufferHandle InTarget = BGFX_INVALID_HANDLE, uint32_t InClearRgba = 0, bool InFlipVertical = false );

    Rml::CompiledGeometryHandle CompileGeometry( Rml::Span<const Rml::Vertex> InVertices, Rml::Span<const int> InIndices ) override;
    void RenderGeometry( Rml::CompiledGeometryHandle InGeometry, Rml::Vector2f InTranslation, Rml::TextureHandle InTexture ) override;
    void ReleaseGeometry( Rml::CompiledGeometryHandle InGeometry ) override;

    Rml::TextureHandle LoadTexture( Rml::Vector2i& OutDimensions, const Rml::String& InSource ) override;
    Rml::TextureHandle GenerateTexture( Rml::Span<const Rml::byte> InSource, Rml::Vector2i InDimensions ) override;
    void ReleaseTexture( Rml::TextureHandle InTexture ) override;

    void EnableScissorRegion( bool InEnable ) override;
    void SetScissorRegion( Rml::Rectanglei InRegion ) override;

    void EnableClipMask( bool InEnable ) override;
    void RenderToClipMask( Rml::ClipMaskOperation InOperation, Rml::CompiledGeometryHandle InGeometry, Rml::Vector2f InTranslation ) override;

    void SetTransform( const Rml::Matrix4f* InTransform ) override;

    // Live handle counts, asserted by the leak doctest.
    int GetLiveGeometryCount() const { return m_liveGeometry; }
    int GetLiveTextureCount() const { return m_liveTextures; }
    // Textures RmlUi has generated since Init (font atlases and effect layers, mostly): what
    // RmlTextWarmup moves to load time.
    int GetGeneratedTextureCount() const { return m_generatedTextures; }
    uint64_t GetGeneratedTextureBytes() const { return m_generatedTextureBytes; }
    // Geometries that have static GPU buffers (the rest draw from transient ones).
    int GetStaticGeometryCount() const { return static_cast<int>( m_staticGeometry ); }
    // Frames a geometry has to last before it gets buffers of its own, and how many get them a frame.
    static constexpr uint32_t kGeometrySettleFrames = 8;
    static constexpr uint32_t kGeometryPromotionsPerFrame = 6;
    // Runtime images holding a texture now (drawn within the last kRuntimeImageIdleFrames).
    int GetHeldRuntimeImageCount() const;
    // A runtime image nothing has drawn for this many frames gives its texture up; drawing it
    // again asks for it again.
    static constexpr uint32_t kRuntimeImageIdleFrames = 900;

private:
    // Geometry starts as a copy of its vertices, drawn from bgfx's transient buffers, and gets
    // static buffers of its own only once it has lasted kGeometrySettleFrames. Geometry that is
    // remade every frame (a fading document, a running timer's text) then never creates a GPU
    // buffer: creating and destroying hundreds a frame cost tens of milliseconds on Vulkan.
    struct Geometry
    {
        bgfx::VertexBufferHandle Vertices = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle Indices = BGFX_INVALID_HANDLE;
        uint32_t IndexCount = 0;
        uint32_t VertexCount = 0;
        uint32_t Created = 0;
        bool Live = false;
        std::vector<Rml::Vertex> PendingVertices;
        std::vector<uint32_t> PendingIndices;
    };
    // Gives a settled geometry its static buffers (at most kGeometryPromotionsPerFrame a frame,
    // so a page that appears at once doesn't create all of its buffers in one frame).
    bool Promote( Geometry& InGeometry, bool InForce );
    uint32_t m_promotedThisFrame = 0;
    uint32_t m_staticGeometry = 0;

    void SubmitGeometry( Geometry& InGeometry, Rml::Vector2f InTranslation, bgfx::TextureHandle InTexture, uint64_t InState, uint32_t InStencil );
    void ApplyTransform( Rml::Vector2f InTranslation );

    std::vector<Geometry> m_geometry;
    std::vector<uint32_t> m_freeGeometry;
    std::vector<bgfx::TextureHandle> m_textures;
    // Textures RmlUi didn't create (render textures, UI-8 <viewport>): never destroyed here; the
    // asset stays alive while the UI uses it.
    std::vector<bool> m_externalTextures;
    std::map<uint32_t, SharedPtr<Moonlight::Texture>> m_externalAssets;
    // Runtime images (an <img> whose src ends "#image-<size>"): decoded in the background,
    // not drawn until they arrive, and let go once nothing has drawn them for a while.
    struct RuntimeImageSlot
    {
        std::string Image;
        uint32_t MaxSize = 0;
        bool Mips = true;
        SharedPtr<Moonlight::Texture> Texture;
        uint32_t LastDrawn = 0;
    };
    SharedPtr<Moonlight::Texture> RequestRuntimeImage( const RuntimeImageSlot& InSlot ) const;
    std::map<uint32_t, RuntimeImageSlot> m_runtimeImages;
    uint32_t m_frame = 0;
    std::vector<uint32_t> m_freeTextures;

    bgfx::VertexLayout m_layout;
    bgfx::ProgramHandle m_program = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle m_textureSampler = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle m_whiteTexture = BGFX_INVALID_HANDLE;

    bgfx::ViewId m_view = 0;
    uint16_t m_width = 0;
    uint16_t m_height = 0;
    bool m_flipVertical = false;

    bool m_scissorEnabled = false;
    Rml::Rectanglei m_scissor = Rml::Rectanglei::MakeInvalid();
    bool m_clipMaskEnabled = false;
    uint8_t m_stencilTestValue = 0;
    uint8_t m_stencilNextValue = 0;
    bool m_haveTransform = false;
    float m_transform[16] = {};
    bool m_warnedInverseClip = false;

    int m_liveGeometry = 0;
    int m_liveTextures = 0;
    int m_generatedTextures = 0;
    uint64_t m_generatedTextureBytes = 0;
    bool m_initialized = false;
};

#endif

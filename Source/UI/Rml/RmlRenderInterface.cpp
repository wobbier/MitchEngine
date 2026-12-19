#include "PCH.h"
#include <optick.h>
#include "UI/Rml/RmlRenderInterface.h"
#include "Graphics/Texture.h"
#include "Graphics/RuntimeImage.h"
#include "Resource/ResourceCache.h"

#if USING( ME_RMLUI )

#include "CLog.h"
#include "Path.h"
#include "VFS/VFS.h"
#include "Utils/BGFXUtils.h"

#include <bimg/bimg.h>
#include <bimg/decode.h>
#include <bx/allocator.h>
#include <bx/math.h>
#include <algorithm>

namespace
{
    bx::DefaultAllocator s_imageAllocator;

    // Premultiplied alpha over the composited frame. BGFX_STATE_MSAA: per-sample coverage when the
    // target is multisampled (RmlUiCore::SetAntialiasing), nothing otherwise.
    constexpr uint64_t kBaseState = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_MSAA
        | BGFX_STATE_BLEND_FUNC( BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA );
    constexpr uint64_t kMaskState = BGFX_STATE_MSAA;   // stencil only: no color, no depth
}

RmlRenderInterface::~RmlRenderInterface()
{
    // Never destroy bgfx handles here: statics die after bgfx::shutdown. The owning core
    // calls Shutdown() while the renderer is still alive.
}


bool RmlRenderInterface::Init( bool InLoadProgram )
{
    if( m_initialized )
    {
        return true;
    }

    m_layout.begin()
        .add( bgfx::Attrib::Position, 2, bgfx::AttribType::Float )
        .add( bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true )
        .add( bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float )
        .end();

    if( InLoadProgram )
    {
        m_program = Moonlight::LoadProgram( "Assets/Shaders/UI/Rml.vert", "Assets/Shaders/UI/Rml.frag" );
        if( !bgfx::isValid( m_program ) )
        {
            YIKES( "[UI] The RmlUi shader program failed to load." );
            return false;
        }
    }

    m_textureSampler = bgfx::createUniform( "s_texture", bgfx::UniformType::Sampler );

    const uint32_t white = 0xFFFFFFFF;
    m_whiteTexture = bgfx::createTexture2D( 1, 1, false, 1, bgfx::TextureFormat::RGBA8,
        BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, bgfx::copy( &white, sizeof( white ) ) );

    m_initialized = true;
    return true;
}


void RmlRenderInterface::Shutdown()
{
    if( !m_initialized )
    {
        return;
    }
    for( Geometry& geometry : m_geometry )
    {
        if( bgfx::isValid( geometry.Vertices ) )
        {
            bgfx::destroy( geometry.Vertices );
            bgfx::destroy( geometry.Indices );
        }
    }
    m_geometry.clear();
    m_freeGeometry.clear();
    m_staticGeometry = 0;
    for( bgfx::TextureHandle& texture : m_textures )
    {
        if( bgfx::isValid( texture ) )
        {
            bgfx::destroy( texture );
        }
    }
    m_textures.clear();
    m_freeTextures.clear();
    m_runtimeImages.clear();
    m_liveGeometry = 0;
    m_liveTextures = 0;
    m_generatedTextures = 0;
    m_generatedTextureBytes = 0;

    if( bgfx::isValid( m_whiteTexture ) )
    {
        bgfx::destroy( m_whiteTexture );
        m_whiteTexture = BGFX_INVALID_HANDLE;
    }
    if( bgfx::isValid( m_textureSampler ) )
    {
        bgfx::destroy( m_textureSampler );
        m_textureSampler = BGFX_INVALID_HANDLE;
    }
    if( bgfx::isValid( m_program ) )
    {
        bgfx::destroy( m_program );
        m_program = BGFX_INVALID_HANDLE;
    }
    m_initialized = false;
}


void RmlRenderInterface::BeginFrame( bgfx::ViewId InView, uint16_t InWidth, uint16_t InHeight, bgfx::FrameBufferHandle InTarget, uint32_t InClearRgba, bool InFlipVertical )
{
    m_view = InView;
    m_flipVertical = InFlipVertical;
    m_width = InWidth;
    m_height = InHeight;
    m_stencilTestValue = 0;
    m_stencilNextValue = 0;
    m_clipMaskEnabled = false;
    m_scissorEnabled = false;
    m_haveTransform = false;

    // Runtime images nothing drew lately give their textures back (a long list scrolled past,
    // a hidden document). The cache keeps them a little longer, so a quick return is free.
    ++m_frame;
    m_promotedThisFrame = 0;
    if( ( m_frame & 63u ) == 0 )
    {
        for( auto& [slot, image] : m_runtimeImages )
        {
            if( image.Texture && m_frame - image.LastDrawn > kRuntimeImageIdleFrames )
            {
                image.Texture = nullptr;
            }
        }
    }

    bgfx::setViewName( m_view, "RmlUi" );
    bgfx::setViewRect( m_view, 0, 0, m_width, m_height );
    bgfx::setViewFrameBuffer( m_view, InTarget );
    // Documents paint back-to-front; submission order is the draw order.
    bgfx::setViewMode( m_view, bgfx::ViewMode::Sequential );
    // Into an offscreen target: start from transparent black so the composite only adds the UI.
    const uint16_t clearFlags = bgfx::isValid( InTarget ) ? uint16_t( BGFX_CLEAR_COLOR | BGFX_CLEAR_STENCIL ) : uint16_t( BGFX_CLEAR_STENCIL );
    bgfx::setViewClear( m_view, clearFlags, InClearRgba, 1.f, 0 );
    // Clear even when nothing is drawn (bgfx skips empty views), or a document that just hid its last
    // element keeps showing the previous frame.
    bgfx::touch( m_view );

    float proj[16];
    // Top-left origin; flipped, the page's top row lands on the target's bottom one.
    const float top = InFlipVertical ? static_cast<float>( m_height ) : 0.f;
    const float bottom = InFlipVertical ? 0.f : static_cast<float>( m_height );
    bx::mtxOrtho( proj, 0.f, static_cast<float>( m_width ), bottom, top,
        0.f, 1000.f, 0.f, bgfx::getCaps()->homogeneousDepth );
    bgfx::setViewTransform( m_view, nullptr, proj );
}


Rml::CompiledGeometryHandle RmlRenderInterface::CompileGeometry( Rml::Span<const Rml::Vertex> InVertices, Rml::Span<const int> InIndices )
{
    OPTICK_EVENT( "RmlUi::CompileGeometry", Optick::Category::UI );
    Geometry geometry;
    geometry.PendingVertices.assign( InVertices.begin(), InVertices.end() );
    geometry.PendingIndices.assign( InIndices.begin(), InIndices.end() );
    geometry.IndexCount = static_cast<uint32_t>( InIndices.size() );
    geometry.VertexCount = static_cast<uint32_t>( InVertices.size() );
    geometry.Created = m_frame;
    geometry.Live = true;

    uint32_t slot;
    if( !m_freeGeometry.empty() )
    {
        slot = m_freeGeometry.back();
        m_freeGeometry.pop_back();
        m_geometry[slot] = std::move( geometry );
    }
    else
    {
        slot = static_cast<uint32_t>( m_geometry.size() );
        m_geometry.push_back( std::move( geometry ) );
    }
    ++m_liveGeometry;
    return static_cast<Rml::CompiledGeometryHandle>( slot + 1 );
}


void RmlRenderInterface::ApplyTransform( Rml::Vector2f InTranslation )
{
    float translate[16];
    bx::mtxTranslate( translate, InTranslation.x, InTranslation.y, 0.f );
    if( m_haveTransform )
    {
        float model[16];
        bx::mtxMul( model, translate, m_transform );
        bgfx::setTransform( model );
    }
    else
    {
        bgfx::setTransform( translate );
    }
}


bool RmlRenderInterface::Promote( Geometry& InGeometry, bool InForce )
{
    if( bgfx::isValid( InGeometry.Vertices ) )
    {
        return true;
    }
    if( !InForce && ( m_frame - InGeometry.Created < kGeometrySettleFrames || m_promotedThisFrame >= kGeometryPromotionsPerFrame ) )
    {
        return false;
    }
    OPTICK_EVENT( "RmlUi::PromoteGeometry", Optick::Category::UI );
    InGeometry.Vertices = bgfx::createVertexBuffer(
        bgfx::copy( InGeometry.PendingVertices.data(), static_cast<uint32_t>( InGeometry.PendingVertices.size() * sizeof( Rml::Vertex ) ) ), m_layout );
    InGeometry.Indices = bgfx::createIndexBuffer(
        bgfx::copy( InGeometry.PendingIndices.data(), static_cast<uint32_t>( InGeometry.PendingIndices.size() * sizeof( uint32_t ) ) ), BGFX_BUFFER_INDEX32 );
    if( !bgfx::isValid( InGeometry.Vertices ) || !bgfx::isValid( InGeometry.Indices ) )
    {
        // Out of handles: it keeps drawing from the transient buffers.
        if( bgfx::isValid( InGeometry.Vertices ) ) bgfx::destroy( InGeometry.Vertices );
        if( bgfx::isValid( InGeometry.Indices ) ) bgfx::destroy( InGeometry.Indices );
        InGeometry.Vertices = BGFX_INVALID_HANDLE;
        InGeometry.Indices = BGFX_INVALID_HANDLE;
        return false;
    }
    InGeometry.PendingVertices = {};
    InGeometry.PendingIndices = {};
    ++m_promotedThisFrame;
    ++m_staticGeometry;
    return true;
}


void RmlRenderInterface::SubmitGeometry( Geometry& InGeometry, Rml::Vector2f InTranslation, bgfx::TextureHandle InTexture, uint64_t InState, uint32_t InStencil )
{
    if( !bgfx::isValid( m_program ) || InGeometry.IndexCount == 0 || InGeometry.VertexCount == 0 )
    {
        return;
    }
    // Its own buffers once it has settled; until then (and when the frame's promotions are
    // spent) a copy in this frame's transient buffers.
    bgfx::TransientVertexBuffer transientVertices;
    bgfx::TransientIndexBuffer transientIndices;
    bool transient = false;
    if( !Promote( InGeometry, false ) )
    {
        if( bgfx::getAvailTransientVertexBuffer( InGeometry.VertexCount, m_layout ) >= InGeometry.VertexCount
            && bgfx::getAvailTransientIndexBuffer( InGeometry.IndexCount, true ) >= InGeometry.IndexCount )
        {
            bgfx::allocTransientVertexBuffer( &transientVertices, InGeometry.VertexCount, m_layout );
            bgfx::allocTransientIndexBuffer( &transientIndices, InGeometry.IndexCount, true );
            memcpy( transientVertices.data, InGeometry.PendingVertices.data(), InGeometry.PendingVertices.size() * sizeof( Rml::Vertex ) );
            memcpy( transientIndices.data, InGeometry.PendingIndices.data(), InGeometry.PendingIndices.size() * sizeof( uint32_t ) );
            transient = true;
        }
        else if( !Promote( InGeometry, true ) )
        {
            // The frame's transient buffers are full and no static ones could be made.
            return;
        }
    }
    ApplyTransform( InTranslation );

    if( m_scissorEnabled && !m_haveTransform )
    {
        const int x = std::max( 0, m_scissor.Left() );
        const int y = std::max( 0, m_scissor.Top() );
        const int right = std::min( static_cast<int>( m_width ), m_scissor.Right() );
        const int bottom = std::min( static_cast<int>( m_height ), m_scissor.Bottom() );
        // Scissor rects are in target pixels: a flipped page's rows count from the other end.
        const int targetY = m_flipVertical ? static_cast<int>( m_height ) - bottom : y;
        bgfx::setScissor( static_cast<uint16_t>( x ), static_cast<uint16_t>( std::max( 0, targetY ) ),
            static_cast<uint16_t>( std::max( 0, right - x ) ), static_cast<uint16_t>( std::max( 0, bottom - y ) ) );
    }

    bgfx::setState( InState );
    bgfx::setStencil( InStencil, BGFX_STENCIL_NONE );
    bgfx::setTexture( 0, m_textureSampler, InTexture, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP );
    // A <viewport> showing a render texture keeps its camera rendering (ME-406).
    Moonlight::Texture::MarkSampled( InTexture );
    if( transient )
    {
        bgfx::setVertexBuffer( 0, &transientVertices );
        bgfx::setIndexBuffer( &transientIndices );
    }
    else
    {
        bgfx::setVertexBuffer( 0, InGeometry.Vertices );
        bgfx::setIndexBuffer( InGeometry.Indices, 0, InGeometry.IndexCount );
    }
    bgfx::submit( m_view, m_program );
}


void RmlRenderInterface::RenderGeometry( Rml::CompiledGeometryHandle InGeometry, Rml::Vector2f InTranslation, Rml::TextureHandle InTexture )
{
    if( InGeometry == 0 )
    {
        return;
    }
    Geometry& geometry = m_geometry[static_cast<uint32_t>( InGeometry ) - 1];
    const uint32_t textureSlot = InTexture != 0 ? static_cast<uint32_t>( InTexture ) - 1 : 0;
    const bool external = InTexture != 0 && textureSlot < m_externalTextures.size() && m_externalTextures[textureSlot];
    bgfx::TextureHandle texture = m_whiteTexture;
    if( external )
    {
        const auto runtime = m_runtimeImages.find( textureSlot );
        if( runtime != m_runtimeImages.end() )
        {
            RuntimeImageSlot& image = runtime->second;
            image.LastDrawn = m_frame;
            if( !image.Texture )
            {
                image.Texture = RequestRuntimeImage( image );
            }
            // Nothing is drawn until the image is in: what is behind the element shows.
            if( !image.Texture || image.Texture->IsPlaceholder() || !bgfx::isValid( image.Texture->TexHandle ) )
            {
                return;
            }
            texture = image.Texture->TexHandle;
        }
        else
        {
            // A render texture's target can be recreated (resized, hot reloaded): read it from the asset.
            texture = m_externalAssets[textureSlot]->TexHandle;
        }
    }
    else if( InTexture != 0 )
    {
        texture = m_textures[textureSlot];
    }

    uint32_t stencil = BGFX_STENCIL_NONE;
    if( m_clipMaskEnabled )
    {
        stencil = BGFX_STENCIL_TEST_EQUAL | BGFX_STENCIL_FUNC_REF( m_stencilTestValue ) | BGFX_STENCIL_FUNC_RMASK( 0xFF )
            | BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_KEEP;
    }
    SubmitGeometry( geometry, InTranslation, texture, kBaseState, stencil );
}


void RmlRenderInterface::ReleaseGeometry( Rml::CompiledGeometryHandle InGeometry )
{
    if( InGeometry == 0 )
    {
        return;
    }
    const uint32_t slot = static_cast<uint32_t>( InGeometry ) - 1;
    Geometry& geometry = m_geometry[slot];
    if( bgfx::isValid( geometry.Vertices ) )
    {
        bgfx::destroy( geometry.Vertices );
        bgfx::destroy( geometry.Indices );
        --m_staticGeometry;
    }
    geometry = Geometry();
    m_freeGeometry.push_back( slot );
    --m_liveGeometry;
}


Rml::TextureHandle RmlRenderInterface::LoadTexture( Rml::Vector2i& OutDimensions, const Rml::String& InSource )
{
    OPTICK_EVENT( "RmlUi::LoadTexture", Optick::Category::UI );
    // A render texture (UI-8 <viewport>): its own live image, owned by the asset.
    if( InSource.size() > 14 && InSource.compare( InSource.size() - 14, 14, ".rendertexture" ) == 0 )
    {
        const Path asset( InSource );
        SharedPtr<Moonlight::Texture> texture = asset.Exists ? ResourceCache::GetInstance().Get<Moonlight::Texture>( asset ) : nullptr;
        if( !texture || !bgfx::isValid( texture->TexHandle ) )
        {
            YIKES( "[UI] Render texture not found: " + InSource );
            return 0;
        }
        OutDimensions = Rml::Vector2i( texture->mWidth, texture->mHeight );
        uint32_t slot;
        if( !m_freeTextures.empty() )
        {
            slot = m_freeTextures.back();
            m_freeTextures.pop_back();
            m_textures[slot] = texture->TexHandle;
        }
        else
        {
            slot = static_cast<uint32_t>( m_textures.size() );
            m_textures.push_back( texture->TexHandle );
        }
        if( m_externalTextures.size() <= slot )
        {
            m_externalTextures.resize( slot + 1, false );
        }
        m_externalTextures[slot] = true;
        m_externalAssets[slot] = texture;
        ++m_liveTextures;
        return static_cast<Rml::TextureHandle>( slot + 1 );
    }
    // A runtime image ("Assets/Covers/Album.png#image-128"): decoded and scaled on a loader
    // thread (Texture::LoadRuntimeImage). Only its header is read here, for its size.
    {
        std::string image;
        Moonlight::RuntimeImageOptions options;
        if( Moonlight::Texture::ParseRuntimeImagePath( InSource, image, options ) )
        {
            RuntimeImageSlot runtime;
            runtime.Image = image;
            runtime.MaxSize = options.MaxSize;
            runtime.Mips = options.Mips;
            runtime.LastDrawn = m_frame;
            uint32_t width = options.MaxSize;
            uint32_t height = options.MaxSize;
            const Path file( image );
            VfsFileStream stream;
            if( file.Exists && !file.IsFolder && stream.Open( file ) )
            {
                // A jpg's size can sit behind an embedded thumbnail: look further if the start
                // of the file doesn't have it.
                std::vector<uint8_t> head;
                Moonlight::RuntimeImage::Header header;
                for( const size_t wanted : { size_t( 64 ) * 1024, size_t( 1024 ) * 1024 } )
                {
                    const size_t size = static_cast<size_t>( std::min<uint64_t>( stream.Size(), wanted ) );
                    head.resize( size );
                    stream.Seek( 0 );
                    head.resize( stream.Read( head.data(), size ) );
                    if( Moonlight::RuntimeImage::ReadHeader( head.data(), head.size(), header ) || size >= stream.Size() )
                    {
                        break;
                    }
                }
                stream.Close();
                if( header.Width > 0 && header.Height > 0 )
                {
                    const bool turned = header.Orientation >= 5;
                    Moonlight::RuntimeImage::FitSize( turned ? header.Height : header.Width, turned ? header.Width : header.Height, options.MaxSize, width, height );
                }
            }
            OutDimensions = Rml::Vector2i( static_cast<int>( width ), static_cast<int>( height ) );
            runtime.Texture = RequestRuntimeImage( runtime );

            uint32_t slot;
            if( !m_freeTextures.empty() )
            {
                slot = m_freeTextures.back();
                m_freeTextures.pop_back();
                m_textures[slot] = BGFX_INVALID_HANDLE;
            }
            else
            {
                slot = static_cast<uint32_t>( m_textures.size() );
                m_textures.push_back( BGFX_INVALID_HANDLE );
            }
            if( m_externalTextures.size() <= slot )
            {
                m_externalTextures.resize( slot + 1, false );
            }
            m_externalTextures[slot] = true;
            m_runtimeImages[slot] = std::move( runtime );
            ++m_liveTextures;
            return static_cast<Rml::TextureHandle>( slot + 1 );
        }
    }
    const Path resolved( InSource );
    std::vector<uint8_t> bytes;
    if( !resolved.Exists || !VFS::Get().ReadBytes( resolved, bytes ) )
    {
        YIKES( "[UI] Image not found: " + InSource );
        return 0;
    }

    bimg::ImageContainer* image = bimg::imageParse( &s_imageAllocator, bytes.data(), static_cast<uint32_t>( bytes.size() ),
        bimg::TextureFormat::RGBA8 );
    if( image == nullptr )
    {
        YIKES( "[UI] Image failed to decode: " + InSource );
        return 0;
    }

    OutDimensions.x = static_cast<int>( image->m_width );
    OutDimensions.y = static_cast<int>( image->m_height );
    const bgfx::Memory* memory = bgfx::copy( image->m_data, image->m_size );
    bimg::imageFree( image );

    // Decoded images carry straight alpha; RmlUi renders everything premultiplied.
    uint8_t* pixels = memory->data;
    for( uint32_t i = 0; i < memory->size; i += 4 )
    {
        const uint32_t alpha = pixels[i + 3];
        pixels[i + 0] = static_cast<uint8_t>( pixels[i + 0] * alpha / 255 );
        pixels[i + 1] = static_cast<uint8_t>( pixels[i + 1] * alpha / 255 );
        pixels[i + 2] = static_cast<uint8_t>( pixels[i + 2] * alpha / 255 );
    }

    const bgfx::TextureHandle texture = bgfx::createTexture2D(
        static_cast<uint16_t>( OutDimensions.x ), static_cast<uint16_t>( OutDimensions.y ), false, 1,
        bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, memory );
    if( !bgfx::isValid( texture ) )
    {
        return 0;
    }

    uint32_t slot;
    if( !m_freeTextures.empty() )
    {
        slot = m_freeTextures.back();
        m_freeTextures.pop_back();
        m_textures[slot] = texture;
    }
    else
    {
        slot = static_cast<uint32_t>( m_textures.size() );
        m_textures.push_back( texture );
    }
    ++m_liveTextures;
    return static_cast<Rml::TextureHandle>( slot + 1 );
}


SharedPtr<Moonlight::Texture> RmlRenderInterface::RequestRuntimeImage( const RuntimeImageSlot& InSlot ) const
{
    OPTICK_EVENT( "RmlUi::RequestRuntimeImage", Optick::Category::UI );
    // The UI blends premultiplied and never tiles an image.
    Moonlight::RuntimeImageOptions options;
    options.MaxSize = InSlot.MaxSize;
    options.Mips = InSlot.Mips;
    options.Wrap = Moonlight::WrapMode::Clamp;
    options.Premultiply = true;
    return Moonlight::Texture::LoadRuntimeImage( Path( InSlot.Image ), options );
}


int RmlRenderInterface::GetHeldRuntimeImageCount() const
{
    int held = 0;
    for( const auto& [slot, image] : m_runtimeImages )
    {
        held += image.Texture ? 1 : 0;
    }
    return held;
}


Rml::TextureHandle RmlRenderInterface::GenerateTexture( Rml::Span<const Rml::byte> InSource, Rml::Vector2i InDimensions )
{
    OPTICK_EVENT( "RmlUi::GenerateTexture", Optick::Category::UI );
    ++m_generatedTextures;
    m_generatedTextureBytes += InSource.size();
    const bgfx::TextureHandle texture = bgfx::createTexture2D(
        static_cast<uint16_t>( InDimensions.x ), static_cast<uint16_t>( InDimensions.y ), false, 1,
        bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
        bgfx::copy( InSource.data(), static_cast<uint32_t>( InSource.size() ) ) );
    if( !bgfx::isValid( texture ) )
    {
        return 0;
    }

    uint32_t slot;
    if( !m_freeTextures.empty() )
    {
        slot = m_freeTextures.back();
        m_freeTextures.pop_back();
        m_textures[slot] = texture;
    }
    else
    {
        slot = static_cast<uint32_t>( m_textures.size() );
        m_textures.push_back( texture );
    }
    ++m_liveTextures;
    return static_cast<Rml::TextureHandle>( slot + 1 );
}


void RmlRenderInterface::ReleaseTexture( Rml::TextureHandle InTexture )
{
    if( InTexture == 0 )
    {
        return;
    }
    const uint32_t slot = static_cast<uint32_t>( InTexture ) - 1;
    if( slot < m_externalTextures.size() && m_externalTextures[slot] )
    {
        m_externalTextures[slot] = false;
        m_externalAssets.erase( slot );
        m_runtimeImages.erase( slot );
    }
    else
    {
        bgfx::destroy( m_textures[slot] );
    }
    m_textures[slot] = BGFX_INVALID_HANDLE;
    m_freeTextures.push_back( slot );
    --m_liveTextures;
}


void RmlRenderInterface::EnableScissorRegion( bool InEnable )
{
    m_scissorEnabled = InEnable;
}


void RmlRenderInterface::SetScissorRegion( Rml::Rectanglei InRegion )
{
    m_scissor = InRegion;
}


void RmlRenderInterface::EnableClipMask( bool InEnable )
{
    m_clipMaskEnabled = InEnable;
}


void RmlRenderInterface::RenderToClipMask( Rml::ClipMaskOperation InOperation, Rml::CompiledGeometryHandle InGeometry, Rml::Vector2f InTranslation )
{
    OPTICK_EVENT( "RmlUi::RenderToClipMask", Optick::Category::UI );
    if( InGeometry == 0 )
    {
        return;
    }
    Geometry& geometry = m_geometry[static_cast<uint32_t>( InGeometry ) - 1];

    uint32_t stencil = BGFX_STENCIL_NONE;
    switch( InOperation )
    {
    case Rml::ClipMaskOperation::SetInverse:
        if( !m_warnedInverseClip )
        {
            BRUH( "[UI] Inverse clip masks fall back to regular masks until UI-2." );
            m_warnedInverseClip = true;
        }
        [[fallthrough]];
    case Rml::ClipMaskOperation::Set:
        // A fresh reference value instead of a stencil clear: stale values never equal it.
        m_stencilTestValue = ++m_stencilNextValue;
        stencil = BGFX_STENCIL_TEST_ALWAYS | BGFX_STENCIL_FUNC_REF( m_stencilTestValue ) | BGFX_STENCIL_FUNC_RMASK( 0xFF )
            | BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_REPLACE;
        break;
    case Rml::ClipMaskOperation::Intersect:
        // Increment where the mask overlaps the current region; the test value follows.
        stencil = BGFX_STENCIL_TEST_EQUAL | BGFX_STENCIL_FUNC_REF( m_stencilTestValue ) | BGFX_STENCIL_FUNC_RMASK( 0xFF )
            | BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_INCR;
        m_stencilTestValue = ++m_stencilNextValue;
        break;
    }

    SubmitGeometry( geometry, InTranslation, m_whiteTexture, kMaskState, stencil );
}


void RmlRenderInterface::SetTransform( const Rml::Matrix4f* InTransform )
{
    m_haveTransform = InTransform != nullptr;
    if( m_haveTransform )
    {
        memcpy( m_transform, InTransform->data(), sizeof( m_transform ) );
    }
}

#endif

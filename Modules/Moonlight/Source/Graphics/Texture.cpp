#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <fstream>
#include "VFS/VFS.h"
#include <vector>
#include <filesystem>
#include <assert.h>
#include "Texture.h"
#include "Graphics/RenderTextureOcclusion.h"
#include "MaterialRevision.h"
#include "CLog.h"
#include "Resource/ResourceCache.h"
#include "Utils/StringUtils.h"
#include <bimg/bimg.h>
#include "Utils/BGFXUtils.h"
#include <Utils/PlatformUtils.h>
#include <bimg/decode.h>
#include <bimg/encode.h>
#include <bx/file.h>
#include <bx/allocator.h>
#include <Utils/HavanaUtils.h>
#include <ImGuiTheme.h>
#include "File.h"
#include "Graphics/DefaultTextures.h"
#include "Graphics/RuntimeImage.h"
#include "Graphics/SpriteSheet.h"
#include "Procedural/Tree/TreeTextures.h"
#include <atomic>
#include <limits>
#include <mutex>
#include <new>


namespace
{
    // ME-406: the renderer frame each texture handle was last bound through Sampleable (0: never).
    // Handles are 16-bit, so the table covers every one; relaxed atomics because binders may run on
    // job threads.
    std::atomic<uint32_t> s_sampleFrame{ 0 };
    std::atomic<uint32_t> s_lastSampled[std::numeric_limits<uint16_t>::max() + 1];

    // Marks made inside a render texture camera's views: that camera's image (Consumer) showed
    // Sampled at Frame. Few (one per feed and screen it films), so a locked list.
    struct SampleEdge
    {
        uint16_t Consumer;
        uint16_t Sampled;
        uint32_t Frame;
    };
    std::mutex s_edgeMutex;
    std::vector<SampleEdge> s_edges;

    // ME-422: which handles are render textures, the frame each was last used outside any draw an
    // occlusion query covers, and the covered draw open on this thread (the renderer's).
    std::atomic<uint8_t> s_isRenderTexture[std::numeric_limits<uint16_t>::max() + 1];
    std::atomic<uint32_t> s_lastUncovered[std::numeric_limits<uint16_t>::max() + 1];
    thread_local Moonlight::Texture::CoveredDraw* t_coveredDraw = nullptr;

    bool IsShownLocked( uint16_t InIdx, uint32_t InNow, uint32_t InWindow, std::vector<uint16_t>& InOutVisiting )
    {
        const uint32_t root = s_lastSampled[InIdx].load( std::memory_order_relaxed );
        if( root != 0 && InNow - root <= InWindow )
        {
            // Drawn lately: shown unless every recent draw was covered by a query that saw nothing.
            const uint32_t uncovered = s_lastUncovered[InIdx].load( std::memory_order_relaxed );
            if( ( uncovered != 0 && InNow - uncovered <= InWindow ) || !Moonlight::RenderTextureOcclusion::Get().IsHidden( InIdx ) )
            {
                return true;
            }
        }
        if( std::find( InOutVisiting.begin(), InOutVisiting.end(), InIdx ) != InOutVisiting.end() || InOutVisiting.size() >= 8 )
        {
            return false;
        }
        InOutVisiting.push_back( InIdx );
        for( const SampleEdge& edge : s_edges )
        {
            if( edge.Sampled == InIdx && InNow - edge.Frame <= InWindow && IsShownLocked( edge.Consumer, InNow, InWindow, InOutVisiting ) )
            {
                InOutVisiting.pop_back();
                return true;
            }
        }
        InOutVisiting.pop_back();
        return false;
    }

#if USING( ME_PLATFORM_LINUX ) && USING( ME_TOOLS )
    std::filesystem::path FindTextureCompilerLauncher()
    {
        namespace fs = std::filesystem;
        std::error_code error;
        const fs::path executable = fs::read_symlink( "/proc/self/exe", error );
        const fs::path workingDirectory = fs::current_path( error );
        // HUB runs from Engine/Tools/HUB; executables normally live in .build/<config>.
        for( fs::path directory : { executable.parent_path(), workingDirectory } )
        {
            while( !directory.empty() )
            {
                for( const char* relative : { "Engine/Tools/RunTextureCompiler.sh", "Tools/RunTextureCompiler.sh" } )
                {
                    const fs::path candidate = directory / relative;
                    if( fs::is_regular_file( candidate, error ) )
                    {
                        return candidate;
                    }
                }
                const fs::path parent = directory.parent_path();
                if( parent == directory )
                {
                    break;
                }
                directory = parent;
            }
        }
        return {};
    }


    std::string ShellQuote( const std::string& text )
    {
        std::string quoted = "'";
        for( char c : text )
        {
            quoted += c == '\'' ? "'\\''" : std::string( 1, c );
        }
        return quoted + "'";
    }
#endif


    void ImageReleaseCb( void*, void* inUserData )
    {
        bimg::imageFree( static_cast<bimg::ImageContainer*>( inUserData ) );
    }


    // Thread safe (loader threads call it), unlike the shared bx reader.
    bool ReadFileBytes( const Path& inPath, std::vector<uint8_t>& outData )
    {
        if( !VFS::Get().ReadBytes( inPath, outData ) )
        {
            YIKES_FMT( "[%s]: can't open the file", inPath.GetLocalPathString().c_str() );
            return false;
        }
        return true;
    }
}


namespace Moonlight
{
    Texture::Texture( const Path& InFilePath, WrapMode mode )
        : Resource( InFilePath )
        , TexHandle( BGFX_INVALID_HANDLE )
        , m_wrapMode( mode )
    {
        //Load();
        // A runtime image's path carries its options ("<image>#image-512-clamp").
        bool outsideProject = false;
        m_isRuntimeImage = ParseRuntimeImagePath( InFilePath.FullPath, m_runtimeImageSource, m_runtimeImageOptions, &outsideProject );
        if( m_isRuntimeImage )
        {
            // The image is read by its project path, so mounts, paks and files that arrive later
            // all answer; a file outside the project is read by the full path it was named with.
            std::string local;
            RuntimeImageOptions unused;
            if( !outsideProject && ParseRuntimeImagePath( InFilePath.GetLocalPathString(), local, unused ) )
            {
                m_runtimeImageSource = local;
            }
            m_wrapMode = m_runtimeImageOptions.Wrap;
            // The placeholder's size, until the image's own is known.
            mWidth = 1;
            mHeight = 1;
            m_mips = 1;
            ShowPlaceholder();
        }
    }

    Texture::~Texture()
    {
        if( m_pendingImage )
        {
            bimg::imageFree( m_pendingImage );
        }
        DestroyRenderTarget();
        ReleaseHandle();
    }

    bool Texture::Load()
    {
        return LoadAsync() && FinishAsyncLoad();
    }


    bool Texture::SupportsAsyncLoad() const
    {
        return true;
    }


    bool Texture::SupportsAsyncReload() const
    {
        // Cooked and render textures reload through Reload(), which knows what to keep.
        return m_isRuntimeImage;
    }


    std::size_t Texture::GetPendingUploadBytes() const
    {
        // Runtime images tend to arrive many at once, so their uploads are spread over frames.
        // Cooked textures aren't budgeted: a scene's textures stream in as before.
        return m_isRuntimeImage && m_pendingImage ? m_pendingImage->m_size : 0;
    }


    void Texture::ReleaseHandle()
    {
        if( bgfx::isValid( TexHandle ) && m_ownsHandle && IsGpuAlive() )
        {
            bgfx::destroy( TexHandle );
        }
        TexHandle = BGFX_INVALID_HANDLE;
        m_ownsHandle = true;
    }


    void Texture::ShowPlaceholder()
    {
        if( !m_isRuntimeImage || bgfx::isValid( TexHandle ) || !IsGpuAlive() )
        {
            return;
        }
        // Shared with every other texture that is waiting: borrowed, never destroyed from here.
        const bgfx::TextureHandle grey = GetDefaultTexture( DefaultTexture::Gray );
        if( bgfx::isValid( grey ) )
        {
            TexHandle = grey;
            m_ownsHandle = false;
            // Materials hash the handle into their batch keys (ME-399).
            MaterialRevision::MarkExternalChange();
        }
    }


    std::string Texture::MakeRuntimeImagePath( const Path& InImage, const RuntimeImageOptions& InOptions )
    {
        if( InImage.FullPath.empty() )
        {
            return {};
        }
        const uint32_t maxSize = InOptions.MaxSize == 0 || InOptions.MaxSize > RuntimeImage::kMaxTextureSide ? RuntimeImage::kMaxTextureSide : InOptions.MaxSize;
        std::string path = InImage.FullPath + "#image-" + std::to_string( maxSize );
        switch( InOptions.Wrap )
        {
        case WrapMode::Clamp: path += "-clamp"; break;
        case WrapMode::Decal: path += "-decal"; break;
        case WrapMode::Mirror: path += "-mirror"; break;
        case WrapMode::Wrap:
        default:
            break;
        }
        if( !InOptions.Mips )
        {
            path += "-nomips";
        }
        if( InOptions.Premultiply )
        {
            path += "-premul";
        }
        // The cache keys resources by their project-local path, which for a file outside the
        // project is only its tail from "Assets" on. When that tail names some other file (or
        // none), a tag made from the full path keeps the two apart.
        const std::string local = InImage.GetLocalPathString();
        if( local != InImage.FullPath && Path( local ).FullPath != InImage.FullPath )
        {
            uint32_t hash = 2166136261u;
            for( const char c : InImage.FullPath )
            {
                hash = ( hash ^ static_cast<uint8_t>( c ) ) * 16777619u;
            }
            char tag[16];
            std::snprintf( tag, sizeof( tag ), "-h%08x", static_cast<unsigned int>( hash ) );
            path += tag;
        }
        return path;
    }


    bool Texture::ParseRuntimeImagePath( const std::string& InPath, std::string& OutImage, RuntimeImageOptions& OutOptions, bool* OutOutsideProject )
    {
        static const std::string kMarker = "#image-";
        const size_t marker = InPath.rfind( kMarker );
        if( marker == std::string::npos || marker == 0 )
        {
            return false;
        }
        RuntimeImageOptions options;
        bool sized = false;
        bool tagged = false;
        size_t at = marker + kMarker.size();
        while( at <= InPath.size() )
        {
            const size_t end = std::min( InPath.find( '-', at ), InPath.size() );
            const std::string word = InPath.substr( at, end - at );
            if( !sized )
            {
                // The size comes first and is required: digits only.
                if( word.empty() || word.size() > 6 || word.find_first_not_of( "0123456789" ) != std::string::npos )
                {
                    return false;
                }
                options.MaxSize = static_cast<uint32_t>( std::stoul( word ) );
                sized = true;
            }
            else if( word == "clamp" )
            {
                options.Wrap = WrapMode::Clamp;
            }
            else if( word == "decal" )
            {
                options.Wrap = WrapMode::Decal;
            }
            else if( word == "mirror" )
            {
                options.Wrap = WrapMode::Mirror;
            }
            else if( word == "nomips" )
            {
                options.Mips = false;
            }
            else if( word == "premul" )
            {
                options.Premultiply = true;
            }
            else if( word.size() == 9 && word[0] == 'h' )
            {
                // The tag MakeRuntimeImagePath adds for a file outside the project.
                tagged = true;
            }
            at = end + 1;
        }
        if( !sized )
        {
            return false;
        }
        if( options.MaxSize == 0 || options.MaxSize > RuntimeImage::kMaxTextureSide )
        {
            options.MaxSize = RuntimeImage::kMaxTextureSide;
        }
        OutImage = InPath.substr( 0, marker );
        OutOptions = options;
        if( OutOutsideProject )
        {
            *OutOutsideProject = tagged;
        }
        return true;
    }


    SharedPtr<Texture> Texture::LoadRuntimeImage( const Path& InImage, const RuntimeImageOptions& InOptions )
    {
        const std::string path = MakeRuntimeImagePath( InImage, InOptions );
        if( path.empty() )
        {
            return nullptr;
        }
        ResourceCache& cache = ResourceCache::GetInstance();
        SharedPtr<Texture> texture = cache.GetAsync<Texture>( Path( path ) );
        if( texture && texture->HasLoadFailed() )
        {
            // Not there or not whole last time (a download in progress): look again.
            cache.ReloadAsync( texture );
        }
        return texture;
    }


    bool Texture::LoadRuntimeImagePixels()
    {
        // Resolved now, not when it was requested: the file may have arrived since.
        const Path source( m_runtimeImageSource );
        std::vector<uint8_t> bytes;
        std::string error;
        VfsFileStream stream;
        const bool readable = source.Exists && !source.IsFolder && stream.Open( source );
        const uint64_t fileBytes = readable ? stream.Size() : 0;
        stream.Close();
        if( readable && fileBytes > RuntimeImage::kMaxFileBytes )
        {
            error = "the file is " + std::to_string( fileBytes / ( 1024u * 1024u ) ) + " MiB; image files may be " + std::to_string( RuntimeImage::kMaxFileBytes / ( 1024u * 1024u ) ) + " MiB";
        }
        else if( readable )
        {
            // The read and the decode allocate by the megabyte, and a loader thread has nobody
            // to catch for it.
            try
            {
                if( VFS::Get().ReadBytes( source, bytes ) )
                {
                    m_pendingImage = RuntimeImage::Decode( bytes.data(), bytes.size(), m_runtimeImageOptions.MaxSize, m_runtimeImageOptions.Mips, error );
                }
                else
                {
                    error = "the file can't be read";
                }
            }
            catch( const std::bad_alloc& )
            {
                m_pendingImage = nullptr;
                error = "out of memory";
            }
            if( m_pendingImage )
            {
                if( m_runtimeImageOptions.Premultiply && m_pendingImage->m_format == bimg::TextureFormat::RGBA8 )
                {
                    // Every mip, in place: the chain is one run of RGBA8 texels.
                    uint8_t* pixels = static_cast<uint8_t*>( m_pendingImage->m_data );
                    for( uint32_t i = 0; i + 3 < m_pendingImage->m_size; i += 4 )
                    {
                        const uint32_t alpha = pixels[i + 3];
                        if( alpha != 255 )
                        {
                            pixels[i + 0] = static_cast<uint8_t>( pixels[i + 0] * alpha / 255 );
                            pixels[i + 1] = static_cast<uint8_t>( pixels[i + 1] * alpha / 255 );
                            pixels[i + 2] = static_cast<uint8_t>( pixels[i + 2] * alpha / 255 );
                        }
                    }
                }
                return true;
            }
        }
        else
        {
            // A cooked build ships an image some scene uses as its .dds only (the source answers
            // Exists, but has no bytes). Use that; FinishAsyncLoad applies MaxSize through its mips.
            const Path compiled( m_runtimeImageSource + ".dds" );
            if( compiled.Exists && VFS::Get().ReadBytes( compiled, bytes ) && !bytes.empty() )
            {
                m_pendingImage = bimg::imageParse( Moonlight::getDefaultAllocator(), bytes.data(), static_cast<uint32_t>( bytes.size() ) );
                if( m_pendingImage )
                {
                    return true;
                }
                error = "its cooked .dds can't be read";
            }
            else
            {
                error = source.Exists ? "the file can't be read" : "the file doesn't exist";
            }
        }
        CLog::Log( CLog::LogType::Error, "Runtime image " + m_runtimeImageSource + ": " + error );
        return false;
    }


    bool Texture::LoadAsync()
    {
        if( m_isExternal )
        {
            return true;
        }
        // Pixels a cancelled load left behind (decoded, never uploaded) go before a new attempt.
        if( m_pendingImage )
        {
            bimg::imageFree( m_pendingImage );
            m_pendingImage = nullptr;
        }
        if( m_isRuntimeImage )
        {
            return LoadRuntimeImagePixels();
        }
        // Generated sub-assets ("<tree>.mtree#bark-color") are baked from their recipe, not read.
        const std::string local = FilePath.GetLocalPathString();
        const size_t tree = local.find( ".mtree#" );
        if( tree != std::string::npos )
        {
            std::string error;
            m_pendingImage = MitchTree::BakeChannel( local.substr( 0, tree + 6 ), local.substr( tree + 7 ), error );
            if( !m_pendingImage ) CLog::Log( CLog::LogType::Error, "Tree texture " + local + ": " + error );
            return m_pendingImage != nullptr;
        }
        // Render textures are their settings file, read as is (no compiled twin).
        if( RenderTextureSettings::IsRenderTexturePath( local ) )
        {
            std::string text;
            if( !VFS::Get().ReadText( FilePath, text ) || !m_pendingRenderSettings.Parse( text ) )
            {
                CLog::Log( CLog::LogType::Error, "Render texture " + local + ": can't read its settings" );
                return false;
            }
            m_hasPendingRenderSettings = true;
            return true;
        }
        Path compiledTexture( FilePath.FullPath + ".dds" );
        if( !compiledTexture.Exists )
        {
            return false;
        }

        std::vector<uint8_t> fileData;
        if( !ReadFileBytes( compiledTexture, fileData ) || fileData.empty() )
        {
            return false;
        }

        // imageParse copies what it needs, so fileData can go out of scope afterwards.
        m_pendingImage = bimg::imageParse( Moonlight::getDefaultAllocator(), fileData.data(), static_cast<uint32_t>( fileData.size() ) );
        return m_pendingImage != nullptr;
    }


    SharedPtr<Texture> Texture::CreateFromImage( const std::string& InName, bimg::ImageContainer* InImage, WrapMode InMode )
    {
        auto texture = MakeShared<Texture>( Path( InName ), InMode );
        texture->m_pendingImage = InImage;
        if( !texture->FinishAsyncLoad() )
        {
            return nullptr;
        }
        return texture;
    }


    SharedPtr<Texture> Texture::CreateExternal( const std::string& InName, bgfx::TextureHandle InHandle, uint16_t InWidth, uint16_t InHeight )
    {
        auto texture = MakeShared<Texture>( Path( InName ), WrapMode::Clamp );
        texture->m_isExternal = true;
        texture->m_mips = 1;
        texture->SetExternalHandle( InHandle, InWidth, InHeight );
        return texture;
    }


    void Texture::SetExternalHandle( bgfx::TextureHandle InHandle, uint16_t InWidth, uint16_t InHeight )
    {
        if( !m_isExternal )
        {
            return;
        }
        const bool changed = TexHandle.idx != InHandle.idx;
        TexHandle = InHandle;
        m_ownsHandle = false;
        mWidth = InWidth;
        mHeight = InHeight;
        if( changed )
        {
            // Materials hash the handle into their batch keys (ME-399).
            MaterialRevision::MarkExternalChange();
        }
    }


    bool Texture::FinishAsyncLoad()
    {
        if( m_isExternal )
        {
            return bgfx::isValid( TexHandle );
        }
        if( m_hasPendingRenderSettings )
        {
            m_hasPendingRenderSettings = false;
            m_isRenderTarget = true;
            m_renderSettings = m_pendingRenderSettings;
            return CreateRenderTarget();
        }
        bimg::ImageContainer* imageContainer = m_pendingImage;
        m_pendingImage = nullptr;
        if( !imageContainer )
        {
            return false;
        }
        m_flags = BGFX_TEXTURE_NONE;
        if( m_wrapMode == WrapMode::Clamp || m_wrapMode == WrapMode::Decal )
            m_flags |= BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        else if( m_wrapMode == WrapMode::Mirror )
            m_flags |= BGFX_SAMPLER_U_MIRROR | BGFX_SAMPLER_V_MIRROR;
        // A size cap starts the upload at the first mip that fits (single 2D images with mips).
        // A runtime image read from its cooked .dds gets its own MaxSize the same way (one decoded
        // from the image file already fits it).
        uint32_t maxSize = s_maxUploadSize;
        if( m_isRuntimeImage && ( maxSize == 0 || m_runtimeImageOptions.MaxSize < maxSize ) )
        {
            maxSize = m_runtimeImageOptions.MaxSize;
        }
        uint8_t skip = 0;
        if( maxSize > 0 && imageContainer->m_numLayers == 1 && !imageContainer->m_cubeMap && imageContainer->m_depth <= 1 )
        {
            while( skip + 1 < imageContainer->m_numMips && std::max( imageContainer->m_width >> skip, imageContainer->m_height >> skip ) > maxSize )
            {
                ++skip;
            }
        }
        bimg::ImageMip firstMip{};
        if( skip > 0 && !bimg::imageGetRawData( *imageContainer, 0, skip, imageContainer->m_data, imageContainer->m_size, firstMip ) )
        {
            skip = 0;
        }
        // The mip's own size (ImageMip reports block-aligned sizes).
        mWidth = static_cast<int>( std::max( imageContainer->m_width >> skip, 1u ) );
        mHeight = static_cast<int>( std::max( imageContainer->m_height >> skip, 1u ) );
        m_mips = static_cast<uint8_t>( imageContainer->m_numMips - skip );
        if( !IsGpuAlive() )
        {
            m_hasImage = true;
            bimg::imageFree( imageContainer );
            return true;
        }

        if( imageContainer->m_cubeMap )
        {
            YIKES( "You gotta implement cubemap textures" );
        }
        else if( 1 < imageContainer->m_depth )
        {
            YIKES( "You gotta implement 3d textures" );
        }
        else if( bgfx::isTextureValid( 0, false, imageContainer->m_numLayers, bgfx::TextureFormat::Enum( imageContainer->m_format ), m_flags ) )
        {
            // bgfx owns the image from here and frees it via ImageReleaseCb once uploaded. Skipped
            // mips come first in the data, so the upload is the tail from the first kept mip.
            const uint8_t* data = skip > 0 ? firstMip.m_data : static_cast<const uint8_t*>( imageContainer->m_data );
            const uint32_t size = imageContainer->m_size - static_cast<uint32_t>( data - static_cast<const uint8_t*>( imageContainer->m_data ) );
            const bgfx::Memory* mem = bgfx::makeRef( data, size, ImageReleaseCb, imageContainer );
            // The placeholder is only borrowed; an image loaded before (ReloadAsync) is replaced.
            ReleaseHandle();
            m_hasImage = true;
            TexHandle = bgfx::createTexture2D( static_cast<uint16_t>( mWidth ), static_cast<uint16_t>( mHeight ), 1 < m_mips, imageContainer->m_numLayers, bgfx::TextureFormat::Enum( imageContainer->m_format ), m_flags, mem );
            // Materials hash the handle into their batch keys (ME-399).
            MaterialRevision::MarkExternalChange();
            if( bgfx::isValid( TexHandle ) )
            {
                bgfx::setName( TexHandle, FilePath.GetLocalPath().data() );
            }
            return true;
        }

        bimg::imageFree( imageContainer );
        return true;
    }

    void Texture::Reload()
    {
        if( m_isExternal )
        {
            return;
        }
        if( m_isRenderTarget || RenderTextureSettings::IsRenderTexturePath( FilePath.GetLocalPathString() ) )
        {
            // Keep the image (and the handles materials bind) unless the settings changed.
            if( !LoadAsync() )
            {
                return;
            }
            m_hasPendingRenderSettings = false;
            if( !m_isRenderTarget || m_pendingRenderSettings != m_renderSettings || ( !bgfx::isValid( TexHandle ) && IsGpuAlive() ) )
            {
                m_isRenderTarget = true;
                m_renderSettings = m_pendingRenderSettings;
                CreateRenderTarget();
            }
            return;
        }
        if( bgfx::isValid( TexHandle ) )
        {
            ReleaseHandle();
            MaterialRevision::MarkExternalChange();
        }
        m_hasImage = false;
        Load();
        // A runtime image that can't be read any more is grey again.
        ShowPlaceholder();
    }


    bool Texture::CreateRenderTarget()
    {
        DestroyRenderTarget();
        ReleaseHandle();
        // Materials hash the handle into their batch keys (ME-399).
        MaterialRevision::MarkExternalChange();

        const RenderTextureSettings& settings = m_renderSettings;
        mWidth = settings.Width;
        mHeight = settings.Height;
        mChannels = 4;
        m_flags = BGFX_TEXTURE_RT;
        if( settings.Wrap == RenderTextureWrap::Clamp )
            m_flags |= BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
        else if( settings.Wrap == RenderTextureWrap::Mirror )
            m_flags |= BGFX_SAMPLER_U_MIRROR | BGFX_SAMPLER_V_MIRROR;
        ++m_renderRevision;
        if( !IsGpuAlive() )
        {
            // Cooks, tests and headless runs: the settings are enough.
            m_mips = 1;
            return true;
        }

        // Display-encoded 8-bit colour, like the camera's own output and like images (no sRGB
        // flag: shaders decode with toLinear). Mips are regenerated after each render, where the
        // format supports that.
        constexpr bgfx::TextureFormat::Enum kFormat = bgfx::TextureFormat::BGRA8;
        const bool mips = settings.Mips && ( bgfx::getCaps()->formats[kFormat] & BGFX_CAPS_FORMAT_TEXTURE_MIP_AUTOGEN ) != 0;
        const uint16_t width = static_cast<uint16_t>( settings.Width );
        const uint16_t height = static_cast<uint16_t>( settings.Height );
        if( !bgfx::isTextureValid( 0, false, 1, kFormat, m_flags ) )
        {
            CLog::Log( CLog::LogType::Error, "Render texture " + FilePath.GetLocalPathString() + ": the GPU can't render to BGRA8 textures" );
            return false;
        }
        // Opaque black until a camera renders into it (render targets start out undefined).
        bgfx::TextureInfo info;
        bgfx::calcTextureSize( info, width, height, 1, false, mips, 1, kFormat );
        const bgfx::Memory* black = bgfx::alloc( info.storageSize );
        std::memset( black->data, 0, black->size );
        for( uint32_t alpha = 3; alpha < black->size; alpha += 4 )
        {
            black->data[alpha] = 0xff;
        }
        TexHandle = bgfx::createTexture2D( width, height, mips, 1, kFormat, m_flags, black );
        MaterialRevision::MarkExternalChange();
        if( !bgfx::isValid( TexHandle ) )
        {
            CLog::Log( CLog::LogType::Error, "Render texture " + FilePath.GetLocalPathString() + ": couldn't create the texture" );
            return false;
        }
        m_mips = info.numMips;
        MarkRenderTextureHandle( TexHandle, true );
        bgfx::setName( TexHandle, FilePath.GetLocalPath().data() );
        // Mipped attachments regenerate their mips whenever a view finishes rendering into them.
        m_renderTarget = bgfx::createFrameBuffer( 1, &TexHandle, false );
        if( !bgfx::isValid( m_renderTarget ) )
        {
            CLog::Log( CLog::LogType::Error, "Render texture " + FilePath.GetLocalPathString() + ": couldn't create the render target" );
            return false;
        }
        bgfx::setName( m_renderTarget, FilePath.GetLocalPath().data() );
        return true;
    }


    bgfx::TextureHandle Texture::Sampleable( bgfx::TextureHandle InHandle )
    {
        return Sampleable( InHandle, GetDefaultTexture( DefaultTexture::Black ) );
    }


    bgfx::TextureHandle Texture::Sampleable( bgfx::TextureHandle InHandle, bgfx::TextureHandle InInstead )
    {
        if( !bgfx::isValid( InHandle ) )
        {
            return InHandle;
        }
        if( InHandle.idx == s_drawingTarget.idx )
        {
            return InInstead;
        }
        MarkSampled( InHandle );
        return InHandle;
    }


    void Texture::SetSampleFrame( uint32_t InFrame )
    {
        s_sampleFrame.store( InFrame, std::memory_order_relaxed );
    }


    uint32_t Texture::GetSampleFrame()
    {
        return s_sampleFrame.load( std::memory_order_relaxed );
    }


    void Texture::MarkSampled( bgfx::TextureHandle InHandle )
    {
        if( !bgfx::isValid( InHandle ) )
        {
            return;
        }
        const uint32_t frame = s_sampleFrame.load( std::memory_order_relaxed );
        if( !bgfx::isValid( s_drawingTarget ) )
        {
            s_lastSampled[InHandle.idx].store( frame, std::memory_order_relaxed );
            if( s_isRenderTexture[InHandle.idx].load( std::memory_order_relaxed ) == 0 )
            {
                return;
            }
            // ME-422: a render texture inside a draw a query may cover waits for the renderer's
            // decision; any other use shows it.
            CoveredDraw* covered = t_coveredDraw;
            if( covered )
            {
                for( uint32_t i = 0; i < covered->Count; ++i )
                {
                    if( covered->Handles[i] == InHandle.idx )
                    {
                        return;
                    }
                }
                if( covered->Count < kMaxCoveredTextures )
                {
                    covered->Handles[covered->Count++] = InHandle.idx;
                    return;
                }
            }
            s_lastUncovered[InHandle.idx].store( frame, std::memory_order_relaxed );
            return;
        }
        // Inside a render texture camera: an edge from its image to this texture.
        std::lock_guard<std::mutex> lock( s_edgeMutex );
        for( SampleEdge& edge : s_edges )
        {
            if( edge.Consumer == s_drawingTarget.idx && edge.Sampled == InHandle.idx )
            {
                edge.Frame = frame;
                return;
            }
        }
        // Forget edges nothing has refreshed for a long while (cameras gone, screens rebuilt).
        if( s_edges.size() >= 64 )
        {
            s_edges.erase( std::remove_if( s_edges.begin(), s_edges.end(), [frame]( const SampleEdge& InEdge ) { return frame - InEdge.Frame > 600u; } ), s_edges.end() );
        }
        s_edges.push_back( { s_drawingTarget.idx, InHandle.idx, frame } );
    }


    bool Texture::IsShown( bgfx::TextureHandle InHandle, uint32_t InWindow )
    {
        if( !bgfx::isValid( InHandle ) )
        {
            return false;
        }
        std::lock_guard<std::mutex> lock( s_edgeMutex );
        std::vector<uint16_t> visiting;
        return IsShownLocked( InHandle.idx, GetSampleFrame(), InWindow, visiting );
    }


    uint32_t Texture::FramesSinceSampled( bgfx::TextureHandle InHandle )
    {
        if( !bgfx::isValid( InHandle ) )
        {
            return std::numeric_limits<uint32_t>::max();
        }
        const uint32_t last = s_lastSampled[InHandle.idx].load( std::memory_order_relaxed );
        if( last == 0 )
        {
            return std::numeric_limits<uint32_t>::max();
        }
        return GetSampleFrame() - last;
    }


    void Texture::MarkRenderTextureHandle( bgfx::TextureHandle InHandle, bool InIsRenderTexture )
    {
        if( bgfx::isValid( InHandle ) )
        {
            s_isRenderTexture[InHandle.idx].store( InIsRenderTexture ? 1 : 0, std::memory_order_relaxed );
            s_lastUncovered[InHandle.idx].store( 0, std::memory_order_relaxed );
            RenderTextureOcclusion::Get().Forget( InHandle.idx );
        }
    }


    bool Texture::IsRenderTextureHandle( bgfx::TextureHandle InHandle )
    {
        return bgfx::isValid( InHandle ) && s_isRenderTexture[InHandle.idx].load( std::memory_order_relaxed ) != 0;
    }


    void Texture::BeginCoveredDraw( CoveredDraw& InOutDraw )
    {
        InOutDraw.Count = 0;
        t_coveredDraw = &InOutDraw;
    }


    void Texture::EndCoveredDraw()
    {
        t_coveredDraw = nullptr;
    }


    void Texture::MarkUncovered( const CoveredDraw& InDraw )
    {
        const uint32_t frame = s_sampleFrame.load( std::memory_order_relaxed );
        for( uint32_t i = 0; i < InDraw.Count && i < kMaxCoveredTextures; ++i )
        {
            s_lastUncovered[InDraw.Handles[i]].store( frame, std::memory_order_relaxed );
        }
    }


    void Texture::DestroyRenderTarget()
    {
        MarkRenderTextureHandle( TexHandle, false );
        if( bgfx::isValid( m_renderTarget ) && IsGpuAlive() )
        {
            bgfx::destroy( m_renderTarget );
        }
        m_renderTarget = BGFX_INVALID_HANDLE;
    }


    std::string Texture::ToString( TextureType type )
    {
        switch( type )
        {
        case TextureType::Diffuse:
            return "Diffuse";
        case TextureType::Normal:
            return "Normal";
        case TextureType::Specular:
            return "Specular";
        case TextureType::Height:
            return "Height";
        case TextureType::Opacity:
            return "Opacity";
        case TextureType::Emissive:
            return "Emissive";
        case TextureType::MetallicRoughness:
            return "MetallicRoughness";
        case TextureType::Occlusion:
            return "Occlusion";
        case TextureType::Metallic:
            return "Metallic";
        case TextureType::Roughness:
            return "Roughness";
        case TextureType::Count:
        default:
            CLog::GetInstance().Log( CLog::LogType::Error, "Couldn't find texture type: " + std::to_string( type ) );
            return "";
        }
    }
}

void TextureResourceMetadata::OnSerialize( json& outJson )
{
    outJson["Type"] = FromEnum( OutputType );
    outJson["MIPs"] = GenerateMIPs;
    outJson["Quality"] = OutputQualityFromEnum( OutputQuality );
    outJson["Format"] = OutputFormatFromEnum( OutputFormat );
}

void TextureResourceMetadata::OnDeserialize( const json& inJson )
{
    // Through the VFS: a pak-served .dds counts (read-only runs must not re-export).
    if( !Path( FilePath.FullPath + ".dds" ).Exists )
    {
        FlaggedForExport = true;
    }

    if( inJson.contains( "Type" ) )
    {
        OutputType = ToEnum( inJson["Type"] );
    }

    if( inJson.contains( "MIPs" ) )
    {
        GenerateMIPs = inJson["MIPs"];
    }

    if( inJson.contains( "Quality" ) )
    {
        OutputQuality = OutputQualityToEnum( inJson["Quality"] );
    }

    if( inJson.contains( "Format" ) )
    {
        OutputFormat = OutputFormatToEnum( inJson["Format"] );
    }
}

std::string TextureResourceMetadata::FromEnum( OutputTextureType inType )
{
    switch( inType )
    {
    case OutputTextureType::NormalMap:
        return "Normal Map";
    case OutputTextureType::Default:
    default:
        return "Default";
        break;
    }
}

TextureResourceMetadata::OutputTextureType TextureResourceMetadata::ToEnum( const std::string& inType )
{
    for( int n = 0; n < (int)OutputTextureType::Count; n++ )
    {
        if( FromEnum( (OutputTextureType)n ) == inType )
        {
            return (OutputTextureType)n;
        }
    }

    return OutputTextureType::Default;
}

std::string TextureResourceMetadata::ReadableOutputQualityFromEnum( OutputTextureQuality inType )
{
    switch( inType )
    {
    case OutputTextureQuality::Fastest:
        return "Fastest";
    case OutputTextureQuality::Highest:
        return "Highest";
    case OutputTextureQuality::Default:
    case OutputTextureQuality::Count:
    default:
        return "Default";
    }
}

std::string TextureResourceMetadata::OutputQualityFromEnum( OutputTextureQuality inType )
{
    switch( inType )
    {
    case OutputTextureQuality::Fastest:
        return "f";
    case OutputTextureQuality::Highest:
        return "h";
    case OutputTextureQuality::Default:
    case OutputTextureQuality::Count:
    default:
        return "d";
    }
}

TextureResourceMetadata::OutputTextureQuality TextureResourceMetadata::OutputQualityToEnum( const std::string& inType )
{
    for( int n = 0; n < (int)OutputTextureQuality::Count; n++ )
    {
        if( OutputQualityFromEnum( (OutputTextureQuality)n ) == inType )
        {
            return (OutputTextureQuality)n;
        }
    }

    return OutputTextureQuality::Default;
}

std::string TextureResourceMetadata::OutputFormatFromEnum( OutputTextureFormat inType )
{
    switch( inType )
    {
    case OutputTextureFormat::Auto:
        return "Auto";
    case OutputTextureFormat::BC1:
        return "BC1";
    //case OutputTextureFormat::BC2:
    //    return "BC2";
    case OutputTextureFormat::BC3:
        return "BC3";
    case OutputTextureFormat::BC4:
        return "BC4";
    case OutputTextureFormat::BC5:
        return "BC5";
    //case OutputTextureFormat::BC6H:
    //    return "BC6H";
    //case OutputTextureFormat::BC7:
    //    return "BC7";
    //case OutputTextureFormat::ETC1:
    //    return "ETC1";
    //case OutputTextureFormat::ETC2:
    //    return "ETC2";
    //case OutputTextureFormat::ETC2A:
    //    return "ETC2A";
    //case OutputTextureFormat::ETC2A1:
    //    return "ETC2A1";
    //case OutputTextureFormat::PTC12:
    //    return "PTC12";
    //case OutputTextureFormat::PTC14:
    //    return "PTC14";
    //case OutputTextureFormat::PTC12A:
    //    return "PTC12A";
    //case OutputTextureFormat::PTC14A:
    //    return "PTC14A";
    //case OutputTextureFormat::PTC22:
    //    return "PTC22";
    //case OutputTextureFormat::PTC24:
    //    return "PTC24";
    //case OutputTextureFormat::ATC:
    //    return "ATC";
    //case OutputTextureFormat::ATCE:
    //    return "ATCE";
    //case OutputTextureFormat::ATCI:
    //    return "ATCI";
    case OutputTextureFormat::Count:
    case OutputTextureFormat::None:
    default:
        return "None";
    }
}

TextureResourceMetadata::OutputTextureFormat TextureResourceMetadata::OutputFormatToEnum( const std::string& inType )
{
    for( int n = 0; n < (int)OutputTextureFormat::Count; n++ )
    {
        if( OutputFormatFromEnum( (OutputTextureFormat)n ) == inType )
        {
            return (OutputTextureFormat)n;
        }
    }

    return OutputTextureFormat::None;
}

namespace
{
    // PNG colour type 4, grey + alpha. bimg decodes it as RG (grey in red, alpha in green), so
    // texturec would export it red-green and opaque (ME-39): Export expands it to RGBA first.
    bool IsGreyAlphaPng( const std::vector<uint8_t>& InData )
    {
        static const uint8_t kSignature[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        return InData.size() > 25 && std::memcmp( InData.data(), kSignature, 8 ) == 0 && std::memcmp( InData.data() + 12, "IHDR", 4 ) == 0 && InData[25] == 4;
    }


    // A grey + alpha PNG as RGBA8: the grey in each colour channel.
    [[maybe_unused]] bool ExpandGreyAlpha( const std::vector<uint8_t>& InData, std::vector<uint8_t>& OutRgba, uint32_t& OutWidth, uint32_t& OutHeight )
    {
        if( InData.empty() )
        {
            return false;
        }
        bx::DefaultAllocator allocator;
        bimg::ImageContainer* image = bimg::imageParse( &allocator, InData.data(), static_cast<uint32_t>( InData.size() ) );
        if( !image )
        {
            return false;
        }
        OutWidth = image->m_width;
        OutHeight = image->m_height;
        const uint64_t pixels = uint64_t( image->m_width ) * image->m_height;
        OutRgba.resize( pixels * 4 );
        bool expanded = true;
        for( uint64_t i = 0; i < pixels && expanded; ++i )
        {
            uint8_t grey = 0;
            uint8_t alpha = 255;
            if( image->m_format == bimg::TextureFormat::RG8 )
            {
                grey = static_cast<const uint8_t*>( image->m_data )[i * 2];
                alpha = static_cast<const uint8_t*>( image->m_data )[i * 2 + 1];
            }
            else if( image->m_format == bimg::TextureFormat::RG16 )
            {
                grey = static_cast<uint8_t>( static_cast<const uint16_t*>( image->m_data )[i * 2] >> 8 );
                alpha = static_cast<uint8_t>( static_cast<const uint16_t*>( image->m_data )[i * 2 + 1] >> 8 );
            }
            else
            {
                expanded = false;
            }
            OutRgba[i * 4 + 0] = grey;
            OutRgba[i * 4 + 1] = grey;
            OutRgba[i * 4 + 2] = grey;
            OutRgba[i * 4 + 3] = alpha;
        }
        bimg::imageFree( image );
        return expanded;
    }


    // True if any pixel of the image isn't fully opaque. Images that can't be read count as
    // transparent, so they get a format that keeps alpha. An empty read (a file caught mid-rewrite
    // by the watcher) is unreadable too: bimg::imageParse dereferences the null data of an empty buffer.
    bool ImageHasTransparency( const std::string& InPath )
    {
        std::vector<uint8_t> data;
        if( !VFS::Get().ReadBytes( Path( InPath, true ), data ) || data.empty() )
        {
            return true;
        }
        bx::DefaultAllocator allocator;
        bimg::ImageContainer* image = bimg::imageParse( &allocator, data.data(), static_cast<uint32_t>( data.size() ) );
        if( !image )
        {
            return true;
        }
        const uint64_t pixels = uint64_t( image->m_width ) * image->m_height;
        const bool greyAlpha = IsGreyAlphaPng( data );
        bool transparent = true;
        switch( image->m_format )
        {
        case bimg::TextureFormat::RG8:
            // Grey + alpha PNGs come back as RG: green is the alpha.
            transparent = false;
            for( uint64_t i = 0; greyAlpha && i < pixels && !transparent; ++i )
            {
                transparent = static_cast<const uint8_t*>( image->m_data )[i * 2 + 1] != 255;
            }
            break;
        case bimg::TextureFormat::RG16:
            transparent = false;
            for( uint64_t i = 0; greyAlpha && i < pixels && !transparent; ++i )
            {
                transparent = static_cast<const uint16_t*>( image->m_data )[i * 2 + 1] != 0xFFFF;
            }
            break;
        case bimg::TextureFormat::R8:
        case bimg::TextureFormat::RGB8:
        case bimg::TextureFormat::R16:
            transparent = false;
            break;
        case bimg::TextureFormat::RGBA8:
        case bimg::TextureFormat::BGRA8:
        {
            const uint8_t* rgba = static_cast<const uint8_t*>( image->m_data );
            transparent = false;
            for( uint64_t i = 0; i < pixels && !transparent; ++i )
            {
                transparent = rgba[i * 4 + 3] != 255;
            }
            break;
        }
        case bimg::TextureFormat::RGBA16:
        {
            const uint16_t* rgba = static_cast<const uint16_t*>( image->m_data );
            transparent = false;
            for( uint64_t i = 0; i < pixels && !transparent; ++i )
            {
                transparent = rgba[i * 4 + 3] != 0xFFFF;
            }
            break;
        }
        default:
            break;
        }
        bimg::imageFree( image );
        return transparent;
    }
}


bool TextureResourceMetadata::LooksLikeNormalMap( const std::string& InFileName )
{
    std::string stem = std::filesystem::path( InFileName ).stem().string();
    std::transform( stem.begin(), stem.end(), stem.begin(), []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
    if( stem.find( "normal" ) != std::string::npos )
    {
        return true;
    }
    // Not a bare "_n": that also names letters and numbers (Decal_Letter_N.png).
    for( const char* suffix : { "_nrm", "_nor", "_ddn", "_nm" } )
    {
        const std::string ending( suffix );
        if( stem.size() > ending.size() && stem.compare( stem.size() - ending.size(), ending.size(), ending ) == 0 )
        {
            return true;
        }
    }
    return false;
}


std::string Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::Enum InFormat )
{
    switch( InFormat )
    {
    case bgfx::TextureFormat::BC1:
    case bgfx::TextureFormat::BC2:
    case bgfx::TextureFormat::BC3:
    case bgfx::TextureFormat::R8:
    case bgfx::TextureFormat::RG8:
    case bgfx::TextureFormat::RGB8:
    case bgfx::TextureFormat::RGBA8:
    case bgfx::TextureFormat::R16F:
    case bgfx::TextureFormat::RG16F:
    case bgfx::TextureFormat::RGBA16F:
    case bgfx::TextureFormat::R32F:
    case bgfx::TextureFormat::RG32F:
    case bgfx::TextureFormat::RGBA32F:
        return {};
    case bgfx::TextureFormat::BC4:
        return "R8";
    case bgfx::TextureFormat::BC5:
        return "RG8";
    case bgfx::TextureFormat::R16:
        return "R16F";
    case bgfx::TextureFormat::RG16:
        return "RG16F";
    case bgfx::TextureFormat::RGBA16:
    case bgfx::TextureFormat::BC6H:
        return "RGBA16F";
    default:
        return "RGBA8";
    }
}


bool Moonlight::WebTextures::ReadFormat( const std::string& InDdsPath, bgfx::TextureFormat::Enum& OutFormat )
{
    // Through the VFS like every runtime read (an absolute path names its file, Docs/VFS.md);
    // ParseFormat reads only the header.
    std::vector<uint8_t> bytes;
    return VFS::Get().ReadBytes( Path( InDdsPath, true ), bytes ) && ParseFormat( bytes.data(), bytes.size(), OutFormat );
}


bool Moonlight::WebTextures::ParseFormat( const void* InBytes, size_t InSize, bgfx::TextureFormat::Enum& OutFormat )
{
    if( !InBytes || InSize == 0 )
    {
        return false;
    }
    bimg::ImageContainer image;
    bx::Error error;
    if( !bimg::imageParse( image, InBytes, static_cast<uint32_t>( std::min<size_t>( InSize, 148 ) ), &error ) || !error.isOk() )
    {
        return false;
    }
    OutFormat = static_cast<bgfx::TextureFormat::Enum>( image.m_format );
    return true;
}


std::string Moonlight::WebTextures::FormatName( bgfx::TextureFormat::Enum InFormat )
{
    return bimg::getName( static_cast<bimg::TextureFormat::Enum>( InFormat ) );
}


#if USING( ME_TOOLS )
bool TextureResourceMetadata::MarkAsNormalMap( const Path& InPath )
{
    SharedPtr<MetaBase> meta = ResourceCache::GetInstance().LoadMetadata( InPath );
    TextureResourceMetadata* texture = dynamic_cast<TextureResourceMetadata*>( meta.get() );
    if( !texture || texture->OutputType == OutputTextureType::NormalMap )
    {
        return false;
    }
    const bool wasCookedAsNormal = texture->IsNormalMap();
    texture->OutputType = OutputTextureType::NormalMap;
    texture->Save();
    if( wasCookedAsNormal )
    {
        return true;    // its name already made it one: same cook
    }
    CLog::Log( CLog::LogType::Info, "Textures: " + InPath.GetLocalPathString() + " is in a normal map slot: marked as a normal map and recooked" );
    if( !ResourceCache::GetInstance().GetCached( InPath ) )
    {
        texture->Export();
    }
    // Loaded: the file watcher reimports it from the saved .meta (recook, then reload in place),
    // as it does for any edited import settings.
    return true;
}
#endif


TextureResourceMetadata::OutputTextureFormat TextureResourceMetadata::ChooseAutoFormat( bool InNormalMap, bool InHasAlpha, bool InHighDynamicRange )
{
    if( InHighDynamicRange )
    {
        return OutputTextureFormat::None;   // BC6H would be the format, but texturec can't encode it
    }
    if( InNormalMap )
    {
        return OutputTextureFormat::BC5;
    }
    return InHasAlpha ? OutputTextureFormat::BC3 : OutputTextureFormat::BC1;
}


bool TextureResourceMetadata::IsNormalMap() const
{
    return OutputType == OutputTextureType::NormalMap || LooksLikeNormalMap( FilePath.FullPath );
}


TextureResourceMetadata::OutputTextureFormat TextureResourceMetadata::ResolveOutputFormat() const
{
    if( OutputFormat != OutputTextureFormat::Auto )
    {
        return OutputFormat;
    }
    std::string extension = std::filesystem::path( FilePath.FullPath ).extension().string();
    std::transform( extension.begin(), extension.end(), extension.begin(), []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
    const bool highDynamicRange = extension == ".hdr" || extension == ".exr";
    const bool normalMap = IsNormalMap();
    // Normal maps and HDR images don't need the (full-image) transparency check.
    const bool hasAlpha = !normalMap && !highDynamicRange && ImageHasTransparency( FilePath.FullPath );
    return ChooseAutoFormat( normalMap, hasAlpha, highDynamicRange );
}


std::string TextureResourceMetadata::GetExtension2() const
{
    return std::string( "dds" );
}

#if USING( ME_EDITOR )

void TextureResourceMetadata::OnEditorInspect()
{
    MetaBase::OnEditorInspect();

    HavanaUtils::Label( "Import Settings" );
    if( ImGui::BeginCombo( "##ImportSettings", FromEnum( OutputType ).c_str() ) )
    {
        for( int n = 0; n < (int)OutputTextureType::Count; n++ )
        {
            if( ImGui::Selectable( FromEnum( (OutputTextureType)n ).c_str(), false ) )
            {
                OutputType = (OutputTextureType)n;

                //static_cast<RenderCore*>(GetEngine().GetWorld().lock()->GetCore(RenderCore::GetTypeId()))->UpdateMesh(this);

                break;
            }
        }
        ImGui::EndCombo();
    }


    HavanaUtils::Label( "Format" );
    if( ImGui::BeginCombo( "##FormatSetting", OutputFormatFromEnum( OutputFormat ).c_str() ) )
    {
        for( int n = 0; n < (int)OutputTextureFormat::Count; n++ )
        {
            if( ImGui::Selectable( OutputFormatFromEnum( (OutputTextureFormat)n ).c_str(), false ) )
            {
                OutputFormat = (OutputTextureFormat)n;

                break;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip( "Auto: BC5 for normal maps, BC3 for images with transparency, BC1 otherwise (HDR stays uncompressed).\nNone keeps every pixel exact, for pixel art, UI and data textures." );

    if( OutputFormat != OutputTextureFormat::None )
    {
        HavanaUtils::Label( "Quality" );
        if( ImGui::BeginCombo( "##QualitySetting", ReadableOutputQualityFromEnum( OutputQuality ).c_str() ) )
        {
            for( int n = 0; n < (int)OutputTextureQuality::Count; n++ )
            {
                if( ImGui::Selectable( ReadableOutputQualityFromEnum( (OutputTextureQuality)n ).c_str(), false ) )
                {
                    OutputQuality = (OutputTextureQuality)n;

                    break;
                }
            }
            ImGui::EndCombo();
        }
    }

    HavanaUtils::Label( "Generate MIPs" );
    ImGui::Checkbox( "##GenerateMIPs", &GenerateMIPs );

    // Pixel art (LOOK-S3): exact texels, no blurred mips. Sprites add Point Filter for the sampling.
    HavanaUtils::Label( "Presets" );
    if( ImGui::Button( "Pixel Art" ) )
    {
        OutputFormat = OutputTextureFormat::None;
        GenerateMIPs = false;
    }
    ImGui::SetItemTooltip( "No compression and no mips, so every texel stays exact (turn on Point Filter on its sprites)" );
    ImGui::SameLine();
    if( ImGui::Button( "Make Sprite Sheet" ) )
    {
        // <image>.spritesheet next to the image, cut into its opaque islands (re-slice it in its inspector).
        const std::string local = FilePath.GetLocalPathString();
        const std::string sheetPath = local.substr( 0, local.find_last_of( '.' ) ) + "." + Moonlight::SpriteSheet::kExtension;
        Moonlight::SpriteSheet sheet{ Path( sheetPath ) };
        sheet.Texture = local;
        sheet.Slicing.Mode = Moonlight::SpriteSliceMode::Auto;
        sheet.Slice();
        File file{ Path( sheetPath ) };
        file.Write( sheet.Write() );
        CLog::Log( CLog::LogType::Info, "Sprite sheet: " + sheetPath + " (" + std::to_string( sheet.Sprites.size() ) + " sprite(s))" );
    }
    ImGui::SetItemTooltip( "Create a .spritesheet beside the image, sliced into its opaque islands" );
}

#endif

#if USING( ME_TOOLS )

void TextureResourceMetadata::Export()
{
    ExportTo( FilePath.FullPath + ".dds", std::string() );
}


bool TextureResourceMetadata::ExportTo( const std::string& InOutputPath, const std::string& InTexturecFormat )
{
    bool exported = true;
    if( !InTexturecFormat.empty() )
    {
        // A format override writes a side copy: a failed run must not leave an old one looking
        // fresh (Win64 and macOS don't report texturec's exit status).
        std::error_code error;
        std::filesystem::remove( InOutputPath, error );
    }
    std::string exportType = " --as dds";
    if( GenerateMIPs )
    {
        exportType += " -m";
    }
    const OutputTextureFormat format = ResolveOutputFormat();
    // -n renormalizes normal maps (each mip too) and keeps x, y in the two channels BC5 stores.
    if( OutputType == OutputTextureType::NormalMap || ( OutputFormat == OutputTextureFormat::Auto && format == OutputTextureFormat::BC5 ) )
    {
        exportType += " -n";
    }
    if( !InTexturecFormat.empty() )
    {
        exportType += " -t " + InTexturecFormat;
    }
    else if( format != OutputTextureFormat::None )
    {
        exportType += " -t " + OutputFormatFromEnum( format );
        exportType += " -q " + OutputQualityFromEnum( OutputQuality );
    }
    /*
        rule texturec_bc1
            command = texturec -f $in -o $out -t bc1 -m
        rule texturec_bc2
            command = texturec -f $in -o $out -t bc2 -m
        rule texturec_bc3
            command = texturec -f $in -o $out -t bc3 -m
        rule texturec_bc4
            command = texturec -f $in -o $out -t bc4 -m
        rule texturec_bc5
            command = texturec -f $in -o $out -t bc5 -m
        rule texturec_bc7
            command = texturec -f $in -o $out -t bc7 -m
        rule texturec_etc1
            command = texturec -f $in -o $out -t etc1 -m
        rule texturec_etc2
            command = texturec -f $in -o $out -t etc2 -m
        rule texturec_diffuse
            command = texturec -f $in -o $out -t bc2 -m
        rule texturec_normal
            command = texturec -f $in -o $out -t bc5 -m -n
        rule texturec_height
            command = texturec -f $in -o $out -t r8
        rule texturec_equirect
            command = texturec -f $in -o $out --max 512 -t rgba16f --equirect
    */

    // texturec reads grey + alpha PNGs as red-green (ME-39): hand it an RGBA copy instead.
    std::string source = FilePath.FullPath;
    std::filesystem::path expandedSource;
    {
        std::vector<uint8_t> data;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> rgba;
        if( VFS::Get().ReadBytes( Path( FilePath.FullPath, true ), data ) && IsGreyAlphaPng( data ) && ExpandGreyAlpha( data, rgba, width, height ) )
        {
            std::error_code error;
            expandedSource = std::filesystem::temp_directory_path( error ) / ( "MitchEngine_" + std::to_string( std::hash<std::string>()( FilePath.FullPath ) ) + "_rgba.png" );
            bx::FileWriter writer;
            bx::Error writeError;
            if( !error && bx::open( &writer, expandedSource.string().c_str(), false, &writeError ) )
            {
                bimg::imageWritePng( &writer, width, height, width * 4, rgba.data(), bimg::TextureFormat::RGBA8, false, &writeError );
                bx::close( &writer );
                if( writeError.isOk() )
                {
                    source = expandedSource.string();
                }
            }
        }
    }

#if USING( ME_PLATFORM_WIN64 )
    Path texturecPath = Path( "Engine/Tools/Win64/texturec.exe" );
    if( !texturecPath.Exists )
    {
        texturecPath = Path( "texturec.exe" );
    }

    std::string progArgs = "-f \"";
    progArgs += source;
    progArgs += "\" -o \"" + InOutputPath + "\"" + exportType;
    // ./shaderc -f ../../../Assets/Shaders/vs_cubes.shader -o ../../../Assets/Shaders/dummy.bin --varyingdef ./varying.def.sc --platform windows -p vs_5_0 --type vertex
    CLog::GetInstance().Log( CLog::LogType::Info, progArgs );
    PlatformUtils::SystemCall( texturecPath, progArgs );
#elif USING( ME_PLATFORM_MACOS )

    Path texturecPath = Path( "Engine/Tools/macOS/texturec" );

    std::string progArgs = "-f \"";
    progArgs += source;
    progArgs += "\" -o \"" + InOutputPath + "\"" + exportType;
    CLog::GetInstance().Log( CLog::LogType::Info, progArgs );
    PlatformUtils::SystemCall( texturecPath, progArgs );

#elif USING( ME_PLATFORM_LINUX )

    const std::filesystem::path launcher = FindTextureCompilerLauncher();
    if( launcher.empty() )
    {
        YIKES( "Could not locate Engine/Tools/RunTextureCompiler.sh for texture export." );
        exported = false;
    }
    else
    {
        const std::string command = ShellQuote( launcher.string() )
            + " -f " + ShellQuote( source )
            + " -o " + ShellQuote( InOutputPath ) + exportType;
        std::string output;
        if( PlatformUtils::RunCommand( command, output ) != 0 )
        {
            YIKES( "Texture export failed for " + FilePath.FullPath + ": " + output );
            exported = false;
        }
    }

#endif
    if( !expandedSource.empty() )
    {
        std::error_code error;
        std::filesystem::remove( expandedSource, error );
    }
    return exported && std::filesystem::exists( InOutputPath );
}

#endif


const Reflection::TypeInfo* RenderTextureMetadata::GetEditableType()
{
    return &Moonlight::RenderTextureSettings::StaticType();
}


void* RenderTextureMetadata::GetEditableData()
{
    if( !m_loaded )
    {
        File file{ FilePath };
        m_settings.Parse( file.Read() );
        m_loaded = true;
    }
    return &m_settings;
}


void RenderTextureMetadata::SaveEditableData()
{
    if( m_loaded )
    {
        m_settings.Clamp();
        File file{ FilePath };
        file.Write( m_settings.Write() );
    }
}

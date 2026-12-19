#pragma once
#include <string>
#include "Dementia.h"
#include "Resource/Resource.h"
#include "bx/allocator.h"
#include "bx/readerwriter.h"
#include "bx/file.h"
#include "bgfx/bgfx.h"
#include <JSON.h>
#include <Resource/MetaRegistry.h>
#include "Graphics/RenderTextureSettings.h"
#include "Graphics/RuntimeImage.h"

namespace bimg {
    struct ImageContainer;
}

namespace Moonlight
{
    enum TextureType
    {
        Diffuse = 0,        // base colour (sRGB)
        Normal,
        Specular,
        Height,
        Opacity,
        Emissive,           // sRGB
        MetallicRoughness,  // glTF: G roughness, B metallic
        Occlusion,          // R
        Metallic,           // R, separate FBX/PBR maps
        Roughness,          // R
        Count
    };

    enum WrapMode
    {
        Clamp,
        Decal,
        Wrap,
        Mirror
    };

    // How Texture::LoadRuntimeImage turns an image file into a texture.
    struct RuntimeImageOptions
    {
        // The texture's longest side, in texels. A bigger image is scaled down to it, keeping its
        // shape; a smaller one is never enlarged. 0 keeps the image's own size. Never more than
        // RuntimeImage::kMaxTextureSide either way.
        uint32_t MaxSize = RuntimeImage::kDefaultMaxSize;
        // Build the full mip chain (in linear light, like a cooked texture's).
        bool Mips = true;
        WrapMode Wrap = WrapMode::Wrap;
        // Multiply colour by alpha as the image is decoded, for a renderer that blends
        // premultiplied (the game UI). Materials want it off.
        bool Premultiply = false;
    };

    class Texture
        : public Resource
    {
    public:
        TextureType Type = TextureType::Diffuse;

        int mWidth = 1920;
        int mHeight = 1080;
        int mChannels;
        Texture() = delete;
        Texture( const Path& InFilePath, WrapMode mode = WrapMode::Wrap );
        ~Texture();

        virtual bool Load() override;
        virtual void Reload() override;
        // Async: the compiled DDS is read and parsed on a loader thread, then uploaded here.
        // A render texture (.rendertexture) reads its settings there and creates its target here.
        bool SupportsAsyncLoad() const override;
        bool LoadAsync() override;
        bool FinishAsyncLoad() override;
        // Runtime images can load again in the background on the same object (ReloadAsync).
        bool SupportsAsyncReload() const override;
        std::size_t GetPendingUploadBytes() const override;

        // Runtime images (ME-423): a .png / .jpg shown without a cooked .dds, in every build. For
        // images that arrive while the game runs (downloads, the player's own files) or that are
        // never cooked; assets a project ships load through ResourceCache::Get as before.
        //
        // Returns at once (main thread, like every cache request). The file is read, decoded,
        // scaled to InOptions.MaxSize and given its mips on a loader thread; the upload happens on
        // the main thread a few frames later (ResourceCache::PumpAsyncLoads). Until then TexHandle
        // is the renderer's 1x1 grey, so a material can take the texture straight away
        // (IsPlaceholder() tells the two apart; the grey is a colour, so this suits colour slots).
        // Nothing is cooked and no .meta or .dds is written next to the image, in tools builds
        // either.
        //
        // The same image with the same options is one cached texture, also while it's still
        // loading. Different options (another MaxSize, Mips or Wrap) are a separate texture with
        // its own decode. InImage may be a project path ("Assets/...", "user://...") or an
        // absolute one.
        //
        // A file that is missing, cut short or not a png or jpg logs an error and leaves
        // HasLoadFailed() set and the grey in place. Asking again tries again, on the same
        // Texture object, so a material that holds it shows the image once it loads. To pick up a
        // file that changed after it loaded, call ResourceCache::ReloadAsync on the texture: it
        // keeps showing the old image until the new one is uploaded (IsLoading() is true
        // meanwhile), and keeps it, with HasLoadFailed() set, if the new file can't be decoded.
        // Null only for an empty path.
        static SharedPtr<Texture> LoadRuntimeImage( const Path& InImage, const RuntimeImageOptions& InOptions = {} );
        // The path a runtime image is cached under: the image's full path plus "#image-<MaxSize>",
        // then "-clamp" / "-decal" / "-mirror" and "-nomips" for the options that differ from the
        // defaults, in that order. A project image's local spelling of it reads
        // "Assets/Art/Cover.jpg#image-512-clamp". Loading that path as a Texture (a material's
        // JSON may name it) is the same request and the same cached texture, as long as it is
        // spelled exactly this way: another word order, or a size of 0 where this writes 4096,
        // loads the same pixels as a second texture. A file outside the project gets a
        // "-h<8 hex digits>" tag at the end; without it such a path means the project file with
        // the same "Assets/..." tail, so let this function write those.
        static std::string MakeRuntimeImagePath( const Path& InImage, const RuntimeImageOptions& InOptions = {} );
        // Splits a runtime image path into the image it names and its options. False for any
        // other path. OutOutsideProject: the path carries the tag MakeRuntimeImagePath gives a file
        // whose project-local spelling would name something else.
        static bool ParseRuntimeImagePath( const std::string& InPath, std::string& OutImage, RuntimeImageOptions& OutOptions, bool* OutOutsideProject = nullptr );
        bool IsRuntimeImage() const { return m_isRuntimeImage; }
        // True while a runtime image has no pixels of its own (TexHandle is the shared grey):
        // before its first upload, after a first load that failed, and after a Reload() that did.
        bool IsPlaceholder() const { return m_isRuntimeImage && !m_hasImage; }
        // The image file a runtime image reads: its project-local path ("Assets/...") when that
        // names the file, its full path otherwise (user://, other folders, files outside the
        // project, and a path with a second "Assets" in it, whose local spelling starts there).
        const std::string& GetRuntimeImageSource() const { return m_runtimeImageSource; }
        const RuntimeImageOptions& GetRuntimeImageOptions() const { return m_runtimeImageOptions; }

        // Render textures: a camera renders into the target (its final, tonemapped image), materials
        // sample TexHandle. They hold display-encoded LDR colour, like an image file, so shaders decode
        // them the same way. The texture owns both handles; a reload with new settings replaces them,
        // so read them when binding, never keep them.
        bool IsRenderTarget() const { return m_isRenderTarget; }
        bgfx::FrameBufferHandle GetRenderTarget() const { return m_renderTarget; }
        const RenderTextureSettings& GetRenderTextureSettings() const { return m_renderSettings; }
        // Changes whenever the target is (re)created.
        uint32_t GetRenderTargetRevision() const { return m_renderRevision; }
        // A camera finished rendering into the target this frame (renderer frame index). The count
        // carries on across reloads.
        void MarkRendered( uint64_t InFrame ) { ++m_renderCount; m_lastRenderedFrame = InFrame; }
        uint32_t GetRenderCount() const { return m_renderCount; }
        uint64_t GetLastRenderedFrame() const { return m_lastRenderedFrame; }

        // The render texture a camera is drawing into right now (the renderer sets it around that
        // camera's views). A camera never samples its own image: binders pass their handles through
        // Sampleable, which swaps that texture for InInstead (black by default).
        static void SetDrawingTarget( bgfx::TextureHandle InHandle ) { s_drawingTarget = InHandle; }
        static bgfx::TextureHandle GetDrawingTarget() { return s_drawingTarget; }
        static bgfx::TextureHandle Sampleable( bgfx::TextureHandle InHandle );
        static bgfx::TextureHandle Sampleable( bgfx::TextureHandle InHandle, bgfx::TextureHandle InInstead );

        // Who still shows a render texture (ME-406). Sampleable stamps every handle it lets through
        // with the renderer's frame index, so a render texture camera can tell whether anything drew
        // its image lately and skip frames when nothing did. Consumers that bind a texture without a
        // material (the RmlUi viewport, the Camera inspector preview) call MarkSampled themselves.
        // The renderer sets the frame index as it starts each frame (main thread); marking is safe
        // from any thread.
        static void SetSampleFrame( uint32_t InFrame );
        static uint32_t GetSampleFrame();
        static void MarkSampled( bgfx::TextureHandle InHandle );
        // A mark made while a render texture camera draws (SetDrawingTarget set) is not a use on its
        // own: it records that this camera's image shows InHandle, which counts only while that image
        // is shown itself. So two feeds filming each other's screens don't keep each other rendering.
        // Frames since InHandle was last marked outside any render texture camera (0: the latest
        // frame); UINT32_MAX when it never was.
        static uint32_t FramesSinceSampled( bgfx::TextureHandle InHandle );
        // Whether something on screen showed InHandle within the last InWindow frames: directly, or
        // through a render texture camera's image that is itself shown (cycles count for nothing).
        // ME-422: a direct use counts only when something that drew it was not proven hidden by an
        // occlusion query (RenderTextureOcclusion): a draw covered by a query whose answer was "no
        // samples" doesn't show the texture; a use outside any covered draw always does.
        static bool IsShown( bgfx::TextureHandle InHandle, uint32_t InWindow );

        // ME-422: which handles are render textures (their targets set it), so a draw's binders can
        // report the render textures it shows.
        static void MarkRenderTextureHandle( bgfx::TextureHandle InHandle, bool InIsRenderTexture );
        static bool IsRenderTextureHandle( bgfx::TextureHandle InHandle );
        // The render textures one draw binds. While a CoveredDraw is open on this thread, marks of
        // render textures outside render texture cameras are collected into it instead of counting
        // as uses on their own: the renderer wraps the draw in an occlusion query for them, or calls
        // MarkUncovered when it can't. Marks that don't fit (more than kMaxCoveredTextures) count
        // as uncovered at once.
        static constexpr uint32_t kMaxCoveredTextures = 4;
        struct CoveredDraw
        {
            uint16_t Handles[kMaxCoveredTextures] = {};
            uint32_t Count = 0;
        };
        static void BeginCoveredDraw( CoveredDraw& InOutDraw );
        static void EndCoveredDraw();
        static void MarkUncovered( const CoveredDraw& InDraw );

        // A texture from an image built in memory, uploaded now (main thread). Takes ownership of
        // InImage; InName only labels it (nothing is read from or cached under it).
        static SharedPtr<Texture> CreateFromImage( const std::string& InName, bimg::ImageContainer* InImage, WrapMode InMode = WrapMode::Wrap );

        // A texture over a handle something else made and owns (a UI target, a video decoder's
        // frame): materials take it like any texture, and it never destroys the handle. The owner
        // swaps the handle with SetExternalHandle when it remakes it, and outlives every use, or
        // swaps in an invalid handle first. InName only labels it. Main thread.
        static SharedPtr<Texture> CreateExternal( const std::string& InName, bgfx::TextureHandle InHandle, uint16_t InWidth, uint16_t InHeight );
        void SetExternalHandle( bgfx::TextureHandle InHandle, uint16_t InWidth, uint16_t InHeight );
        bool IsExternal() const { return m_isExternal; }

        // Longest side a loaded texture may upload at (0 = no cap; a hardware profile sets it).
        // Bigger mipped textures upload from the first mip that fits and report that size;
        // textures already loaded keep theirs until reloaded. Main thread.
        static void SetMaxUploadSize( uint32_t InTexels ) { s_maxUploadSize = InTexels; }
        static uint32_t GetMaxUploadSize() { return s_maxUploadSize; }

        template<typename T> static constexpr T NumMipmapLevels( T width, T height )
        {
            T levels = 1;
            while( ( width | height ) >> levels ) {
                ++levels;
            }
            return levels;
        }

        bx::FileReaderI* s_fileReader = nullptr;
        bx::FileWriterI* s_fileWriter = nullptr/* = BX_NEW(s_allocator, Moonlight::FileWriter)*/;
        bx::AllocatorI* getDefaultAllocator();

        // Textures should not be copied around in memory
        ME_NONCOPYABLE( Texture );

        bgfx::TextureHandle TexHandle;
        static std::string ToString( TextureType type );
        uint64_t m_flags = 0;
        uint8_t m_mips = 0;

    private:
        // Render textures: (re)creates the target for m_renderSettings (main thread).
        bool CreateRenderTarget();
        void DestroyRenderTarget();
        // Runtime images: the loader thread's half (read, decode, scale, mips).
        bool LoadRuntimeImagePixels();
        // Destroys TexHandle if this texture owns it, and leaves it invalid (main thread).
        void ReleaseHandle();
        // Runtime images without pixels yet show the renderer's grey (main thread).
        void ShowPlaceholder();

        static inline uint32_t s_maxUploadSize = 0;
        static inline bgfx::TextureHandle s_drawingTarget = BGFX_INVALID_HANDLE;
        WrapMode m_wrapMode = WrapMode::Wrap;
        // Parsed by LoadAsync, uploaded (and handed to bgfx) by FinishAsyncLoad.
        bimg::ImageContainer* m_pendingImage = nullptr;
        // False while TexHandle is a texture this one only borrows (a runtime image's placeholder).
        bool m_ownsHandle = true;
        // CreateExternal: TexHandle is borrowed for good; Load and Reload leave it alone.
        bool m_isExternal = false;

        // Set once by the constructor from the path; the loader thread only reads them.
        bool m_isRuntimeImage = false;
        // Main thread: an image of this texture's own has been uploaded (or would have been, with
        // no GPU).
        bool m_hasImage = false;
        std::string m_runtimeImageSource;
        RuntimeImageOptions m_runtimeImageOptions;

        bool m_isRenderTarget = false;
        // Parsed by LoadAsync (loader thread) for FinishAsyncLoad.
        bool m_hasPendingRenderSettings = false;
        RenderTextureSettings m_pendingRenderSettings;
        RenderTextureSettings m_renderSettings;
        bgfx::FrameBufferHandle m_renderTarget = BGFX_INVALID_HANDLE;
        uint32_t m_renderRevision = 0;
        uint32_t m_renderCount = 0;
        uint64_t m_lastRenderedFrame = 0;
    };
}

namespace Moonlight::WebTextures
{
    // WEB-26: what bgfx's WebGL2 backend uploads as is. BC1-BC3 (S3TC), 8-bit R / RG / RGB / RGBA
    // and 16/32-bit float formats are native; it decodes BC4 and BC5 on the CPU, swizzles BGRA8 on the
    // CPU, emulates 16-bit unorm and rejects BC6H and BC7. Empty when InFormat is native, else the
    // texturec format a web cook re-encodes the image into: R8 for BC4, RG8 for BC5 (normal maps keep
    // x, y in two channels), half floats for 16-bit unorm and BC6H, RGBA8 for the rest.
    std::string FallbackFormat( bgfx::TextureFormat::Enum InFormat );

    // The format of a cooked .dds (a path or an absolute file, read through the VFS). False when it
    // can't be read or parsed.
    bool ReadFormat( const std::string& InDdsPath, bgfx::TextureFormat::Enum& OutFormat );
    // The same from an image's bytes (the header is enough).
    bool ParseFormat( const void* InBytes, size_t InSize, bgfx::TextureFormat::Enum& OutFormat );

    // bimg's name for a format ("BC5", "RGBA8").
    std::string FormatName( bgfx::TextureFormat::Enum InFormat );
}

struct TextureResourceMetadata
    : public MetaBase
{
    enum class OutputTextureType : uint8_t
    {
        Default = 0,
        NormalMap,
        Count
    };

    enum class OutputTextureQuality : uint8_t
    {
        Default = 0,
        Highest,
        Fastest,

        Count
    };

    enum class OutputTextureFormat : uint8_t
    {
        // Picked per texture when it's cooked (ChooseAutoFormat): BC5 for normal maps, BC3 when
        // the image has transparency, BC1 otherwise; HDR images stay uncompressed.
        Auto,
        None,
        BC1,          //!< DXT1: RGB, 4 bits per pixel
        //BC2,          //!< DXT3
        BC3,          //!< DXT5: RGBA, 8 bits per pixel
        BC4,          //!< LATC1/ATI1: one channel (masks, heights)
        BC5,          //!< LATC2/ATI2: two channels (normal maps; shaders rebuild z)
        //BC6H,         //!< BC6H (bimg's texturec can't encode BC6H or BC7)
        //BC7,          //!< BC7
        //ETC1,         //!< ETC1 RGB8
        //ETC2,         //!< ETC2 RGB8
        //ETC2A,        //!< ETC2 RGBA8
        //ETC2A1,       //!< ETC2 RGB8A1
        //PTC12,        //!< PVRTC1 RGB 2BPP
        //PTC14,        //!< PVRTC1 RGB 4BPP
        //PTC12A,       //!< PVRTC1 RGBA 2BPP
        //PTC14A,       //!< PVRTC1 RGBA 4BPP
        //PTC22,        //!< PVRTC2 RGBA 2BPP
        //PTC24,        //!< PVRTC2 RGBA 4BPP
        //ATC,          //!< ATC RGB 4BPP
        //ATCE,         //!< ATCE RGBA 8 BPP explicit alpha
        //ATCI,         //!< ATCI RGBA 8 BPP interpolated alpha

        Count
    };

    TextureResourceMetadata( const Path& filePath )
        : MetaBase( filePath )
    {
        // New images take the project look's import defaults (LookPresets); saved metas override.
        if( s_defaultUncompressed )
        {
            OutputFormat = OutputTextureFormat::None;
        }
        GenerateMIPs = s_defaultMips;
    }

    // Import defaults for images without a .meta yet (the project look sets them: pixel art).
    static inline bool s_defaultUncompressed = false;
    static inline bool s_defaultMips = true;

    virtual std::string GetExtension2() const override;

    void OnSerialize( json& inJson ) override;
    void OnDeserialize( const json& inJson ) override;

    bool GenerateMIPs = true;
    OutputTextureType OutputType = OutputTextureType::Default;
    // I haven't seen much difference in final images with changing this setting, it just takes longer?
    // Might not apply to the formats I'm using based off the source code
    OutputTextureQuality OutputQuality = OutputTextureQuality::Default;
    OutputTextureFormat OutputFormat = OutputTextureFormat::Auto;

    // The format a cook writes: OutputFormat, with Auto resolved for this image.
    OutputTextureFormat ResolveOutputFormat() const;
    // Type NormalMap, or a file named like a normal map (Brick_N.png, rock_normal.png, wall_nrm.tga).
    bool IsNormalMap() const;
    static bool LooksLikeNormalMap( const std::string& InFileName );
    static OutputTextureFormat ChooseAutoFormat( bool InNormalMap, bool InHasAlpha, bool InHighDynamicRange );
#if USING( ME_TOOLS )
    // ME-239: a texture put in a normal-map slot is a normal map, whatever its name: sets its meta
    // Type to NormalMap, recooks it (BC5) and reloads it if loaded. False when it already was one
    // (or isn't a texture with import settings, like a render texture).
    static bool MarkAsNormalMap( const Path& InPath );
#endif

#if USING( ME_EDITOR )
    virtual void OnEditorInspect() final;
#endif

#if USING( ME_TOOLS )
    void Export() override;
    // Cooks the image into InOutputPath (a .dds), as texturec format InTexturecFormat ("R8",
    // "RGBA8"...; empty: the import settings' format, as Export does). Mips and normal-map
    // renormalization follow the import settings. False when texturec failed.
    bool ExportTo( const std::string& InOutputPath, const std::string& InTexturecFormat );
    // texturec runs off the main thread on hot reload.
    bool ExportsInBackground() const override
    {
        return true;
    }
#endif

private:
    std::string FromEnum( OutputTextureType inType );
    OutputTextureType ToEnum( const std::string& inType );

    std::string ReadableOutputQualityFromEnum( OutputTextureQuality inType );
    std::string OutputQualityFromEnum( OutputTextureQuality inType );
    OutputTextureQuality OutputQualityToEnum( const std::string& inType );

    std::string OutputFormatFromEnum( OutputTextureFormat inType );
    OutputTextureFormat OutputFormatToEnum( const std::string& inType );
};

struct TextureResourceMetadataJpg
    : public TextureResourceMetadata
{
    TextureResourceMetadataJpg( const Path& filePath ) : TextureResourceMetadata( filePath ) {}
};


struct TextureResourceMetadataTga
    : public TextureResourceMetadata
{
    TextureResourceMetadataTga( const Path& filePath ) : TextureResourceMetadata( filePath ) {}
};


// A .rendertexture is its own runtime form: nothing is imported or cooked, the meta only carries the
// asset's GUID. The asset browser edits the file's settings, and saving them hot reloads the texture.
struct RenderTextureMetadata
    : public MetaBase
{
    explicit RenderTextureMetadata( const Path& InPath )
        : MetaBase( InPath )
    {
    }

    std::string GetExtension2() const override
    {
        return Moonlight::RenderTextureSettings::kExtension;
    }
    void OnSerialize( json& OutJson ) override
    {
    }
    void OnDeserialize( const json& InJson ) override
    {
    }

    const Reflection::TypeInfo* GetEditableType() override;
    void* GetEditableData() override;
    void SaveEditableData() override;

private:
    Moonlight::RenderTextureSettings m_settings;
    bool m_loaded = false;
};


ME_REGISTER_METADATA( "png", TextureResourceMetadata );
ME_REGISTER_METADATA( "jpg", TextureResourceMetadataJpg );
ME_REGISTER_METADATA( "tga", TextureResourceMetadataTga );
ME_REGISTER_METADATA( "rendertexture", RenderTextureMetadata );

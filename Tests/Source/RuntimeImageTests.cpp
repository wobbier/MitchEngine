#include <doctest/doctest.h>
#include "Jobs/ThreadMode.h"

#include "Graphics/RuntimeImage.h"
#include "Graphics/Texture.h"
#include "Resource/ResourceCache.h"
#include "Graphics/DefaultTextures.h"
#include "Utils/BGFXUtils.h"
#include "VFS/VFS.h"
#include "Path.h"
#include <bgfx/bgfx.h>
#include <bimg/bimg.h>
#include <bimg/decode.h>
#include <bx/file.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Runtime images (ME-423): a raw .png / .jpg decoded straight into a texture, in every build.
// The images these tests read are committed in Tests/Assets/RuntimeImages, next to the scripts
// that made them (Generate.sh and Generate.py: python-written pngs with exact texels, ImageMagick
// jpgs; a run reproduces the committed bytes). The four
// colours of every "quadrant" image, top left / top right / bottom left / bottom right:
// (200,30,40) (20,180,60) (30,60,220) (240,220,10).
namespace RuntimeImageTest
{
    namespace RI = Moonlight::RuntimeImage;
    using Moonlight::RuntimeImageOptions;
    using Moonlight::Texture;

    constexpr const char* kScratch = ".tmp/Tests/RuntimeImages";

    struct Texel
    {
        int R = 0;
        int G = 0;
        int B = 0;
        int A = 255;
    };

    const Texel kQuad[4] = { { 200, 30, 40, 255 }, { 20, 180, 60, 255 }, { 30, 60, 220, 255 }, { 240, 220, 10, 255 } };

    struct ImageFree
    {
        void operator()( bimg::ImageContainer* InImage ) const
        {
            if( InImage )
            {
                bimg::imageFree( InImage );
            }
        }
    };
    using ImagePtr = std::unique_ptr<bimg::ImageContainer, ImageFree>;


    // The committed test images: an absolute folder, in a game checkout and an engine one alike.
    std::string ImageDir()
    {
        return ( std::filesystem::path( VFS::Get().GetEngineRoot() ) / "Tests" / "Assets" / "RuntimeImages" ).lexically_normal().generic_string();
    }


    std::string ImagePath( const std::string& InName )
    {
        return ImageDir() + "/" + InName;
    }


    std::vector<uint8_t> ReadFile( const std::string& InPath )
    {
        std::ifstream file( InPath, std::ios::binary );
        return std::vector<uint8_t>( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
    }


    std::vector<uint8_t> ReadImage( const std::string& InName )
    {
        return ReadFile( ImagePath( InName ) );
    }


    void WriteFile( const std::string& InPath, const std::vector<uint8_t>& InBytes )
    {
        const std::filesystem::path path( InPath );
        if( path.has_parent_path() )
        {
            std::filesystem::create_directories( path.parent_path() );
        }
        std::ofstream file( path, std::ios::binary | std::ios::trunc );
        file.write( reinterpret_cast<const char*>( InBytes.data() ), static_cast<std::streamsize>( InBytes.size() ) );
    }


    // Every file under a folder.
    std::set<std::string> ListFiles( const std::string& InFolder )
    {
        std::set<std::string> files;
        std::error_code error;
        for( std::filesystem::recursive_directory_iterator it( InFolder, error ), end; !error && it != end; it.increment( error ) )
        {
            if( it->is_regular_file( error ) )
            {
                files.insert( it->path().generic_string() );
            }
        }
        return files;
    }


    // Neither a cooked twin nor import settings sit next to the image.
    bool NothingCookedNextTo( const std::string& InImage )
    {
        return !std::filesystem::exists( InImage + ".dds" ) && !std::filesystem::exists( InImage + ".meta" );
    }


    ImagePtr Decode( const std::vector<uint8_t>& InBytes, uint32_t InMaxSize, bool InMips, std::string& OutError )
    {
        return ImagePtr( RI::Decode( InBytes.data(), InBytes.size(), InMaxSize, InMips, OutError ) );
    }


    ImagePtr DecodeImage( const std::string& InName, uint32_t InMaxSize = 0, bool InMips = true )
    {
        std::string error;
        ImagePtr image = Decode( ReadImage( InName ), InMaxSize, InMips, error );
        DOCTEST_INFO( InName << ": " << error );
        CHECK( image );
        return image;
    }


    bool GetMip( const bimg::ImageContainer& InImage, uint8_t InLod, bimg::ImageMip& OutMip )
    {
        return bimg::imageGetRawData( InImage, 0, InLod, InImage.m_data, InImage.m_size, OutMip );
    }


    Texel TexelAt( const bimg::ImageMip& InMip, uint32_t InX, uint32_t InY )
    {
        const uint8_t* at = InMip.m_data + ( static_cast<size_t>( InY ) * InMip.m_width + InX ) * 4;
        return { at[0], at[1], at[2], at[3] };
    }


    Texel TexelAt( const bimg::ImageContainer& InImage, uint8_t InLod, uint32_t InX, uint32_t InY )
    {
        bimg::ImageMip mip;
        if( !GetMip( InImage, InLod, mip ) || InX >= mip.m_width || InY >= mip.m_height )
        {
            return { -1, -1, -1, -1 };
        }
        return TexelAt( mip, InX, InY );
    }


    bool Near( const Texel& InA, const Texel& InB, int InTolerance )
    {
        return std::abs( InA.R - InB.R ) <= InTolerance && std::abs( InA.G - InB.G ) <= InTolerance
            && std::abs( InA.B - InB.B ) <= InTolerance && std::abs( InA.A - InB.A ) <= InTolerance;
    }


    std::string Describe( const Texel& InTexel )
    {
        std::ostringstream text;
        text << "(" << InTexel.R << "," << InTexel.G << "," << InTexel.B << "," << InTexel.A << ")";
        return text.str();
    }


    // Checks every texel of a mip against what InExpected says it should be (false from it: this
    // texel isn't checked). Returns the first texel that is off and how many are, or "" when all fit.
    std::string Mismatch( const bimg::ImageContainer& InImage, uint8_t InLod, int InTolerance,
        const std::function<bool( uint32_t InX, uint32_t InY, uint32_t InWidth, uint32_t InHeight, Texel& OutExpected )>& InExpected )
    {
        bimg::ImageMip mip;
        if( !GetMip( InImage, InLod, mip ) )
        {
            return "no mip " + std::to_string( InLod );
        }
        int wrong = 0;
        int checked = 0;
        std::string first;
        for( uint32_t y = 0; y < mip.m_height; ++y )
        {
            for( uint32_t x = 0; x < mip.m_width; ++x )
            {
                Texel expected;
                if( !InExpected( x, y, mip.m_width, mip.m_height, expected ) )
                {
                    continue;
                }
                ++checked;
                const Texel got = TexelAt( mip, x, y );
                if( !Near( got, expected, InTolerance ) )
                {
                    if( wrong == 0 )
                    {
                        first = "texel " + std::to_string( x ) + "," + std::to_string( y ) + " of " + std::to_string( mip.m_width ) + "x" + std::to_string( mip.m_height )
                            + " is " + Describe( got ) + ", expected " + Describe( expected ) + " +-" + std::to_string( InTolerance );
                    }
                    ++wrong;
                }
            }
        }
        if( checked == 0 )
        {
            return "nothing was checked";
        }
        return wrong == 0 ? std::string() : first + " (" + std::to_string( wrong ) + " of " + std::to_string( checked ) + " texels off)";
    }


    // The image is four solid quadrants (top left, top right, bottom left, bottom right); texels
    // within InMargin of the two seams aren't checked (a scaled or lossy image blends there).
    std::string QuadrantMismatch( const bimg::ImageContainer& InImage, uint8_t InLod, const Texel InColours[4], int InTolerance, uint32_t InMargin )
    {
        return Mismatch( InImage, InLod, InTolerance, [InColours, InMargin]( uint32_t InX, uint32_t InY, uint32_t InWidth, uint32_t InHeight, Texel& OutExpected ) {
            const double fromSeamX = ( InX + 0.5 ) - InWidth / 2.0;
            const double fromSeamY = ( InY + 0.5 ) - InHeight / 2.0;
            if( std::abs( fromSeamX ) < InMargin + 0.5 || std::abs( fromSeamY ) < InMargin + 0.5 )
            {
                return false;
            }
            OutExpected = InColours[( fromSeamY > 0 ? 2 : 0 ) + ( fromSeamX > 0 ? 1 : 0 )];
            return true;
        } );
    }


    // The image is a solid left half and a solid right half.
    std::string HalvesMismatch( const bimg::ImageContainer& InImage, uint8_t InLod, const Texel& InLeft, const Texel& InRight, int InTolerance, uint32_t InMargin )
    {
        return Mismatch( InImage, InLod, InTolerance, [InLeft, InRight, InMargin]( uint32_t InX, uint32_t, uint32_t InWidth, uint32_t, Texel& OutExpected ) {
            const double fromSeam = ( InX + 0.5 ) - InWidth / 2.0;
            if( std::abs( fromSeam ) < InMargin + 0.5 )
            {
                return false;
            }
            OutExpected = fromSeam > 0 ? InRight : InLeft;
            return true;
        } );
    }


    // Big.jpg: 1024x768, red ramps 0..255 left to right, green top to bottom, blue stays 128.
    std::string RampMismatch( const bimg::ImageContainer& InImage, int InTolerance )
    {
        return Mismatch( InImage, 0, InTolerance, []( uint32_t InX, uint32_t InY, uint32_t InWidth, uint32_t InHeight, Texel& OutExpected ) {
            if( InX % 7 != 0 || InY % 5 != 0 )
            {
                return false;   // a grid of samples is plenty
            }
            const double sourceX = ( InX + 0.5 ) * 1024.0 / InWidth - 0.5;
            const double sourceY = ( InY + 0.5 ) * 768.0 / InHeight - 0.5;
            OutExpected = { static_cast<int>( std::lround( sourceX * 255.0 / 1023.0 ) ), static_cast<int>( std::lround( sourceY * 255.0 / 767.0 ) ), 128, 255 };
            return true;
        } );
    }


    uint32_t FullMipCount( uint32_t InWidth, uint32_t InHeight )
    {
        uint32_t count = 1;
        for( uint32_t side = std::max( InWidth, InHeight ); side > 1; side >>= 1 )
        {
            ++count;
        }
        return count;
    }


    // The sRGB transfer functions, written out again here (the tests' own, not the engine's).
    double ToLinear( int InValue )
    {
        const double c = InValue / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow( ( c + 0.055 ) / 1.055, 2.4 );
    }


    int ToSrgb( double InLinear )
    {
        const double c = InLinear <= 0.0031308 ? InLinear * 12.92 : 1.055 * std::pow( InLinear, 1.0 / 2.4 ) - 0.055;
        return static_cast<int>( std::lround( c * 255.0 ) );
    }


    std::vector<uint8_t> Solid( uint32_t InWidth, uint32_t InHeight, const Texel& InColour )
    {
        std::vector<uint8_t> pixels( static_cast<size_t>( InWidth ) * InHeight * 4 );
        for( size_t i = 0; i < pixels.size(); i += 4 )
        {
            pixels[i] = static_cast<uint8_t>( InColour.R );
            pixels[i + 1] = static_cast<uint8_t>( InColour.G );
            pixels[i + 2] = static_cast<uint8_t>( InColour.B );
            pixels[i + 3] = static_cast<uint8_t>( InColour.A );
        }
        return pixels;
    }


    Texel PixelAt( const std::vector<uint8_t>& InPixels, uint32_t InWidth, uint32_t InX, uint32_t InY )
    {
        const uint8_t* at = InPixels.data() + ( static_cast<size_t>( InY ) * InWidth + InX ) * 4;
        return { at[0], at[1], at[2], at[3] };
    }


    RuntimeImageOptions Options( uint32_t InMaxSize, bool InMips = true, Moonlight::WrapMode InWrap = Moonlight::WrapMode::Wrap )
    {
        RuntimeImageOptions options;
        options.MaxSize = InMaxSize;
        options.Mips = InMips;
        options.Wrap = InWrap;
        return options;
    }


    // Scratch files under .tmp/Tests/RuntimeImages (project-relative), gone when the test ends.
    struct Scratch
    {
        Scratch()
        {
            std::error_code error;
            std::filesystem::remove_all( kScratch, error );
            std::filesystem::create_directories( kScratch );
        }

        ~Scratch()
        {
            std::error_code error;
            std::filesystem::remove_all( kScratch, error );
        }

        static std::string File( const std::string& InName )
        {
            return std::string( kScratch ) + "/" + InName;
        }

        static std::string Copy( const std::string& InImage, const std::string& InName )
        {
            const std::string path = File( InName );
            WriteFile( path, ReadImage( InImage ) );
            return path;
        }
    };


    // A scratch asset root mounted over the project (logical "Assets/..." paths resolve into it).
    struct TempRoot
    {
        explicit TempRoot( const std::string& InRelative )
        {
            Root = std::filesystem::absolute( InRelative ).lexically_normal().generic_string();
            std::filesystem::remove_all( Root );
            std::filesystem::create_directories( Root );
            VFS::Get().MountDirectory( "", Root, 300 );
        }

        ~TempRoot()
        {
            VFS::Get().ResetToDefaults();
            std::error_code error;
            std::filesystem::remove_all( Root, error );
        }

        std::string File( const std::string& InRelative ) const
        {
            return Root + "/" + InRelative;
        }

        std::string Root;
    };


    // Finishes what is loading and drops the cache's entries for the textures a test made, so the
    // next test (and the next bgfx context) starts without them.
    struct CacheGuard
    {
        CacheGuard()
        {
            // Loads other test cases left behind finish now, not in the middle of this one.
            ResourceCache::GetInstance().WaitForAsyncLoads();
        }

        ~CacheGuard()
        {
            Release();
        }

        SharedPtr<Texture> Keep( const SharedPtr<Texture>& InTexture )
        {
            if( InTexture )
            {
                m_textures.push_back( InTexture );
            }
            return InTexture;
        }

        SharedPtr<Texture> Load( const std::string& InPath, const RuntimeImageOptions& InOptions = {} )
        {
            return Keep( Texture::LoadRuntimeImage( Path( InPath ), InOptions ) );
        }

        void Release()
        {
            ResourceCache& cache = ResourceCache::GetInstance();
            cache.WaitForAsyncLoads();
            for( const SharedPtr<Texture>& texture : m_textures )
            {
                cache.Evict( texture->GetPath().FullPath );
            }
            m_textures.clear();
        }

    private:
        std::vector<SharedPtr<Texture>> m_textures;
    };


    struct UploadBudgetGuard
    {
        UploadBudgetGuard()
            : Saved( ResourceCache::GetInstance().GetAsyncUploadBudget() )
        {
        }

        ~UploadBudgetGuard()
        {
            ResourceCache::GetInstance().SetAsyncUploadBudget( Saved );
        }

        std::size_t Saved;
    };


    // bgfx's Noop renderer: handles are real, nothing is drawn. Registers a 1x1 grey as the
    // renderer's default (the renderer isn't running here). Everything goes back when it ends.
    struct NoopGpu
    {
        NoopGpu()
        {
            // Nothing another test left loading may finish as a GPU texture of this context.
            ResourceCache::GetInstance().WaitForAsyncLoads();
            bgfx::renderFrame();
            bgfx::Init init;
            init.type = bgfx::RendererType::Noop;
            Started = bgfx::init( init );
            if( !Started )
            {
                return;
            }
            Moonlight::SetGpuAlive( true );
            m_previousGrey = Moonlight::GetDefaultTexture( Moonlight::DefaultTexture::Gray );
            const uint8_t grey[4] = { 128, 128, 128, 255 };
            Grey = bgfx::createTexture2D( 1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE, bgfx::copy( grey, sizeof( grey ) ) );
            Moonlight::SetDefaultTexture( Moonlight::DefaultTexture::Gray, Grey );
        }

        ~NoopGpu()
        {
            if( !Started )
            {
                return;
            }
            Moonlight::SetDefaultTexture( Moonlight::DefaultTexture::Gray, m_previousGrey );
            if( bgfx::isValid( Grey ) )
            {
                bgfx::destroy( Grey );
            }
            Frames();
            Moonlight::SetGpuAlive( false );
            bgfx::shutdown();
        }

        // bgfx retires destroyed handles (and releases uploaded memory) as frames go by.
        static void Frames( int InCount = 3 )
        {
            for( int i = 0; i < InCount; ++i )
            {
                bgfx::frame();
            }
        }

        static int TextureCount()
        {
            Frames();
            return static_cast<int>( bgfx::getStats()->numTextures );
        }

        bool Started = false;
        bgfx::TextureHandle Grey = BGFX_INVALID_HANDLE;

    private:
        bgfx::TextureHandle m_previousGrey = BGFX_INVALID_HANDLE;
    };


    // Pumps like the engine does each frame until the resource has loaded (or 10 s pass).
    bool PumpUntilLoaded( const SharedPtr<Resource>& InResource )
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
        while( InResource->IsLoading() && std::chrono::steady_clock::now() < deadline )
        {
            ResourceCache::GetInstance().PumpAsyncLoads();
            std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
        }
        return !InResource->IsLoading();
    }


    // Rotated.jpg with its EXIF orientation value replaced (the block is the one the generator
    // writes: "Exif\0\0", a little-endian TIFF header, one directory entry).
    std::vector<uint8_t> WithOrientation( std::vector<uint8_t> InJpg, uint8_t InOrientation )
    {
        static const char kExif[] = { 'E', 'x', 'i', 'f', 0, 0 };
        const auto exif = std::search( InJpg.begin(), InJpg.end(), std::begin( kExif ), std::end( kExif ) );
        if( exif == InJpg.end() || InJpg.end() - exif < 26 )
        {
            return {};
        }
        // "Exif\0\0" (6), TIFF header (8), entry count (2), tag (2), type (2), count (4), value.
        *( exif + 24 ) = InOrientation;
        return InJpg;
    }


    // A jpg with its EXIF block (the first segment after the start marker) swapped for a
    // big-endian one that says InOrientation.
    std::vector<uint8_t> WithBigEndianExif( const std::vector<uint8_t>& InJpg, uint8_t InOrientation )
    {
        if( InJpg.size() < 6 || InJpg[2] != 0xFF || InJpg[3] != 0xE1 )
        {
            return {};
        }
        const size_t length = ( static_cast<size_t>( InJpg[4] ) << 8 ) | InJpg[5];
        const std::vector<uint8_t> exif = {
            'E', 'x', 'i', 'f', 0, 0,
            'M', 'M', 0, 42, 0, 0, 0, 8,
            0, 1,
            0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, InOrientation, 0, 0,
            0, 0, 0, 0 };
        std::vector<uint8_t> out = { 0xFF, 0xD8, 0xFF, 0xE1, static_cast<uint8_t>( ( exif.size() + 2 ) >> 8 ), static_cast<uint8_t>( ( exif.size() + 2 ) & 0xFF ) };
        out.insert( out.end(), exif.begin(), exif.end() );
        out.insert( out.end(), InJpg.begin() + 4 + static_cast<std::ptrdiff_t>( length ), InJpg.end() );
        return out;
    }


    // The first bytes of a png that says it is InWidth x InHeight (8-bit RGB), then junk.
    std::vector<uint8_t> PngHeaderClaiming( uint32_t InWidth, uint32_t InHeight )
    {
        std::vector<uint8_t> bytes = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R' };
        for( const uint32_t side : { InWidth, InHeight } )
        {
            bytes.push_back( static_cast<uint8_t>( side >> 24 ) );
            bytes.push_back( static_cast<uint8_t>( side >> 16 ) );
            bytes.push_back( static_cast<uint8_t>( side >> 8 ) );
            bytes.push_back( static_cast<uint8_t>( side ) );
        }
        const uint8_t rest[] = { 8, 2, 0, 0, 0 };
        bytes.insert( bytes.end(), std::begin( rest ), std::end( rest ) );
        for( int i = 0; i < 200; ++i )
        {
            bytes.push_back( static_cast<uint8_t>( i * 37 + 11 ) );
        }
        return bytes;
    }


    // Whether a reason names InNumber (as a number of its own: "16" doesn't name 1).
    bool NamesNumber( const std::string& InText, uint32_t InNumber )
    {
        const std::string number = std::to_string( InNumber );
        for( size_t at = InText.find( number ); at != std::string::npos; at = InText.find( number, at + 1 ) )
        {
            const bool digitBefore = at > 0 && InText[at - 1] >= '0' && InText[at - 1] <= '9';
            const size_t end = at + number.size();
            const bool digitAfter = end < InText.size() && InText[end] >= '0' && InText[end] <= '9';
            if( !digitBefore && !digitAfter )
            {
                return true;
            }
        }
        return false;
    }


    // Where a jpg's first scan data starts (after the SOS segment's own header); 0 when there is none.
    size_t ScanDataStart( const std::vector<uint8_t>& InJpg )
    {
        size_t at = 2;
        while( at + 4 <= InJpg.size() && InJpg[at] == 0xFF )
        {
            const size_t length = ( static_cast<size_t>( InJpg[at + 2] ) << 8 ) | InJpg[at + 3];
            if( InJpg[at + 1] == 0xDA )
            {
                return at + 2 + length;
            }
            at += 2 + length;
        }
        return 0;
    }


    // Where a jpg's frame header (SOF0..SOF2) starts; 0 when there is none.
    size_t FrameHeaderStart( const std::vector<uint8_t>& InJpg )
    {
        size_t at = 2;
        while( at + 4 <= InJpg.size() && InJpg[at] == 0xFF )
        {
            if( InJpg[at + 1] >= 0xC0 && InJpg[at + 1] <= 0xC2 )
            {
                return at;
            }
            at += 2 + ( ( static_cast<size_t>( InJpg[at + 2] ) << 8 ) | InJpg[at + 3] );
        }
        return 0;
    }


    double Milliseconds( std::chrono::steady_clock::time_point InFrom, std::chrono::steady_clock::time_point InTo )
    {
        return std::chrono::duration<double, std::milli>( InTo - InFrom ).count();
    }
}

using namespace RuntimeImageTest;


TEST_CASE( "Runtime images: ReadHeader reads the kind, size and orientation without decoding" )
{
    struct Expected
    {
        const char* Name;
        RI::Format Kind;
        uint32_t Width;
        uint32_t Height;
        uint8_t Orientation;
        uint8_t BitDepth;
    };
    const Expected expected[] = {
        { "Rgb.png", RI::Format::Png, 300, 200, 1, 8 },
        { "Rgba.png", RI::Format::Png, 64, 48, 1, 8 },
        { "Grey.png", RI::Format::Png, 40, 30, 1, 8 },
        { "Grey1.png", RI::Format::Png, 40, 30, 1, 1 },
        { "GreyAlpha.png", RI::Format::Png, 40, 30, 1, 8 },
        { "Palette.png", RI::Format::Png, 32, 32, 1, 8 },
        { "Rgb16.png", RI::Format::Png, 32, 16, 1, 16 },
        { "Rgba16.png", RI::Format::Png, 32, 16, 1, 16 },
        { "Grey16.png", RI::Format::Png, 32, 16, 1, 16 },
        { "Interlaced.png", RI::Format::Png, 120, 80, 1, 8 },
        { "PaletteAlpha.png", RI::Format::Png, 32, 32, 1, 8 },
        { "Palette4.png", RI::Format::Png, 32, 32, 1, 4 },
        { "Grey4.png", RI::Format::Png, 40, 30, 1, 4 },
        { "RgbKey.png", RI::Format::Png, 40, 30, 1, 8 },
        { "GreyAlpha16.png", RI::Format::Png, 32, 16, 1, 16 },
        { "Wide8192.png", RI::Format::Png, 8192, 2, 1, 8 },
        { "Wide8193.png", RI::Format::Png, 8193, 2, 1, 8 },
        { "Baseline.jpg", RI::Format::Jpeg, 240, 160, 1, 8 },
        { "Progressive.jpg", RI::Format::Jpeg, 240, 160, 1, 8 },
        { "Grey.jpg", RI::Format::Jpeg, 120, 80, 1, 8 },
        { "Cmyk.jpg", RI::Format::Jpeg, 240, 160, 1, 8 },
        { "Big.jpg", RI::Format::Jpeg, 1024, 768, 1, 8 },
        // The size is the stored one; the orientation says how to turn it.
        { "Rotated.jpg", RI::Format::Jpeg, 120, 80, 6, 8 },
    };
    for( const Expected& image : expected )
    {
        CAPTURE( image.Name );
        const std::vector<uint8_t> bytes = ReadImage( image.Name );
        REQUIRE_FALSE( bytes.empty() );
        RI::Header header;
        REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
        CHECK( header.Kind == image.Kind );
        CHECK( header.Width == image.Width );
        CHECK( header.Height == image.Height );
        CHECK( static_cast<int>( header.Orientation ) == static_cast<int>( image.Orientation ) );
        // Bits per channel (per index for a palette), as stored: Decode takes 8 and 16 only.
        CHECK( static_cast<int>( header.BitDepth ) == static_cast<int>( image.BitDepth ) );
        CHECK( header.Complete );
    }

    // Every orientation a jpg can carry is reported; anything else counts as "shown as stored".
    const std::vector<uint8_t> rotated = ReadImage( "Rotated.jpg" );
    for( int orientation = 1; orientation <= 8; ++orientation )
    {
        const std::vector<uint8_t> bytes = WithOrientation( rotated, static_cast<uint8_t>( orientation ) );
        REQUIRE_FALSE( bytes.empty() );
        RI::Header header;
        REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
        CHECK( static_cast<int>( header.Orientation ) == orientation );
        CHECK( header.Width == 120 );
        CHECK( header.Height == 80 );
    }
    for( const int invalid : { 0, 9, 200 } )
    {
        const std::vector<uint8_t> bytes = WithOrientation( rotated, static_cast<uint8_t>( invalid ) );
        RI::Header header;
        REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
        CHECK( static_cast<int>( header.Orientation ) == 1 );
    }
    // Cameras write the block in either byte order.
    const std::vector<uint8_t> bigEndian = WithBigEndianExif( rotated, 8 );
    REQUIRE_FALSE( bigEndian.empty() );
    RI::Header header;
    REQUIRE( RI::ReadHeader( bigEndian.data(), bigEndian.size(), header ) );
    CHECK( static_cast<int>( header.Orientation ) == 8 );
    CHECK( header.Width == 120 );
    CHECK( header.Complete );
}


TEST_CASE( "Runtime images: ReadHeader refuses what isn't an image and marks a cut jpg incomplete" )
{
    RI::Header header;
    CHECK_FALSE( RI::ReadHeader( nullptr, 0, header ) );
    const uint8_t nothing = 0;
    CHECK_FALSE( RI::ReadHeader( &nothing, 0, header ) );

    const std::vector<uint8_t> text = ReadImage( "NotAnImage.png" );
    REQUIRE_FALSE( text.empty() );
    CHECK_FALSE( RI::ReadHeader( text.data(), text.size(), header ) );
    CHECK( ReadImage( "Empty.png" ).empty() );

    // The truncated jpg still has its header: the size is right, the image isn't all there.
    const std::vector<uint8_t> truncated = ReadImage( "Truncated.jpg" );
    REQUIRE( RI::ReadHeader( truncated.data(), truncated.size(), header ) );
    CHECK( header.Kind == RI::Format::Jpeg );
    CHECK( header.Width == 240 );
    CHECK( header.Height == 160 );
    CHECK_FALSE( header.Complete );

    // Cut right after the frame header: a size, and no image data at all.
    const std::vector<uint8_t> headerOnly = ReadImage( "HeaderOnly.jpg" );
    REQUIRE( RI::ReadHeader( headerOnly.data(), headerOnly.size(), header ) );
    CHECK( header.Width == 240 );
    CHECK( header.Height == 160 );
    CHECK_FALSE( header.Complete );

    // Every way of cutting a jpg short: never a wrong size, never "complete"; too short for the
    // size is a refusal.
    for( const char* name : { "Baseline.jpg", "Progressive.jpg", "Rotated.jpg" } )
    {
        CAPTURE( name );
        const std::vector<uint8_t> whole = ReadImage( name );
        RI::Header full;
        REQUIRE( RI::ReadHeader( whole.data(), whole.size(), full ) );
        int refused = 0;
        int wrongSize = 0;
        int complete = 0;
        int refusedAfterAccepted = 0;
        bool accepted = false;
        for( size_t size = 0; size < whole.size(); ++size )
        {
            RI::Header cut;
            if( !RI::ReadHeader( whole.data(), size, cut ) )
            {
                ++refused;
                refusedAfterAccepted += accepted ? 1 : 0;
                continue;
            }
            accepted = true;
            wrongSize += ( cut.Width != full.Width || cut.Height != full.Height ) ? 1 : 0;
            complete += cut.Complete ? 1 : 0;
        }
        CHECK( refused > 20 );      // the first bytes can't hold the size
        CHECK( wrongSize == 0 );
        CHECK( complete == 0 );
        CHECK( refusedAfterAccepted == 0 );
    }

    // A png's size and bit depth sit in its first 26 bytes.
    const std::vector<uint8_t> png = ReadImage( "Rgb.png" );
    for( size_t size = 0; size < 26; ++size )
    {
        CAPTURE( size );
        CHECK_FALSE( RI::ReadHeader( png.data(), size, header ) );
    }
    REQUIRE( RI::ReadHeader( png.data(), 26, header ) );
    CHECK( header.Kind == RI::Format::Png );
    CHECK( header.Width == 300 );
    CHECK( header.Height == 200 );
    CHECK( static_cast<int>( header.BitDepth ) == 8 );
}


TEST_CASE( "Runtime images: FitSize keeps the shape under the cap and never enlarges" )
{
    struct Case
    {
        uint32_t Width;
        uint32_t Height;
        uint32_t MaxSize;
        uint32_t ExpectedWidth;
        uint32_t ExpectedHeight;
    };
    const Case cases[] = {
        // Never enlarged.
        { 300, 200, 512, 300, 200 },
        { 200, 300, 512, 200, 300 },
        { 512, 512, 512, 512, 512 },
        { 1, 1, 512, 1, 1 },
        { 3, 7, 4096, 3, 7 },
        // The longest side lands on the cap; the other keeps the shape, rounded.
        { 1024, 768, 512, 512, 384 },
        { 768, 1024, 512, 384, 512 },
        { 1024, 768, 100, 100, 75 },
        { 300, 200, 100, 100, 67 },     // 66.67
        { 200, 300, 100, 67, 100 },
        { 300, 150, 100, 100, 50 },
        { 1000, 999, 10, 10, 10 },      // 9.99
        { 1000, 949, 10, 10, 9 },       // 9.49
        { 7, 5, 2, 2, 1 },              // 1.43
        { 513, 1, 512, 512, 1 },
        { 4000, 3000, 1, 1, 1 },
        // 0, or more than the limit, means the limit.
        { 5000, 2500, 0, 4096, 2048 },
        { 5000, 2500, 5000, 4096, 2048 },
        { 5000, 2500, 100000, 4096, 2048 },
        { 8192, 8192, 0, 4096, 4096 },
        { 4096, 4096, 0, 4096, 4096 },
        { 4097, 100, 4096, 4096, 100 },
        { 300, 200, 0, 300, 200 },
        // Extreme shapes never lose a side.
        { 8000, 3, 64, 64, 1 },
        { 3, 8000, 64, 1, 64 },
        { 8192, 1, 2, 2, 1 },
        { 8192, 2, 512, 512, 1 },
    };
    for( const Case& c : cases )
    {
        CAPTURE( c.Width );
        CAPTURE( c.Height );
        CAPTURE( c.MaxSize );
        uint32_t width = 12345;
        uint32_t height = 12345;
        RI::FitSize( c.Width, c.Height, c.MaxSize, width, height );
        CHECK( width == c.ExpectedWidth );
        CHECK( height == c.ExpectedHeight );
    }
    CHECK( RI::kMaxTextureSide == 4096 );
    CHECK( RI::kMaxSourceSide == 8192 );
    CHECK( RI::kDefaultMaxSize == RuntimeImageOptions().MaxSize );

    // Whatever goes in: never larger than the source or the cap, never empty, the shape within
    // half a texel.
    int broken = 0;
    for( uint32_t width = 1; width <= 8192; width = width * 3 + 1 )
    {
        for( uint32_t height = 1; height <= 8192; height = height * 5 + 2 )
        {
            for( const uint32_t maxSize : { 0u, 1u, 2u, 3u, 64u, 100u, 512u, 4096u, 9000u } )
            {
                uint32_t outWidth = 0;
                uint32_t outHeight = 0;
                RI::FitSize( width, height, maxSize, outWidth, outHeight );
                const uint32_t limit = ( maxSize == 0 || maxSize > 4096 ) ? 4096 : maxSize;
                const uint32_t longest = std::max( width, height );
                bool good = outWidth >= 1 && outHeight >= 1 && outWidth <= width && outHeight <= height && std::max( outWidth, outHeight ) <= limit;
                if( longest > limit )
                {
                    good = good && std::max( outWidth, outHeight ) == limit;
                    const double scale = static_cast<double>( limit ) / longest;
                    good = good && std::abs( outWidth - std::max( 1.0, width * scale ) ) <= 0.5 + 1e-9;
                    good = good && std::abs( outHeight - std::max( 1.0, height * scale ) ) <= 0.5 + 1e-9;
                }
                else
                {
                    good = good && outWidth == width && outHeight == height;
                }
                broken += good ? 0 : 1;
            }
        }
    }
    CHECK( broken == 0 );
}


TEST_CASE( "Runtime images: Resample copies equal sizes and refuses to enlarge" )
{
    // Equal sizes: a copy, texel for texel.
    std::vector<uint8_t> source( 13 * 7 * 4 );
    for( size_t i = 0; i < source.size(); ++i )
    {
        source[i] = static_cast<uint8_t>( i * 73 + 19 );
    }
    std::vector<uint8_t> copy( source.size(), 0 );
    REQUIRE( RI::Resample( source.data(), 13, 7, copy.data(), 13, 7 ) );
    CHECK( copy == source );

    // Larger on either side: false, and the output isn't touched.
    const std::vector<uint8_t> small = Solid( 2, 2, { 10, 20, 30, 40 } );
    const uint32_t larger[][2] = { { 3, 2 }, { 2, 3 }, { 4, 4 }, { 3, 1 }, { 1, 3 } };
    for( const auto& size : larger )
    {
        CAPTURE( size[0] );
        CAPTURE( size[1] );
        std::vector<uint8_t> out( 4 * 4 * 4, 0xAB );
        CHECK_FALSE( RI::Resample( small.data(), 2, 2, out.data(), size[0], size[1] ) );
        CHECK( std::all_of( out.begin(), out.end(), []( uint8_t InValue ) { return InValue == 0xAB; } ) );
    }

    // Smaller on one side only is still a downscale.
    std::vector<uint8_t> out( 2 * 2 * 4, 0xAB );
    const std::vector<uint8_t> wide = Solid( 4, 2, { 10, 20, 30, 40 } );
    REQUIRE( RI::Resample( wide.data(), 4, 2, out.data(), 2, 2 ) );
    CHECK( out == Solid( 2, 2, { 10, 20, 30, 40 } ) );
    // And only what was asked for is written.
    std::vector<uint8_t> guarded( 2 * 1 * 4 + 8, 0xCD );
    REQUIRE( RI::Resample( wide.data(), 4, 2, guarded.data(), 2, 1 ) );
    CHECK( std::all_of( guarded.begin() + 8, guarded.end(), []( uint8_t InValue ) { return InValue == 0xCD; } ) );
}


TEST_CASE( "Runtime images: Resample keeps a solid colour exact at any ratio" )
{
    // Every 8-bit value, in colour (through linear light and back) and in alpha.
    int drifted = 0;
    std::string first;
    for( int value = 0; value < 256; ++value )
    {
        const Texel colour = { value, 255 - value, ( value * 7 ) % 256, value };
        const std::vector<uint8_t> source = Solid( 6, 5, colour );
        std::vector<uint8_t> out( 3 * 2 * 4, 0 );
        REQUIRE( RI::Resample( source.data(), 6, 5, out.data(), 3, 2 ) );
        if( out != Solid( 3, 2, colour ) )
        {
            if( drifted == 0 )
            {
                first = Describe( colour ) + " became " + Describe( PixelAt( out, 3, 0, 0 ) );
            }
            ++drifted;
        }
    }
    CHECK_MESSAGE( drifted == 0, first );

    // The dark and bright ends at ratios that aren't whole numbers.
    const uint32_t sizes[][4] = {
        { 7, 5, 3, 2 }, { 16, 16, 1, 1 }, { 5, 3, 2, 1 }, { 300, 200, 100, 67 }, { 9, 1, 4, 1 },
        { 64, 48, 63, 47 }, { 1024, 768, 100, 75 }, { 3, 3, 2, 2 }, { 1000, 1, 3, 1 }, { 2, 2, 1, 1 } };
    for( const auto& size : sizes )
    {
        for( const int value : { 0, 1, 2, 3, 4, 13, 127, 128, 200, 253, 254, 255 } )
        {
            CAPTURE( size[0] );
            CAPTURE( size[1] );
            CAPTURE( size[2] );
            CAPTURE( size[3] );
            CAPTURE( value );
            const Texel colour = { value, value, 255 - value, value };
            const std::vector<uint8_t> source = Solid( size[0], size[1], colour );
            std::vector<uint8_t> out( static_cast<size_t>( size[2] ) * size[3] * 4, 0x55 );
            REQUIRE( RI::Resample( source.data(), size[0], size[1], out.data(), size[2], size[3] ) );
            CHECK( out == Solid( size[2], size[3], colour ) );
        }
    }
}


TEST_CASE( "Runtime images: Resample averages colour in linear light, alpha as is, by area" )
{
    // White (see-through) next to black (solid): half the light is sRGB 188, not 128; alpha is
    // a plain average.
    {
        const std::vector<uint8_t> pair = { 255, 255, 255, 0, 0, 0, 0, 255 };
        std::vector<uint8_t> out( 4, 0 );
        REQUIRE( RI::Resample( pair.data(), 2, 1, out.data(), 1, 1 ) );
        CHECK( ToSrgb( 0.5 ) == 188 );
        CHECK( std::abs( out[0] - 188 ) <= 1 );
        CHECK( out[0] == out[1] );
        CHECK( out[1] == out[2] );
        CHECK( ( out[3] == 127 || out[3] == 128 ) );
    }

    // 2x2 blocks: one bright texel in four.
    {
        std::vector<uint8_t> source = Solid( 4, 4, { 0, 0, 0, 0 } );
        source[0] = 255;                    // red of texel 0,0
        source[( 1 * 4 + 3 ) * 4 + 1] = 200; // green of texel 3,1
        source[( 2 * 4 + 0 ) * 4 + 3] = 255; // alpha of texel 0,2
        std::vector<uint8_t> out( 2 * 2 * 4, 0x55 );
        REQUIRE( RI::Resample( source.data(), 4, 4, out.data(), 2, 2 ) );
        CHECK( std::abs( PixelAt( out, 2, 0, 0 ).R - ToSrgb( 0.25 ) ) <= 1 );
        CHECK( PixelAt( out, 2, 0, 0 ).G == 0 );
        CHECK( std::abs( PixelAt( out, 2, 1, 0 ).G - ToSrgb( ToLinear( 200 ) / 4.0 ) ) <= 1 );
        CHECK( PixelAt( out, 2, 1, 0 ).R == 0 );
        CHECK( PixelAt( out, 2, 0, 1 ).A == 64 );    // 255 / 4 = 63.75
        CHECK( PixelAt( out, 2, 1, 1 ).A == 0 );
        CHECK( PixelAt( out, 2, 1, 1 ).R == 0 );
    }

    // 5x3 -> 2x1: each output texel covers 2.5 columns, so the middle column counts half for both.
    auto columns = []( const int InValues[5], bool InAlpha ) {
        std::vector<uint8_t> source = Solid( 5, 3, { 0, 0, 0, InAlpha ? 0 : 255 } );
        for( uint32_t y = 0; y < 3; ++y )
        {
            for( uint32_t x = 0; x < 5; ++x )
            {
                source[( y * 5 + x ) * 4 + ( InAlpha ? 3 : 0 )] = static_cast<uint8_t>( InValues[x] );
            }
        }
        std::vector<uint8_t> out( 2 * 4, 0x55 );
        REQUIRE( RI::Resample( source.data(), 5, 3, out.data(), 2, 1 ) );
        return out;
    };
    {
        const int first[5] = { 255, 0, 0, 0, 0 };
        const int middle[5] = { 0, 0, 255, 0, 0 };
        const int mixed[5] = { 255, 100, 60, 0, 200 };

        std::vector<uint8_t> out = columns( first, true );
        CHECK( out[3] == 102 );     // 255 / 2.5
        CHECK( out[7] == 0 );
        out = columns( middle, true );
        CHECK( out[3] == 51 );      // 255 / 2 / 2.5
        CHECK( out[7] == 51 );
        out = columns( mixed, true );
        CHECK( std::abs( out[3] - 154 ) <= 1 );     // ( 255 + 100 + 30 ) / 2.5
        CHECK( std::abs( out[7] - 92 ) <= 1 );      // ( 30 + 0 + 200 ) / 2.5

        out = columns( first, false );
        CHECK( std::abs( out[0] - ToSrgb( 1.0 / 2.5 ) ) <= 1 );
        CHECK( out[4] == 0 );
        CHECK( out[3] == 255 );
        out = columns( middle, false );
        CHECK( std::abs( out[0] - ToSrgb( 0.5 / 2.5 ) ) <= 1 );
        CHECK( out[0] == out[4] );
        out = columns( mixed, false );
        CHECK( std::abs( out[0] - ToSrgb( ( ToLinear( 255 ) + ToLinear( 100 ) + ToLinear( 60 ) / 2.0 ) / 2.5 ) ) <= 1 );
        CHECK( std::abs( out[4] - ToSrgb( ( ToLinear( 60 ) / 2.0 + ToLinear( 200 ) ) / 2.5 ) ) <= 1 );
    }

    // Rows weigh in the same way: 1x3 -> 1x1 is a third of each.
    {
        const std::vector<uint8_t> rows = { 255, 0, 90, 255, 0, 0, 90, 0, 0, 255, 90, 60 };
        std::vector<uint8_t> out( 4, 0x55 );
        REQUIRE( RI::Resample( rows.data(), 1, 3, out.data(), 1, 1 ) );
        CHECK( std::abs( out[0] - ToSrgb( 1.0 / 3.0 ) ) <= 1 );
        CHECK( std::abs( out[1] - ToSrgb( 1.0 / 3.0 ) ) <= 1 );
        CHECK( out[2] == 90 );
        CHECK( out[3] == 105 );     // ( 255 + 0 + 60 ) / 3
    }

    // 3x1 -> 2x1: texels cover 1.5 columns each.
    {
        const std::vector<uint8_t> row = { 0, 0, 0, 0, 0, 0, 0, 255, 0, 0, 0, 0 };
        std::vector<uint8_t> out( 2 * 4, 0x55 );
        REQUIRE( RI::Resample( row.data(), 3, 1, out.data(), 2, 1 ) );
        CHECK( out[3] == 85 );      // half of the middle texel over 1.5
        CHECK( out[7] == 85 );
    }
}


TEST_CASE( "Runtime images: Decode gives RGBA8 at the image's size with its full mip chain" )
{
    struct Expected
    {
        const char* Name;
        uint32_t Width;
        uint32_t Height;
    };
    const Expected expected[] = {
        { "Rgb.png", 300, 200 }, { "Rgba.png", 64, 48 }, { "Grey.png", 40, 30 },
        { "GreyAlpha.png", 40, 30 }, { "Palette.png", 32, 32 }, { "Rgb16.png", 32, 16 }, { "Rgba16.png", 32, 16 },
        { "Grey16.png", 32, 16 }, { "Interlaced.png", 120, 80 }, { "PaletteAlpha.png", 32, 32 },
        { "RgbKey.png", 40, 30 }, { "GreyAlpha16.png", 32, 16 }, { "Baseline.jpg", 240, 160 },
        { "Progressive.jpg", 240, 160 }, { "Grey.jpg", 120, 80 }, { "Cmyk.jpg", 240, 160 }, { "Big.jpg", 1024, 768 },
        // Turned upright: stored 120x80.
        { "Rotated.jpg", 80, 120 },
    };
    CHECK( FullMipCount( 300, 200 ) == 9 );
    CHECK( FullMipCount( 1024, 768 ) == 11 );
    CHECK( FullMipCount( 1, 1 ) == 1 );
    for( const Expected& entry : expected )
    {
        CAPTURE( entry.Name );
        // 0: the image's own size (up to the limit).
        ImagePtr image = DecodeImage( entry.Name, 0, true );
        REQUIRE( image );
        CHECK( image->m_format == bimg::TextureFormat::RGBA8 );
        CHECK( image->m_width == entry.Width );
        CHECK( image->m_height == entry.Height );
        CHECK( image->m_numLayers == 1 );
        CHECK( image->m_depth <= 1 );
        CHECK_FALSE( image->m_cubeMap );
        CHECK( static_cast<uint32_t>( image->m_numMips ) == FullMipCount( entry.Width, entry.Height ) );
        for( uint8_t lod = 0; lod < image->m_numMips; ++lod )
        {
            CAPTURE( static_cast<int>( lod ) );
            bimg::ImageMip mip;
            REQUIRE( GetMip( *image, lod, mip ) );
            CHECK( mip.m_width == std::max( 1u, entry.Width >> lod ) );
            CHECK( mip.m_height == std::max( 1u, entry.Height >> lod ) );
            CHECK( mip.m_format == bimg::TextureFormat::RGBA8 );
        }

        // Without mips: the one level, the same texels.
        ImagePtr flat = DecodeImage( entry.Name, 0, false );
        REQUIRE( flat );
        CHECK( flat->m_format == bimg::TextureFormat::RGBA8 );
        CHECK( flat->m_width == entry.Width );
        CHECK( flat->m_height == entry.Height );
        CHECK( static_cast<int>( flat->m_numMips ) == 1 );
        bimg::ImageMip top;
        bimg::ImageMip only;
        REQUIRE( GetMip( *image, 0, top ) );
        REQUIRE( GetMip( *flat, 0, only ) );
        CHECK( std::memcmp( top.m_data, only.m_data, static_cast<size_t>( entry.Width ) * entry.Height * 4 ) == 0 );

        // The default cap doesn't touch an image that is already under it.
        if( std::max( entry.Width, entry.Height ) <= RI::kDefaultMaxSize )
        {
            ImagePtr capped = DecodeImage( entry.Name, RI::kDefaultMaxSize, false );
            REQUIRE( capped );
            bimg::ImageMip cappedMip;
            REQUIRE( GetMip( *capped, 0, cappedMip ) );
            CHECK( capped->m_width == entry.Width );
            CHECK( capped->m_height == entry.Height );
            CHECK( std::memcmp( top.m_data, cappedMip.m_data, static_cast<size_t>( entry.Width ) * entry.Height * 4 ) == 0 );
        }
    }
}


TEST_CASE( "Runtime images: Decode keeps a png's texels exact, whatever it is stored as" )
{
    // 8-bit RGB: every texel is the generator's colour, and the same bytes bimg's own png
    // reader gives.
    {
        ImagePtr image = DecodeImage( "Rgb.png", 512, true );
        REQUIRE( image );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 0, 0 ) == "" );
        CHECK( Describe( TexelAt( *image, 0, 0, 0 ) ) == "(200,30,40,255)" );
        CHECK( Describe( TexelAt( *image, 0, 299, 0 ) ) == "(20,180,60,255)" );
        CHECK( Describe( TexelAt( *image, 0, 0, 199 ) ) == "(30,60,220,255)" );
        CHECK( Describe( TexelAt( *image, 0, 299, 199 ) ) == "(240,220,10,255)" );
        // The seams are where the generator put them.
        CHECK( Describe( TexelAt( *image, 0, 149, 99 ) ) == "(200,30,40,255)" );
        CHECK( Describe( TexelAt( *image, 0, 150, 100 ) ) == "(240,220,10,255)" );

        const std::vector<uint8_t> bytes = ReadImage( "Rgb.png" );
        ImagePtr reference( bimg::imageParse( Moonlight::getDefaultAllocator(), bytes.data(), static_cast<uint32_t>( bytes.size() ), bimg::TextureFormat::RGBA8 ) );
        REQUIRE( reference );
        REQUIRE( reference->m_width == 300 );
        bimg::ImageMip mine;
        bimg::ImageMip theirs;
        REQUIRE( GetMip( *image, 0, mine ) );
        REQUIRE( GetMip( *reference, 0, theirs ) );
        CHECK( std::memcmp( mine.m_data, theirs.m_data, 300 * 200 * 4 ) == 0 );
    }

    // 8-bit RGBA: alpha comes through, and a fully transparent texel keeps its colour.
    {
        ImagePtr image = DecodeImage( "Rgba.png" );
        REQUIRE( image );
        const Texel colours[4] = { { 10, 200, 100, 255 }, { 255, 0, 0, 0 }, { 10, 200, 100, 255 }, { 50, 60, 70, 128 } };
        CHECK( QuadrantMismatch( *image, 0, colours, 0, 0 ) == "" );
        CHECK( TexelAt( *image, 0, 60, 4 ).A == 0 );
        CHECK( TexelAt( *image, 0, 60, 44 ).A == 128 );

        const std::vector<uint8_t> bytes = ReadImage( "Rgba.png" );
        ImagePtr reference( bimg::imageParse( Moonlight::getDefaultAllocator(), bytes.data(), static_cast<uint32_t>( bytes.size() ), bimg::TextureFormat::RGBA8 ) );
        REQUIRE( reference );
        bimg::ImageMip mine;
        bimg::ImageMip theirs;
        REQUIRE( GetMip( *image, 0, mine ) );
        REQUIRE( GetMip( *reference, 0, theirs ) );
        CHECK( std::memcmp( mine.m_data, theirs.m_data, 64 * 48 * 4 ) == 0 );
    }

    // Greyscale: the grey in all three colour channels, opaque.
    {
        ImagePtr image = DecodeImage( "Grey.png" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 60, 60, 60, 255 }, { 200, 200, 200, 255 }, 0, 0 ) == "" );
    }

    // Grey + alpha: grey (not red and green), with its alpha.
    {
        ImagePtr image = DecodeImage( "GreyAlpha.png" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 90, 90, 90, 255 }, { 220, 220, 220, 64 }, 0, 0 ) == "" );
        const Texel right = TexelAt( *image, 0, 30, 10 );
        CHECK( right.R == right.G );
        CHECK( right.G == right.B );
        CHECK( right.A == 64 );
    }

    // Indexed: the palette's colours.
    {
        ImagePtr image = DecodeImage( "Palette.png" );
        REQUIRE( image );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 0, 0 ) == "" );
    }

    // 16 bits per channel, here exact multiples of 257: the 8-bit values come back exactly.
    {
        ImagePtr image = DecodeImage( "Rgb16.png" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 200, 100, 50, 255 }, { 10, 20, 250, 255 }, 0, 0 ) == "" );
    }
    {
        ImagePtr image = DecodeImage( "Rgba16.png" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 200, 100, 50, 255 }, { 10, 20, 250, 51 }, 0, 0 ) == "" );
    }
    {
        ImagePtr image = DecodeImage( "Grey16.png" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 60, 60, 60, 255 }, { 200, 200, 200, 255 }, 0, 0 ) == "" );
    }

    // Interlaced (Adam7): the same picture as a plain one.
    {
        ImagePtr image = DecodeImage( "Interlaced.png" );
        REQUIRE( image );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 0, 0 ) == "" );
    }

    // 16-bit grey + alpha.
    {
        ImagePtr image = DecodeImage( "GreyAlpha16.png" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 90, 90, 90, 255 }, { 220, 220, 220, 64 }, 0, 0 ) == "" );
    }

    // Transparency that isn't an alpha channel (a tRNS chunk). A palette with an alpha per entry:
    // the top right is fully transparent (its colour is nobody's business), the bottom right half.
    {
        ImagePtr image = DecodeImage( "PaletteAlpha.png" );
        REQUIRE( image );
        const Texel colours[4] = { kQuad[0], { 20, 180, 60, 0 }, kQuad[2], { 240, 220, 10, 128 } };
        CHECK( Mismatch( *image, 0, 0, [&colours]( uint32_t InX, uint32_t InY, uint32_t InWidth, uint32_t InHeight, Texel& OutExpected ) {
            const int quadrant = ( InY >= InHeight / 2 ? 2 : 0 ) + ( InX >= InWidth / 2 ? 1 : 0 );
            OutExpected = colours[quadrant];
            return quadrant != 1;
        } ) == "" );
        CHECK( TexelAt( *image, 0, 24, 8 ).A == 0 );
        CHECK( TexelAt( *image, 0, 31, 0 ).A == 0 );
        CHECK( TexelAt( *image, 0, 24, 24 ).A == 128 );
    }
    // RGB with one colour named as transparent: the left half is that colour.
    {
        ImagePtr image = DecodeImage( "RgbKey.png" );
        REQUIRE( image );
        CHECK( TexelAt( *image, 0, 5, 5 ).A == 0 );
        CHECK( TexelAt( *image, 0, 19, 29 ).A == 0 );
        CHECK( Describe( TexelAt( *image, 0, 20, 0 ) ) == "(20,180,60,255)" );
        CHECK( Describe( TexelAt( *image, 0, 39, 29 ) ) == "(20,180,60,255)" );
    }
}


TEST_CASE( "Runtime images: Decode refuses bit depths other than 8 and 16, naming the depth" )
{
    // pngs of 1, 2 or 4 bits per channel or per palette index (the decoder behind this gets those
    // wrong, so they are refused rather than shown wrong). The header still reads.
    struct Refused
    {
        const char* Name;
        uint32_t BitDepth;
    };
    const Refused refused[] = { { "Grey1.png", 1 }, { "Grey4.png", 4 }, { "Palette4.png", 4 } };
    for( const Refused& entry : refused )
    {
        CAPTURE( entry.Name );
        const std::vector<uint8_t> bytes = ReadImage( entry.Name );
        REQUIRE_FALSE( bytes.empty() );
        RI::Header header;
        REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
        CHECK( static_cast<uint32_t>( header.BitDepth ) == entry.BitDepth );
        for( const bool mips : { true, false } )
        {
            for( const uint32_t maxSize : { 0u, 16u, 512u } )
            {
                std::string error;
                ImagePtr image = Decode( bytes, maxSize, mips, error );
                CHECK_FALSE( image );
                CHECK_MESSAGE( NamesNumber( error, entry.BitDepth ), "the reason should name the bit depth: " << error );
            }
        }
    }

    // A jpg of 12 bits per channel: Baseline.jpg with its frame header saying so.
    {
        std::vector<uint8_t> bytes = ReadImage( "Baseline.jpg" );
        const size_t frame = FrameHeaderStart( bytes );
        REQUIRE( frame > 0 );
        REQUIRE( bytes[frame + 4] == 8 );
        bytes[frame + 4] = 12;
        RI::Header header;
        REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
        CHECK( static_cast<int>( header.BitDepth ) == 12 );
        CHECK( header.Width == 240 );
        std::string error;
        ImagePtr image = Decode( bytes, 512, true, error );
        CHECK_FALSE( image );
        CHECK_MESSAGE( NamesNumber( error, 12 ), "the reason should name the bit depth: " << error );
    }

    // 8 and 16 are the ones that load, in every colour type (their texels are checked above).
    for( const char* name : { "Grey.png", "Palette.png", "PaletteAlpha.png", "Rgb16.png", "Grey16.png", "GreyAlpha16.png", "Rgba16.png" } )
    {
        CAPTURE( name );
        std::string error;
        ImagePtr image = Decode( ReadImage( name ), 512, true, error );
        CHECK_MESSAGE( image, error );
    }
}


TEST_CASE( "Runtime images: Decode reads baseline, progressive, grey and CMYK jpgs" )
{
    // Lossy: colours within 12 of the source's, away from the seams (chroma is stored at half
    // size, in 16x16 blocks).
    for( const char* name : { "Baseline.jpg", "Progressive.jpg" } )
    {
        CAPTURE( name );
        ImagePtr image = DecodeImage( name );
        REQUIRE( image );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 12, 16 ) == "" );
        // Not upside down, not mirrored: the corners.
        CHECK( Near( TexelAt( *image, 0, 2, 2 ), kQuad[0], 12 ) );
        CHECK( Near( TexelAt( *image, 0, 237, 2 ), kQuad[1], 12 ) );
        CHECK( Near( TexelAt( *image, 0, 2, 157 ), kQuad[2], 12 ) );
        CHECK( Near( TexelAt( *image, 0, 237, 157 ), kQuad[3], 12 ) );
    }

    // A grey jpg: the grey in every colour channel, opaque.
    {
        ImagePtr image = DecodeImage( "Grey.jpg" );
        REQUIRE( image );
        CHECK( HalvesMismatch( *image, 0, { 60, 60, 60, 255 }, { 200, 200, 200, 255 }, 12, 8 ) == "" );
        int coloured = 0;
        bimg::ImageMip mip;
        REQUIRE( GetMip( *image, 0, mip ) );
        for( uint32_t y = 0; y < mip.m_height; ++y )
        {
            for( uint32_t x = 0; x < mip.m_width; ++x )
            {
                const Texel texel = TexelAt( mip, x, y );
                coloured += ( texel.R != texel.G || texel.G != texel.B || texel.A != 255 ) ? 1 : 0;
            }
        }
        CHECK( coloured == 0 );
    }

    // CMYK (what print tools export): the same picture, in RGB.
    {
        ImagePtr image = DecodeImage( "Cmyk.jpg" );
        REQUIRE( image );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 12, 16 ) == "" );
    }

    // Every jpg is opaque.
    for( const char* name : { "Baseline.jpg", "Progressive.jpg", "Cmyk.jpg", "Big.jpg", "Rotated.jpg" } )
    {
        CAPTURE( name );
        ImagePtr image = DecodeImage( name, 64, false );
        REQUIRE( image );
        bimg::ImageMip mip;
        REQUIRE( GetMip( *image, 0, mip ) );
        int seeThrough = 0;
        for( uint32_t y = 0; y < mip.m_height; ++y )
        {
            for( uint32_t x = 0; x < mip.m_width; ++x )
            {
                seeThrough += TexelAt( mip, x, y ).A != 255 ? 1 : 0;
            }
        }
        CHECK( seeThrough == 0 );
    }
}


TEST_CASE( "Runtime images: Decode scales an image over the cap down to it" )
{
    // 1024x768: untouched at its own size, then the longest side on the cap.
    {
        ImagePtr full = DecodeImage( "Big.jpg", 0, false );
        REQUIRE( full );
        CHECK( full->m_width == 1024 );
        CHECK( full->m_height == 768 );
        CHECK( RampMismatch( *full, 12 ) == "" );
    }
    struct Capped
    {
        uint32_t MaxSize;
        uint32_t Width;
        uint32_t Height;
    };
    const Capped caps[] = { { 512, 512, 384 }, { 100, 100, 75 }, { 1024, 1024, 768 }, { 2000, 1024, 768 }, { 1000, 1000, 750 }, { 7, 7, 5 }, { 1, 1, 1 } };
    for( const Capped& cap : caps )
    {
        CAPTURE( cap.MaxSize );
        ImagePtr image = DecodeImage( "Big.jpg", cap.MaxSize, true );
        REQUIRE( image );
        CHECK( image->m_width == cap.Width );
        CHECK( image->m_height == cap.Height );
        CHECK( static_cast<uint32_t>( image->m_numMips ) == FullMipCount( cap.Width, cap.Height ) );
        if( cap.Width >= 7 )
        {
            // The same picture, smaller: the ramps still run left to right and top to bottom.
            CHECK( RampMismatch( *image, 12 ) == "" );
        }
    }

    // A png keeps its solid areas exact when it shrinks (300x200 -> 100x67), and its layout.
    {
        ImagePtr image = DecodeImage( "Rgb.png", 100, true );
        REQUIRE( image );
        CHECK( image->m_width == 100 );
        CHECK( image->m_height == 67 );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 0, 1 ) == "" );
        CHECK( Describe( TexelAt( *image, 0, 0, 0 ) ) == "(200,30,40,255)" );
        CHECK( Describe( TexelAt( *image, 0, 99, 66 ) ) == "(240,220,10,255)" );
    }
    // Alpha shrinks with it: transparent stays transparent, half stays half.
    {
        ImagePtr image = DecodeImage( "Rgba.png", 16, true );
        REQUIRE( image );
        CHECK( image->m_width == 16 );
        CHECK( image->m_height == 12 );
        const Texel colours[4] = { { 10, 200, 100, 255 }, { 255, 0, 0, 0 }, { 10, 200, 100, 255 }, { 50, 60, 70, 128 } };
        CHECK( QuadrantMismatch( *image, 0, colours, 0, 0 ) == "" );
    }

    // A source at the size limit comes down to the texture limit; extreme shapes keep a side.
    {
        ImagePtr image = DecodeImage( "Wide8192.png", 0, true );
        REQUIRE( image );
        CHECK( image->m_width == 4096 );
        CHECK( image->m_height == 1 );
        CHECK( static_cast<int>( image->m_numMips ) == 13 );
        CHECK( HalvesMismatch( *image, 0, { 0, 0, 0, 255 }, { 255, 255, 255, 255 }, 0, 0 ) == "" );

        ImagePtr capped = DecodeImage( "Wide8192.png", 64, true );
        REQUIRE( capped );
        CHECK( capped->m_width == 64 );
        CHECK( capped->m_height == 1 );
        CHECK( HalvesMismatch( *capped, 0, { 0, 0, 0, 255 }, { 255, 255, 255, 255 }, 0, 0 ) == "" );

        ImagePtr over = DecodeImage( "Wide8192.png", 100000, false );
        REQUIRE( over );
        CHECK( over->m_width == 4096 );
    }
}


TEST_CASE( "Runtime images: Decode builds every mip from the one above, in linear light" )
{
    // Solid areas stay exactly their colour down the chain; only the seams blend.
    {
        ImagePtr image = DecodeImage( "Rgb.png" );
        REQUIRE( image );
        REQUIRE( static_cast<int>( image->m_numMips ) == 9 );
        for( uint8_t lod = 1; lod <= 4; ++lod )
        {
            CAPTURE( static_cast<int>( lod ) );
            CHECK( QuadrantMismatch( *image, lod, kQuad, 0, 1 ) == "" );
        }
        // 2x1: each texel is mostly its own half of the picture (sizes that don't halve evenly
        // let a little of the other half in on the way down).
        const Texel left = TexelAt( *image, 7, 0, 0 );
        const Texel right = TexelAt( *image, 7, 1, 0 );
        CHECK( left.B > right.B + 50 );     // the left half holds the blue quadrant
        CHECK( right.G > left.G + 50 );     // the right half is green and yellow
        CHECK( left.A == 255 );
        CHECK( right.A == 255 );
    }

    // A power-of-two image halves cleanly: the quadrants stay exact down to 2x2, and the last
    // level is the average of the four colours' light.
    {
        ImagePtr image = DecodeImage( "Palette.png" );
        REQUIRE( image );
        REQUIRE( static_cast<int>( image->m_numMips ) == 6 );
        for( uint8_t lod = 0; lod <= 4; ++lod )
        {
            CAPTURE( static_cast<int>( lod ) );
            CHECK( QuadrantMismatch( *image, lod, kQuad, 0, 0 ) == "" );
        }
        const Texel last = TexelAt( *image, 5, 0, 0 );
        const Texel expected = {
            ToSrgb( ( ToLinear( 200 ) + ToLinear( 20 ) + ToLinear( 30 ) + ToLinear( 240 ) ) / 4 ),
            ToSrgb( ( ToLinear( 30 ) + ToLinear( 180 ) + ToLinear( 60 ) + ToLinear( 220 ) ) / 4 ),
            ToSrgb( ( ToLinear( 40 ) + ToLinear( 60 ) + ToLinear( 220 ) + ToLinear( 10 ) ) / 4 ), 255 };
        CHECK_MESSAGE( Near( last, expected, 1 ), Describe( last ) << " expected " << Describe( expected ) );
        // Not the plain average of the stored values (122, 122, 82): that would be too dark.
        CHECK( last.R > 140 );
    }

    // Two greys: the last mip lies between them, at the average of their light (about 151; the
    // plain average of the stored values is 130).
    {
        ImagePtr image = DecodeImage( "Grey.png" );
        REQUIRE( image );
        const uint8_t last = static_cast<uint8_t>( image->m_numMips - 1 );
        const Texel texel = TexelAt( *image, last, 0, 0 );
        CHECK( texel.R > 60 );
        CHECK( texel.R < 200 );
        CHECK( texel.R == texel.G );
        CHECK( texel.G == texel.B );
        CHECK( texel.A == 255 );
        const int expected = ToSrgb( ( ToLinear( 60 ) + ToLinear( 200 ) ) / 2 );
        CHECK( expected > 145 );
        CHECK( std::abs( texel.R - expected ) <= 3 );
    }

    // Alpha is averaged as stored: 255 and 64 meet at 159 or 160; the colour ends between the two.
    {
        ImagePtr image = DecodeImage( "GreyAlpha.png" );
        REQUIRE( image );
        const Texel texel = TexelAt( *image, static_cast<uint8_t>( image->m_numMips - 1 ), 0, 0 );
        CHECK( std::abs( texel.A - 160 ) <= 2 );
        CHECK( texel.R > 90 );
        CHECK( texel.R < 220 );
    }

    // Each level is the area average of the one above it (checked against Resample itself).
    {
        ImagePtr image = DecodeImage( "Big.jpg", 100, true );
        REQUIRE( image );
        for( uint8_t lod = 1; lod < image->m_numMips; ++lod )
        {
            CAPTURE( static_cast<int>( lod ) );
            bimg::ImageMip above;
            bimg::ImageMip mip;
            REQUIRE( GetMip( *image, static_cast<uint8_t>( lod - 1 ), above ) );
            REQUIRE( GetMip( *image, lod, mip ) );
            std::vector<uint8_t> expected( static_cast<size_t>( mip.m_width ) * mip.m_height * 4 );
            REQUIRE( RI::Resample( above.m_data, above.m_width, above.m_height, expected.data(), mip.m_width, mip.m_height ) );
            CHECK( std::memcmp( expected.data(), mip.m_data, expected.size() ) == 0 );
        }
    }
}


TEST_CASE( "Runtime images: Decode turns a jpg upright by its EXIF orientation" )
{
    const std::vector<uint8_t> rotated = ReadImage( "Rotated.jpg" );
    const Texel& a = kQuad[0];  // stored top left
    const Texel& b = kQuad[1];  // stored top right
    const Texel& c = kQuad[2];  // stored bottom left
    const Texel& d = kQuad[3];  // stored bottom right

    // Orientation 6 asks for a quarter turn clockwise: the stored left column becomes the top
    // row, and width and height swap.
    {
        std::string error;
        ImagePtr image = Decode( rotated, 0, true, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_width == 80 );
        CHECK( image->m_height == 120 );
        const Texel upright[4] = { c, a, d, b };
        CHECK( QuadrantMismatch( *image, 0, upright, 12, 16 ) == "" );
        // The stored left column (top left, bottom left) is the top row now.
        CHECK( Near( TexelAt( *image, 0, 76, 3 ), a, 12 ) );
        CHECK( Near( TexelAt( *image, 0, 3, 3 ), c, 12 ) );
        // The mips are of the upright picture too.
        CHECK( QuadrantMismatch( *image, 1, upright, 12, 8 ) == "" );
        bimg::ImageMip mip;
        REQUIRE( GetMip( *image, 1, mip ) );
        CHECK( mip.m_width == 40 );
        CHECK( mip.m_height == 60 );
    }

    // The cap applies to the picture, whichever way it lies: 120x80 at 60 is 60x40, upright 40x60.
    {
        std::string error;
        ImagePtr image = Decode( rotated, 60, false, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_width == 40 );
        CHECK( image->m_height == 60 );
        const Texel upright[4] = { c, a, d, b };
        CHECK( QuadrantMismatch( *image, 0, upright, 12, 8 ) == "" );
    }

    // All eight orientations (EXIF: which side of the picture the stored first row and first
    // column are). Quadrants upright: top left, top right, bottom left, bottom right.
    struct Turn
    {
        int Orientation;
        bool Swaps;
        Texel Upright[4];
    };
    const Turn turns[] = {
        { 1, false, { a, b, c, d } },   // as stored
        { 2, false, { b, a, d, c } },   // mirrored left to right
        { 3, false, { d, c, b, a } },   // upside down
        { 4, false, { c, d, a, b } },   // mirrored top to bottom
        { 5, true, { a, c, b, d } },    // first row is the left side, first column the top
        { 6, true, { c, a, d, b } },    // first row is the right side, first column the top
        { 7, true, { d, b, c, a } },    // first row is the right side, first column the bottom
        { 8, true, { b, d, a, c } },    // first row is the left side, first column the bottom
    };
    for( const Turn& turn : turns )
    {
        CAPTURE( turn.Orientation );
        const std::vector<uint8_t> bytes = WithOrientation( rotated, static_cast<uint8_t>( turn.Orientation ) );
        REQUIRE_FALSE( bytes.empty() );
        std::string error;
        ImagePtr image = Decode( bytes, 0, false, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_width == ( turn.Swaps ? 80u : 120u ) );
        CHECK( image->m_height == ( turn.Swaps ? 120u : 80u ) );
        CHECK( QuadrantMismatch( *image, 0, turn.Upright, 12, 16 ) == "" );
    }

    // A value outside 1..8 is shown as stored.
    {
        const std::vector<uint8_t> bytes = WithOrientation( rotated, 9 );
        std::string error;
        ImagePtr image = Decode( bytes, 0, false, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_width == 120 );
        CHECK( QuadrantMismatch( *image, 0, kQuad, 12, 16 ) == "" );
    }

    // A big-endian block turns the picture the same way.
    {
        const std::vector<uint8_t> bytes = WithBigEndianExif( rotated, 6 );
        REQUIRE_FALSE( bytes.empty() );
        std::string error;
        ImagePtr image = Decode( bytes, 0, false, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_width == 80 );
        CHECK( image->m_height == 120 );
        const Texel upright[4] = { c, a, d, b };
        CHECK( QuadrantMismatch( *image, 0, upright, 12, 16 ) == "" );
    }
}


TEST_CASE( "Runtime images: Decode refuses broken, cut and oversized files with a reason" )
{
    // Nothing at all.
    {
        std::string error;
        CHECK( RI::Decode( nullptr, 0, 512, true, error ) == nullptr );
        CHECK_FALSE( error.empty() );
        error.clear();
        const uint8_t nothing = 0;
        CHECK( RI::Decode( &nothing, 0, 512, true, error ) == nullptr );
        CHECK_FALSE( error.empty() );
    }

    // The committed broken files: null, with a reason, and no crash.
    for( const char* name : { "Empty.png", "NotAnImage.png", "Truncated.jpg", "Truncated.png", "CutAtChunk.png", "HeaderOnly.jpg" } )
    {
        CAPTURE( name );
        for( const bool mips : { true, false } )
        {
            std::string error;
            ImagePtr image = Decode( ReadImage( name ), 512, mips, error );
            CHECK_FALSE( image );
            CHECK_FALSE( error.empty() );
        }
    }

    // A jpg cut anywhere fails: never a picture that is grey from the cut on.
    for( const char* name : { "Baseline.jpg", "Progressive.jpg", "Grey.jpg", "Rotated.jpg" } )
    {
        CAPTURE( name );
        const std::vector<uint8_t> whole = ReadImage( name );
        REQUIRE_FALSE( whole.empty() );
        int decoded = 0;
        int silent = 0;
        size_t firstDecoded = 0;
        for( size_t size = 1; size < whole.size(); ++size )
        {
            std::string error;
            ImagePtr image( RI::Decode( whole.data(), size, 512, false, error ) );
            if( image )
            {
                firstDecoded = decoded == 0 ? size : firstDecoded;
                ++decoded;
            }
            else if( error.empty() )
            {
                ++silent;
            }
        }
        CHECK_MESSAGE( decoded == 0, "a cut at " << firstDecoded << " of " << whole.size() << " bytes decoded" );
        CHECK( silent == 0 );
    }

    // A png cut anywhere before the end of its pixel data fails (its last 12 bytes are the end
    // chunk; a cut inside those has every texel, so there it may only decode the whole picture).
    for( const char* name : { "Rgb.png", "Rgba.png", "Palette.png", "Interlaced.png" } )
    {
        CAPTURE( name );
        const std::vector<uint8_t> whole = ReadImage( name );
        REQUIRE( whole.size() > 12 );
        std::string error;
        ImagePtr complete = Decode( whole, 512, false, error );
        REQUIRE_MESSAGE( complete, error );
        bimg::ImageMip completeMip;
        REQUIRE( GetMip( *complete, 0, completeMip ) );
        int decoded = 0;
        int silent = 0;
        int partial = 0;
        size_t firstDecoded = 0;
        for( size_t size = 1; size < whole.size(); ++size )
        {
            error.clear();
            ImagePtr image( RI::Decode( whole.data(), size, 512, false, error ) );
            if( !image )
            {
                silent += error.empty() ? 1 : 0;
                continue;
            }
            bimg::ImageMip mip;
            const bool same = image->m_width == complete->m_width && image->m_height == complete->m_height && GetMip( *image, 0, mip )
                && std::memcmp( mip.m_data, completeMip.m_data, static_cast<size_t>( complete->m_width ) * complete->m_height * 4 ) == 0;
            partial += same ? 0 : 1;
            if( size < whole.size() - 12 )
            {
                firstDecoded = decoded == 0 ? size : firstDecoded;
                ++decoded;
            }
        }
        CHECK_MESSAGE( decoded == 0, "a cut at " << firstDecoded << " of " << whole.size() << " bytes decoded" );
        CHECK( partial == 0 );
        CHECK( silent == 0 );
    }

    // A png whose data is damaged, not cut: its checksums catch it.
    {
        std::vector<uint8_t> damaged = ReadImage( "Rgb.png" );
        REQUIRE( damaged.size() > 100 );
        damaged[damaged.size() / 2] ^= 0x5A;
        std::string error;
        ImagePtr image = Decode( damaged, 512, false, error );
        CHECK_FALSE( image );
        CHECK_FALSE( error.empty() );
    }

    // A jpg damaged in the middle (bytes of its scan data changed, the end marker still there) has
    // no checksum to fail: it may decode, with the damage in the picture. All that is promised is
    // no crash, and a picture of the header's size if there is one.
    {
        struct Damaged
        {
            const char* Name;
            int Variants;
        };
        const Damaged damaged[] = { { "Baseline.jpg", 150 }, { "Progressive.jpg", 150 }, { "Grey.jpg", 100 }, { "Big.jpg", 24 } };
        uint32_t random = 0x2545F491u;
        auto next = [&random]() {
            random = random * 1664525u + 1013904223u;
            return random >> 8;
        };
        int decoded = 0;
        int refused = 0;
        for( const Damaged& entry : damaged )
        {
            CAPTURE( entry.Name );
            const std::vector<uint8_t> whole = ReadImage( entry.Name );
            const size_t scan = ScanDataStart( whole );
            REQUIRE( scan > 0 );
            REQUIRE( scan + 8 < whole.size() );
            RI::Header header;
            REQUIRE( RI::ReadHeader( whole.data(), whole.size(), header ) );
            uint32_t width = 0;
            uint32_t height = 0;
            RI::FitSize( header.Width, header.Height, 64, width, height );
            int wrongSize = 0;
            int silent = 0;
            for( int variant = 0; variant < entry.Variants; ++variant )
            {
                std::vector<uint8_t> bytes = whole;
                // One to four bytes of the scan data, anywhere before the end marker.
                const int flips = 1 + static_cast<int>( next() % 4 );
                for( int i = 0; i < flips; ++i )
                {
                    const size_t at = scan + next() % ( whole.size() - 2 - scan );
                    bytes[at] = static_cast<uint8_t>( bytes[at] ^ ( 1u + next() % 255u ) );
                }
                std::string error;
                ImagePtr image = Decode( bytes, 64, variant % 2 == 0, error );
                if( image )
                {
                    ++decoded;
                    wrongSize += ( image->m_width != width || image->m_height != height || image->m_format != bimg::TextureFormat::RGBA8 ) ? 1 : 0;
                }
                else
                {
                    ++refused;
                    silent += error.empty() ? 1 : 0;
                }
            }
            CHECK( wrongSize == 0 );
            CHECK( silent == 0 );
        }
        CHECK( decoded + refused == 424 );
        MESSAGE( "jpgs damaged in the middle: " << decoded << " decoded (with the damage), " << refused << " refused" );
    }

    // Oversized: a header that claims 9000x9000 is refused for its size (there is nothing behind
    // it to decode, and nothing that large is allocated to find out).
    {
        const std::vector<uint8_t> claim = PngHeaderClaiming( 9000, 9000 );
        std::string error;
        const auto start = std::chrono::steady_clock::now();
        ImagePtr image = Decode( claim, 512, true, error );
        const double took = Milliseconds( start, std::chrono::steady_clock::now() );
        CHECK_FALSE( image );
        CHECK_MESSAGE( error.find( "9000" ) != std::string::npos, "the reason should name the size: " << error );
        CHECK( took < 250.0 );  // 9000x9000 RGBA is 324 MB; decoding into that takes far longer

        // Either side over the limit, and an empty image.
        const uint32_t sizes[][2] = { { 8193, 16 }, { 16, 8193 }, { 0, 16 }, { 16, 0 }, { 0xFFFFFFFFu, 0xFFFFFFFFu }, { 65536, 65536 } };
        for( const auto& size : sizes )
        {
            CAPTURE( size[0] );
            CAPTURE( size[1] );
            error.clear();
            ImagePtr refused = Decode( PngHeaderClaiming( size[0], size[1] ), 512, true, error );
            CHECK_FALSE( refused );
            CHECK_FALSE( error.empty() );
        }
    }
    // A valid png one texel over the limit is refused; one at the limit loads (8192 is allowed).
    {
        std::string error;
        ImagePtr over = Decode( ReadImage( "Wide8193.png" ), 512, true, error );
        CHECK_FALSE( over );
        CHECK_MESSAGE( error.find( "8193" ) != std::string::npos, "the reason should name the size: " << error );
        error.clear();
        ImagePtr at = Decode( ReadImage( "Wide8192.png" ), 512, true, error );
        REQUIRE_MESSAGE( at, error );
        CHECK( at->m_width == 512 );
        CHECK( at->m_height == 1 );
    }
}


TEST_CASE( "Runtime images: Decode is safe on several threads at once" )
{
    const std::vector<uint8_t> bytes = ReadImage( "Big.jpg" );
    std::string error;
    ImagePtr reference = Decode( bytes, 200, true, error );
    REQUIRE_MESSAGE( reference, error );

    const int kThreads = 6;
    std::vector<ImagePtr> results( kThreads );
    std::vector<std::thread> threads;
    for( int i = 0; i < kThreads; ++i )
    {
        threads.emplace_back( [&bytes, &results, i] {
            for( int round = 0; round < 3; ++round )
            {
                std::string threadError;
                results[i] = ImagePtr( RI::Decode( bytes.data(), bytes.size(), 200, true, threadError ) );
            }
        } );
    }
    for( std::thread& thread : threads )
    {
        thread.join();
    }
    for( int i = 0; i < kThreads; ++i )
    {
        CAPTURE( i );
        REQUIRE( results[i] );
        REQUIRE( results[i]->m_size == reference->m_size );
        CHECK( std::memcmp( results[i]->m_data, reference->m_data, reference->m_size ) == 0 );
    }
}


TEST_CASE( "Runtime images: what a camera adds to a jpg doesn't confuse its size, end or orientation" )
{
    // Bytes after the end marker (cameras append previews and maker data): still the whole picture.
    {
        const std::vector<uint8_t> plain = ReadImage( "Baseline.jpg" );
        std::vector<uint8_t> appended = plain;
        for( int i = 0; i < 300; ++i )
        {
            appended.push_back( static_cast<uint8_t>( i % 200 ) );  // never 0xFF: no marker in it
        }
        RI::Header header;
        REQUIRE( RI::ReadHeader( appended.data(), appended.size(), header ) );
        CHECK( header.Complete );
        CHECK( header.Width == 240 );
        std::string error;
        ImagePtr image = Decode( appended, 0, false, error );
        REQUIRE_MESSAGE( image, error );
        ImagePtr reference = Decode( plain, 0, false, error );
        REQUIRE( reference );
        REQUIRE( image->m_size == reference->m_size );
        CHECK( std::memcmp( image->m_data, reference->m_data, reference->m_size ) == 0 );
    }

    // Rotated.jpg starts: FF D8, then the EXIF block (FF E1, its length, its bytes).
    const std::vector<uint8_t> rotated = ReadImage( "Rotated.jpg" );
    REQUIRE( rotated.size() > 40 );
    REQUIRE( rotated[2] == 0xFF );
    REQUIRE( rotated[3] == 0xE1 );
    const size_t blockEnd = 4 + ( ( static_cast<size_t>( rotated[4] ) << 8 ) | rotated[5] );
    REQUIRE( blockEnd < rotated.size() );
    const Texel upright[4] = { kQuad[2], kQuad[0], kQuad[3], kQuad[1] };

    // A thumbnail inside the EXIF block is a little jpg of its own, with its own start, frame
    // header (16x16 here) and end marker. None of that is the picture's.
    {
        const uint8_t thumbnail[] = { 0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x10, 0x00, 0x10, 0x01, 0x01, 0x11, 0x00, 0xFF, 0xD9 };
        const size_t length = blockEnd - 4 + sizeof( thumbnail );
        std::vector<uint8_t> bytes( rotated.begin(), rotated.begin() + 4 );
        bytes.push_back( static_cast<uint8_t>( length >> 8 ) );
        bytes.push_back( static_cast<uint8_t>( length & 0xFF ) );
        bytes.insert( bytes.end(), rotated.begin() + 6, rotated.begin() + static_cast<std::ptrdiff_t>( blockEnd ) );
        bytes.insert( bytes.end(), std::begin( thumbnail ), std::end( thumbnail ) );
        bytes.insert( bytes.end(), rotated.begin() + static_cast<std::ptrdiff_t>( blockEnd ), rotated.end() );

        RI::Header header;
        REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
        CHECK( header.Width == 120 );
        CHECK( header.Height == 80 );
        CHECK( static_cast<int>( header.Orientation ) == 6 );
        CHECK( header.Complete );
        std::string error;
        ImagePtr image = Decode( bytes, 0, false, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_width == 80 );
        CHECK( image->m_height == 120 );
        CHECK( QuadrantMismatch( *image, 0, upright, 12, 16 ) == "" );

        // Cut anywhere, the thumbnail's end marker never passes for the picture's.
        int complete = 0;
        int wrongSize = 0;
        int decoded = 0;
        for( size_t size = 1; size < bytes.size(); ++size )
        {
            RI::Header cut;
            if( RI::ReadHeader( bytes.data(), size, cut ) )
            {
                complete += cut.Complete ? 1 : 0;
                wrongSize += ( cut.Width != 120 || cut.Height != 80 ) ? 1 : 0;
            }
            ImagePtr partial( RI::Decode( bytes.data(), size, 0, false, error ) );
            decoded += partial ? 1 : 0;
        }
        CHECK( complete == 0 );
        CHECK( wrongSize == 0 );
        CHECK( decoded == 0 );
    }

    // A second block with the same marker that isn't EXIF (XMP), after the EXIF one or before it:
    // the orientation is still read.
    {
        const std::string xmp = std::string( "http://ns.adobe.com/xap/1.0/" ) + '\0' + "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>";
        std::vector<uint8_t> block = { 0xFF, 0xE1, static_cast<uint8_t>( ( xmp.size() + 2 ) >> 8 ), static_cast<uint8_t>( ( xmp.size() + 2 ) & 0xFF ) };
        block.insert( block.end(), xmp.begin(), xmp.end() );
        for( const size_t at : { blockEnd, static_cast<size_t>( 2 ) } )
        {
            CAPTURE( at );
            std::vector<uint8_t> bytes = rotated;
            bytes.insert( bytes.begin() + static_cast<std::ptrdiff_t>( at ), block.begin(), block.end() );
            RI::Header header;
            REQUIRE( RI::ReadHeader( bytes.data(), bytes.size(), header ) );
            CHECK( static_cast<int>( header.Orientation ) == 6 );
            CHECK( header.Width == 120 );
            CHECK( header.Complete );
            std::string error;
            ImagePtr image = Decode( bytes, 0, false, error );
            REQUIRE_MESSAGE( image, error );
            CHECK( image->m_width == 80 );
            CHECK( image->m_height == 120 );
            CHECK( QuadrantMismatch( *image, 0, upright, 12, 16 ) == "" );
        }
    }
}


TEST_CASE( "Runtime images: LoadRuntimeImage returns at once and the image arrives later" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    const std::set<std::string> committedBefore = ListFiles( ImageDir() );
    REQUIRE( committedBefore.size() >= 20 );

    struct Expected
    {
        const char* Name;
        int Width;
        int Height;
        int Mips;
    };
    // The default options: a 512 cap, mips.
    const Expected expected[] = { { "Rgb.png", 300, 200, 9 }, { "Baseline.jpg", 240, 160, 8 }, { "Big.jpg", 512, 384, 10 }, { "Rotated.jpg", 80, 120, 7 } };
    for( const Expected& entry : expected )
    {
        CAPTURE( entry.Name );
        const std::string file = ImagePath( entry.Name );
        const Path image( file );
        REQUIRE( image.Exists );

        SharedPtr<Texture> texture = guard.Keep( Texture::LoadRuntimeImage( image ) );
        REQUIRE( texture );
        CHECK( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->IsRuntimeImage() );
        CHECK( cache.GetPendingLoadCount() >= 1 );
        // The same request while it loads: the same texture, no second decode.
        const std::size_t pending = cache.GetPendingLoadCount();
        CHECK( Texture::LoadRuntimeImage( image ) == texture );
        CHECK( Texture::LoadRuntimeImage( Path( file ), RuntimeImageOptions() ) == texture );
        CHECK( cache.GetPendingLoadCount() <= pending );
        CHECK( texture->IsLoading() );

        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->IsRuntimeImage() );
        CHECK( texture->mWidth == entry.Width );
        CHECK( texture->mHeight == entry.Height );
        CHECK( static_cast<int>( texture->m_mips ) == entry.Mips );
        // No GPU in this test: the sizes are right, there is nothing to bind.
        CHECK_FALSE( bgfx::isValid( texture->TexHandle ) );
        CHECK( cache.GetPendingLoadCount() == 0 );

        // And after: still the one texture, not loading again.
        CHECK( Texture::LoadRuntimeImage( image ) == texture );
        CHECK_FALSE( texture->IsLoading() );
        CHECK( cache.GetCached( Path( Texture::MakeRuntimeImagePath( image ) ) ) == texture );
        CHECK( cache.GetCached( texture->GetPath() ) == texture );
        CHECK( texture->GetRuntimeImageOptions().MaxSize == 512 );
        CHECK( texture->GetRuntimeImageOptions().Mips );
        CHECK( texture->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Wrap );
        // Outside the project: the file's full path.
        CHECK( texture->GetRuntimeImageSource() == file );

        // Nothing was cooked, in this tools build either.
        CHECK( NothingCookedNextTo( file ) );
    }

    // A scratch image inside the project folder: the same, and its folder holds only the image.
    {
        const std::string file = Scratch::Copy( "Rgba.png", "Fresh.png" );
        SharedPtr<Texture> texture = guard.Load( file );
        REQUIRE( texture );
        CHECK( texture->IsLoading() );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 64 );
        CHECK( texture->mHeight == 48 );
        CHECK( static_cast<int>( texture->m_mips ) == 7 );
        CHECK( NothingCookedNextTo( file ) );
        CHECK( NothingCookedNextTo( std::filesystem::absolute( file ).generic_string() ) );
        CHECK( ListFiles( kScratch ).size() == 1 );
        // Its absolute spelling is the same file, so the same texture.
        CHECK( Texture::LoadRuntimeImage( Path( std::filesystem::absolute( file ).lexically_normal().generic_string() ) ) == texture );
        // Not under Assets: its full path.
        CHECK( texture->GetRuntimeImageSource() == Path( file ).FullPath );
    }

    // An empty path is the one request that gives nothing.
    CHECK( Texture::LoadRuntimeImage( Path() ) == nullptr );
    CHECK( Texture::LoadRuntimeImage( Path(), Options( 64 ) ) == nullptr );

    CHECK( ListFiles( ImageDir() ) == committedBefore );
}


TEST_CASE( "Runtime images: frames pump a load to its end, and a plain Get finishes it on the spot" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;

    // The engine's way: PumpAsyncLoads once a frame.
    for( const char* name : { "Rgb.png", "Big.jpg" } )
    {
        CAPTURE( name );
        const std::string file = Scratch::Copy( name, std::string( "Pumped_" ) + name );
        SharedPtr<Texture> texture = guard.Load( file, Options( 256 ) );
        REQUIRE( texture );
        CHECK( texture->IsLoading() );
        REQUIRE( PumpUntilLoaded( texture ) );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( std::max( texture->mWidth, texture->mHeight ) == 256 );
        CHECK( static_cast<int>( texture->m_mips ) == 9 );
        CHECK( cache.GetPendingLoadCount() == 0 );
        CHECK( NothingCookedNextTo( file ) );
    }

    // CompleteLoad and a synchronous Get both finish it now, still without a cook.
    {
        const std::string file = Scratch::Copy( "Grey.png", "Completed.png" );
        SharedPtr<Texture> texture = guard.Load( file );
        REQUIRE( texture );
        cache.CompleteLoad( texture );
        CHECK_FALSE( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 40 );
        CHECK( texture->mHeight == 30 );
        CHECK( NothingCookedNextTo( file ) );
    }
    {
        const std::string file = Scratch::Copy( "Baseline.jpg", "Got.jpg" );
        SharedPtr<Texture> pending = guard.Load( file );
        REQUIRE( pending );
        CHECK( pending->IsLoading() );
        SharedPtr<Texture> loaded = cache.Get<Texture>( Path( Texture::MakeRuntimeImagePath( Path( file ) ) ) );
        CHECK( loaded == pending );
        CHECK_FALSE( loaded->IsLoading() );
        CHECK_FALSE( loaded->HasLoadFailed() );
        CHECK( loaded->mWidth == 240 );
        CHECK( NothingCookedNextTo( file ) );
    }
    // A Get of a runtime image nobody asked for yet loads it there and then.
    {
        const std::string file = Scratch::Copy( "Palette.png", "GotFirst.png" );
        SharedPtr<Texture> loaded = guard.Keep( cache.Get<Texture>( Path( Texture::MakeRuntimeImagePath( Path( file ), Options( 16 ) ) ) ) );
        REQUIRE( loaded );
        CHECK_FALSE( loaded->IsLoading() );
        CHECK_FALSE( loaded->HasLoadFailed() );
        CHECK( loaded->IsRuntimeImage() );
        CHECK( loaded->mWidth == 16 );
        CHECK( loaded->mHeight == 16 );
        CHECK( static_cast<int>( loaded->m_mips ) == 5 );
        CHECK( Texture::LoadRuntimeImage( Path( file ), Options( 16 ) ) == loaded );
        CHECK( NothingCookedNextTo( file ) );
    }
    CHECK( ListFiles( kScratch ).size() == 5 );
}


TEST_CASE( "Runtime images: other options are other textures; a cap of 0 and one over the limit are the same" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    CacheGuard guard;
    const std::string file = ImagePath( "Big.jpg" );

    SharedPtr<Texture> standard = guard.Load( file );
    SharedPtr<Texture> small = guard.Load( file, Options( 100 ) );
    SharedPtr<Texture> flat = guard.Load( file, Options( 512, false ) );
    SharedPtr<Texture> clamped = guard.Load( file, Options( 512, true, Moonlight::WrapMode::Clamp ) );
    SharedPtr<Texture> mirrored = guard.Load( file, Options( 512, true, Moonlight::WrapMode::Mirror ) );
    SharedPtr<Texture> decal = guard.Load( file, Options( 512, true, Moonlight::WrapMode::Decal ) );
    SharedPtr<Texture> flatClamped = guard.Load( file, Options( 100, false, Moonlight::WrapMode::Clamp ) );
    SharedPtr<Texture> whole = guard.Load( file, Options( 0 ) );
    SharedPtr<Texture> over = guard.Load( file, Options( 5000 ) );
    SharedPtr<Texture> limit = guard.Load( file, Options( 4096 ) );
    const std::vector<SharedPtr<Texture>> all = { standard, small, flat, clamped, mirrored, decal, flatClamped, whole };
    for( size_t i = 0; i < all.size(); ++i )
    {
        REQUIRE( all[i] );
        CHECK( all[i]->IsLoading() );
        for( size_t j = i + 1; j < all.size(); ++j )
        {
            CAPTURE( i );
            CAPTURE( j );
            CHECK( all[i] != all[j] );
        }
    }
    // 0, the limit itself and anything over it all mean the limit: one texture.
    CHECK( over == whole );
    CHECK( limit == whole );
    // The explicit default is the default.
    CHECK( Texture::LoadRuntimeImage( Path( file ), Options( 512, true, Moonlight::WrapMode::Wrap ) ) == standard );
    CHECK( Texture::LoadRuntimeImage( Path( file ), Options( RI::kDefaultMaxSize ) ) == standard );

    cache.WaitForAsyncLoads();
    for( const SharedPtr<Texture>& texture : all )
    {
        CHECK_FALSE( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
    }
    CHECK( standard->mWidth == 512 );
    CHECK( standard->mHeight == 384 );
    CHECK( static_cast<int>( standard->m_mips ) == 10 );
    CHECK( small->mWidth == 100 );
    CHECK( small->mHeight == 75 );
    CHECK( static_cast<int>( small->m_mips ) == 7 );
    CHECK( flat->mWidth == 512 );
    CHECK( flat->mHeight == 384 );
    CHECK( static_cast<int>( flat->m_mips ) == 1 );
    CHECK( flatClamped->mWidth == 100 );
    CHECK( static_cast<int>( flatClamped->m_mips ) == 1 );
    // Never enlarged: its own 1024x768.
    CHECK( whole->mWidth == 1024 );
    CHECK( whole->mHeight == 768 );
    CHECK( static_cast<int>( whole->m_mips ) == 11 );

    // Each remembers what it was asked for, and samples that way.
    CHECK( small->GetRuntimeImageOptions().MaxSize == 100 );
    CHECK_FALSE( flat->GetRuntimeImageOptions().Mips );
    CHECK( clamped->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Clamp );
    CHECK( mirrored->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Mirror );
    CHECK( decal->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Decal );
    CHECK( flatClamped->GetRuntimeImageOptions().MaxSize == 100 );
    CHECK_FALSE( flatClamped->GetRuntimeImageOptions().Mips );
    CHECK( flatClamped->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Clamp );
    const uint64_t clampFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    const uint64_t mirrorFlags = BGFX_SAMPLER_U_MIRROR | BGFX_SAMPLER_V_MIRROR;
    CHECK( ( standard->m_flags & ( clampFlags | mirrorFlags ) ) == 0 );
    CHECK( ( clamped->m_flags & ( clampFlags | mirrorFlags ) ) == clampFlags );
    CHECK( ( mirrored->m_flags & ( clampFlags | mirrorFlags ) ) == mirrorFlags );
    CHECK( ( flatClamped->m_flags & ( clampFlags | mirrorFlags ) ) == clampFlags );

    // They all read the one file.
    for( const SharedPtr<Texture>& texture : all )
    {
        CHECK( texture->GetRuntimeImageSource() == file );
    }
    CHECK( NothingCookedNextTo( file ) );
}


TEST_CASE( "Runtime images: the hardware upload cap applies on top of the image's own" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    struct UploadSizeGuard
    {
        uint32_t Saved = Texture::GetMaxUploadSize();
        ~UploadSizeGuard() { Texture::SetMaxUploadSize( Saved ); }
    } uploadSize;

    // "Bigger mipped textures upload from the first mip that fits and report that size."
    Texture::SetMaxUploadSize( 128 );
    SharedPtr<Texture> mipped = guard.Load( Scratch::Copy( "Big.jpg", "Capped.jpg" ) );
    SharedPtr<Texture> under = guard.Load( Scratch::Copy( "Big.jpg", "Under.jpg" ), Options( 100 ) );
    cache.WaitForAsyncLoads();
    REQUIRE( mipped );
    REQUIRE( under );
    CHECK_FALSE( mipped->HasLoadFailed() );
    CHECK( mipped->mWidth == 128 );
    CHECK( mipped->mHeight == 96 );
    CHECK( static_cast<int>( mipped->m_mips ) == 8 );
    // The image's own cap is the smaller one here.
    CHECK( under->mWidth == 100 );
    CHECK( under->mHeight == 75 );
}


TEST_CASE( "Runtime images: cache paths carry the options and split back into them" )
{
    Scratch scratch;
    TempRoot root( Scratch::File( "Root" ) );
    WriteFile( root.File( "Assets/RuntimeImageTest/Cover.jpg" ), ReadImage( "Baseline.jpg" ) );
    const Path project( "Assets/RuntimeImageTest/Cover.jpg" );
    REQUIRE( project.Exists );
    const Path outside( ImagePath( "Rgb.png" ) );
    REQUIRE( outside.Exists );

    // The image's path plus "#image-<MaxSize>" and what differs from the defaults.
    const auto endsWith = []( const std::string& InText, const std::string& InEnd ) {
        return InText.size() >= InEnd.size() && InText.compare( InText.size() - InEnd.size(), InEnd.size(), InEnd ) == 0;
    };
    CHECK( Path( Texture::MakeRuntimeImagePath( project ) ).GetLocalPathString() == "Assets/RuntimeImageTest/Cover.jpg#image-512" );
    CHECK( Path( Texture::MakeRuntimeImagePath( project, Options( 512, true, Moonlight::WrapMode::Clamp ) ) ).GetLocalPathString() == "Assets/RuntimeImageTest/Cover.jpg#image-512-clamp" );
    CHECK( endsWith( Texture::MakeRuntimeImagePath( project, Options( 64, false ) ), "Cover.jpg#image-64-nomips" ) );
    CHECK( endsWith( Texture::MakeRuntimeImagePath( project, Options( 0 ) ), "Cover.jpg#image-4096" ) );
    CHECK( Texture::MakeRuntimeImagePath( project, Options( 0 ) ) == Texture::MakeRuntimeImagePath( project, Options( 5000 ) ) );
    CHECK( Texture::MakeRuntimeImagePath( project, Options( 0 ) ) == Texture::MakeRuntimeImagePath( project, Options( 4096 ) ) );
    CHECK( Texture::MakeRuntimeImagePath( project ) == Texture::MakeRuntimeImagePath( project, RuntimeImageOptions() ) );

    // Every combination splits back into the image and its options, and no two share a path.
    std::set<std::string> paths;
    int combinations = 0;
    for( const Path* image : { &project, &outside } )
    {
        for( const uint32_t maxSize : { 1u, 64u, 100u, 512u, 4096u } )
        {
            for( const bool mips : { true, false } )
            {
                for( const Moonlight::WrapMode wrap : { Moonlight::WrapMode::Clamp, Moonlight::WrapMode::Decal, Moonlight::WrapMode::Wrap, Moonlight::WrapMode::Mirror } )
                {
                    CAPTURE( image->FullPath );
                    CAPTURE( maxSize );
                    CAPTURE( mips );
                    CAPTURE( static_cast<int>( wrap ) );
                    const std::string path = Texture::MakeRuntimeImagePath( *image, Options( maxSize, mips, wrap ) );
                    CHECK( paths.insert( path ).second );
                    ++combinations;

                    std::string parsedImage;
                    RuntimeImageOptions parsed;
                    bool outsideProject = image == &project;
                    REQUIRE( Texture::ParseRuntimeImagePath( path, parsedImage, parsed, &outsideProject ) );
                    CHECK( parsed.MaxSize == maxSize );
                    CHECK( parsed.Mips == mips );
                    CHECK( parsed.Wrap == wrap );
                    CHECK( Path( parsedImage ).FullPath == image->FullPath );
                    CHECK( outsideProject == ( image == &outside ) );
                    // The last argument is optional.
                    std::string again;
                    RuntimeImageOptions againOptions;
                    CHECK( Texture::ParseRuntimeImagePath( path, again, againOptions ) );
                    CHECK( again == parsedImage );

                    // The cache's spelling of it splits the same way.
                    const std::string local = Path( path ).GetLocalPathString();
                    REQUIRE( Texture::ParseRuntimeImagePath( local, parsedImage, parsed ) );
                    CHECK( parsed.MaxSize == maxSize );
                    CHECK( parsed.Mips == mips );
                    CHECK( parsed.Wrap == wrap );
                }
            }
        }
    }
    CHECK( paths.size() == static_cast<size_t>( combinations ) );

    // Hand-written, as a material's JSON would have it.
    {
        std::string image;
        RuntimeImageOptions options;
        REQUIRE( Texture::ParseRuntimeImagePath( "Assets/Art/Cover.jpg#image-512-clamp", image, options ) );
        CHECK( image == "Assets/Art/Cover.jpg" );
        CHECK( options.MaxSize == 512 );
        CHECK( options.Mips );
        CHECK( options.Wrap == Moonlight::WrapMode::Clamp );
        REQUIRE( Texture::ParseRuntimeImagePath( "user://Covers/Album.png#image-256-mirror-nomips", image, options ) );
        CHECK( image == "user://Covers/Album.png" );
        CHECK( options.MaxSize == 256 );
        CHECK_FALSE( options.Mips );
        CHECK( options.Wrap == Moonlight::WrapMode::Mirror );
        CHECK_FALSE( options.Premultiply );
        // Premultiplied (what the game UI asks for) is its own texture, spelled last.
        REQUIRE( Texture::ParseRuntimeImagePath( "Assets/Art/Cover.png#image-128-clamp-premul", image, options ) );
        CHECK( image == "Assets/Art/Cover.png" );
        CHECK( options.Premultiply );
        CHECK( options.Wrap == Moonlight::WrapMode::Clamp );
        {
            RuntimeImageOptions premultiplied;
            premultiplied.MaxSize = 128;
            premultiplied.Mips = false;
            premultiplied.Premultiply = true;
            const std::string made = Texture::MakeRuntimeImagePath( Path( "Assets/Art/Cover.png" ), premultiplied );
            CHECK( made.size() > 24 );
            CHECK( made.find( "#image-128-nomips-premul" ) != std::string::npos );
        }
        // A folder that looks like the marker doesn't confuse it.
        REQUIRE( Texture::ParseRuntimeImagePath( "Assets/A#image-/B.png#image-64", image, options ) );
        CHECK( image == "Assets/A#image-/B.png" );
        CHECK( options.MaxSize == 64 );
        // Sizes out of range mean the limit.
        REQUIRE( Texture::ParseRuntimeImagePath( "Assets/A.png#image-0", image, options ) );
        CHECK( options.MaxSize == 4096 );
        REQUIRE( Texture::ParseRuntimeImagePath( "Assets/A.png#image-9999", image, options ) );
        CHECK( options.MaxSize == 4096 );
    }

    // Any other path isn't one, and leaves no half answer to trip over.
    for( const char* other : { "Assets/A.png", "Assets/A#image-/B.png", "x#image-abc", "", "Assets/A.png#image-", "Assets/A.png#image", "Assets/A.png#image-clamp",
        "Assets/Tree.mtree#bark-color", "Assets/A.png#image--64", "Assets/A.png#image-64x64", "Assets/A.png.dds" } )
    {
        CAPTURE( other );
        std::string image = "untouched";
        RuntimeImageOptions options;
        bool outsideProject = false;
        CHECK_FALSE( Texture::ParseRuntimeImagePath( other, image, options, &outsideProject ) );
        CHECK( Texture( Path( other ) ).IsRuntimeImage() == false );
    }
}


TEST_CASE( "Runtime images: loading the cache path as a texture is the same request" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    TempRoot root( Scratch::File( "Root" ) );
    CacheGuard guard;
    WriteFile( root.File( "Assets/RuntimeImageTest/Named.jpg" ), ReadImage( "Baseline.jpg" ) );

    // What a material's JSON does: a plain texture load of "<image>#image-64".
    SharedPtr<Texture> named = guard.Keep( cache.GetAsync<Moonlight::Texture>( Path( "Assets/RuntimeImageTest/Named.jpg#image-64" ) ) );
    REQUIRE( named );
    CHECK( named->IsRuntimeImage() );
    CHECK( named->IsLoading() );
    SharedPtr<Texture> requested = Texture::LoadRuntimeImage( Path( "Assets/RuntimeImageTest/Named.jpg" ), Options( 64 ) );
    CHECK( requested == named );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( named->HasLoadFailed() );
    CHECK( named->mWidth == 64 );
    CHECK( named->mHeight == 43 );      // 160 * 64 / 240 = 42.67
    CHECK( named->GetRuntimeImageOptions().MaxSize == 64 );
    CHECK( named->GetRuntimeImageSource() == "Assets/RuntimeImageTest/Named.jpg" );

    // The other way round, with an option in the name.
    SharedPtr<Texture> first = guard.Load( "Assets/RuntimeImageTest/Named.jpg", Options( 32, false ) );
    REQUIRE( first );
    SharedPtr<Texture> byName = guard.Keep( cache.GetAsync<Moonlight::Texture>( Path( "Assets/RuntimeImageTest/Named.jpg#image-32-nomips" ) ) );
    CHECK( byName == first );
    SharedPtr<Texture> clamped = guard.Load( "Assets/RuntimeImageTest/Named.jpg", Options( 512, true, Moonlight::WrapMode::Clamp ) );
    REQUIRE( clamped );
    SharedPtr<Texture> clampedByName = guard.Keep( cache.GetAsync<Moonlight::Texture>( Path( "Assets/RuntimeImageTest/Named.jpg#image-512-clamp" ) ) );
    CHECK( clampedByName == clamped );
    cache.WaitForAsyncLoads();
    CHECK( first->mWidth == 32 );
    CHECK( static_cast<int>( first->m_mips ) == 1 );
    CHECK( clamped->mWidth == 240 );
    CHECK( clamped->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Clamp );

    // Only MakeRuntimeImagePath's exact spelling is the same cached texture. Another word order,
    // or a size of 0 where it writes 4096, loads the same pixels as a second texture.
    {
        SharedPtr<Texture> both = guard.Load( "Assets/RuntimeImageTest/Named.jpg", Options( 48, false, Moonlight::WrapMode::Clamp ) );
        SharedPtr<Texture> swapped = guard.Keep( cache.GetAsync<Moonlight::Texture>( Path( "Assets/RuntimeImageTest/Named.jpg#image-48-nomips-clamp" ) ) );
        REQUIRE( both );
        REQUIRE( swapped );
        CHECK( swapped != both );
        CHECK( cache.GetCached( Path( "Assets/RuntimeImageTest/Named.jpg#image-48-clamp-nomips" ) ) == both );
        SharedPtr<Texture> limit = guard.Load( "Assets/RuntimeImageTest/Named.jpg", Options( 0 ) );
        SharedPtr<Texture> zero = guard.Keep( cache.GetAsync<Moonlight::Texture>( Path( "Assets/RuntimeImageTest/Named.jpg#image-0" ) ) );
        REQUIRE( limit );
        REQUIRE( zero );
        CHECK( zero != limit );
        CHECK( cache.GetCached( Path( "Assets/RuntimeImageTest/Named.jpg#image-4096" ) ) == limit );
        cache.WaitForAsyncLoads();
        // The same pixels' worth either way: size, mips, options.
        CHECK_FALSE( both->HasLoadFailed() );
        CHECK_FALSE( swapped->HasLoadFailed() );
        CHECK( both->mWidth == 48 );
        CHECK( both->mHeight == 32 );
        CHECK( swapped->mWidth == both->mWidth );
        CHECK( swapped->mHeight == both->mHeight );
        CHECK( static_cast<int>( both->m_mips ) == 1 );
        CHECK( static_cast<int>( swapped->m_mips ) == 1 );
        CHECK( swapped->GetRuntimeImageOptions().Wrap == Moonlight::WrapMode::Clamp );
        CHECK_FALSE( swapped->GetRuntimeImageOptions().Mips );
        CHECK( swapped->GetRuntimeImageSource() == both->GetRuntimeImageSource() );
        CHECK_FALSE( limit->HasLoadFailed() );
        CHECK_FALSE( zero->HasLoadFailed() );
        CHECK( limit->mWidth == 240 );
        CHECK( limit->mHeight == 160 );
        CHECK( zero->mWidth == limit->mWidth );
        CHECK( zero->mHeight == limit->mHeight );
        CHECK( static_cast<int>( zero->m_mips ) == static_cast<int>( limit->m_mips ) );
        CHECK( zero->GetRuntimeImageOptions().MaxSize == limit->GetRuntimeImageOptions().MaxSize );
    }

    // For a file outside the project, the path MakeRuntimeImagePath gives is the one to store.
    const Path outside( ImagePath( "Grey.png" ) );
    SharedPtr<Texture> outsideTexture = guard.Keep( Texture::LoadRuntimeImage( outside, Options( 20 ) ) );
    REQUIRE( outsideTexture );
    SharedPtr<Texture> outsideByName = cache.GetAsync<Moonlight::Texture>( Path( Texture::MakeRuntimeImagePath( outside, Options( 20 ) ) ) );
    CHECK( outsideByName == outsideTexture );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( outsideTexture->HasLoadFailed() );
    CHECK( outsideTexture->mWidth == 20 );
    CHECK( outsideTexture->mHeight == 15 );
    CHECK( NothingCookedNextTo( root.File( "Assets/RuntimeImageTest/Named.jpg" ) ) );
    CHECK( NothingCookedNextTo( outside.FullPath ) );
}


TEST_CASE( "Runtime images: a project path and the absolute path of the same file are one texture" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    TempRoot root( Scratch::File( "Root" ) );
    CacheGuard guard;
    const std::string absolute = root.File( "Assets/RuntimeImageTest/Cover.jpg" );
    WriteFile( absolute, ReadImage( "Baseline.jpg" ) );

    const Path logical( "Assets/RuntimeImageTest/Cover.jpg" );
    REQUIRE( logical.Exists );
    SharedPtr<Texture> texture = guard.Keep( Texture::LoadRuntimeImage( logical ) );
    REQUIRE( texture );
    CHECK( texture->IsLoading() );
    CHECK( texture->GetRuntimeImageSource() == "Assets/RuntimeImageTest/Cover.jpg" );
    // The absolute spelling, while it loads and after.
    CHECK( Texture::LoadRuntimeImage( Path( absolute ) ) == texture );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->IsLoading() );
    CHECK_FALSE( texture->HasLoadFailed() );
    CHECK( texture->mWidth == 240 );
    CHECK( texture->mHeight == 160 );
    CHECK( Texture::LoadRuntimeImage( Path( absolute ) ) == texture );
    CHECK( Texture::LoadRuntimeImage( logical ) == texture );
    CHECK( texture->GetRuntimeImageSource() == "Assets/RuntimeImageTest/Cover.jpg" );
    CHECK( cache.GetCached( Path( Texture::MakeRuntimeImagePath( logical ) ) ) == texture );
    CHECK( cache.GetCached( Path( Texture::MakeRuntimeImagePath( Path( absolute ) ) ) ) == texture );
    CHECK( NothingCookedNextTo( absolute ) );

    // Asked by its absolute path first, then by its project path.
    const std::string second = root.File( "Assets/RuntimeImageTest/Second.png" );
    WriteFile( second, ReadImage( "Rgb.png" ) );
    SharedPtr<Texture> byAbsolute = guard.Keep( Texture::LoadRuntimeImage( Path( second ), Options( 64 ) ) );
    REQUIRE( byAbsolute );
    CHECK( Texture::LoadRuntimeImage( Path( "Assets/RuntimeImageTest/Second.png" ), Options( 64 ) ) == byAbsolute );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( byAbsolute->HasLoadFailed() );
    CHECK( byAbsolute->mWidth == 64 );
    CHECK( byAbsolute->mHeight == 43 );
    CHECK( byAbsolute->GetRuntimeImageSource() == "Assets/RuntimeImageTest/Second.png" );

    // user:// is a project path too.
    VFS::Get().SetUserRoot( std::filesystem::absolute( Scratch::File( "User" ) ).lexically_normal().generic_string() );
    const std::string userFile = VFS::Get().GetUserRoot() + "/Covers/Album.png";
    WriteFile( userFile, ReadImage( "Rgba.png" ) );
    const Path userPath( "user://Covers/Album.png" );
    REQUIRE( userPath.Exists );
    SharedPtr<Texture> userTexture = guard.Keep( Texture::LoadRuntimeImage( userPath ) );
    REQUIRE( userTexture );
    CHECK( userTexture->IsLoading() );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( userTexture->HasLoadFailed() );
    CHECK( userTexture->mWidth == 64 );
    CHECK( userTexture->mHeight == 48 );
    CHECK( Texture::LoadRuntimeImage( userPath ) == userTexture );
    // No "Assets/..." spelling: its full path.
    CHECK( userTexture->GetRuntimeImageSource() == userPath.FullPath );
    CHECK( NothingCookedNextTo( userFile ) );
}


TEST_CASE( "Runtime images: a file outside the project is never taken for a project file with the same tail" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    TempRoot root( Scratch::File( "Root" ) );
    CacheGuard guard;
    // In the project: 240x160.
    WriteFile( root.File( "Assets/RuntimeImageTest/Cover.jpg" ), ReadImage( "Baseline.jpg" ) );
    // Outside it, with the same "Assets/..." tail: 120x80, and a second folder with 80x120.
    const std::filesystem::path outsideRoot = std::filesystem::temp_directory_path() / "MitchRuntimeImageTest";
    struct RemoveOutside
    {
        std::filesystem::path Folder;
        ~RemoveOutside()
        {
            std::error_code error;
            std::filesystem::remove_all( Folder, error );
        }
    } removeOutside{ outsideRoot };
    std::error_code error;
    std::filesystem::remove_all( outsideRoot, error );
    const std::string outsideFile = ( outsideRoot / "A" / "Assets" / "RuntimeImageTest" / "Cover.jpg" ).generic_string();
    const std::string otherFile = ( outsideRoot / "B" / "Assets" / "RuntimeImageTest" / "Cover.jpg" ).generic_string();
    const std::string looseFile = ( outsideRoot / "Loose" / "Cover.jpg" ).generic_string();
    WriteFile( outsideFile, ReadImage( "Grey.jpg" ) );
    WriteFile( otherFile, ReadImage( "Rotated.jpg" ) );
    WriteFile( looseFile, ReadImage( "Rgba.png" ) );      // a png behind a .jpg name: the bytes decide

    SUBCASE( "the project's file first" )
    {
        SharedPtr<Texture> project = guard.Load( "Assets/RuntimeImageTest/Cover.jpg" );
        SharedPtr<Texture> outside = guard.Load( outsideFile );
        SharedPtr<Texture> other = guard.Load( otherFile );
        REQUIRE( project );
        REQUIRE( outside );
        REQUIRE( other );
        CHECK( outside != project );
        CHECK( other != project );
        CHECK( other != outside );
        cache.WaitForAsyncLoads();
        CHECK( project->mWidth == 240 );
        CHECK( project->mHeight == 160 );
        CHECK_FALSE( outside->HasLoadFailed() );
        CHECK( outside->mWidth == 120 );
        CHECK( outside->mHeight == 80 );
        CHECK_FALSE( other->HasLoadFailed() );
        CHECK( other->mWidth == 80 );
        CHECK( other->mHeight == 120 );
        CHECK( project->GetRuntimeImageSource() == "Assets/RuntimeImageTest/Cover.jpg" );
        CHECK( outside->GetRuntimeImageSource() == outsideFile );
        CHECK( other->GetRuntimeImageSource() == otherFile );
        // Each is found again by its own path.
        CHECK( Texture::LoadRuntimeImage( Path( outsideFile ) ) == outside );
        CHECK( Texture::LoadRuntimeImage( Path( otherFile ) ) == other );
        CHECK( Texture::LoadRuntimeImage( Path( "Assets/RuntimeImageTest/Cover.jpg" ) ) == project );
        CHECK( cache.GetCached( Path( Texture::MakeRuntimeImagePath( Path( outsideFile ) ) ) ) == outside );
    }

    SUBCASE( "the outside file first" )
    {
        SharedPtr<Texture> outside = guard.Load( outsideFile );
        SharedPtr<Texture> project = guard.Load( "Assets/RuntimeImageTest/Cover.jpg" );
        REQUIRE( project );
        REQUIRE( outside );
        CHECK( outside != project );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( outside->HasLoadFailed() );
        CHECK( outside->mWidth == 120 );
        CHECK( outside->mHeight == 80 );
        CHECK( project->mWidth == 240 );
        CHECK( project->mHeight == 160 );
    }

    SUBCASE( "the tail names nothing in the project" )
    {
        std::filesystem::remove( root.File( "Assets/RuntimeImageTest/Cover.jpg" ) );
        SharedPtr<Texture> outside = guard.Load( outsideFile );
        REQUIRE( outside );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( outside->HasLoadFailed() );
        CHECK( outside->mWidth == 120 );
        CHECK( outside->GetRuntimeImageSource() == outsideFile );
        // The project gets such a file later: still two textures.
        WriteFile( root.File( "Assets/RuntimeImageTest/Cover.jpg" ), ReadImage( "Baseline.jpg" ) );
        SharedPtr<Texture> project = guard.Load( "Assets/RuntimeImageTest/Cover.jpg" );
        REQUIRE( project );
        CHECK( project != outside );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( project->HasLoadFailed() );
        CHECK( project->mWidth == 240 );
        CHECK( Texture::LoadRuntimeImage( Path( outsideFile ) ) == outside );
    }

    SUBCASE( "no Assets folder in its path at all" )
    {
        SharedPtr<Texture> loose = guard.Load( looseFile, Options( 32 ) );
        REQUIRE( loose );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( loose->HasLoadFailed() );
        CHECK( loose->mWidth == 32 );
        CHECK( loose->mHeight == 24 );
        CHECK( loose->GetRuntimeImageSource() == looseFile );
        CHECK( Texture::LoadRuntimeImage( Path( looseFile ), Options( 32 ) ) == loose );
    }

    guard.Release();
    CHECK( NothingCookedNextTo( outsideFile ) );
    CHECK( NothingCookedNextTo( otherFile ) );
    CHECK( NothingCookedNextTo( looseFile ) );
    CHECK( ListFiles( outsideRoot.generic_string() ).size() == 3 );
}


TEST_CASE( "Runtime images: file names with spaces, quotes and '#' load like any other" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    // What downloaded covers and players' own files are called.
    const std::string live = Scratch::Copy( "Baseline.jpg", "What's My Age Again #1 (live).jpg" );
    const std::string dotted = Scratch::Copy( "Rgb.png", "cover.final.v2.PNG" );
    const std::string bare = Scratch::Copy( "Grey.jpg", "Folder #2/cover" );     // no extension: the bytes decide
    SharedPtr<Texture> liveTexture = guard.Load( live );
    SharedPtr<Texture> dottedTexture = guard.Load( dotted, Options( 64 ) );
    SharedPtr<Texture> bareTexture = guard.Load( bare );
    REQUIRE( liveTexture );
    REQUIRE( dottedTexture );
    REQUIRE( bareTexture );
    CHECK( liveTexture != bareTexture );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( liveTexture->HasLoadFailed() );
    CHECK( liveTexture->mWidth == 240 );
    CHECK( liveTexture->mHeight == 160 );
    CHECK_FALSE( dottedTexture->HasLoadFailed() );
    CHECK( dottedTexture->mWidth == 64 );
    CHECK( dottedTexture->mHeight == 43 );
    CHECK_FALSE( bareTexture->HasLoadFailed() );
    CHECK( bareTexture->mWidth == 120 );
    CHECK( bareTexture->mHeight == 80 );
    CHECK( Texture::LoadRuntimeImage( Path( live ) ) == liveTexture );
    CHECK( Texture::LoadRuntimeImage( Path( bare ) ) == bareTexture );
    CHECK( cache.GetCached( Path( Texture::MakeRuntimeImagePath( Path( live ) ) ) ) == liveTexture );
    std::string image;
    RuntimeImageOptions options;
    REQUIRE( Texture::ParseRuntimeImagePath( Texture::MakeRuntimeImagePath( Path( live ), Options( 64 ) ), image, options ) );
    CHECK( Path( image ).FullPath == Path( live ).FullPath );
    CHECK( options.MaxSize == 64 );

    // The file watcher telling the cache that the image changed cooks nothing either (a runtime
    // image is picked up with ReloadAsync), and leaves the texture as it is.
    const std::vector<std::string> changed = { Path( live ).FullPath, Path( dotted ).FullPath };
    CHECK_NOTHROW( cache.OnFilesChanged( changed ) );
    CHECK_NOTHROW( cache.WaitForReimports() );
    CHECK_FALSE( liveTexture->HasLoadFailed() );
    CHECK( liveTexture->mWidth == 240 );
    CHECK( ListFiles( kScratch ).size() == 3 );
}


TEST_CASE( "Runtime images: a file or folder with \"Assets\" in its name still loads its own image" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    TempRoot root( Scratch::File( "Root" ) );
    CacheGuard guard;

    // A file name with the word in it, in the project folder (by its relative path).
    SUBCASE( "a file name in the project folder" )
    {
        const std::string file = std::filesystem::absolute( Scratch::File( "My Assets Cover.jpg" ) ).lexically_normal().generic_string();
        WriteFile( file, ReadImage( "Grey.jpg" ) );
        const Path relative( Scratch::File( "My Assets Cover.jpg" ) );
        REQUIRE( relative.Exists );
        SharedPtr<Texture> texture = guard.Keep( Texture::LoadRuntimeImage( relative ) );
        REQUIRE( texture );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 120 );
        CHECK( texture->mHeight == 80 );
        // Not under the project's Assets: its full path, whatever the name has in it.
        CHECK( texture->GetRuntimeImageSource() == file );
    }

    // A song called that, under the project's Assets folder.
    SUBCASE( "a file name under the project's Assets" )
    {
        WriteFile( root.File( "Assets/RuntimeImageTest/Stolen Assets.png" ), ReadImage( "Rgb.png" ) );
        const Path logical( "Assets/RuntimeImageTest/Stolen Assets.png" );
        REQUIRE( logical.Exists );
        SharedPtr<Texture> texture = guard.Keep( Texture::LoadRuntimeImage( logical ) );
        REQUIRE( texture );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 300 );
        CHECK( texture->mHeight == 200 );
        // The cache's local spelling starts at the last "Assets" (here the file's own name), which
        // doesn't name this file: it is tagged and read by its full path.
        CHECK( texture->GetRuntimeImageSource() == logical.FullPath );
        CHECK( Texture::MakeRuntimeImagePath( logical ).find( "-h" ) != std::string::npos );
    }

    // Two packs that each bring a folder called Assets: two images, two textures.
    SUBCASE( "nested Assets folders" )
    {
        WriteFile( root.File( "Assets/RuntimeImageTest/PackA/Assets/Cover.png" ), ReadImage( "Rgb.png" ) );
        WriteFile( root.File( "Assets/RuntimeImageTest/PackB/Assets/Cover.png" ), ReadImage( "Rgba.png" ) );
        const Path a( "Assets/RuntimeImageTest/PackA/Assets/Cover.png" );
        const Path b( "Assets/RuntimeImageTest/PackB/Assets/Cover.png" );
        REQUIRE( a.Exists );
        REQUIRE( b.Exists );
        SharedPtr<Texture> first = guard.Keep( Texture::LoadRuntimeImage( a ) );
        SharedPtr<Texture> second = guard.Keep( Texture::LoadRuntimeImage( b ) );
        REQUIRE( first );
        REQUIRE( second );
        CHECK( first != second );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( first->HasLoadFailed() );
        CHECK( first->mWidth == 300 );
        CHECK( first->mHeight == 200 );
        CHECK_FALSE( second->HasLoadFailed() );
        CHECK( second->mWidth == 64 );
        CHECK( second->mHeight == 48 );
        // Both local spellings are "Assets/Cover.png": each is tagged and read by its full path.
        CHECK( first->GetRuntimeImageSource() == a.FullPath );
        CHECK( second->GetRuntimeImageSource() == b.FullPath );
        CHECK( Texture::MakeRuntimeImagePath( a ) != Texture::MakeRuntimeImagePath( b ) );
    }
}


TEST_CASE( "Runtime images: missing and broken files fail without throwing" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    const std::set<std::string> committedBefore = ListFiles( ImageDir() );

    std::vector<std::pair<std::string, SharedPtr<Texture>>> failing;
    auto request = [&]( const std::string& InWhat, const std::string& InPath ) {
        SharedPtr<Texture> texture;
        CHECK_NOTHROW( texture = guard.Load( InPath ) );
        // Missing or broken, the request itself still answers with a texture to hold on to.
        REQUIRE_MESSAGE( texture, InWhat );
        CHECK_MESSAGE( texture->IsLoading(), InWhat );
        CHECK_MESSAGE( texture->IsRuntimeImage(), InWhat );
        failing.emplace_back( InWhat, texture );
    };
    request( "a missing file", ImagePath( "DoesNotExist.png" ) );
    request( "a missing project file", "Assets/RuntimeImageTest/Nowhere.jpg" );
    request( "a missing scratch file", Scratch::File( "Nowhere.jpg" ) );
    request( "an empty file", ImagePath( "Empty.png" ) );
    request( "a text file", ImagePath( "NotAnImage.png" ) );
    request( "a truncated jpg", ImagePath( "Truncated.jpg" ) );
    request( "a truncated png", ImagePath( "Truncated.png" ) );
    request( "a png cut between chunks", ImagePath( "CutAtChunk.png" ) );
    request( "a jpg with only its header", ImagePath( "HeaderOnly.jpg" ) );
    request( "a png over the size limit", ImagePath( "Wide8193.png" ) );
    request( "a 1-bit png", ImagePath( "Grey1.png" ) );
    request( "a 4-bit grey png", ImagePath( "Grey4.png" ) );
    request( "a 4-bit palette png", ImagePath( "Palette4.png" ) );
    request( "a folder", ImageDir() );
    request( "a scratch truncated jpg", Scratch::Copy( "Truncated.jpg", "Cut.jpg" ) );

    CHECK_NOTHROW( cache.WaitForAsyncLoads() );
    for( const auto& [what, texture] : failing )
    {
        CAPTURE( what );
        CHECK_FALSE( texture->IsLoading() );
        CHECK( texture->HasLoadFailed() );
        CHECK_FALSE( bgfx::isValid( texture->TexHandle ) );
    }
    CHECK( cache.GetPendingLoadCount() == 0 );

    // The pumped way fails the same.
    SharedPtr<Texture> pumped = guard.Load( Scratch::Copy( "NotAnImage.png", "Text.png" ) );
    REQUIRE( pumped );
    REQUIRE( PumpUntilLoaded( pumped ) );
    CHECK( pumped->HasLoadFailed() );

    // A good image next to all of that is not disturbed.
    SharedPtr<Texture> good = guard.Load( ImagePath( "Rgb.png" ) );
    cache.WaitForAsyncLoads();
    REQUIRE( good );
    CHECK_FALSE( good->HasLoadFailed() );
    CHECK( good->mWidth == 300 );

    CHECK( ListFiles( ImageDir() ) == committedBefore );
    CHECK( ListFiles( kScratch ).size() == 2 );
}


TEST_CASE( "Runtime images: asking again retries a failed load on the same texture" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;

    // A file that isn't there yet (a download that hasn't landed).
    {
        const std::string file = Scratch::File( "Late.png" );
        SharedPtr<Texture> texture = guard.Load( file );
        REQUIRE( texture );
        cache.WaitForAsyncLoads();
        REQUIRE( texture->HasLoadFailed() );
        CHECK_FALSE( texture->IsLoading() );

        // Asking again with the file still missing: the same texture, failing again.
        SharedPtr<Texture> again = Texture::LoadRuntimeImage( Path( file ) );
        CHECK( again == texture );
        CHECK( texture->IsLoading() );
        cache.WaitForAsyncLoads();
        CHECK( texture->HasLoadFailed() );

        WriteFile( file, ReadImage( "Rgb.png" ) );
        // The file alone changes nothing: somebody has to ask.
        CHECK( texture->HasLoadFailed() );
        CHECK_FALSE( texture->IsLoading() );

        again = Texture::LoadRuntimeImage( Path( file ) );
        CHECK( again == texture );
        CHECK( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
        // And asking while that retry runs doesn't queue another.
        const std::size_t pending = cache.GetPendingLoadCount();
        CHECK( Texture::LoadRuntimeImage( Path( file ) ) == texture );
        CHECK( cache.GetPendingLoadCount() <= pending );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->IsLoading() );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 300 );
        CHECK( texture->mHeight == 200 );
        CHECK( static_cast<int>( texture->m_mips ) == 9 );
        CHECK( cache.GetCached( texture->GetPath() ) == texture );

        // Loaded: asking again is just the cached texture, no reload.
        CHECK( Texture::LoadRuntimeImage( Path( file ) ) == texture );
        CHECK_FALSE( texture->IsLoading() );
        CHECK( NothingCookedNextTo( file ) );
    }

    // A file that is only partly there (a download in progress), completed afterwards.
    for( const char* name : { "Rgb.png", "Baseline.jpg" } )
    {
        CAPTURE( name );
        const std::vector<uint8_t> whole = ReadImage( name );
        const std::string file = Scratch::File( std::string( "Partial_" ) + name );
        WriteFile( file, std::vector<uint8_t>( whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>( whole.size() * 6 / 10 ) ) );
        SharedPtr<Texture> texture = guard.Load( file, Options( 128 ) );
        REQUIRE( texture );
        cache.WaitForAsyncLoads();
        REQUIRE( texture->HasLoadFailed() );

        WriteFile( file, whole );
        SharedPtr<Texture> again = Texture::LoadRuntimeImage( Path( file ), Options( 128 ) );
        CHECK( again == texture );
        CHECK( texture->IsLoading() );
        REQUIRE( PumpUntilLoaded( texture ) );
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( std::max( texture->mWidth, texture->mHeight ) == 128 );
        CHECK( NothingCookedNextTo( file ) );
    }

    // ReloadAsync is the same retry, for whoever holds the texture.
    {
        const std::string file = Scratch::File( "LateReload.jpg" );
        SharedPtr<Texture> texture = guard.Load( file );
        REQUIRE( texture );
        cache.WaitForAsyncLoads();
        REQUIRE( texture->HasLoadFailed() );
        WriteFile( file, ReadImage( "Grey.jpg" ) );
        CHECK( texture->SupportsAsyncReload() );
        CHECK( cache.ReloadAsync( texture ) );
        CHECK( texture->IsLoading() );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 120 );
        CHECK( texture->mHeight == 80 );
    }
}


TEST_CASE( "Runtime images: ReloadAsync picks up a changed file on the same texture" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    const std::string file = Scratch::Copy( "Rgb.png", "Swap.png" );

    SharedPtr<Texture> texture = guard.Load( file );
    REQUIRE( texture );
    // Still loading: there is nothing to reload yet.
    CHECK_FALSE( cache.ReloadAsync( texture ) );
    cache.WaitForAsyncLoads();
    REQUIRE_FALSE( texture->HasLoadFailed() );
    CHECK( texture->mWidth == 300 );
    CHECK( texture->mHeight == 200 );
    CHECK( texture->SupportsAsyncReload() );
    CHECK( cache.ReloadAsync( nullptr ) == false );

    // Another picture under the same name. Asking for the image again doesn't look at the file...
    WriteFile( file, ReadImage( "Rgba.png" ) );
    CHECK( Texture::LoadRuntimeImage( Path( file ) ) == texture );
    CHECK_FALSE( texture->IsLoading() );
    CHECK( texture->mWidth == 300 );

    // ...ReloadAsync does: the same object, loading, keeping what it has until the new one is in.
    CHECK( cache.ReloadAsync( texture ) );
    CHECK( texture->IsLoading() );
    CHECK( texture->mWidth == 300 );
    CHECK( texture->mHeight == 200 );
    CHECK_FALSE( cache.ReloadAsync( texture ) );    // already loading
    CHECK( Texture::LoadRuntimeImage( Path( file ) ) == texture );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->IsLoading() );
    CHECK_FALSE( texture->HasLoadFailed() );
    CHECK( texture->mWidth == 64 );
    CHECK( texture->mHeight == 48 );
    CHECK( static_cast<int>( texture->m_mips ) == 7 );
    CHECK( cache.GetCached( texture->GetPath() ) == texture );
    CHECK( texture->GetRuntimeImageOptions().MaxSize == 512 );

    // Pumped, and with a jpg behind the .png name (the bytes decide, not the name).
    WriteFile( file, ReadImage( "Big.jpg" ) );
    CHECK( cache.ReloadAsync( texture ) );
    REQUIRE( PumpUntilLoaded( texture ) );
    CHECK_FALSE( texture->HasLoadFailed() );
    CHECK( texture->mWidth == 512 );
    CHECK( texture->mHeight == 384 );

    // A reload that fails keeps what the texture had.
    WriteFile( file, ReadImage( "NotAnImage.png" ) );
    CHECK( cache.ReloadAsync( texture ) );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->IsLoading() );
    CHECK( texture->HasLoadFailed() );
    CHECK( texture->mWidth == 512 );
    CHECK( texture->mHeight == 384 );
    CHECK( static_cast<int>( texture->m_mips ) == 10 );

    // And the next good file brings it back.
    WriteFile( file, ReadImage( "Grey.png" ) );
    CHECK( cache.ReloadAsync( texture ) );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->HasLoadFailed() );
    CHECK( texture->mWidth == 40 );
    CHECK( texture->mHeight == 30 );
    CHECK( NothingCookedNextTo( file ) );
    CHECK( ListFiles( kScratch ).size() == 1 );
}


TEST_CASE( "Runtime images: dropped textures and a released cache survive pending decodes" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    const std::vector<uint8_t> big = ReadImage( "Big.jpg" );
    const int kCount = 16;
    auto files = [&]( const std::string& InTag ) {
        std::vector<std::string> paths;
        for( int i = 0; i < kCount; ++i )
        {
            paths.push_back( Scratch::File( InTag + std::to_string( i ) + ".jpg" ) );
            WriteFile( paths.back(), big );
        }
        return paths;
    };

    // Dropped by the only holder while most are still queued; the cache keeps them, they finish.
    {
        const std::vector<std::string> paths = files( "Dropped" );
        std::vector<std::string> keys;
        for( const std::string& path : paths )
        {
            SharedPtr<Texture> texture = Texture::LoadRuntimeImage( Path( path ) );
            REQUIRE( texture );
            keys.push_back( texture->GetPath().FullPath );
        }
        CHECK( cache.GetPendingLoadCount() >= 1 );
        CHECK_NOTHROW( cache.WaitForAsyncLoads() );
        CHECK( cache.GetPendingLoadCount() == 0 );
        for( const std::string& key : keys )
        {
            SharedPtr<Texture> texture = std::dynamic_pointer_cast<Texture>( cache.GetCached( Path( key ) ) );
            REQUIRE( texture );
            CHECK_FALSE( texture->IsLoading() );
            CHECK_FALSE( texture->HasLoadFailed() );
            CHECK( texture->mWidth == 512 );
            guard.Keep( texture );
        }
    }

    // Dropped and evicted: only the loader holds them. Pumped to the end without a crash.
    {
        const std::vector<std::string> paths = files( "Evicted" );
        std::vector<std::weak_ptr<Texture>> weak;
        for( const std::string& path : paths )
        {
            SharedPtr<Texture> texture = Texture::LoadRuntimeImage( Path( path ) );
            REQUIRE( texture );
            cache.Evict( texture->GetPath().FullPath );
            weak.push_back( texture );
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 20 );
        while( cache.GetPendingLoadCount() > 0 && std::chrono::steady_clock::now() < deadline )
        {
            cache.PumpAsyncLoads();
            std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
        }
        CHECK( cache.GetPendingLoadCount() == 0 );
        for( const std::weak_ptr<Texture>& texture : weak )
        {
            CHECK( texture.expired() );
        }
    }

    // ReleaseAll with decodes pending: it comes back, nothing is left loading, nothing is cached.
    std::vector<SharedPtr<Texture>> cancelled;
    {
        const std::vector<std::string> paths = files( "Cancelled" );
        for( const std::string& path : paths )
        {
            cancelled.push_back( Texture::LoadRuntimeImage( Path( path ) ) );
            REQUIRE( cancelled.back() );
        }
        const auto start = std::chrono::steady_clock::now();
        CHECK_NOTHROW( cache.ReleaseAll() );
        CHECK( Milliseconds( start, std::chrono::steady_clock::now() ) < 10000.0 );
        CHECK( cache.GetPendingLoadCount() == 0 );
        for( const SharedPtr<Texture>& texture : cancelled )
        {
            CHECK_FALSE( texture->IsLoading() );
            CHECK( cache.GetCached( texture->GetPath() ) == nullptr );
        }

        // A request afterwards works: a new texture (the released one is no longer the cache's).
        SharedPtr<Texture> after = guard.Load( paths[0] );
        REQUIRE( after );
        CHECK( after != cancelled[0] );
        CHECK( after->IsLoading() );
        REQUIRE( PumpUntilLoaded( after ) );
        CHECK_FALSE( after->HasLoadFailed() );
        CHECK( after->mWidth == 512 );
        CHECK( after->mHeight == 384 );
    }
    cancelled.clear();
    CHECK_NOTHROW( cache.WaitForAsyncLoads() );
}


TEST_CASE( "Runtime images: an image that only has its cooked .dds loads from it, at the cap" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    TempRoot root( Scratch::File( "Root" ) );
    CacheGuard guard;

    // A 256x256 RGBA8 .dds with its mips, and no Cooked.png next to it (what a cooked build ships).
    const std::string twin = root.File( "Assets/RuntimeImageTest/Cooked.png.dds" );
    std::filesystem::create_directories( std::filesystem::path( twin ).parent_path() );
    {
        ImagePtr image( bimg::imageAlloc( Moonlight::getDefaultAllocator(), bimg::TextureFormat::RGBA8, 256, 256, 1, 1, false, true ) );
        REQUIRE( image );
        REQUIRE( static_cast<int>( image->m_numMips ) == 9 );
        std::memset( image->m_data, 0x80, image->m_size );
        bx::FileWriter writer;
        bx::Error error;
        REQUIRE( bx::open( &writer, twin.c_str(), false, &error ) );
        bimg::imageWriteDds( &writer, *image, image->m_data, image->m_size, &error );
        bx::close( &writer );
        REQUIRE( error.isOk() );
    }
    REQUIRE( std::filesystem::exists( twin ) );
    REQUIRE_FALSE( Path( "Assets/RuntimeImageTest/Cooked.png" ).Exists );

    // The cap is applied by starting at the first mip that fits.
    SharedPtr<Texture> capped = guard.Load( "Assets/RuntimeImageTest/Cooked.png", Options( 64 ) );
    SharedPtr<Texture> between = guard.Load( "Assets/RuntimeImageTest/Cooked.png", Options( 100 ) );
    SharedPtr<Texture> whole = guard.Load( "Assets/RuntimeImageTest/Cooked.png", Options( 0 ) );
    SharedPtr<Texture> standard = guard.Load( "Assets/RuntimeImageTest/Cooked.png" );
    REQUIRE( capped );
    CHECK( capped->IsLoading() );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( capped->HasLoadFailed() );
    CHECK( capped->mWidth == 64 );
    CHECK( capped->mHeight == 64 );
    CHECK( static_cast<int>( capped->m_mips ) == 7 );
    REQUIRE( between );
    CHECK_FALSE( between->HasLoadFailed() );
    CHECK( between->mWidth == 64 );
    CHECK( between->mHeight == 64 );
    REQUIRE( whole );
    CHECK_FALSE( whole->HasLoadFailed() );
    CHECK( whole->mWidth == 256 );
    CHECK( static_cast<int>( whole->m_mips ) == 9 );
    REQUIRE( standard );
    CHECK_FALSE( standard->HasLoadFailed() );
    CHECK( standard->mWidth == 256 );    // never enlarged
    // Only the twin is there, as before.
    CHECK( ListFiles( root.File( "Assets/RuntimeImageTest" ) ).size() == 1 );
}


TEST_CASE( "Runtime images: the upload budget spreads finished loads over pumps" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    UploadBudgetGuard budgetGuard;
    // Nothing has changed it: the documented default.
    CHECK( cache.GetAsyncUploadBudget() == ResourceCache::kDefaultAsyncUploadBudget );
    CHECK( ResourceCache::kDefaultAsyncUploadBudget > 0 );

    const int kCount = 6;
    // What one of these textures hands to the GPU: the decoded image, mips and all.
    std::size_t imageBytes = 0;
    {
        ImagePtr image = DecodeImage( "Rgb.png", 512, true );
        REQUIRE( image );
        imageBytes = image->m_size;
        CHECK( imageBytes > 300u * 200u * 4u );
        REQUIRE( imageBytes * static_cast<std::size_t>( kCount ) <= ResourceCache::kDefaultAsyncUploadBudget );
    }

    int batchIndex = 0;
    // Requests kCount images, gives their background parts InWaitMs to finish, then pumps (with
    // all the time in the world) until every one is done. Returns how many each pump finished.
    auto runBatch = [&]( std::size_t InBudget, int InWaitMs ) {
        cache.SetAsyncUploadBudget( InBudget );
        CHECK( cache.GetAsyncUploadBudget() == InBudget );
        std::vector<SharedPtr<Texture>> batch;
        ++batchIndex;
        for( int i = 0; i < kCount; ++i )
        {
            batch.push_back( guard.Load( Scratch::Copy( "Rgb.png", "Budget" + std::to_string( batchIndex ) + "_" + std::to_string( i ) + ".png" ) ) );
        }
        std::this_thread::sleep_for( std::chrono::milliseconds( InWaitMs ) );
        std::vector<int> perPump;
        int finished = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
        while( finished < kCount && std::chrono::steady_clock::now() < deadline )
        {
            const int now = cache.PumpAsyncLoads( 1000.0 );
            perPump.push_back( now );
            finished += now;
            if( now == 0 )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
            }
        }
        CHECK( finished == kCount );
        for( const SharedPtr<Texture>& texture : batch )
        {
            CHECK_FALSE( texture->IsLoading() );
            CHECK_FALSE( texture->HasLoadFailed() );
        }
        return perPump;
    };

    struct Case
    {
        const char* What;
        std::size_t Budget;
        int PerPump;
    };
    const Case cases[] = {
        { "1 byte: always at least one", 1, 1 },
        { "one byte short of two images", imageBytes * 2 - 1, 1 },
        { "exactly two images", imageBytes * 2, 2 },
        { "three images and a bit", imageBytes * 3 + 100, 3 },
        { "0: no limit", 0, kCount },
        { "the default holds all six", ResourceCache::kDefaultAsyncUploadBudget, kCount },
    };
    for( const Case& c : cases )
    {
        CAPTURE( c.What );
        const std::vector<int> expected( static_cast<size_t>( kCount / c.PerPump ), c.PerPump );
        // The background parts need a moment before the first pump; on a busy machine, longer.
        bool matched = false;
        std::vector<int> perPump;
        for( const int waitMs : { 150, 1000, 4000 } )
        {
            perPump = runBatch( c.Budget, waitMs );
            // Whatever the timing: never more per pump than the budget allows.
            CHECK( *std::max_element( perPump.begin(), perPump.end() ) <= c.PerPump );
            if( perPump == expected )
            {
                matched = true;
                break;
            }
        }
        std::string counts;
        for( const int count : perPump )
        {
            counts += std::to_string( count ) + " ";
        }
        CHECK_MESSAGE( matched, "pumps finished: " << counts );
    }
}


TEST_CASE( "Runtime images: a loading texture shows the renderer's grey and never destroys it" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    NoopGpu gpu;
    REQUIRE( gpu.Started );
    Scratch scratch;
    CacheGuard guard;
    REQUIRE( bgfx::isValid( gpu.Grey ) );
    const int before = NoopGpu::TextureCount();
    REQUIRE( before >= 1 );

    // Requested: the grey at once, so a material can take the texture as it is.
    const std::string file = Scratch::Copy( "Rgb.png", "Shown.png" );
    SharedPtr<Texture> texture = Texture::LoadRuntimeImage( Path( file ) );
    REQUIRE( texture );
    CHECK( texture->IsLoading() );
    CHECK( texture->TexHandle.idx == gpu.Grey.idx );
    CHECK( NoopGpu::TextureCount() == before );

    // Loaded: its own texture.
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->IsLoading() );
    CHECK_FALSE( texture->HasLoadFailed() );
    CHECK( bgfx::isValid( texture->TexHandle ) );
    CHECK( texture->TexHandle.idx != gpu.Grey.idx );
    CHECK( texture->mWidth == 300 );
    CHECK( NoopGpu::TextureCount() == before + 1 );

    // A reload keeps showing the image it has, then swaps it; never the grey in between.
    {
        const uint16_t shown = texture->TexHandle.idx;
        WriteFile( file, ReadImage( "Rgba.png" ) );
        CHECK( cache.ReloadAsync( texture ) );
        CHECK( texture->IsLoading() );
        CHECK( texture->TexHandle.idx == shown );
        cache.WaitForAsyncLoads();
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( bgfx::isValid( texture->TexHandle ) );
        CHECK( texture->TexHandle.idx != gpu.Grey.idx );
        CHECK( texture->mWidth == 64 );
        // The image it replaced is gone: still one texture more than at the start.
        CHECK( NoopGpu::TextureCount() == before + 1 );

        // A reload that fails keeps the image.
        const uint16_t kept = texture->TexHandle.idx;
        WriteFile( file, ReadImage( "NotAnImage.png" ) );
        CHECK( cache.ReloadAsync( texture ) );
        cache.WaitForAsyncLoads();
        CHECK( texture->HasLoadFailed() );
        CHECK( texture->TexHandle.idx == kept );
        CHECK( NoopGpu::TextureCount() == before + 1 );
    }

    // Every reference gone: its texture goes, the grey stays.
    cache.Evict( texture->GetPath().FullPath );
    texture.reset();
    CHECK( NoopGpu::TextureCount() == before );
    CHECK( bgfx::isValid( Moonlight::GetDefaultTexture( Moonlight::DefaultTexture::Gray ) ) );
    CHECK( Moonlight::GetDefaultTexture( Moonlight::DefaultTexture::Gray ).idx == gpu.Grey.idx );

    // A load that fails keeps the grey...
    const std::string late = Scratch::File( "Late.png" );
    SharedPtr<Texture> failed = Texture::LoadRuntimeImage( Path( late ) );
    REQUIRE( failed );
    CHECK( failed->TexHandle.idx == gpu.Grey.idx );
    cache.WaitForAsyncLoads();
    CHECK( failed->HasLoadFailed() );
    CHECK( failed->TexHandle.idx == gpu.Grey.idx );
    CHECK( NoopGpu::TextureCount() == before );
    // ...and shows the image once the file is there and somebody asks again.
    WriteFile( late, ReadImage( "Grey.png" ) );
    CHECK( Texture::LoadRuntimeImage( Path( late ) ) == failed );
    CHECK( failed->IsLoading() );
    CHECK( failed->TexHandle.idx == gpu.Grey.idx );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( failed->HasLoadFailed() );
    CHECK( bgfx::isValid( failed->TexHandle ) );
    CHECK( failed->TexHandle.idx != gpu.Grey.idx );
    CHECK( NoopGpu::TextureCount() == before + 1 );
    cache.Evict( failed->GetPath().FullPath );
    failed.reset();
    CHECK( NoopGpu::TextureCount() == before );

    // Destroyed while it still shows the grey (a failed load, dropped): the grey isn't its to destroy.
    {
        SharedPtr<Texture> broken = Texture::LoadRuntimeImage( Path( ImagePath( "Truncated.jpg" ) ) );
        REQUIRE( broken );
        cache.WaitForAsyncLoads();
        CHECK( broken->HasLoadFailed() );
        CHECK( broken->TexHandle.idx == gpu.Grey.idx );
        std::weak_ptr<Texture> weak = broken;
        cache.Evict( broken->GetPath().FullPath );
        broken.reset();
        CHECK( weak.expired() );
        CHECK( NoopGpu::TextureCount() == before );
    }
    // Destroyed before its decode is finished: nothing leaks, the grey stays.
    {
        std::vector<std::weak_ptr<Texture>> weak;
        for( int i = 0; i < 8; ++i )
        {
            SharedPtr<Texture> pending = Texture::LoadRuntimeImage( Path( Scratch::Copy( "Big.jpg", "Pending" + std::to_string( i ) + ".jpg" ) ) );
            REQUIRE( pending );
            CHECK( pending->TexHandle.idx == gpu.Grey.idx );
            cache.Evict( pending->GetPath().FullPath );
            weak.push_back( pending );
        }
        cache.WaitForAsyncLoads();
        for( const std::weak_ptr<Texture>& texture : weak )
        {
            CHECK( texture.expired() );
        }
        CHECK( NoopGpu::TextureCount() == before );
    }
    // The grey is still a texture others can show.
    {
        SharedPtr<Texture> another = guard.Load( ImagePath( "Grey.jpg" ) );
        REQUIRE( another );
        CHECK( another->TexHandle.idx == gpu.Grey.idx );
        cache.WaitForAsyncLoads();
        CHECK( bgfx::isValid( another->TexHandle ) );
        CHECK( another->TexHandle.idx != gpu.Grey.idx );
        guard.Release();
        another.reset();
        CHECK( NoopGpu::TextureCount() == before );
    }
}


TEST_CASE( "Runtime images: request and finish times on the main thread" )
{
    if( Jobs::IsNoThreads() )
    {
        MESSAGE( "--no-threads: this case tests the main thread's cost with decodes on loader threads (Tests/Source/NoThreadsModeTests.cpp covers the mode)" );
        return;
    }
    ResourceCache& cache = ResourceCache::GetInstance();
    NoopGpu gpu;
    REQUIRE( gpu.Started );
    Scratch scratch;
    CacheGuard guard;
    UploadBudgetGuard budgetGuard;

    // 64 files, each its own cache entry: a 1024x768 jpg, loaded with the default options (a 512
    // cap, mips). Writing the copies is not part of any number below.
    const int kCount = 64;
    const std::vector<uint8_t> source = ReadImage( "Big.jpg" );
    std::vector<std::string> files;
    for( int i = 0; i < kCount; ++i )
    {
        files.push_back( Scratch::File( "Timing/Cover_" + std::to_string( i ) + ".jpg" ) );
        WriteFile( files.back(), source );
    }
    // One load first, so the loader threads and the decoder's tables exist (a game pays that once).
    {
        const std::string warm = Scratch::File( "Timing/Warm.jpg" );
        WriteFile( warm, source );
        guard.Load( warm );
        cache.WaitForAsyncLoads();
    }
    // One texture finished per pump, so each pump timed below is one FinishAsyncLoad.
    cache.SetAsyncUploadBudget( 1 );

    std::vector<double> pathMs;
    std::vector<double> requestMs;
    std::vector<double> finishMs;
    std::vector<SharedPtr<Texture>> textures;
    const auto start = std::chrono::steady_clock::now();
    for( const std::string& file : files )
    {
        const auto t0 = std::chrono::steady_clock::now();
        const Path path( file );
        const auto t1 = std::chrono::steady_clock::now();
        SharedPtr<Texture> texture = Texture::LoadRuntimeImage( path );
        const auto t2 = std::chrono::steady_clock::now();
        pathMs.push_back( Milliseconds( t0, t1 ) );
        requestMs.push_back( Milliseconds( t1, t2 ) );
        textures.push_back( guard.Keep( texture ) );
    }
    const auto requested = std::chrono::steady_clock::now();
    for( const SharedPtr<Texture>& texture : textures )
    {
        REQUIRE( texture );
        CHECK( texture->IsLoading() );
    }

    int finished = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 60 );
    while( finished < kCount && std::chrono::steady_clock::now() < deadline )
    {
        const auto t0 = std::chrono::steady_clock::now();
        const int now = cache.PumpAsyncLoads( 1000.0 );
        const auto t1 = std::chrono::steady_clock::now();
        if( now == 0 )
        {
            std::this_thread::sleep_for( std::chrono::microseconds( 200 ) );
            continue;
        }
        REQUIRE( now == 1 );
        finishMs.push_back( Milliseconds( t0, t1 ) );
        ++finished;
        bgfx::frame();  // a frame per pump, as the engine runs; not timed
    }
    const auto done = std::chrono::steady_clock::now();
    REQUIRE( finished == kCount );
    for( const SharedPtr<Texture>& texture : textures )
    {
        CHECK_FALSE( texture->HasLoadFailed() );
        CHECK( texture->mWidth == 512 );
        CHECK( texture->mHeight == 384 );
        CHECK( bgfx::isValid( texture->TexHandle ) );
    }

    auto average = []( const std::vector<double>& InValues ) {
        double total = 0.0;
        for( const double value : InValues )
        {
            total += value;
        }
        return total / static_cast<double>( InValues.size() );
    };
    auto worst = []( const std::vector<double>& InValues ) {
        return *std::max_element( InValues.begin(), InValues.end() );
    };
    const std::string build =
#if USING( ME_DEBUG )
        "Debug";
#elif USING( ME_RETAIL )
        "Retail";
#else
        "Release";
#endif
    MESSAGE( "Runtime image timing, " << kCount << " distinct 1024x768 jpgs -> 512x384 RGBA8 with mips, " << build << " build, bgfx Noop (no real GPU upload), "
        << ResourceCache::GetPoolThreadCount() << " loader threads, steady clock, after one warm-up load. "
        << "Main thread, one Texture::LoadRuntimeImage call (the request): average " << average( requestMs ) << " ms, worst " << worst( requestMs ) << " ms. "
        << "Building its Path argument first: average " << average( pathMs ) << " ms, worst " << worst( pathMs ) << " ms. "
        << "Main thread, one ResourceCache::PumpAsyncLoads call that finishes exactly one texture (upload budget 1 byte; bgfx::createTexture2D by reference, "
        << "no copy; the frame that would upload it is not timed): average " << average( finishMs ) << " ms, worst " << worst( finishMs ) << " ms. "
        << "All " << kCount << " requests took " << Milliseconds( start, requested ) << " ms; from the first request to the last texture finished: "
        << Milliseconds( start, done ) << " ms wall (decode, scale and mips on the loader threads)." );

    // Loose: a request is a cache lookup and a queue push, a finish is a texture handle.
    CHECK( average( requestMs ) < 1.0 );
    CHECK( average( finishMs ) < 2.0 );
}


namespace RuntimeImageTest
{
    // An async resource that uploads nothing: the upload budget must never hold it back.
    class UnbudgetedResource
        : public Resource
    {
    public:
        explicit UnbudgetedResource( const Path& InPath )
            : Resource( InPath )
        {
        }

        bool SupportsAsyncLoad() const override { return true; }
        bool LoadAsync() override { return true; }
        bool FinishAsyncLoad() override { return true; }
    };


    // A png header (signature + IHDR) that claims a size, with nothing behind it.
    std::vector<uint8_t> PngHeaderOnly( uint32_t InWidth, uint32_t InHeight, uint8_t InBitDepth, uint8_t InColourType )
    {
        std::vector<uint8_t> bytes = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R' };
        for( int shift = 24; shift >= 0; shift -= 8 ) bytes.push_back( static_cast<uint8_t>( InWidth >> shift ) );
        for( int shift = 24; shift >= 0; shift -= 8 ) bytes.push_back( static_cast<uint8_t>( InHeight >> shift ) );
        bytes.push_back( InBitDepth );
        bytes.push_back( InColourType );
        bytes.insert( bytes.end(), 64, 0 );
        return bytes;
    }
}


TEST_CASE( "Runtime images: a jpg with a second frame header is refused, whatever sizes the two claim" )
{
    // A decoder takes the first frame header; a check that took the last would let a huge image
    // through behind a small one (or show uninitialised pixels behind a large one).
    const std::vector<uint8_t> good = ReadImage( "Baseline.jpg" );
    const size_t frame = FrameHeaderStart( good );
    REQUIRE( frame > 0 );
    REQUIRE( frame + 4 <= good.size() );
    const size_t length = 2 + ( static_cast<size_t>( good[frame + 2] ) << 8 | good[frame + 3] );
    REQUIRE( frame + length <= good.size() );

    for( const bool hugeFirst : { true, false } )
    {
        CAPTURE( hugeFirst );
        std::vector<uint8_t> first( good.begin() + static_cast<std::ptrdiff_t>( frame ), good.begin() + static_cast<std::ptrdiff_t>( frame + length ) );
        std::vector<uint8_t> second = first;
        // Height and width sit after the marker (2), the length (2) and the precision (1).
        std::vector<uint8_t>& huge = hugeFirst ? first : second;
        huge[5] = 0x2E; huge[6] = 0xE0;     // 12000
        huge[7] = 0x2E; huge[8] = 0xE0;
        std::vector<uint8_t> doubled( good.begin(), good.begin() + static_cast<std::ptrdiff_t>( frame ) );
        doubled.insert( doubled.end(), first.begin(), first.end() );
        doubled.insert( doubled.end(), second.begin(), second.end() );
        doubled.insert( doubled.end(), good.begin() + static_cast<std::ptrdiff_t>( frame + length ), good.end() );

        RI::Header header;
        CHECK_FALSE( RI::ReadHeader( doubled.data(), doubled.size(), header ) );
        CHECK( header.Kind == RI::Format::Jpeg );
        std::string error;
        const auto start = std::chrono::steady_clock::now();
        ImagePtr image = Decode( doubled, 64, true, error );
        CHECK_FALSE( image );
        CHECK_FALSE( error.empty() );
        // Refused from the header: nothing 12000 wide was decoded on the way.
        CHECK( Milliseconds( start, std::chrono::steady_clock::now() ) < 250.0 );
    }
}


TEST_CASE( "Runtime images: images over the texel and file limits are refused before decoding" )
{
    struct Claim
    {
        uint32_t Width;
        uint32_t Height;
        uint8_t BitDepth;
        uint8_t ColourType;
        bool Refused;
    };
    // The texel limit is 50 million, and a 16-bit png's texels count twice. (The headers that pass
    // it fail later, in the decoder: there is no image behind them.)
    const Claim claims[] = {
        { 8192, 8192, 8, 6, true },     // 67 million
        { 8000, 6250, 8, 2, false },    // 50 million exactly
        { 8000, 6251, 8, 2, true },
        { 6000, 6000, 16, 6, true },    // 36 million at 16 bits
        { 5000, 5000, 16, 6, false },   // 25 million at 16 bits
    };
    for( const Claim& claim : claims )
    {
        CAPTURE( claim.Width );
        CAPTURE( claim.Height );
        CAPTURE( static_cast<int>( claim.BitDepth ) );
        const std::vector<uint8_t> bytes = PngHeaderOnly( claim.Width, claim.Height, claim.BitDepth, claim.ColourType );
        std::string error;
        const auto start = std::chrono::steady_clock::now();
        CHECK_FALSE( Decode( bytes, 64, true, error ) );
        CHECK( Milliseconds( start, std::chrono::steady_clock::now() ) < 250.0 );
        CHECK( ( error.find( "million texels" ) != std::string::npos ) == claim.Refused );
    }
    CHECK( RI::kMaxSourceTexels == 50000000ull );

    // A file over the size limit isn't read at all (sparse here: only its length is large).
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    const std::string big = Scratch::File( "TooBig.png" );
    WriteFile( big, ReadImage( "Rgb.png" ) );
    std::filesystem::resize_file( big, RI::kMaxFileBytes + 1 );
    SharedPtr<Texture> refused = guard.Load( big );
    REQUIRE( refused );
    cache.WaitForAsyncLoads();
    CHECK( refused->HasLoadFailed() );
    CHECK( refused->IsPlaceholder() );

    // The same image with a little padding after it still loads: it was the length that refused it.
    const std::string padded = Scratch::File( "Padded.png" );
    WriteFile( padded, ReadImage( "Rgb.png" ) );
    std::filesystem::resize_file( padded, std::filesystem::file_size( padded ) + 4096 );
    SharedPtr<Texture> read = guard.Load( padded );
    REQUIRE( read );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( read->HasLoadFailed() );
    CHECK( read->mWidth == 300 );
    CHECK( read->mHeight == 200 );
}


TEST_CASE( "Runtime images: IsPlaceholder is true until the image's own pixels are there" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;

    SharedPtr<Texture> texture = guard.Load( Scratch::Copy( "Rgb.png", "Placeholder.png" ) );
    REQUIRE( texture );
    CHECK( texture->IsPlaceholder() );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->IsPlaceholder() );
    // A reload keeps the image it has while the new one loads.
    REQUIRE( cache.ReloadAsync( texture ) );
    CHECK( texture->IsLoading() );
    CHECK_FALSE( texture->IsPlaceholder() );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( texture->IsPlaceholder() );

    SharedPtr<Texture> missing = guard.Load( Scratch::File( "NeverThere.png" ) );
    REQUIRE( missing );
    CHECK( missing->IsPlaceholder() );
    cache.WaitForAsyncLoads();
    CHECK( missing->HasLoadFailed() );
    CHECK( missing->IsPlaceholder() );

    // Not a runtime image: never a placeholder, and not reloaded in the background.
    SharedPtr<Texture> plain = MakeShared<Texture>( Path( Scratch::File( "Plain.png" ) ) );
    CHECK_FALSE( plain->IsRuntimeImage() );
    CHECK_FALSE( plain->IsPlaceholder() );
    CHECK_FALSE( plain->SupportsAsyncReload() );
    CHECK_FALSE( cache.ReloadAsync( plain ) );
    CHECK_FALSE( plain->IsLoading() );
    CHECK( texture->SupportsAsyncReload() );
}


TEST_CASE( "Runtime images: the upload budget never holds back loads that upload nothing" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    Scratch scratch;
    CacheGuard guard;
    UploadBudgetGuard budgetGuard;
    cache.SetAsyncUploadBudget( 1 );

    // Three images first, then three loads without a size, in that order in the queue.
    std::vector<SharedPtr<Texture>> images;
    for( int i = 0; i < 3; ++i )
    {
        images.push_back( guard.Load( Scratch::Copy( "Rgb.png", "Held" + std::to_string( i ) + ".png" ) ) );
    }
    std::vector<SharedPtr<UnbudgetedResource>> others;
    for( int i = 0; i < 3; ++i )
    {
        const std::string path = Scratch::File( "Other" + std::to_string( i ) + ".unbudgeted" );
        WriteFile( path, { 'x' } );
        others.push_back( cache.GetAsync<UnbudgetedResource>( Path( path ) ) );
        REQUIRE( others.back() );
    }
    // Their background parts are quick; wait until all six are ready to finish. (Polling the
    // textures' pending bytes would race the loader threads, so give them time instead.)
    bool asExpected = false;
    for( const int waitMs : { 300, 1500, 5000 } )
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( waitMs ) );
        const int finished = cache.PumpAsyncLoads( 1000.0 );
        // Everything not budgeted, plus the one image a pump always lets through.
        int imagesDone = 0;
        for( const SharedPtr<Texture>& image : images )
        {
            imagesDone += image->IsLoading() ? 0 : 1;
        }
        int othersDone = 0;
        for( const SharedPtr<UnbudgetedResource>& other : others )
        {
            othersDone += other->IsLoading() ? 0 : 1;
        }
        CHECK( imagesDone <= 1 );
        if( finished == 4 && imagesDone == 1 && othersDone == 3 )
        {
            asExpected = true;
            break;
        }
        if( finished > 0 )
        {
            break;  // the loaders were slower than the wait: this run can't show it any more
        }
    }
    CHECK( asExpected );
    // The images left go one per pump.
    CHECK( cache.PumpAsyncLoads( 1000.0 ) <= 1 );
    cache.WaitForAsyncLoads();
    for( const SharedPtr<Texture>& image : images )
    {
        CHECK_FALSE( image->HasLoadFailed() );
    }
    for( const SharedPtr<UnbudgetedResource>& other : others )
    {
        cache.Evict( other->GetPath().FullPath );
    }
}

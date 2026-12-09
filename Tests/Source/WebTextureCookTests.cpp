#include <doctest/doctest.h>
#include "Dementia.h"
#include "Path.h"
#include "Graphics/Texture.h"

#include <filesystem>
#include <string>

// WEB-26: a web cook ships only texture formats bgfx's WebGL2 backend uploads as is.
TEST_CASE( "web textures: native formats need no fallback" )
{
    for( bgfx::TextureFormat::Enum format : { bgfx::TextureFormat::BC1, bgfx::TextureFormat::BC2, bgfx::TextureFormat::BC3, bgfx::TextureFormat::R8,
             bgfx::TextureFormat::RG8, bgfx::TextureFormat::RGBA8, bgfx::TextureFormat::RGBA16F, bgfx::TextureFormat::RGBA32F } )
    {
        CHECK_MESSAGE( Moonlight::WebTextures::FallbackFormat( format ).empty(), Moonlight::WebTextures::FormatName( format ) );
    }
}


TEST_CASE( "web textures: decoded, emulated and rejected formats get an uncompressed fallback" )
{
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::BC4 ) == "R8" );
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::BC5 ) == "RG8" );
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::BC6H ) == "RGBA16F" );
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::BC7 ) == "RGBA8" );
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::BGRA8 ) == "RGBA8" );
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::R16 ) == "R16F" );
    CHECK( Moonlight::WebTextures::FallbackFormat( bgfx::TextureFormat::RGBA16 ) == "RGBA16F" );
    // Every fallback is itself native.
    for( int i = 0; i < bgfx::TextureFormat::Count; ++i )
    {
        const std::string fallback = Moonlight::WebTextures::FallbackFormat( static_cast<bgfx::TextureFormat::Enum>( i ) );
        if( fallback.empty() )
        {
            continue;
        }
        bool found = false;
        for( int j = 0; j < bgfx::TextureFormat::Count; ++j )
        {
            if( Moonlight::WebTextures::FormatName( static_cast<bgfx::TextureFormat::Enum>( j ) ) == fallback )
            {
                found = true;
                CHECK_MESSAGE( Moonlight::WebTextures::FallbackFormat( static_cast<bgfx::TextureFormat::Enum>( j ) ).empty(), fallback );
            }
        }
        CHECK_MESSAGE( found, fallback );
    }
}


#if USING( ME_TOOLS )
TEST_CASE( "web textures: a BC5 normal map re-encodes as RG8" )
{
#if !USING( ME_PROCESSES )
    MESSAGE( "skipped: this build starts no child processes (ME_PROCESSES off), so it can't run texturec" );
#else
    const std::filesystem::path directory = std::filesystem::path( Path( ".tmp/WebTextureCookTests" ).FullPath );
    std::filesystem::remove_all( directory );
    std::filesystem::create_directories( directory );
    const std::filesystem::path source = directory / "Brick_normal.png";
    std::filesystem::copy_file( Path( "Assets/Textures/Prototype/Grid.png" ).FullPath, source );

    TextureResourceMetadata meta( Path( source.generic_string() ) );
    REQUIRE( meta.ResolveOutputFormat() == TextureResourceMetadata::OutputTextureFormat::BC5 );
    const std::string desktop = ( directory / "Brick_normal.png.dds" ).generic_string();
    REQUIRE( meta.ExportTo( desktop, std::string() ) );
    bgfx::TextureFormat::Enum format = bgfx::TextureFormat::Unknown;
    REQUIRE( Moonlight::WebTextures::ReadFormat( desktop, format ) );
    CHECK( format == bgfx::TextureFormat::BC5 );

    const std::string fallback = Moonlight::WebTextures::FallbackFormat( format );
    REQUIRE( fallback == "RG8" );
    const std::string web = ( directory / "Brick_normal.png.web.dds" ).generic_string();
    REQUIRE( meta.ExportTo( web, fallback ) );
    REQUIRE( Moonlight::WebTextures::ReadFormat( web, format ) );
    CHECK( format == bgfx::TextureFormat::RG8 );
    std::filesystem::remove_all( directory );
#endif
}
#endif

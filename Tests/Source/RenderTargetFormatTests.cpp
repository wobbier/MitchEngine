#include <doctest/doctest.h>
#include "Device/FrameBuffer.h"

#include <string>

// WEB-23: the colour formats every camera needs are checked against the renderer's caps at startup,
// so a context without float targets (WebGL2 without EXT_color_buffer_float) says so readably.
namespace
{
    constexpr uint32_t kRenderAndSample = BGFX_CAPS_FORMAT_TEXTURE_2D | BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER;
}


TEST_CASE( "Render target formats: caps with RGBA16F and RGBA8 targets need nothing more" )
{
    bgfx::Caps caps{};
    caps.formats[bgfx::TextureFormat::RGBA16F] = kRenderAndSample;
    caps.formats[bgfx::TextureFormat::RGBA8] = kRenderAndSample;
    CHECK( Moonlight::FrameBuffer::MissingRequiredFormats( caps ).empty() );
}


TEST_CASE( "Render target formats: a context without float targets is named in the error" )
{
    bgfx::Caps caps{};
    caps.formats[bgfx::TextureFormat::RGBA8] = kRenderAndSample;
    // Sampleable but not renderable: WebGL2 before EXT_color_buffer_float is enabled.
    caps.formats[bgfx::TextureFormat::RGBA16F] = BGFX_CAPS_FORMAT_TEXTURE_2D;
    const std::string error = Moonlight::FrameBuffer::MissingRequiredFormats( caps );
    CHECK( error.find( "RGBA16F" ) != std::string::npos );
    CHECK( error.find( "EXT_color_buffer_float" ) != std::string::npos );
    CHECK( error.find( "RGBA8" ) == std::string::npos );
}


TEST_CASE( "Render target formats: every missing format is listed" )
{
    bgfx::Caps caps{};
    const std::string error = Moonlight::FrameBuffer::MissingRequiredFormats( caps );
    CHECK( error.find( "RGBA16F, RGBA8" ) != std::string::npos );
}

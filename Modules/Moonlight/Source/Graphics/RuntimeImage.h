#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace bimg
{
    struct ImageContainer;
}

// Runtime images: a raw .png / .jpg decoded straight into texture pixels, with no cooked .dds
// (Texture::LoadRuntimeImage). This is the CPU half: everything here is plain memory work, safe on
// any thread, and never touches the GPU.
namespace Moonlight::RuntimeImage
{
    // The longest side a runtime image's texture gets when the request doesn't say.
    constexpr uint32_t kDefaultMaxSize = 512;
    // The longest side any runtime image's texture may have (a request for more, or for 0, gets this).
    constexpr uint32_t kMaxTextureSide = 4096;
    // Source images bigger than this on either side are refused before they are decoded.
    constexpr uint32_t kMaxSourceSide = 8192;
    // So are images with more texels than this; a 16-bit png's texels count twice (the decoder
    // holds them at their stored depth).
    constexpr uint64_t kMaxSourceTexels = 50'000'000;
    // Texture::LoadRuntimeImage doesn't read image files larger than this.
    constexpr uint64_t kMaxFileBytes = 64ull * 1024ull * 1024ull;

    enum class Format : uint8_t
    {
        Unknown,
        Png,
        Jpeg
    };

    struct Header
    {
        Format Kind = Format::Unknown;
        uint32_t Width = 0;
        uint32_t Height = 0;
        // EXIF orientation, 1..8 (1: shown as stored). Only a jpg carries one.
        uint8_t Orientation = 1;
        // Bits per channel (a palette png: per index), as the file stores them.
        uint8_t BitDepth = 8;
        // False when the bytes end before the image does (a jpg without its end marker after the
        // scan data). A png's own checksums catch that when it's decoded.
        bool Complete = false;
    };

    // Reads the kind, size and orientation from the file's own header, without decoding. False when
    // the bytes aren't a png or jpg, stop before the header ends, or are a jpg with more than one
    // frame header (decoders disagree on which one counts).
    bool ReadHeader( const void* InData, size_t InSize, Header& OutHeader );

    // The size a InWidth x InHeight image gets under InMaxSize: its shape kept, its longest side at
    // most InMaxSize (0, or more than kMaxTextureSide: kMaxTextureSide), never enlarged.
    void FitSize( uint32_t InWidth, uint32_t InHeight, uint32_t InMaxSize, uint32_t& OutWidth, uint32_t& OutHeight );

    // Scales RGBA8 pixels down by area (each output texel is the average of the source area it
    // covers). Colour is averaged in linear light (decoded from sRGB, encoded back), alpha as is:
    // what the texture cooker does for its mips. Equal sizes copy. False (nothing written) when
    // the output would be larger than the input on either side.
    bool Resample( const uint8_t* InRgba, uint32_t InWidth, uint32_t InHeight, uint8_t* OutRgba, uint32_t InOutWidth, uint32_t InOutHeight );

    // Decodes a png or jpg into an RGBA8 image no longer than InMaxSize on its longest side (see
    // FitSize), turned upright by its EXIF orientation, with its full mip chain when InMips. The
    // caller owns the result (bimg::imageFree). Null with a reason in OutError when the bytes
    // aren't a complete, supported image: pngs need 8 or 16 bits per channel (or index), jpgs 8.
    // A jpg has no checksums, so one damaged in the middle (not cut short) still decodes, with
    // whatever the decoder makes of the damage. Running out of memory in its own buffers throws
    // std::bad_alloc, with nothing leaked.
    bimg::ImageContainer* Decode( const void* InData, size_t InSize, uint32_t InMaxSize, bool InMips, std::string& OutError );
}

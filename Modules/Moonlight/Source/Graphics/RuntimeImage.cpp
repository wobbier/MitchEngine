#include "Graphics/RuntimeImage.h"

#include "Utils/BGFXUtils.h"
#include <bimg/bimg.h>
#include <bimg/decode.h>
#include <bx/error.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>


namespace
{
    constexpr uint32_t kChannels = 4;
    // Steps of the linear-to-sRGB table: fine enough that an 8-bit value survives the round trip.
    constexpr uint32_t kEncodeSteps = 16384;


    // Frees a bimg image when its holder goes, whichever way Decode is left.
    struct ImageFree
    {
        void operator()( bimg::ImageContainer* InImage ) const
        {
            bimg::imageFree( InImage );
        }
    };
    using ImageHolder = std::unique_ptr<bimg::ImageContainer, ImageFree>;


    float SrgbToLinear( float InValue )
    {
        return InValue <= 0.04045f ? InValue / 12.92f : std::pow( ( InValue + 0.055f ) / 1.055f, 2.4f );
    }


    float LinearToSrgb( float InValue )
    {
        return InValue <= 0.0031308f ? InValue * 12.92f : 1.055f * std::pow( InValue, 1.f / 2.4f ) - 0.055f;
    }


    struct ColourTables
    {
        float Decode[256];
        uint8_t Encode[kEncodeSteps + 1];

        ColourTables()
        {
            for( uint32_t i = 0; i < 256; ++i )
            {
                Decode[i] = SrgbToLinear( static_cast<float>( i ) / 255.f );
            }
            for( uint32_t i = 0; i <= kEncodeSteps; ++i )
            {
                const float encoded = LinearToSrgb( static_cast<float>( i ) / static_cast<float>( kEncodeSteps ) );
                Encode[i] = static_cast<uint8_t>( std::clamp( encoded * 255.f + 0.5f, 0.f, 255.f ) );
            }
        }
    };


    // Built on first use; function-local statics initialise once, whichever thread gets there first.
    const ColourTables& Tables()
    {
        static const ColourTables s_tables;
        return s_tables;
    }


    uint16_t ReadBig16( const uint8_t* InData )
    {
        return static_cast<uint16_t>( ( InData[0] << 8 ) | InData[1] );
    }


    uint32_t ReadBig32( const uint8_t* InData )
    {
        return ( static_cast<uint32_t>( InData[0] ) << 24 ) | ( static_cast<uint32_t>( InData[1] ) << 16 ) | ( static_cast<uint32_t>( InData[2] ) << 8 ) | InData[3];
    }


    // The orientation tag (0x0112) of an EXIF block ("Exif\0\0" + a TIFF header + its first
    // directory); 1 when there is none or the block is cut short.
    uint8_t ReadExifOrientation( const uint8_t* InData, size_t InSize )
    {
        if( InSize < 14 || std::memcmp( InData, "Exif\0\0", 6 ) != 0 )
        {
            return 1;
        }
        const uint8_t* tiff = InData + 6;
        const size_t size = InSize - 6;
        const bool little = tiff[0] == 'I' && tiff[1] == 'I';
        if( !little && !( tiff[0] == 'M' && tiff[1] == 'M' ) )
        {
            return 1;
        }
        auto read16 = [little]( const uint8_t* InAt ) -> uint32_t {
            return little ? static_cast<uint32_t>( InAt[0] | ( InAt[1] << 8 ) ) : static_cast<uint32_t>( ( InAt[0] << 8 ) | InAt[1] );
        };
        auto read32 = [little]( const uint8_t* InAt ) -> uint32_t {
            return little
                ? ( static_cast<uint32_t>( InAt[0] ) | ( static_cast<uint32_t>( InAt[1] ) << 8 ) | ( static_cast<uint32_t>( InAt[2] ) << 16 ) | ( static_cast<uint32_t>( InAt[3] ) << 24 ) )
                : ReadBig32( InAt );
        };
        const size_t directory = read32( tiff + 4 );
        if( directory > size || size - directory < 2 )
        {
            return 1;
        }
        const uint32_t entries = read16( tiff + directory );
        for( uint32_t i = 0; i < entries; ++i )
        {
            const size_t entry = directory + 2 + static_cast<size_t>( i ) * 12;
            if( entry + 12 > size )
            {
                break;
            }
            // Tag 0x0112, stored as one SHORT (type 3).
            if( read16( tiff + entry ) == 0x0112 && read16( tiff + entry + 2 ) == 3 )
            {
                const uint32_t value = read16( tiff + entry + 8 );
                return value >= 1 && value <= 8 ? static_cast<uint8_t>( value ) : 1;
            }
        }
        return 1;
    }


    bool ReadPngHeader( const uint8_t* InData, size_t InSize, Moonlight::RuntimeImage::Header& OutHeader )
    {
        // Signature (8), then the IHDR chunk: length (4), "IHDR" (4), width (4), height (4), bit
        // depth (1), colour type (1).
        if( InSize < 26 || std::memcmp( InData + 12, "IHDR", 4 ) != 0 )
        {
            return false;
        }
        OutHeader.Width = ReadBig32( InData + 16 );
        OutHeader.Height = ReadBig32( InData + 20 );
        OutHeader.BitDepth = InData[24];
        // The decoder checks the data's checksums, which is what catches a file cut short.
        OutHeader.Complete = true;
        return true;
    }


    bool ReadJpegHeader( const uint8_t* InData, size_t InSize, Moonlight::RuntimeImage::Header& OutHeader )
    {
        bool sized = false;
        size_t at = 2;
        while( at + 4 <= InSize )
        {
            if( InData[at] != 0xFF )
            {
                return false;
            }
            const uint8_t marker = InData[at + 1];
            if( marker == 0xFF )
            {
                ++at;   // fill byte
                continue;
            }
            if( marker == 0xD8 || marker == 0x01 || ( marker >= 0xD0 && marker <= 0xD7 ) )
            {
                at += 2;    // markers without a length
                continue;
            }
            if( marker == 0xD9 )
            {
                return false;   // the image ended before it had a size
            }
            const size_t length = ReadBig16( InData + at + 2 );
            if( length < 2 )
            {
                return false;
            }
            const bool frame = marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
            if( frame )
            {
                // Precision (1), height (2), width (2). One frame only: the decoder takes the
                // first, so a second one must not get to change the size checked here.
                if( sized || at + 9 > InSize )
                {
                    return false;
                }
                OutHeader.BitDepth = InData[at + 4];
                OutHeader.Height = ReadBig16( InData + at + 5 );
                OutHeader.Width = ReadBig16( InData + at + 7 );
                sized = true;
            }
            else if( marker == 0xE1 && at + 2 + length <= InSize )
            {
                const uint8_t orientation = ReadExifOrientation( InData + at + 4, length - 2 );
                if( orientation != 1 )
                {
                    OutHeader.Orientation = orientation;
                }
            }
            else if( marker == 0xDA )
            {
                if( !sized )
                {
                    return false;
                }
                // Scan data follows. Inside it 0xFF is always followed by 0x00 or a restart
                // marker, so an end marker after this point is the image's own (a thumbnail's sits
                // in an earlier block). A complete file has it at the very end, or just before
                // whatever a camera appended.
                const size_t scan = at + 2 + length;
                for( size_t i = InSize; i >= scan + 2; --i )
                {
                    if( InData[i - 2] == 0xFF && InData[i - 1] == 0xD9 )
                    {
                        OutHeader.Complete = true;
                        break;
                    }
                }
                return true;
            }
            at += 2 + length;
        }
        // Ran out of bytes before the scan: the header may be whole, the image isn't.
        return sized;
    }


    // One row of a decoded image as RGBA8, whatever it was stored as.
    class SourceRows
    {
    public:
        bool Init( const bimg::ImageContainer& InImage )
        {
            bimg::ImageMip mip;
            if( !bimg::imageGetRawData( InImage, 0, 0, InImage.m_data, InImage.m_size, mip ) )
            {
                return false;
            }
            switch( InImage.m_format )
            {
            case bimg::TextureFormat::R8: m_bytes = 1; break;
            case bimg::TextureFormat::RG8: m_bytes = 2; break;
            case bimg::TextureFormat::RGB8: m_bytes = 3; break;
            case bimg::TextureFormat::RGBA8:
            case bimg::TextureFormat::BGRA8: m_bytes = 4; break;
            case bimg::TextureFormat::R16: m_bytes = 2; break;
            case bimg::TextureFormat::RG16: m_bytes = 4; break;
            case bimg::TextureFormat::RGBA16: m_bytes = 8; break;
            default:
                return false;
            }
            m_format = InImage.m_format;
            m_width = InImage.m_width;
            m_height = InImage.m_height;
            m_data = mip.m_data;
            return static_cast<uint64_t>( m_width ) * m_height * m_bytes <= mip.m_size;
        }

        uint32_t Width() const { return m_width; }
        uint32_t Height() const { return m_height; }

        void Read( uint32_t InRow, uint8_t* OutRgba ) const
        {
            const uint8_t* row = m_data + static_cast<size_t>( InRow ) * m_width * m_bytes;
            // 16-bit channels are stored in the host's byte order.
            auto wide = []( const uint8_t* InAt ) -> uint8_t {
                uint16_t value = 0;
                std::memcpy( &value, InAt, sizeof( value ) );
                return static_cast<uint8_t>( ( static_cast<uint32_t>( value ) * 255u + 32767u ) / 65535u );
            };
            switch( m_format )
            {
            case bimg::TextureFormat::R8:
                // Greyscale: the grey in every colour channel.
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = OutRgba[1] = OutRgba[2] = row[x];
                    OutRgba[3] = 255;
                }
                break;
            case bimg::TextureFormat::RG8:
                // Grey + alpha comes back as two channels: grey, then alpha.
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = OutRgba[1] = OutRgba[2] = row[x * 2];
                    OutRgba[3] = row[x * 2 + 1];
                }
                break;
            case bimg::TextureFormat::RGB8:
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = row[x * 3];
                    OutRgba[1] = row[x * 3 + 1];
                    OutRgba[2] = row[x * 3 + 2];
                    OutRgba[3] = 255;
                }
                break;
            case bimg::TextureFormat::RGBA8:
                std::memcpy( OutRgba, row, static_cast<size_t>( m_width ) * 4 );
                break;
            case bimg::TextureFormat::BGRA8:
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = row[x * 4 + 2];
                    OutRgba[1] = row[x * 4 + 1];
                    OutRgba[2] = row[x * 4];
                    OutRgba[3] = row[x * 4 + 3];
                }
                break;
            case bimg::TextureFormat::R16:
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = OutRgba[1] = OutRgba[2] = wide( row + x * 2 );
                    OutRgba[3] = 255;
                }
                break;
            case bimg::TextureFormat::RG16:
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = OutRgba[1] = OutRgba[2] = wide( row + x * 4 );
                    OutRgba[3] = wide( row + x * 4 + 2 );
                }
                break;
            case bimg::TextureFormat::RGBA16:
                for( uint32_t x = 0; x < m_width; ++x, OutRgba += 4 )
                {
                    OutRgba[0] = wide( row + x * 8 );
                    OutRgba[1] = wide( row + x * 8 + 2 );
                    OutRgba[2] = wide( row + x * 8 + 4 );
                    OutRgba[3] = wide( row + x * 8 + 6 );
                }
                break;
            default:
                break;
            }
        }

    private:
        const uint8_t* m_data = nullptr;
        bimg::TextureFormat::Enum m_format = bimg::TextureFormat::Unknown;
        uint32_t m_width = 0;
        uint32_t m_height = 0;
        uint32_t m_bytes = 0;
    };


    // Rows of pixels that already are RGBA8.
    class PixelRows
    {
    public:
        PixelRows( const uint8_t* InRgba, uint32_t InWidth, uint32_t InHeight )
            : m_data( InRgba )
            , m_width( InWidth )
            , m_height( InHeight )
        {
        }

        uint32_t Width() const { return m_width; }
        uint32_t Height() const { return m_height; }

        void Read( uint32_t InRow, uint8_t* OutRgba ) const
        {
            std::memcpy( OutRgba, m_data + static_cast<size_t>( InRow ) * m_width * kChannels, static_cast<size_t>( m_width ) * kChannels );
        }

    private:
        const uint8_t* m_data;
        uint32_t m_width;
        uint32_t m_height;
    };


    // The source texels one output texel covers along an axis: First..Last, with the two at the
    // ends covered only in part.
    struct Span
    {
        uint32_t First = 0;
        uint32_t Last = 0;
        float FirstWeight = 1.f;
        float LastWeight = 0.f;
    };


    std::vector<Span> BuildSpans( uint32_t InSource, uint32_t InTarget )
    {
        std::vector<Span> spans( InTarget );
        const double scale = static_cast<double>( InSource ) / static_cast<double>( InTarget );
        for( uint32_t i = 0; i < InTarget; ++i )
        {
            const double begin = i * scale;
            const double end = std::min( ( i + 1 ) * scale, static_cast<double>( InSource ) );
            Span& span = spans[i];
            span.First = std::min( static_cast<uint32_t>( begin ), InSource - 1 );
            span.Last = std::min( static_cast<uint32_t>( std::ceil( end ) ) - 1, InSource - 1 );
            span.Last = std::max( span.Last, span.First );
            if( span.First == span.Last )
            {
                span.FirstWeight = static_cast<float>( end - begin );
                span.LastWeight = 0.f;
            }
            else
            {
                span.FirstWeight = static_cast<float>( ( span.First + 1 ) - begin );
                span.LastWeight = static_cast<float>( end - span.Last );
            }
        }
        return spans;
    }


    // Area downscale of InRows into OutRgba, one source row at a time (the working memory is a few
    // rows, whatever the source's size).
    template<typename Rows>
    void ResampleRows( const Rows& InRows, uint8_t* OutRgba, uint32_t InOutWidth, uint32_t InOutHeight )
    {
        const uint32_t sourceWidth = InRows.Width();
        const uint32_t sourceHeight = InRows.Height();
        if( sourceWidth == InOutWidth && sourceHeight == InOutHeight )
        {
            for( uint32_t y = 0; y < InOutHeight; ++y )
            {
                InRows.Read( y, OutRgba + static_cast<size_t>( y ) * InOutWidth * kChannels );
            }
            return;
        }

        const ColourTables& tables = Tables();
        const std::vector<Span> columns = BuildSpans( sourceWidth, InOutWidth );
        const std::vector<Span> rows = BuildSpans( sourceHeight, InOutHeight );
        const float area = ( static_cast<float>( sourceWidth ) / static_cast<float>( InOutWidth ) ) * ( static_cast<float>( sourceHeight ) / static_cast<float>( InOutHeight ) );

        std::vector<uint8_t> packed( static_cast<size_t>( sourceWidth ) * kChannels );
        std::vector<float> linear( static_cast<size_t>( sourceWidth ) * kChannels );
        // The source row last squeezed to the output's width: neighbouring output rows share the
        // row their edges fall in.
        std::vector<float> squeezed( static_cast<size_t>( InOutWidth ) * kChannels );
        uint32_t squeezedRow = std::numeric_limits<uint32_t>::max();
        std::vector<float> sum( static_cast<size_t>( InOutWidth ) * kChannels );

        auto squeeze = [&]( uint32_t InRow ) {
            if( InRow == squeezedRow )
            {
                return;
            }
            squeezedRow = InRow;
            InRows.Read( InRow, packed.data() );
            for( size_t i = 0; i < linear.size(); i += kChannels )
            {
                linear[i] = tables.Decode[packed[i]];
                linear[i + 1] = tables.Decode[packed[i + 1]];
                linear[i + 2] = tables.Decode[packed[i + 2]];
                linear[i + 3] = static_cast<float>( packed[i + 3] ) * ( 1.f / 255.f );
            }
            for( uint32_t x = 0; x < InOutWidth; ++x )
            {
                const Span& span = columns[x];
                float* out = &squeezed[static_cast<size_t>( x ) * kChannels];
                for( uint32_t c = 0; c < kChannels; ++c )
                {
                    float total = linear[static_cast<size_t>( span.First ) * kChannels + c] * span.FirstWeight;
                    for( uint32_t s = span.First + 1; s < span.Last; ++s )
                    {
                        total += linear[static_cast<size_t>( s ) * kChannels + c];
                    }
                    if( span.Last > span.First )
                    {
                        total += linear[static_cast<size_t>( span.Last ) * kChannels + c] * span.LastWeight;
                    }
                    out[c] = total;
                }
            }
        };

        for( uint32_t y = 0; y < InOutHeight; ++y )
        {
            const Span& span = rows[y];
            std::fill( sum.begin(), sum.end(), 0.f );
            for( uint32_t s = span.First; s <= span.Last; ++s )
            {
                const float weight = s == span.First ? span.FirstWeight : s == span.Last ? span.LastWeight : 1.f;
                squeeze( s );
                for( size_t i = 0; i < sum.size(); ++i )
                {
                    sum[i] += squeezed[i] * weight;
                }
            }
            uint8_t* out = OutRgba + static_cast<size_t>( y ) * InOutWidth * kChannels;
            for( size_t i = 0; i < sum.size(); i += kChannels )
            {
                for( uint32_t c = 0; c < 3; ++c )
                {
                    const float value = std::clamp( sum[i + c] / area, 0.f, 1.f );
                    out[i + c] = tables.Encode[static_cast<uint32_t>( value * static_cast<float>( kEncodeSteps ) + 0.5f )];
                }
                out[i + 3] = static_cast<uint8_t>( std::clamp( sum[i + 3] / area, 0.f, 1.f ) * 255.f + 0.5f );
            }
        }
    }


    // Turns the pixels upright for an EXIF orientation (1..8); 5 to 8 swap width and height.
    void ApplyOrientation( std::vector<uint8_t>& InOutRgba, uint32_t& InOutWidth, uint32_t& InOutHeight, uint8_t InOrientation )
    {
        if( InOrientation <= 1 || InOrientation > 8 )
        {
            return;
        }
        const uint32_t width = InOutWidth;
        const uint32_t height = InOutHeight;
        const bool swaps = InOrientation >= 5;
        const uint32_t outWidth = swaps ? height : width;
        const uint32_t outHeight = swaps ? width : height;
        std::vector<uint8_t> turned( InOutRgba.size() );
        for( uint32_t y = 0; y < outHeight; ++y )
        {
            for( uint32_t x = 0; x < outWidth; ++x )
            {
                uint32_t sourceX = x;
                uint32_t sourceY = y;
                switch( InOrientation )
                {
                case 2: sourceX = width - 1 - x; break;                             // mirrored left to right
                case 3: sourceX = width - 1 - x; sourceY = height - 1 - y; break;   // upside down
                case 4: sourceY = height - 1 - y; break;                            // mirrored top to bottom
                case 5: sourceX = y; sourceY = x; break;                            // transposed
                case 6: sourceX = y; sourceY = height - 1 - x; break;               // needs a quarter turn clockwise
                case 7: sourceX = width - 1 - y; sourceY = height - 1 - x; break;   // transposed the other way
                case 8: sourceX = width - 1 - y; sourceY = x; break;                // needs a quarter turn anticlockwise
                default: break;
                }
                std::memcpy( &turned[( static_cast<size_t>( y ) * outWidth + x ) * kChannels], &InOutRgba[( static_cast<size_t>( sourceY ) * width + sourceX ) * kChannels], kChannels );
            }
        }
        InOutRgba.swap( turned );
        InOutWidth = outWidth;
        InOutHeight = outHeight;
    }
}


namespace Moonlight::RuntimeImage
{
    bool ReadHeader( const void* InData, size_t InSize, Header& OutHeader )
    {
        OutHeader = Header();
        const uint8_t* data = static_cast<const uint8_t*>( InData );
        static const uint8_t kPng[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        if( data && InSize >= sizeof( kPng ) && std::memcmp( data, kPng, sizeof( kPng ) ) == 0 )
        {
            OutHeader.Kind = Format::Png;
            return ReadPngHeader( data, InSize, OutHeader );
        }
        if( data && InSize >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF )
        {
            OutHeader.Kind = Format::Jpeg;
            return ReadJpegHeader( data, InSize, OutHeader );
        }
        return false;
    }


    void FitSize( uint32_t InWidth, uint32_t InHeight, uint32_t InMaxSize, uint32_t& OutWidth, uint32_t& OutHeight )
    {
        const uint32_t limit = InMaxSize == 0 || InMaxSize > kMaxTextureSide ? kMaxTextureSide : InMaxSize;
        const uint32_t longest = std::max( InWidth, InHeight );
        OutWidth = InWidth;
        OutHeight = InHeight;
        if( longest > limit )
        {
            // The longest side lands on the limit exactly; the other keeps the shape, rounded.
            OutWidth = static_cast<uint32_t>( ( static_cast<uint64_t>( InWidth ) * limit + longest / 2 ) / longest );
            OutHeight = static_cast<uint32_t>( ( static_cast<uint64_t>( InHeight ) * limit + longest / 2 ) / longest );
        }
        OutWidth = std::max( OutWidth, 1u );
        OutHeight = std::max( OutHeight, 1u );
    }


    bool Resample( const uint8_t* InRgba, uint32_t InWidth, uint32_t InHeight, uint8_t* OutRgba, uint32_t InOutWidth, uint32_t InOutHeight )
    {
        if( !InRgba || !OutRgba || InOutWidth == 0 || InOutHeight == 0 || InOutWidth > InWidth || InOutHeight > InHeight )
        {
            return false;
        }
        ResampleRows( PixelRows( InRgba, InWidth, InHeight ), OutRgba, InOutWidth, InOutHeight );
        return true;
    }


    bimg::ImageContainer* Decode( const void* InData, size_t InSize, uint32_t InMaxSize, bool InMips, std::string& OutError )
    {
        if( !InData || InSize == 0 )
        {
            OutError = "the file is empty";
            return nullptr;
        }
        Header header;
        if( !ReadHeader( InData, InSize, header ) )
        {
            OutError = header.Kind == Format::Unknown ? "not a png or jpg image" : "its header is cut short or malformed";
            return nullptr;
        }
        if( !header.Complete )
        {
            OutError = "the file is cut short (the image data has no end)";
            return nullptr;
        }
        if( header.Width == 0 || header.Height == 0 || header.Width > kMaxSourceSide || header.Height > kMaxSourceSide )
        {
            OutError = "it is " + std::to_string( header.Width ) + "x" + std::to_string( header.Height ) + "; images may be 1 to " + std::to_string( kMaxSourceSide ) + " texels on a side";
            return nullptr;
        }
        // bimg's png reader gets greys of 2 and 4 bits too dark and leaves the last texels of a
        // 1, 2 or 4-bit image unwritten when they don't fill a byte, so those are refused whole.
        if( header.Kind == Format::Png ? ( header.BitDepth != 8 && header.BitDepth != 16 ) : header.BitDepth != 8 )
        {
            OutError = std::string( header.Kind == Format::Png ? "pngs need 8 or 16 bits per channel" : "jpgs need 8 bits per channel" ) + "; this one has " + std::to_string( header.BitDepth );
            return nullptr;
        }
        const uint64_t texels = static_cast<uint64_t>( header.Width ) * header.Height * ( header.BitDepth == 16 ? 2u : 1u );
        if( texels > kMaxSourceTexels )
        {
            OutError = "it is " + std::to_string( header.Width ) + "x" + std::to_string( header.Height ) + " at " + std::to_string( header.BitDepth )
                + " bits; images may have " + std::to_string( kMaxSourceTexels / 1000000u ) + " million texels (half that at 16 bits)";
            return nullptr;
        }
        if( InSize > std::numeric_limits<uint32_t>::max() )
        {
            OutError = "the file is too large";
            return nullptr;
        }

        bx::AllocatorI* allocator = Moonlight::getDefaultAllocator();
        bx::Error error;
        ImageHolder decoded( bimg::imageParse( allocator, InData, static_cast<uint32_t>( InSize ), bimg::TextureFormat::Count, &error ) );
        if( !decoded )
        {
            const bx::StringLiteral& reason = error.getMessage();
            OutError = "the decoder refused it";
            if( !reason.isEmpty() )
            {
                OutError += " (" + std::string( reason.getCPtr(), static_cast<size_t>( reason.getLength() ) ) + ")";
            }
            return nullptr;
        }
        // The header decided what this is; a decoder for some other format doesn't get a say.
        if( decoded->m_parser != ( header.Kind == Format::Png ? bimg::ImageParser::Png : bimg::ImageParser::Jpeg ) )
        {
            OutError = header.Kind == Format::Png ? "it isn't a valid png" : "it isn't a valid jpg";
            return nullptr;
        }
        SourceRows rows;
        const bool flat = decoded->m_numLayers == 1 && !decoded->m_cubeMap && decoded->m_depth <= 1 && decoded->m_width > 0 && decoded->m_height > 0
            && decoded->m_width <= kMaxSourceSide && decoded->m_height <= kMaxSourceSide;
        if( !flat || !rows.Init( *decoded ) )
        {
            OutError = "its pixel format isn't supported (8 or 16 bits per channel: grey, grey + alpha, RGB or RGBA)";
            return nullptr;
        }

        uint32_t width = 0;
        uint32_t height = 0;
        FitSize( rows.Width(), rows.Height(), InMaxSize, width, height );
        std::vector<uint8_t> base( static_cast<size_t>( width ) * height * kChannels );
        ResampleRows( rows, base.data(), width, height );
        decoded.reset();
        ApplyOrientation( base, width, height, header.Orientation );

        ImageHolder image( bimg::imageAlloc( allocator, bimg::TextureFormat::RGBA8, static_cast<uint16_t>( width ), static_cast<uint16_t>( height ), 1, 1, false, InMips ) );
        if( !image )
        {
            OutError = "out of memory";
            return nullptr;
        }
        const uint8_t* previous = nullptr;
        uint32_t previousWidth = 0;
        uint32_t previousHeight = 0;
        for( uint8_t lod = 0; lod < image->m_numMips; ++lod )
        {
            bimg::ImageMip mip;
            if( !bimg::imageGetRawData( *image, 0, lod, image->m_data, image->m_size, mip ) || mip.m_size < static_cast<uint64_t>( mip.m_width ) * mip.m_height * kChannels )
            {
                OutError = "its mip chain couldn't be laid out";
                return nullptr;
            }
            uint8_t* texels = const_cast<uint8_t*>( mip.m_data );
            if( lod == 0 )
            {
                std::memcpy( texels, base.data(), base.size() );
            }
            else
            {
                // Each level is the one above it, halved by area in linear light.
                ResampleRows( PixelRows( previous, previousWidth, previousHeight ), texels, mip.m_width, mip.m_height );
            }
            previous = texels;
            previousWidth = mip.m_width;
            previousHeight = mip.m_height;
        }
        return image.release();
    }
}

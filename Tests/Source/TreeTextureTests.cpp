#include <doctest/doctest.h>

#include "Procedural/Tree/TreeAsset.h"
#include "Procedural/Tree/TreePresets.h"
#include "Procedural/Tree/TreeTextures.h"
#include "Path.h"
#include <SDL_stdinc.h>
#include <bimg/bimg.h>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace TreeTextureTest
{
    // Mean absolute difference between two columns (or rows) of an RGBA8 image.
    double EdgeDifference( const MitchTree::Image& InImage, bool InColumns, int InA, int InB )
    {
        double sum = 0.0;
        const int count = InColumns ? InImage.Height : InImage.Width;
        for( int i = 0; i < count; ++i )
        {
            const int ax = InColumns ? InA : i, ay = InColumns ? i : InA, bx = InColumns ? InB : i, by = InColumns ? i : InB;
            for( int c = 0; c < 3; ++c )
            {
                sum += std::abs( InImage.Pixels[( static_cast<size_t>( ay ) * InImage.Width + ax ) * 4 + c] - InImage.Pixels[( static_cast<size_t>( by ) * InImage.Width + bx ) * 4 + c] );
            }
        }
        return sum / ( count * 3.0 );
    }


    double AlphaCoverage( const uint8_t* InPixels, uint32_t InWidth, uint32_t InHeight, float InCutoff )
    {
        size_t covered = 0;
        for( size_t i = 0; i < static_cast<size_t>( InWidth ) * InHeight; ++i ) covered += InPixels[i * 4 + 3] / 255.f > InCutoff;
        return static_cast<double>( covered ) / ( static_cast<double>( InWidth ) * InHeight );
    }


    double Cross( const Vector2& InOrigin, const Vector2& InA, const Vector2& InB )
    {
        return ( static_cast<double>( InA.x ) - InOrigin.x ) * ( static_cast<double>( InB.y ) - InOrigin.y ) - ( static_cast<double>( InA.y ) - InOrigin.y ) * ( static_cast<double>( InB.x ) - InOrigin.x );
    }


    double PolygonArea( const std::vector<Vector2>& InPolygon )
    {
        double area = 0.0;
        for( size_t i = 0; i < InPolygon.size(); ++i )
        {
            const Vector2& a = InPolygon[i];
            const Vector2& b = InPolygon[( i + 1 ) % InPolygon.size()];
            area += static_cast<double>( a.x ) * b.y - static_cast<double>( b.x ) * a.y;
        }
        return std::abs( area ) * 0.5;
    }


    // Every turn the same way (collinear corners allowed).
    bool IsConvex( const std::vector<Vector2>& InPolygon )
    {
        bool left = false, right = false;
        for( size_t i = 0; i < InPolygon.size(); ++i )
        {
            const double turn = Cross( InPolygon[i], InPolygon[( i + 1 ) % InPolygon.size()], InPolygon[( i + 2 ) % InPolygon.size()] );
            left |= turn > 1e-9;
            right |= turn < -1e-9;
        }
        return !( left && right );
    }


    // Inside a convex polygon or on its edge (a texel's width of float error allowed).
    bool Inside( const std::vector<Vector2>& InPolygon, const Vector2& InPoint )
    {
        bool left = false, right = false;
        for( size_t i = 0; i < InPolygon.size(); ++i )
        {
            const double side = Cross( InPolygon[i], InPolygon[( i + 1 ) % InPolygon.size()], InPoint );
            left |= side > 1e-7;
            right |= side < -1e-7;
        }
        return !( left && right );
    }
}


TEST_CASE( "MitchTree textures: every bark style tiles seamlessly" )
{
    using namespace TreeTextureTest;
    for( MitchTree::BarkStyle style : { MitchTree::BarkStyle::Furrowed, MitchTree::BarkStyle::Plated, MitchTree::BarkStyle::Smooth,
             MitchTree::BarkStyle::Birch, MitchTree::BarkStyle::Ringed, MitchTree::BarkStyle::Weathered } )
    {
        CAPTURE( static_cast<int>( style ) );
        MitchTree::BarkTexture settings;
        settings.Style = style;
        settings.Resolution = 128;
        const MitchTree::BarkImages bark = MitchTree::GenerateBark( settings );
        REQUIRE( bark.Color.Width == 128 );
        REQUIRE( bark.Normal.Pixels.size() == bark.Color.Pixels.size() );
        // The wrap seam differs no more than two neighbouring interior columns/rows do.
        const double seamX = EdgeDifference( bark.Color, true, 0, 127 ), interiorX = EdgeDifference( bark.Color, true, 63, 64 );
        const double seamY = EdgeDifference( bark.Color, false, 0, 127 ), interiorY = EdgeDifference( bark.Color, false, 63, 64 );
        CHECK( seamX < interiorX * 2.5 + 2.0 );
        CHECK( seamY < interiorY * 2.5 + 2.0 );
        // Not a flat fill.
        CHECK( EdgeDifference( bark.Color, true, 10, 70 ) > 1.0 );
    }
}


TEST_CASE( "MitchTree textures: leaf atlases are deterministic and fill every cell" )
{
    using namespace TreeTextureTest;
    for( MitchTree::LeafShape shape : { MitchTree::LeafShape::Oval, MitchTree::LeafShape::Lobed, MitchTree::LeafShape::Palmate,
             MitchTree::LeafShape::Serrated, MitchTree::LeafShape::Round, MitchTree::LeafShape::Needles, MitchTree::LeafShape::Frond } )
    {
        CAPTURE( static_cast<int>( shape ) );
        MitchTree::LeafTexture settings;
        settings.Shape = shape;
        settings.Resolution = 256;
        const MitchTree::LeafImages a = MitchTree::GenerateLeaves( settings );
        const MitchTree::LeafImages b = MitchTree::GenerateLeaves( settings );
        CHECK( a.Color.Pixels == b.Color.Pixels );
        const std::vector<MitchTree::LeafRegion> regions = MitchTree::GeneratedLeafRegions( settings );
        if( shape == MitchTree::LeafShape::Frond )
        {
            CHECK( regions.empty() );
            CHECK( AlphaCoverage( a.Color.Pixels.data(), 256, 256, 0.5f ) > 0.15 );
            continue;
        }
        REQUIRE( regions.size() == static_cast<size_t>( settings.Columns * settings.Rows ) );
        for( const MitchTree::LeafRegion& region : regions )
        {
            // Some leaf in each cell, and the stalk at its pivot.
            const int x0 = static_cast<int>( region.Rect.x * 256 ), y0 = static_cast<int>( region.Rect.y * 256 );
            const int x1 = static_cast<int>( region.Rect.z * 256 ), y1 = static_cast<int>( region.Rect.w * 256 );
            size_t covered = 0;
            for( int y = y0; y < y1; ++y ) for( int x = x0; x < x1; ++x ) covered += a.Color.Pixels[( static_cast<size_t>( y ) * 256 + x ) * 4 + 3] > 128;
            CHECK( static_cast<double>( covered ) / ( ( x1 - x0 ) * ( y1 - y0 ) ) > 0.04 );
            const int px = static_cast<int>( region.Pivot.x * 256 ), py = static_cast<int>( region.Pivot.y * 256 ) - 2;
            CHECK( a.Color.Pixels[( static_cast<size_t>( py ) * 256 + px ) * 4 + 3] > 64 );
        }
    }
}


TEST_CASE( "MitchTree textures: baked channels are mipmapped and keep leaf coverage" )
{
    using namespace TreeTextureTest;
    const std::filesystem::path folder = std::filesystem::path( Path( ".tmp" ).FullPath ) / "Tests" / "TreeTextures";
    std::filesystem::create_directories( folder );
    MitchTree::TreeRecipe recipe;
    REQUIRE( MitchTree::MakePreset( "Oak", recipe ) );
    recipe.LeafTextures.Resolution = 256;
    recipe.BarkTextures.Resolution = 128;
    const std::string file = ( folder / "Coverage.mtree" ).string();
    std::string error;
    REQUIRE( MitchTree::SaveRecipe( file, recipe, error ) );
    const std::string local = Path( file ).GetLocalPathString();
    for( const std::string& channel : MitchTree::TextureChannels() )
    {
        CAPTURE( channel );
        bimg::ImageContainer* image = MitchTree::BakeChannel( local, channel, error );
        REQUIRE_MESSAGE( image, error );
        CHECK( image->m_numMips > 4 );
        if( channel == "leaf-color" )
        {
            bimg::ImageMip full, small;
            REQUIRE( bimg::imageGetRawData( *image, 0, 0, image->m_data, image->m_size, full ) );
            REQUIRE( bimg::imageGetRawData( *image, 0, 4, image->m_data, image->m_size, small ) );
            const double fullCoverage = AlphaCoverage( full.m_data, full.m_width, full.m_height, recipe.Foliage.AlphaCutoff );
            const double smallCoverage = AlphaCoverage( small.m_data, small.m_width, small.m_height, recipe.Foliage.AlphaCutoff );
            MESSAGE( "coverage " << fullCoverage << " full, " << smallCoverage << " at mip 4" );
            CHECK( std::abs( smallCoverage - fullCoverage ) < 0.08 );
        }
        bimg::imageFree( image );
    }
    CHECK_FALSE( MitchTree::BakeChannel( local, "nonsense", error ) );
    // Exporting writes ordinary PNGs.
    const MitchTree::BarkImages bark = MitchTree::GenerateBark( recipe.BarkTextures );
    CHECK( MitchTree::WritePng( bark.Color, ( folder / "Bark.png" ).string(), error ) );
    CHECK( std::filesystem::file_size( folder / "Bark.png" ) > 1000 );
}


TEST_CASE( "MitchTree textures: a leaf picture's outline holds every texel its baked mips can show" )
{
    using namespace TreeTextureTest;
    // Leaf cards are cut to these outlines, so a texel that passes the alpha test outside one would
    // be a leaf clipped by a straight edge. Checked against the texture as it is baked: mip 0 and
    // the mips below it, whose alpha is rescaled to keep coverage.
    // Every preset, and an atlas whose cells don't fall on texel boundaries at every mip (three
    // across a 512 texture) with a low cutoff, where filtering carries a passing alpha furthest.
    std::vector<std::string> names = MitchTree::PresetNames();
    names.push_back( "Oak, 3 x 3" );
    for( const std::string& name : names )
    {
        CAPTURE( name );
        MitchTree::TreeRecipe recipe;
        const bool odd = name == "Oak, 3 x 3";
        REQUIRE( MitchTree::MakePreset( odd ? "Oak" : name, recipe ) );
        if( odd )
        {
            recipe.LeafTextures.Columns = 3;
            recipe.LeafTextures.Rows = 3;
            recipe.LeafTextures.Resolution = 512;
            recipe.Foliage.AlphaCutoff = 0.2f;
        }
        if( recipe.Leaves.Kind == MitchTree::LeafKind::None || recipe.Leaves.Kind == MitchTree::LeafKind::Frond ) continue;
        const float cutoff = recipe.Foliage.AlphaCutoff;
        const std::vector<MitchTree::LeafRegion> regions = MitchTree::GeneratedLeafRegions( recipe.LeafTextures );
        const std::vector<std::vector<Vector2>> hulls = MitchTree::GeneratedLeafHulls( recipe.LeafTextures, cutoff );
        REQUIRE( hulls.size() == regions.size() );
        // The same again comes from the cache.
        CHECK( MitchTree::GeneratedLeafHulls( recipe.LeafTextures, cutoff ).size() == hulls.size() );

        std::vector<std::vector<Vector2>> fine, coarse;
        double fineArea = 0.0, coarseArea = 0.0;
        size_t corners = 0;
        for( size_t r = 0; r < regions.size(); ++r )
        {
            CAPTURE( r );
            const Vector4& rect = regions[r].Rect;
            const double cell = static_cast<double>( rect.z - rect.x ) * ( rect.w - rect.y );
            REQUIRE( hulls[r].size() >= 3 );
            // As the generator asks for them: up to eight corners, fewer while that costs under 5%
            // of the hull's area, and four for the far levels.
            const std::vector<Vector2> eight = MitchTree::FitOutline( hulls[r], 8, rect );
            fine.push_back( MitchTree::FitOutline( hulls[r], 8, rect, 0.05f ) );
            coarse.push_back( MitchTree::FitOutline( hulls[r], 4, rect ) );
            CHECK( eight.size() <= 8 );
            CHECK( fine.back().size() <= eight.size() );
            CHECK( PolygonArea( fine.back() ) <= std::max( PolygonArea( eight ), PolygonArea( hulls[r] ) * 1.05 ) + 1e-6 );
            CHECK( coarse.back().size() <= 4 );
            for( const std::vector<Vector2>* outline : { &fine.back(), &coarse.back() } )
            {
                REQUIRE( outline->size() >= 3 );
                CHECK( IsConvex( *outline ) );
                CHECK( PolygonArea( *outline ) >= PolygonArea( hulls[r] ) - 1e-6 );
                CHECK( PolygonArea( *outline ) <= cell + 1e-6 );
                for( const Vector2& point : *outline )
                {
                    CHECK( point.x >= rect.x - 1e-5f );
                    CHECK( point.x <= rect.z + 1e-5f );
                    CHECK( point.y >= rect.y - 1e-5f );
                    CHECK( point.y <= rect.w + 1e-5f );
                }
            }
            // Worth cutting: a picture is a twig or a spray, never its whole cell.
            // (Small cells of a small texture are mostly margin by the fifth mip.)
            if( !odd ) CHECK( PolygonArea( fine.back() ) < 0.75 * cell );
            fineArea += PolygonArea( fine.back() ) / cell / static_cast<double>( regions.size() );
            coarseArea += PolygonArea( coarse.back() ) / cell / static_cast<double>( regions.size() );
            corners += fine.back().size();
        }
        MESSAGE( name << ": a card draws " << fineArea << " of its picture's cell with " << static_cast<double>( corners ) / static_cast<double>( regions.size() ) << " corners, " << coarseArea << " with four" );

        std::string error;
        bimg::ImageContainer* image = MitchTree::BakeChannel( recipe, "leaf-color", error );
        REQUIRE_MESSAGE( image, error );
        size_t shown = 0, outside = 0;
        for( uint8_t level = 0; level < 5 && level < image->m_numMips; ++level )
        {
            bimg::ImageMip mip;
            REQUIRE( bimg::imageGetRawData( *image, 0, level, image->m_data, image->m_size, mip ) );
            for( uint32_t y = 0; y < mip.m_height; ++y )
            {
                for( uint32_t x = 0; x < mip.m_width; ++x )
                {
                    if( mip.m_data[( static_cast<size_t>( y ) * mip.m_width + x ) * 4 + 3] / 255.f < cutoff ) continue;
                    ++shown;
                    const Vector2 texel( ( static_cast<float>( x ) + 0.5f ) / static_cast<float>( mip.m_width ), ( static_cast<float>( y ) + 0.5f ) / static_cast<float>( mip.m_height ) );
                    bool held = false;
                    for( size_t r = 0; r < regions.size() && !held; ++r )
                    {
                        const Vector4& rect = regions[r].Rect;
                        if( texel.x < rect.x || texel.x >= rect.z || texel.y < rect.y || texel.y >= rect.w ) continue;
                        held = Inside( hulls[r], texel ) && Inside( fine[r], texel ) && Inside( coarse[r], texel );
                    }
                    outside += held ? 0 : 1;
                }
            }
        }
        bimg::imageFree( image );
        CHECK( shown > 1000 );
        CHECK( outside == 0 );
    }
    // No alpha test, nothing to cut.
    CHECK( MitchTree::GeneratedLeafHulls( MitchTree::LeafTexture(), 0.f ).empty() );
    // A hull that already fits is returned as it is, and one no edge can leave falls back to its box.
    const std::vector<Vector2> square = { Vector2( 0.f, 0.f ), Vector2( 1.f, 0.f ), Vector2( 1.f, 1.f ), Vector2( 0.f, 1.f ) };
    CHECK( MitchTree::FitOutline( square, 8, Vector4( 0.f, 0.f, 1.f, 1.f ) ).size() == 4 );
    const std::vector<Vector2> octagon = { Vector2( 0.3f, 0.f ), Vector2( 0.7f, 0.f ), Vector2( 1.f, 0.3f ), Vector2( 1.f, 0.7f ),
        Vector2( 0.7f, 1.f ), Vector2( 0.3f, 1.f ), Vector2( 0.f, 0.7f ), Vector2( 0.f, 0.3f ) };
    const std::vector<Vector2> boxed = MitchTree::FitOutline( octagon, 4, Vector4( 0.f, 0.f, 1.f, 1.f ) );
    REQUIRE( boxed.size() == 4 );
    CHECK( PolygonArea( boxed ) == doctest::Approx( 1.0 ) );
    CHECK( MitchTree::FitOutline( {}, 8, Vector4( 0.f, 0.f, 1.f, 1.f ) ).empty() );
}


// Writes every preset's generated maps to .tmp/TreeTextures for a look (ME_TREE_TEXTURE_EXPORT=1).
TEST_CASE( "MitchTree textures: export preset maps" )
{
    if( !SDL_getenv( "ME_TREE_TEXTURE_EXPORT" ) ) return;
    const std::filesystem::path folder = std::filesystem::path( Path( ".tmp" ).FullPath ) / "TreeTextures";
    std::filesystem::create_directories( folder );
    for( const std::string& name : MitchTree::PresetNames() )
    {
        MitchTree::TreeRecipe recipe;
        REQUIRE( MitchTree::MakePreset( name, recipe ) );
        std::string error;
        const MitchTree::BarkImages bark = MitchTree::GenerateBark( recipe.BarkTextures );
        CHECK( MitchTree::WritePng( bark.Color, ( folder / ( name + "_BarkColor.png" ) ).string(), error ) );
        CHECK( MitchTree::WritePng( bark.Normal, ( folder / ( name + "_BarkNormal.png" ) ).string(), error ) );
        if( recipe.Leaves.Kind == MitchTree::LeafKind::None ) continue;
        const MitchTree::LeafImages leaves = MitchTree::GenerateLeaves( recipe.LeafTextures );
        CHECK( MitchTree::WritePng( leaves.Color, ( folder / ( name + "_LeafColor.png" ) ).string(), error ) );
        CHECK( MitchTree::WritePng( leaves.Normal, ( folder / ( name + "_LeafNormal.png" ) ).string(), error ) );
    }
}

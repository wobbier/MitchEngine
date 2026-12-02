#pragma once
#include "TreeRecipe.h"
#include <cstdint>
#include <string>
#include <vector>

namespace bimg { struct ImageContainer; }

// Procedural bark and leaf textures for MitchTree. A recipe's generated textures are virtual
// sub-assets ("<tree>.mtree#bark-color"): the texture loader bakes them from the recipe (with
// mip chains) instead of reading a file, so they always match the recipe and need no files.
namespace MitchTree
{
    struct Image
    {
        int Width = 0;
        int Height = 0;
        std::vector<uint8_t> Pixels;    // RGBA8, rows top to bottom
    };

    struct BarkImages
    {
        Image Color;    // sRGB
        Image Normal;   // tangent space, +Y along increasing v
        Image Orm;      // R occlusion, G roughness, B metallic
    };

    struct LeafImages
    {
        Image Color;    // sRGB, alpha = coverage
        Image Normal;
    };

    BarkImages GenerateBark( const BarkTexture& InSettings );
    LeafImages GenerateLeaves( const LeafTexture& InSettings );
    // The leaf pictures a generated atlas contains (known without rasterizing it).
    std::vector<LeafRegion> GeneratedLeafRegions( const LeafTexture& InSettings );
    // Around each of those pictures (same order), the convex hull in texture coordinates of what it
    // can show: the texels that pass the alpha test at InAlphaCutoff on the baked texture's first
    // mips, widened by the half texel filtering can add. Leaf cards are cut to it (FitOutline), so
    // the empty corners of a picture are never rasterized. Empty for a picture that shows nothing,
    // and no hulls at all without an alpha test. Kept per atlas and cutoff after the first call.
    std::vector<std::vector<Vector2>> GeneratedLeafHulls( const LeafTexture& InSettings, float InAlphaCutoff );
    // A convex polygon of at most InMaxVertices (4 or more) around InHull that stays inside InRect
    // (u0, v0, u1, v1): edges are taken out one at a time, each time the one whose removal adds the
    // least area. With InSlack, more edges go after that (down to 4 corners) for as long as the
    // polygon's area stays within that share over the hull's: 0.05 trades up to 5% more area for
    // fewer triangles. When InMaxVertices can't be reached without leaving InRect, the hull's
    // bounding rectangle.
    std::vector<Vector2> FitOutline( const std::vector<Vector2>& InHull, int InMaxVertices, const Vector4& InRect, float InSlack = 0.f );

    // Virtual texture channels of a recipe: bark-color, bark-normal, bark-orm, leaf-color, leaf-normal.
    const std::vector<std::string>& TextureChannels();
    std::string ChannelPath( const std::string& InRecipePath, const std::string& InChannel );
    // A mipmapped RGBA8 image for one channel of the recipe at InRecipePath (used by Texture loads of
    // "<recipe>#<channel>" paths). Alpha-tested leaf mips keep their coverage.
    bimg::ImageContainer* BakeChannel( const std::string& InRecipePath, const std::string& InChannel, std::string& OutError );
    // The same from a recipe in memory (the MitchTree editor previews unsaved texture settings).
    bimg::ImageContainer* BakeChannel( const TreeRecipe& InRecipe, const std::string& InChannel, std::string& OutError );

    // Writes an image as PNG (exporting textures for editing elsewhere).
    bool WritePng( const Image& InImage, const std::string& InFullPath, std::string& OutError );
}

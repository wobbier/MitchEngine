#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Moonlight
{
    // How a model's meshes get levels of detail (its import settings; see ModelResourceMetadata).
    struct MeshLodSettings
    {
        // Simplified levels after the full mesh (0 = none).
        int Levels = 2;
        // Each level keeps this fraction of the previous level's triangles.
        float Reduction = 0.5f;
        // Relative screen height (the mesh's bounding sphere over the view's height) below which
        // level 1 draws; each further level switches at half the previous height.
        float TransitionHeight = 0.3f;
        // Meshes with fewer triangles keep full detail only.
        uint32_t MinTriangles = 256;
        // Largest deviation a level may introduce, relative to the mesh's size.
        float MaxError = 0.02f;
    };

    // One level of detail: an index list over the full mesh's vertices.
    struct MeshLod
    {
        std::vector<uint32_t> Indices;
        // Drawn while the mesh covers less than this relative screen height.
        float ScreenHeight = 0.f;
    };

    // Simplifies a triangle list (meshoptimizer; attribute seams found from coincident positions are
    // kept closed) into progressively coarser levels sharing the same vertices. Stops early when a
    // level can't get meaningfully smaller than the one before it.
    std::vector<MeshLod> BuildMeshLods( const float* InPositions, size_t InVertexCount, size_t InPositionStride, const std::vector<uint32_t>& InIndices, const MeshLodSettings& InSettings );

    // Relative screen height of a bounding sphere: its diameter over the height the view sees at its
    // distance (perspective), or over the view's height (orthographic). Can exceed 1 when close.
    float RelativeScreenHeight( float InRadius, float InDistance, float InVerticalFovDegrees, bool InOrthographic, float InOrthographicSize );

    // The level to draw (0 = full detail) for a mesh covering InScreenHeight; InBias scales the
    // height first (above 1 keeps detail longer).
    uint8_t SelectLod( float InScreenHeight, const float* InLodHeights, size_t InLodCount, float InBias = 1.f );

    // A mesh's LOD crossfade (ME-279): the level shown, the one fading out (0xFF = none) and when
    // the fade began. StepLodCrossfade takes this frame's selected level and the time (seconds):
    // a change starts a InSeconds fade from the level shown, and a change mid-fade restarts it
    // from the level then shown. The first frame takes the selection as is. OutProgress is the
    // incoming level's share, 0..1 (1 = settled).
    struct LodCrossfade
    {
        uint8_t Shown = 0xFF;
        uint8_t From = 0xFF;
        double Start = 0.0;
    };
    void StepLodCrossfade( LodCrossfade& InOutState, uint8_t InSelected, double InNow, float InSeconds, float& OutProgress );

    // The camera levels are picked for, one frame to the next, to tell a cut from a move: a cut to
    // another shot, a teleport, another camera made main, a snap zoom. Half a scene's meshes can
    // change level on that frame, and there is nothing to fade from (the whole picture changed),
    // so levels snap instead of each crossfading on its own.
    //
    // StepLodCamera takes this frame's camera and returns true on a cut:
    // - it moved further than kLodCutDistance and kLodCutTravelRatio times what it moved the frame
    //   before (so a fast camera is not a cut, however fast), or
    // - its view scale (the tangent of half the field of view, or the orthographic size) changed
    //   by more than kLodCutZoom, or it changed projection.
    // The first frame is not a cut. kLodCutDistance is also how far a mesh may move in a frame
    // before its own level snaps (RenderCore).
    constexpr float kLodCutDistance = 5.f;
    constexpr float kLodCutTravelRatio = 4.f;
    constexpr float kLodCutZoom = 1.5f;
    struct LodCamera
    {
        float Position[3] = { 0.f, 0.f, 0.f };
        float ViewScale = 0.f;
        // How far it moved in the frame before.
        float Travel = 0.f;
        bool Orthographic = false;
        bool Valid = false;
    };
    bool StepLodCamera( LodCamera& InOutState, float InX, float InY, float InZ, float InVerticalFovDegrees, bool InOrthographic, float InOrthographicSize );
}

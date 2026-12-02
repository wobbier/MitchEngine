#include <doctest/doctest.h>
#include "Graphics/RenderTextureOcclusion.h"
#include "Graphics/Texture.h"

namespace RenderTextureOcclusionTest
{
    using Moonlight::RenderTextureOcclusion;

    RenderTextureOcclusion::Viewer At( float InX, float InFrontX = 0.f, float InFov = 45.f )
    {
        RenderTextureOcclusion::Viewer viewer;
        viewer.Position[0] = InX;
        viewer.Front[0] = InFrontX;
        viewer.Front[2] = 1.f;
        viewer.Scale = InFov;
        return viewer;
    }

    // One frame from a camera at InX, with one queried draw of InTexture; returns its ticket.
    uint32_t Frame( RenderTextureOcclusion& InOcclusion, uint32_t InFrame, uint16_t InTexture, float InX = 0.f )
    {
        InOcclusion.BeginFrame( InFrame );
        InOcclusion.AddViewer( At( InX ) );
        return InTexture != 0 ? InOcclusion.Open( &InTexture, 1 ) : 0u;
    }
}


TEST_CASE( "Render texture occlusion: hidden only once every query of a finished frame saw nothing (ME-422)" )
{
    using namespace RenderTextureOcclusionTest;
    RenderTextureOcclusion occlusion;
    const uint16_t screen = 7;

    // Nothing measured yet (the first frame): seen.
    const uint32_t first = Frame( occlusion, 10, screen );
    CHECK( first != 0 );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    // Its answer arrives before the frame is over: nothing settles until the next frame starts.
    occlusion.Resolve( first, false );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    const uint32_t second = Frame( occlusion, 11, screen );
    CHECK( occlusion.IsHidden( screen ) );

    // A frame with two draws of the screen: one seen keeps it seen, whatever the order.
    const uint16_t both[1] = { screen };
    Frame( occlusion, 12, 0 );
    const uint32_t a = occlusion.Open( both, 1 );
    const uint32_t b = occlusion.Open( both, 1 );
    occlusion.Resolve( second, false );
    occlusion.Resolve( a, false );
    Frame( occlusion, 13, 0 );
    CHECK( occlusion.IsHidden( screen ) );   // frame 12 still waits on b; frame 11 stands
    occlusion.Resolve( b, true );
    CHECK_FALSE( occlusion.IsHidden( screen ) );

    // Unknown tickets (expired, or from before a reset) are ignored.
    occlusion.Resolve( 999999, false );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
}


TEST_CASE( "Render texture occlusion: late answers keep the last verdict, lost ones count as seen (ME-422)" )
{
    using namespace RenderTextureOcclusionTest;
    RenderTextureOcclusion occlusion;
    const uint16_t screen = 3;

    const uint32_t hidden = Frame( occlusion, 100, screen );
    occlusion.Resolve( hidden, false );
    // The screen comes out from behind something in frame 101; the GPU answers two frames later.
    const uint32_t out = Frame( occlusion, 101, screen );
    const uint32_t out2 = Frame( occlusion, 102, screen );
    CHECK( occlusion.IsHidden( screen ) );   // still frame 100's verdict: the lag the window allows
    occlusion.Resolve( out, true );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    // An older frame settling after a newer one never overrides it.
    Frame( occlusion, 103, screen );
    occlusion.Resolve( out2, false );
    CHECK( occlusion.IsHidden( screen ) );   // 102 is newer than 101

    // A later draw whose answer is overdue (the GPU running behind) voids the verdict standing.
    RenderTextureOcclusion behind;
    behind.Resolve( Frame( behind, 20, screen ), false );
    Frame( behind, 21, screen );   // never answered
    CHECK( behind.IsHidden( screen ) );
    for( uint32_t f = 22; f <= 21 + RenderTextureOcclusion::kMaxAnswerFrames; ++f )
    {
        Frame( behind, f, 0 );
        CHECK( behind.IsHidden( screen ) );
    }
    Frame( behind, 22 + RenderTextureOcclusion::kMaxAnswerFrames, 0 );
    CHECK_FALSE( behind.IsHidden( screen ) );

    // A hidden verdict older than kMaxVerdictAge no longer counts, even with every answer in.
    RenderTextureOcclusion old;
    old.Resolve( Frame( old, 30, screen ), false );
    for( uint32_t f = 31; f <= 30 + RenderTextureOcclusion::kMaxVerdictAge; ++f )
    {
        Frame( old, f, 0 );
        CHECK( old.IsHidden( screen ) );
    }
    Frame( old, 31 + RenderTextureOcclusion::kMaxVerdictAge, 0 );
    CHECK_FALSE( old.IsHidden( screen ) );
    // Forget drops a texture's verdict (its handle went to another texture).
    RenderTextureOcclusion forget;
    forget.Resolve( Frame( forget, 40, screen ), false );
    Frame( forget, 41, 0 );
    CHECK( forget.IsHidden( screen ) );
    forget.Forget( screen );
    CHECK_FALSE( forget.IsHidden( screen ) );

    // A query that never answers: its frame expires as seen after kMaxPendingFrames.
    RenderTextureOcclusion lost;
    const uint32_t ticket = Frame( lost, 200, screen );
    lost.Resolve( ticket, false );
    const uint32_t never = Frame( lost, 201, screen );
    CHECK( never != 0 );
    Frame( lost, 202, 0 );
    CHECK( lost.IsHidden( screen ) );
    Frame( lost, 203, 0 );
    for( uint32_t f = 204; f <= 201 + RenderTextureOcclusion::kMaxPendingFrames + 1; ++f )
    {
        Frame( lost, f, 0 );
    }
    CHECK( lost.GetPendingCount() == 0 );
    CHECK_FALSE( lost.IsHidden( screen ) );
}


TEST_CASE( "Render texture occlusion: a cut or a new camera voids hidden verdicts (ME-422)" )
{
    using namespace RenderTextureOcclusionTest;
    RenderTextureOcclusion occlusion;
    const uint16_t screen = 9;

    occlusion.Resolve( Frame( occlusion, 50, screen, 0.f ), false );
    Frame( occlusion, 51, 0, 0.1f );   // a small move: the verdict still stands
    CHECK( occlusion.IsHidden( screen ) );
    Frame( occlusion, 52, 0, 4.f );    // a cut: the feed renders at once
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    Frame( occlusion, 53, 0, 0.f );    // back where it was measured
    CHECK( occlusion.IsHidden( screen ) );

    // A turn of more than two degrees, a zoom, or a second camera.
    occlusion.BeginFrame( 54 );
    occlusion.AddViewer( At( 0.f, 0.2f ) );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    occlusion.BeginFrame( 55 );
    occlusion.AddViewer( At( 0.f, 0.f, 30.f ) );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    occlusion.BeginFrame( 56 );
    occlusion.AddViewer( At( 0.f ) );
    occlusion.AddViewer( At( 5.f ) );
    CHECK_FALSE( occlusion.IsHidden( screen ) );
    // No camera rendered at all: nothing to compare with, so seen.
    occlusion.BeginFrame( 57 );
    CHECK_FALSE( occlusion.IsHidden( screen ) );

    // The frame of a cut: the last frame still matches, but the main camera is about to render
    // from elsewhere, so the feed renders on the cut's first frame.
    RenderTextureOcclusion cut;
    cut.Resolve( Frame( cut, 60, screen ), false );
    Frame( cut, 61, 0 );
    const RenderTextureOcclusion::Viewer same = At( 0.05f );
    cut.SetUpcomingViewer( &same );
    CHECK( cut.IsHidden( screen ) );
    const RenderTextureOcclusion::Viewer elsewhere = At( 6.f );
    cut.SetUpcomingViewer( &elsewhere );
    CHECK_FALSE( cut.IsHidden( screen ) );
    cut.SetUpcomingViewer( nullptr );
    CHECK( cut.IsHidden( screen ) );
    // The next frame starts without it (CameraCore sets it each update).
    cut.SetUpcomingViewer( &elsewhere );
    Frame( cut, 62, 0 );
    CHECK( cut.IsHidden( screen ) );
}


TEST_CASE( "Render texture occlusion: no mechanism, full pools and Texture::IsShown (ME-422)" )
{
    using namespace RenderTextureOcclusionTest;
    using Moonlight::Texture;

    // Before any frame (the mechanism off, or a backend without queries) nothing opens or hides.
    RenderTextureOcclusion off;
    const uint16_t one = 1;
    CHECK( off.Open( &one, 1 ) == 0 );
    CHECK_FALSE( off.IsHidden( one ) );

    // A frame opens at most kMaxQueriesPerFrame queries; past that the draw counts as seen.
    RenderTextureOcclusion full;
    full.BeginFrame( 1 );
    full.AddViewer( At( 0.f ) );
    for( uint32_t i = 0; i < RenderTextureOcclusion::kMaxQueriesPerFrame; ++i )
    {
        CHECK( full.Open( &one, 1 ) != 0 );
    }
    CHECK( full.Open( &one, 1 ) == 0 );

    // Through Texture: a render texture drawn only inside covered draws is shown until the shared
    // tracker proves those draws hidden; an uncovered use (a decal, the UI) keeps it shown.
    RenderTextureOcclusion& shared = RenderTextureOcclusion::Get();
    shared.Reset();
    const uint32_t savedFrame = Texture::GetSampleFrame();
    const bgfx::TextureHandle screen = { 4101 };
    const bgfx::TextureHandle black = { 4102 };
    Texture::MarkRenderTextureHandle( screen, true );
    CHECK( Texture::IsRenderTextureHandle( screen ) );

    Texture::SetSampleFrame( 300 );
    shared.BeginFrame( 300 );
    shared.AddViewer( At( 0.f ) );
    Texture::CoveredDraw draw;
    Texture::BeginCoveredDraw( draw );
    Texture::Sampleable( screen, black );
    Texture::Sampleable( screen, black );
    Texture::EndCoveredDraw();
    CHECK( draw.Count == 1 );
    const uint32_t ticket = shared.Open( draw.Handles, draw.Count );
    CHECK( Texture::IsShown( screen, 3 ) );   // the answer hasn't come
    Texture::SetSampleFrame( 301 );
    shared.Resolve( ticket, false );
    shared.BeginFrame( 301 );
    shared.AddViewer( At( 0.f ) );
    CHECK_FALSE( Texture::IsShown( screen, 3 ) );
    // The same frame, a use no query covers: shown.
    Texture::MarkSampled( screen );
    CHECK( Texture::IsShown( screen, 3 ) );
    // A draw the renderer couldn't query reports its textures as uncovered.
    Texture::SetSampleFrame( 310 );
    shared.BeginFrame( 310 );
    shared.AddViewer( At( 0.f ) );
    Texture::BeginCoveredDraw( draw );
    Texture::Sampleable( screen, black );
    Texture::EndCoveredDraw();
    shared.Resolve( shared.Open( draw.Handles, draw.Count ), false );
    Texture::SetSampleFrame( 311 );
    shared.BeginFrame( 311 );
    shared.AddViewer( At( 0.f ) );
    CHECK_FALSE( Texture::IsShown( screen, 3 ) );
    Texture::MarkUncovered( draw );
    CHECK( Texture::IsShown( screen, 3 ) );

    Texture::MarkRenderTextureHandle( screen, false );
    shared.Reset();
    Texture::SetSampleFrame( savedFrame );
}

#include "PCH.h"
#include <doctest/doctest.h>
#include "Engine/DebugPanels.h"

#if USING( ME_DEBUG_PANELS )

#include <imgui.h>
#include <algorithm>
#include <cstddef>

namespace
{
    // A headless ImGui context to draw the panels into.
    struct PanelContext
    {
        ImGuiContext* Previous = ImGui::GetCurrentContext();
        ImGuiContext* Context = ImGui::CreateContext();
        PanelContext()
        {
            ImGui::SetCurrentContext( Context );
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2( 1280.f, 720.f );
            io.DeltaTime = 1.f / 60.f;
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32( &pixels, &width, &height );
        }
        ~PanelContext()
        {
            ImGui::DestroyContext( Context );
            ImGui::SetCurrentContext( Previous );
        }
        void Frame()
        {
            ImGui::NewFrame();
            ImGui::Begin( "Probe" );
            DebugPanels::Get().DrawPanels();
            ImGui::End();
            ImGui::Render();
        }
    };
}


TEST_CASE( "Debug panels: handles own their panel, paths sort, and a panel can remove itself while drawing" )
{
    DebugPanels& panels = DebugPanels::Get();
    const size_t before = panels.GetCount();
    int drawnA = 0;
    int drawnB = 0;
    {
        DebugPanels::Handle b = panels.Add( "TestPanels/B", [&drawnB]() { ++drawnB; } );
        DebugPanels::Handle a = panels.Add( "TestPanels/A", [&drawnA]() { ++drawnA; } );
        DebugPanels::Handle loose = panels.Add( "TestLoose", []() {} );
        CHECK( panels.GetCount() == before + 3 );
        const std::vector<std::string> paths = panels.GetPaths();
        const auto at = [&paths]( const char* InPath ) { return std::find( paths.begin(), paths.end(), InPath ) - paths.begin(); };
        CHECK( at( "TestPanels/A" ) < at( "TestPanels/B" ) );
        CHECK( at( "TestLoose" ) < static_cast<std::ptrdiff_t>( paths.size() ) );

        // Moving a handle moves the ownership: the panel stays until the new owner lets it go.
        DebugPanels::Handle moved = std::move( b );
        CHECK_FALSE( b.IsValid() );
        CHECK( moved.IsValid() );
        CHECK( panels.GetCount() == before + 3 );
        moved.Reset();
        CHECK( panels.GetCount() == before + 2 );
    }
    CHECK( panels.GetCount() == before );

    // A panel whose button ends its owner: removed (and another added) mid-draw, safely.
    PanelContext context;
    DebugPanels::Handle self;
    DebugPanels::Handle added;
    int selfDraws = 0;
    self = panels.Add( "TestPanels/Self", [&]() {
        ++selfDraws;
        added = panels.Add( "TestPanels/Added", []() {} );
        self.Reset();
    } );
    context.Frame();
    CHECK( selfDraws == 1 );
    CHECK_FALSE( self.IsValid() );
    CHECK( panels.GetCount() == before + 1 );
    context.Frame();
    CHECK( selfDraws == 1 );
    added.Reset();
    CHECK( panels.GetCount() == before );

    // Drawn while registered (the first tab opens by default), not after.
    DebugPanels::Handle a = panels.Add( "TestPanels/A", [&drawnA]() { ++drawnA; } );
    context.Frame();
    a.Reset();
    context.Frame();
    if( before == 0 )
    {
        CHECK( drawnA == 1 );
    }
}

#endif

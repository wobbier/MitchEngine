#include <doctest/doctest.h>
#include "Dementia.h"

#if USING( ME_RMLUI )

#include "Components/UI/UISurface.h"
#include "UI/Rml/RmlInterfaces.h"
#include "UI/Rml/RmlNavigation.h"
#include "UI/Rml/RmlRenderInterface.h"
#include "UI/Rml/RmlScriptModels.h"
#include "UI/Rml/RmlSettings.h"
#include "Engine/PlayerSettings.h"
#include "UI/Rml/RmlTextWarmup.h"
#include "JSON.h"
#include <RmlUi/Core.h>
#include <bgfx/bgfx.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <string>

namespace RmlUiTest
{
    // Rml on bgfx's Noop renderer (no window, no GPU) with Inter loaded, and one 960x540 context.
    struct NoopRml
    {
        NoopRml()
        {
            bgfx::renderFrame();
            bgfx::Init init;
            init.type = bgfx::RendererType::Noop;
            REQUIRE( bgfx::init( init ) );
            render.Init( false );
            Rml::SetSystemInterface( &system );
            Rml::SetFileInterface( &files );
            Rml::SetRenderInterface( &render );
            REQUIRE( Rml::Initialise() );
            REQUIRE( Rml::LoadFontFace( "Assets/Fonts/Inter-Regular.ttf", true ) );
            Context = Rml::CreateContext( "models", Rml::Vector2i( 960, 540 ) );
            REQUIRE( Context != nullptr );
        }

        ~NoopRml()
        {
            Rml::RemoveContext( "models" );
            Rml::Shutdown();
            render.Shutdown();
            bgfx::shutdown();
        }

        void Frame()
        {
            system.AdvanceTime( 1.0 / 60.0 );
            Context->Update();
            render.BeginFrame( 0, 960, 540 );
            Context->Render();
        }

        RmlSystemInterface system;
        RmlFileInterface files;
        RmlRenderInterface render;
        Rml::Context* Context = nullptr;
    };

    void WriteTextFile( const std::string& InPath, const char* InText )
    {
        std::filesystem::create_directories( std::filesystem::path( InPath ).parent_path() );
        std::ofstream stream( InPath );
        stream << InText;
    }
}

TEST_CASE( "RmlUi: a document lifecycle leaks no geometry or texture handles (bgfx Noop)" )
{
    // Single-threaded Noop renderer: no window, no GPU, handle bookkeeping only.
    bgfx::renderFrame();
    bgfx::Init init;
    init.type = bgfx::RendererType::Noop;
    REQUIRE( bgfx::init( init ) );

    {
        RmlSystemInterface system;
        RmlFileInterface files;
        RmlRenderInterface render;
        // No shader program on Noop; geometry and texture lifecycles still run for real.
        CHECK( render.Init( false ) );
        Rml::SetSystemInterface( &system );
        Rml::SetFileInterface( &files );
        Rml::SetRenderInterface( &render );
        REQUIRE( Rml::Initialise() );
        REQUIRE( Rml::LoadFontFace( "Assets/Fonts/Inter-Regular.ttf", true ) );

        // Text (font atlas -> GenerateTexture), a rounded clip (stencil mask geometry) and a
        // transform: the same features UITest.lvl shows.
        RmlUiTest::WriteTextFile( ".tmp/RmlUiTests/doc.rcss",
            "body { font-family: Inter; font-size: 20px; width: 100%; height: 100%; color: #fff; }\n"
            "#clip { position: absolute; top: 40px; left: 40px; width: 200px; height: 120px;\n"
            "        border-radius: 30px; overflow: hidden; background-color: #123; }\n"
            "#fill { position: absolute; top: -20px; left: -20px; width: 300px; height: 90px;\n"
            "        background-color: #2EC4B6; transform: rotate(-10deg); }\n" );
        RmlUiTest::WriteTextFile( ".tmp/RmlUiTests/doc.rml",
            "<rml><head><link type=\"text/rcss\" href=\"doc.rcss\"/><title>t</title></head>\n"
            "<body><p>leak probe</p><div id=\"clip\"><div id=\"fill\"/></div></body></rml>\n" );

        Rml::Context* context = Rml::CreateContext( "tests", Rml::Vector2i( 960, 540 ) );
        REQUIRE( context != nullptr );
        Rml::ElementDocument* document = context->LoadDocument( ".tmp/RmlUiTests/doc.rml" );
        REQUIRE( document != nullptr );
        document->Show();

        for( int frame = 0; frame < 3; ++frame )
        {
            system.AdvanceTime( 1.0 / 60.0 );
            context->Update();
            render.BeginFrame( 0, 960, 540 );
            context->Render();
        }
        // The render really compiled geometry and the font atlas really generated a texture.
        CHECK( render.GetLiveGeometryCount() > 0 );
        CHECK( render.GetLiveTextureCount() > 0 );

        document->Close();
        context->Update();
        Rml::RemoveContext( "tests" );
        Rml::Shutdown();

        // Everything RmlUi compiled or generated must have been released back through us.
        CHECK( render.GetLiveGeometryCount() == 0 );
        CHECK( render.GetLiveTextureCount() == 0 );

        render.Shutdown();
        std::error_code ec;
        std::filesystem::remove_all( ".tmp/RmlUiTests", ec );
    }

    bgfx::shutdown();
}


TEST_CASE( "RmlUi: warmed text makes no textures when it first shows" )
{
    RmlUiTest::NoopRml rml;
    // A popup that is not shown at load, in a size and effect nothing else uses. Each run takes
    // its own size: the font engine keeps a size's textures for as long as Rml lives.
    // Returns the textures generated when the popup first shows InText.
    auto firstShow = [&rml]( int InSize, bool InWarm, const char* InWarmCharacters, const char* InText ) {
        const std::string source = "<rml><head><style>"
            "body { font-family: Inter; font-size: 20px; color: #fff; }"
            "#popup { display: none; font-size: " + std::to_string( InSize ) + "px; font-effect: outline( 2px #000 ); }"
            "</style></head><body><p>score</p><div id=\"popup\">READY</div></body></rml>";
        Rml::ElementDocument* document = rml.Context->LoadDocumentFromMemory( source );
        REQUIRE( document != nullptr );
        document->Show();
        rml.Frame();
        rml.Frame();
        if( InWarm )
        {
            const RmlTextWarmup::Result warmed = RmlTextWarmup::Warm( *rml.Context, InWarmCharacters );
            // The body's plain text and the popup's outlined size.
            CHECK( warmed.Styles == 2 );
            CHECK( warmed.Textures >= 3 );
        }
        const int before = rml.render.GetGeneratedTextureCount();
        Rml::Element* popup = document->GetElementById( "popup" );
        REQUIRE( popup != nullptr );
        popup->SetInnerRML( InText );
        popup->SetProperty( "display", "block" );
        rml.Frame();
        rml.Frame();
        const int generated = rml.render.GetGeneratedTextureCount() - before;
        document->Close();
        rml.Context->Update();
        return generated;
    };

    // Not warmed: the size's glyphs and their outline are made on the frame the popup shows.
    CHECK( firstShow( 31, false, "", "PERFECT" ) >= 2 );
    // Warmed: nothing is left to make.
    CHECK( firstShow( 33, true, "", "PERFECT" ) == 0 );

    // A character outside ASCII rebuilds the size's textures when it first appears...
    CHECK( firstShow( 35, true, "", "caf\xC3\xA9" ) >= 2 );
    // ...unless the warm-up was told it was coming.
    CHECK( firstShow( 37, true, "\xC3\xA9", "caf\xC3\xA9" ) == 0 );
}


TEST_CASE( "RmlUi: script models bind values, and data-event-click arguments reach the script as JSON (ME-312)" )
{
    RmlUiTest::NoopRml rml;
    RmlScriptModels models;
    models.Ensure( "menu" );
    models.SetString( "menu", "label", "Go" );
    models.RegisterEvent( "menu", "pick" );
    models.RegisterEvent( "menu", "close" );
    CHECK( models.Sync( *rml.Context ) );          // new model: documents must (re)load
    CHECK_FALSE( models.Sync( *rml.Context ) );    // nothing new since

    Rml::ElementDocument* document = rml.Context->LoadDocumentFromMemory(
        "<rml><head><style>body { font-family: Inter; }</style></head><body data-model=\"menu\">"
        "<button id=\"two\" data-event-click=\"pick(2, 'fast', true)\">{{ label }}</button>"
        "<button id=\"close\" data-event-click=\"close\">x</button></body></rml>" );
    REQUIRE( document != nullptr );
    document->Show();
    rml.Frame();
    Rml::Element* two = document->GetElementById( "two" );
    REQUIRE( two != nullptr );
    CHECK( two->GetInnerRML() == "Go" );

    // A changed value redraws; an unchanged one isn't dirtied.
    models.SetString( "menu", "label", "Went" );
    CHECK_FALSE( models.Sync( *rml.Context ) );
    rml.Frame();
    CHECK( two->GetInnerRML() == "Went" );

    two->Click();
    document->GetElementById( "close" )->Click();
    CHECK( models.PollEvent( "menu" ) == "pick" );
    const json args = json::parse( models.LastEventArgs( "menu" ) );
    REQUIRE( args.is_array() );
    REQUIRE( args.size() == 3 );
    CHECK( args[0].get<double>() == doctest::Approx( 2.0 ) );
    // A whole number goes out as one, so C#'s UIEvent.String(0) reads "2", not "2.0".
    CHECK( models.LastEventArgs( "menu" ) == "[2,\"fast\",true]" );
    CHECK( args[1] == "fast" );
    CHECK( args[2] == true );
    CHECK( models.PollEvent( "menu" ) == "close" );
    CHECK( models.LastEventArgs( "menu" ) == "[]" );
    CHECK( models.PollEvent( "menu" ).empty() );
    CHECK( models.PollEvent( "nobody" ).empty() );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlUi: a script list drives data-for rows that grow, change and shrink; a row's click names its index (ME-312)" )
{
    RmlUiTest::NoopRml rml;
    RmlScriptModels models;
    models.Ensure( "board" );
    models.SetItemString( "board", "players", 0, "name", "Ada" );
    models.SetItemNumber( "board", "players", 0, "kills", 3 );
    models.SetItemString( "board", "players", 1, "name", "Bo" );   // grows to 2; Bo has no kills yet
    models.RegisterEvent( "board", "pick" );
    CHECK( models.GetListCount( "board", "players" ) == 2 );
    CHECK( models.Sync( *rml.Context ) );

    Rml::ElementDocument* document = rml.Context->LoadDocumentFromMemory(
        "<rml><head><style>body { font-family: Inter; }</style></head><body data-model=\"board\">"
        "<p id=\"count\">{{ players.size }}</p>"
        "<div class=\"row\" data-for=\"row : players\" data-event-click=\"pick(it_index)\">{{ row.name }}:{{ row.kills }}</div>"
        "</body></rml>" );
    REQUIRE( document != nullptr );
    document->Show();
    rml.Frame();

    // The rows data-for made (it keeps its hidden template element, the one with the attribute).
    const auto rowElements = [&]() {
        Rml::ElementList elements;
        document->GetElementsByClassName( elements, "row" );
        elements.erase( std::remove_if( elements.begin(), elements.end(), []( Rml::Element* InElement ) { return InElement->HasAttribute( "data-for" ); } ), elements.end() );
        return elements;
    };
    const auto rows = [&]() {
        std::vector<std::string> texts;
        for( Rml::Element* element : rowElements() )
        {
            texts.push_back( element->GetInnerRML() );
        }
        return texts;
    };
    CHECK( rows() == std::vector<std::string>{ "Ada:3", "Bo:" } );   // an unset field reads ""
    CHECK( document->GetElementById( "count" )->GetInnerRML() == "2" );

    // Changed fields and a new row redraw.
    models.SetItemNumber( "board", "players", 1, "kills", 5 );
    models.SetItemString( "board", "players", 2, "name", "Cy" );
    models.SetItemNumber( "board", "players", 2, "kills", 0 );
    CHECK_FALSE( models.Sync( *rml.Context ) );
    rml.Frame();
    CHECK( rows() == std::vector<std::string>{ "Ada:3", "Bo:5", "Cy:0" } );
    CHECK( document->GetElementById( "count" )->GetInnerRML() == "3" );

    // The third row's click carries its index.
    const Rml::ElementList elements = rowElements();
    REQUIRE( elements.size() == 3 );
    elements[2]->Click();
    CHECK( models.PollEvent( "board" ) == "pick" );
    CHECK( models.LastEventArgs( "board" ) == "[2]" );   // it_index, a whole number

    // Shrinking drops rows from the end.
    models.SetListCount( "board", "players", 1 );
    models.Sync( *rml.Context );
    rml.Frame();
    CHECK( rows() == std::vector<std::string>{ "Ada:3" } );
    CHECK( models.GetListCount( "board", "players" ) == 1 );
    CHECK( models.GetListCount( "board", "nothing" ) == 0 );

    // A script bug (a NetId, a garbage int) as a row or count is refused, not allocated.
    models.SetItemString( "board", "players", RmlScriptModels::kMaxListItems, "name", "Zed" );
    models.SetItemNumber( "board", "players", 0x10000, "kills", 1 );
    models.SetListCount( "board", "players", std::numeric_limits<int>::max() );
    CHECK( models.GetListCount( "board", "players" ) == 1 );
    models.SetItemString( "board", "players", RmlScriptModels::kMaxListItems - 1, "name", "Last" );
    CHECK( models.GetListCount( "board", "players" ) == RmlScriptModels::kMaxListItems );   // the limit itself is fine
    models.SetListCount( "board", "players", 1 );
    CHECK( models.GetListCount( "board", "players" ) == 1 );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlUi: one script model feeds the screen's context and a surface's, and a new context binds without touching the old one" )
{
    RmlUiTest::NoopRml rml;
    Rml::Context* surface = Rml::CreateContext( "surface-test", Rml::Vector2i( 640, 400 ) );
    REQUIRE( surface != nullptr );
    RmlScriptModels models;
    models.Ensure( "shop" );
    models.SetString( "shop", "status", "Loading" );
    std::vector<RmlScriptModels::Materialized> materialized;
    CHECK( models.Sync( { rml.Context }, &materialized ) );
    REQUIRE( materialized.size() == 1 );
    CHECK( materialized[0].Context == rml.Context );
    CHECK( materialized[0].Model == "shop" );

    // The surface's context arrives later: only it reports something new.
    materialized.clear();
    CHECK( models.Sync( { rml.Context, surface }, &materialized ) );
    REQUIRE( materialized.size() == 1 );
    CHECK( materialized[0].Context == surface );

    const char* source = "<rml><head><style>body { font-family: Inter; }</style></head><body data-model=\"shop\"><p id=\"status\">{{ status }}</p></body></rml>";
    Rml::ElementDocument* screenDocument = rml.Context->LoadDocumentFromMemory( source );
    Rml::ElementDocument* surfaceDocument = surface->LoadDocumentFromMemory( source );
    REQUIRE( screenDocument != nullptr );
    REQUIRE( surfaceDocument != nullptr );
    screenDocument->Show();
    surfaceDocument->Show();
    rml.Frame();
    surface->Update();

    // A change reaches both.
    models.SetString( "shop", "status", "12 songs" );
    materialized.clear();
    CHECK_FALSE( models.Sync( { rml.Context, surface }, &materialized ) );
    CHECK( materialized.empty() );
    rml.Frame();
    surface->Update();
    CHECK( screenDocument->GetElementById( "status" )->GetInnerRML() == "12 songs" );
    CHECK( surfaceDocument->GetElementById( "status" )->GetInnerRML() == "12 songs" );

    // A context that goes away is forgotten: a new one at any address binds afresh.
    surfaceDocument->Close();
    surface->Update();
    models.Forget( surface );
    Rml::RemoveContext( "surface-test" );
    screenDocument->Close();
    rml.Frame();
}


namespace RmlUiTest
{
    // A document for the focus-scope cases: focusable .item rows 30px tall, in Inter.
    Rml::ElementDocument* LoadNavDocument( NoopRml& InRml, const std::string& InBody, const std::string& InStyle = {} )
    {
        const std::string source = "<rml><head><style>"
            "body { font-family: Inter; font-size: 16px; width: 100%; height: 100%; }"
            ".item { display: block; height: 30px; tab-index: auto; focus: auto; }"
            "input { display: block; width: 200px; height: 30px; tab-index: auto; focus: auto; }"
            + InStyle + "</style></head><body>" + InBody + "</body></rml>";
        Rml::ElementDocument* document = InRml.Context->LoadDocumentFromMemory( source );
        REQUIRE( document != nullptr );
        document->Show( Rml::ModalFlag::None, Rml::FocusFlag::None );
        InRml.Frame();
        return document;
    }


    std::string FocusedId( NoopRml& InRml )
    {
        Rml::Element* focus = InRml.Context->GetFocusElement();
        return focus != nullptr ? focus->GetId() : std::string();
    }


    // Counts the events it hears.
    struct EventCounter final : Rml::EventListener
    {
        void ProcessEvent( Rml::Event& ) final { ++Count; }
        int Count = 0;
    };
}


TEST_CASE( "RmlNavigation: a scope goes in document order across a scroll container, scrolling it, and wraps" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div nav-scope id=\"menu\">"
        "<div class=\"item\" id=\"a\">A</div>"
        "<div id=\"list\"><div class=\"item\" id=\"b\">B</div><div class=\"item\" id=\"c\">C</div>"
        "<div class=\"item\" id=\"d\">D</div><div class=\"item\" id=\"e\">E</div></div>"
        "<div id=\"row\"><div class=\"item side\" id=\"y\">Y</div><div class=\"item side\" id=\"z\">Z</div></div>"
        "</div>",
        // nav: auto, so RmlUi's own spatial navigation would take Left from Z to Y beside it.
        "#list { overflow-y: auto; height: 60px; } .item { nav: auto; } .side { display: inline-block; width: 100px; }" );

    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == document->GetElementById( "menu" ) );
    // Nothing focused: the first press lands on the first row.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "a" );
    const char* order[] = { "b", "c", "d", "e", "y", "z", "a" };
    for( const char* id : order )
    {
        CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
        rml.Frame();
        CHECK( RmlUiTest::FocusedId( rml ) == id );
        if( std::string( id ) == "e" )
        {
            // The last row of the scrolling list was scrolled into view.
            CHECK( document->GetElementById( "list" )->GetScrollTop() > 0.f );
        }
    }
    // Up from the first wraps to the last; Left and Right never move the focus.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Up ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "z" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Left ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Right ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "z" );

    // nowrap stops at the ends.
    document->GetElementById( "menu" )->SetAttribute( "nav-scope", "nowrap" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "z" );
    document->GetElementById( "a" )->Focus();
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Up ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "a" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "b" );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: a document with no scope is left to RmlUi" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div class=\"item\" id=\"a\">A</div><div class=\"item\" id=\"b\">B</div>" );
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == nullptr );
    CHECK_FALSE( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK_FALSE( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    CHECK_FALSE( navigation.Land( *rml.Context ) );
    const Rml::Element* focus = rml.Context->GetFocusElement();
    CHECK( RmlUiTest::FocusedId( rml ) != "a" );
    // And the settle step leaves its focus alone.
    navigation.NoteNavigationInput( *rml.Context );
    navigation.Settle( *rml.Context );
    CHECK( rml.Context->GetFocusElement() == focus );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: the last visible scope holds the focus, and the topmost document decides" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div nav-scope id=\"menu\"><div class=\"item\" id=\"m1\">M1</div><div class=\"item\" id=\"m2\">M2</div></div>"
        "<div nav-scope id=\"panel\"><div class=\"item\" id=\"p1\">P1</div><div class=\"item\" id=\"p2\">P2</div></div>" );
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == document->GetElementById( "panel" ) );

    // Focus left in the menu: the press lands in the panel, and the panel wraps on itself.
    document->GetElementById( "m2" )->Focus();
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "p1" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "p1" );
    // Accept outside the scope lands too, and clicks nothing.
    RmlUiTest::EventCounter clicks;
    document->GetElementById( "m1" )->AddEventListener( Rml::EventId::Click, &clicks );
    document->GetElementById( "p1" )->AddEventListener( Rml::EventId::Click, &clicks );
    document->GetElementById( "m1" )->Focus();
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "p1" );
    CHECK( clicks.Count == 0 );
    // In the scope, Accept clicks.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    CHECK( clicks.Count == 1 );
    document->GetElementById( "m1" )->RemoveEventListener( Rml::EventId::Click, &clicks );
    document->GetElementById( "p1" )->RemoveEventListener( Rml::EventId::Click, &clicks );

    // The panel hidden: the menu is the scope again.
    document->GetElementById( "panel" )->SetProperty( "display", "none" );
    rml.Frame();
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == document->GetElementById( "menu" ) );

    // A document on top with something to focus and no scope: no scope applies.
    Rml::ElementDocument* dialog = RmlUiTest::LoadNavDocument( rml, "<div class=\"item\" id=\"ok\">OK</div>" );
    dialog->SetProperty( "z-index", "10" );
    rml.Frame();
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == nullptr );
    // One with nothing to focus (a HUD) is passed over.
    dialog->GetElementById( "ok" )->SetProperty( "display", "none" );
    rml.Frame();
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == document->GetElementById( "menu" ) );
    dialog->Close();
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: a text field outside the scope keeps its caret keys and its focus while typed in" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<input type=\"text\" id=\"search\" value=\"abc\"/>"
        "<div nav-scope id=\"menu\"><div class=\"item\" id=\"m1\">M1</div><div class=\"item\" id=\"m2\">M2</div></div>" );
    // The pointer put the focus in the field.
    document->GetElementById( "search" )->Focus();
    navigation.NoteOtherInput();
    // Left and Right are the caret's, Return the field's own, and the settle step leaves it be.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Left ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "search" );
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "search" );
    RmlUiTest::EventCounter clicks;
    document->GetElementById( "m1" )->AddEventListener( Rml::EventId::Click, &clicks );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "search" );
    CHECK( clicks.Count == 0 );
    document->GetElementById( "m1" )->RemoveEventListener( Rml::EventId::Click, &clicks );
    // Down leaves the field for the scope.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "m1" );
    // A field that is hidden under the focus does not keep it: the scope takes it back.
    document->GetElementById( "search" )->Focus();
    document->GetElementById( "search" )->SetProperty( "display", "none" );
    rml.Frame();
    navigation.NoteNavigationInput( *rml.Context );
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "m1" );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: a data-if card and data-attrif-nav-scope list; focus settles back on the row it left" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    bool card = false;
    Rml::DataModelConstructor constructor = rml.Context->CreateDataModel( "navtest" );
    REQUIRE( static_cast<bool>( constructor.GetModelHandle() ) );
    constructor.Bind( "card", &card );
    Rml::DataModelHandle handle = constructor.GetModelHandle();

    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div data-model=\"navtest\">"
        "<div id=\"list\" data-attrif-nav-scope=\"!card\">"
        "<div class=\"item\" id=\"r1\">1</div><div class=\"item\" id=\"r2\">2</div><div class=\"item\" id=\"r3\">3</div></div>"
        "<div id=\"card\" data-if=\"card\" nav-scope><input type=\"text\" id=\"name\"/>"
        "<div class=\"item\" id=\"play\">PLAY</div><div class=\"item\" id=\"back\">BACK</div></div>"
        "</div>" );
    CHECK( document->GetElementById( "list" )->HasAttribute( "nav-scope" ) );
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == document->GetElementById( "list" ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );   // lands on r1
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "r3" );

    // The card opens (the row's click would set the model): the list is no longer a scope, the
    // card is, and the settle step lands in it, past the text field.
    card = true;
    handle.DirtyVariable( "card" );
    rml.Frame();
    CHECK_FALSE( document->GetElementById( "list" )->HasAttribute( "nav-scope" ) );
    CHECK( RmlNavigation::FindActiveScope( *rml.Context ) == document->GetElementById( "card" ) );
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "play" );
    // A press lands nowhere new: it moves.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "back" );

    // The card closes: the focus is left on its hidden button, and settles on the row it left.
    card = false;
    handle.DirtyVariable( "card" );
    rml.Frame();
    CHECK( RmlUiTest::FocusedId( rml ) == "back" );
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "r3" );

    // Opened again, the card lands on the row it was left on (data-if keeps its elements; a
    // card that should open on PLAY every time marks it autofocus). A pointer user's focus is
    // not moved: the next press lands instead.
    card = true;
    handle.DirtyVariable( "card" );
    rml.Frame();
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "back" );
    navigation.NoteOtherInput();
    card = false;
    handle.DirtyVariable( "card" );
    rml.Frame();
    navigation.Settle( *rml.Context );
    CHECK( RmlUiTest::FocusedId( rml ) == "back" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "r3" );

    // An autofocus row wins the landing over the remembered one.
    document->GetElementById( "r2" )->SetAttribute( "autofocus", "" );
    CHECK( navigation.Land( *rml.Context ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "r2" );
    document->Close();
    rml.Frame();
    rml.Context->RemoveDataModel( "navtest" );
}


TEST_CASE( "RmlNavigation: nav-order=\"position\" goes by place on screen, not document order" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    // Slots of a windowed list, recycled out of row order.
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div nav-scope id=\"menu\"><div id=\"window\" nav-order=\"position\">"
        "<div class=\"item slot\" id=\"third\" style=\"top: 60px;\">3</div>"
        "<div class=\"item slot\" id=\"first\" style=\"top: 0px;\">1</div>"
        "<div class=\"item slot\" id=\"second\" style=\"top: 30px;\">2</div>"
        "</div><div class=\"item\" id=\"after\">after</div></div>",
        "#window { position: relative; height: 90px; } .slot { position: absolute; left: 0px; width: 100px; }" );
    const std::vector<Rml::Element*> elements = RmlNavigation::GetScopeElements( *document->GetElementById( "menu" ) );
    REQUIRE( elements.size() == 4 );
    CHECK( elements[0]->GetId() == "first" );
    CHECK( elements[1]->GetId() == "second" );
    CHECK( elements[2]->GetId() == "third" );
    CHECK( elements[3]->GetId() == "after" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "first" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "second" );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: navigating one context does not settle the focus in another (each surface its own)" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    Rml::Context* surface = Rml::CreateContext( "nav-surface", Rml::Vector2i( 640, 400 ) );
    REQUIRE( surface != nullptr );
    const char* source = "<rml><head><style>body { font-family: Inter; } .item { display: block; height: 30px; tab-index: auto; focus: auto; }</style></head>"
        "<body><div nav-scope><div class=\"item\" id=\"s1\">S1</div></div></body></rml>";
    Rml::ElementDocument* surfaceDocument = surface->LoadDocumentFromMemory( source );
    REQUIRE( surfaceDocument != nullptr );
    surfaceDocument->Show( Rml::ModalFlag::None, Rml::FocusFlag::None );
    surface->Update();
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml, "<div nav-scope><div class=\"item\" id=\"a\">A</div></div>" );

    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "a" );
    navigation.Settle( *surface );
    Rml::Element* surfaceFocus = surface->GetFocusElement();
    CHECK( ( surfaceFocus == nullptr || surfaceFocus->GetId() != "s1" ) );
    // Navigating the surface does settle it; the pointer anywhere stops both.
    navigation.NoteNavigationInput( *surface );
    navigation.Settle( *surface );
    CHECK( surface->GetFocusElement() == surfaceDocument->GetElementById( "s1" ) );
    navigation.NoteOtherInput();
    CHECK_FALSE( navigation.WasLastInputNavigation( *rml.Context ) );
    CHECK_FALSE( navigation.WasLastInputNavigation( *surface ) );

    navigation.Forget( surface );
    surfaceDocument->Close();
    surface->Update();
    Rml::RemoveContext( "nav-surface" );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: nav-adjust grabs a range input with Accept, Up/Down change it, Left nudges it, Back lets go (ME-496)" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div nav-scope id=\"menu\"><div class=\"item\" id=\"top\">top</div>"
        "<input type=\"range\" id=\"volume\" nav-adjust min=\"0\" max=\"10\" step=\"1\" value=\"5\"/>"
        "<div class=\"item\" id=\"bottom\">bottom</div></div>" );
    Rml::Element* volume = document->GetElementById( "volume" );
    const auto value = [volume]() { return volume->GetAttribute<float>( "value", -1.f ); };
    // Each step sends the change event that data-value and data-event-change hear.
    RmlUiTest::EventCounter changes;
    volume->AddEventListener( Rml::EventId::Change, &changes );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );   // lands on top
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "volume" );

    // Accept, Down, Down, Accept: two steps down, and the focus never moved.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    CHECK( navigation.GetAdjusting( *rml.Context ) == volume );
    CHECK( volume->IsPseudoClassSet( "adjusting" ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( value() == doctest::Approx( 3.f ) );
    CHECK( changes.Count == 2 );
    CHECK( RmlUiTest::FocusedId( rml ) == "volume" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    CHECK( navigation.GetAdjusting( *rml.Context ) == nullptr );
    CHECK_FALSE( volume->IsPseudoClassSet( "adjusting" ) );
    CHECK( value() == doctest::Approx( 3.f ) );

    // Left nudges without the mode; the value stops at its ends.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Left ) );
    CHECK( value() == doctest::Approx( 2.f ) );
    CHECK( navigation.GetAdjusting( *rml.Context ) == nullptr );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Right ) );
    CHECK( value() == doctest::Approx( 3.f ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    for( int i = 0; i < 12; ++i )
    {
        navigation.HandleKey( *rml.Context, RmlNavKey::Up );
    }
    CHECK( value() == doctest::Approx( 10.f ) );

    // Back lets go and is taken (RmlUiCore raises no back flag for it); the next Back is not.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Back ) );
    CHECK( navigation.GetAdjusting( *rml.Context ) == nullptr );
    CHECK_FALSE( navigation.HandleKey( *rml.Context, RmlNavKey::Back ) );
    // Out of the mode, Down moves on.
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "bottom" );

    // Losing the focus ends the mode.
    volume->Focus();
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    document->GetElementById( "top" )->Focus();
    navigation.Settle( *rml.Context );
    CHECK( navigation.GetAdjusting( *rml.Context ) == nullptr );
    CHECK_FALSE( volume->IsPseudoClassSet( "adjusting" ) );
    volume->RemoveEventListener( Rml::EventId::Change, &changes );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlNavigation: a nav-adjust element that is not a range input gets the adjust event with its delta, and :adjusting styles it (ME-496)" )
{
    RmlUiTest::NoopRml rml;
    RmlScriptModels models;
    models.Ensure( "opts" );
    models.RegisterEvent( "opts", "bet" );
    models.Sync( *rml.Context );
    RmlNavigation navigation;
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div data-model=\"opts\" nav-scope id=\"menu\">"
        "<div class=\"item\" id=\"stepper\" nav-adjust data-event-adjust=\"bet(ev.delta)\">BET</div>"
        "<div class=\"item\" id=\"other\">other</div></div>",
        "#stepper { width: 100px; } #stepper:adjusting { width: 333px; }" );
    Rml::Element* stepper = document->GetElementById( "stepper" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "stepper" );

    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Right ) );
    CHECK( models.PollEvent( "opts" ) == "bet" );
    CHECK( models.LastEventArgs( "opts" ) == "[1]" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    rml.Frame();
    CHECK( stepper->GetBox().GetSize().x == doctest::Approx( 333.f ) );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Down ) );
    CHECK( models.PollEvent( "opts" ) == "bet" );
    CHECK( models.LastEventArgs( "opts" ) == "[-1]" );
    CHECK( navigation.HandleKey( *rml.Context, RmlNavKey::Accept ) );
    rml.Frame();
    CHECK( stepper->GetBox().GetSize().x == doctest::Approx( 100.f ) );
    CHECK( models.PollEvent( "opts" ).empty() );
    document->Close();
    rml.Frame();
}


TEST_CASE( "RmlSettings: data-focus-selected puts autofocus on the current choice, so a scope opening on the list lands there (DRU-123)" )
{
    RmlUiTest::NoopRml rml;
    RmlNavigation navigation;
    PlayerSettings& settings = PlayerSettings::Get();
    const json before = settings.GetValue( "Graphics.MaxFrameRate" );
    REQUIRE( settings.SetValue( "Graphics.MaxFrameRate", 120 ) );
    Rml::ElementDocument* document = RmlUiTest::LoadNavDocument( rml,
        "<div nav-scope id=\"list\" data-focus-selected>"
        "<div class=\"item\" id=\"fps-0\" data-setting-selected=\"Graphics.MaxFrameRate|0\">None</div>"
        "<div class=\"item\" id=\"fps-60\" data-setting-selected=\"Graphics.MaxFrameRate|60\">60</div>"
        "<div class=\"item\" id=\"fps-120\" data-setting-selected=\"Graphics.MaxFrameRate|120\">120</div>"
        "</div>"
        "<div class=\"item\" id=\"plain\" data-setting-selected=\"Graphics.MaxFrameRate|120\">not opted in</div>" );
    RmlSettings::Refresh( *document );
    CHECK( document->GetElementById( "fps-120" )->HasAttribute( "autofocus" ) );
    CHECK_FALSE( document->GetElementById( "fps-0" )->HasAttribute( "autofocus" ) );
    // Without data-focus-selected only the class follows the setting.
    CHECK( document->GetElementById( "plain" )->IsClassSet( "selected" ) );
    CHECK_FALSE( document->GetElementById( "plain" )->HasAttribute( "autofocus" ) );
    CHECK( navigation.Land( *rml.Context ) );
    CHECK( RmlUiTest::FocusedId( rml ) == "fps-120" );

    // The setting moves: the attribute moves with it.
    REQUIRE( settings.SetValue( "Graphics.MaxFrameRate", 60 ) );
    RmlSettings::Refresh( *document );
    CHECK( document->GetElementById( "fps-60" )->HasAttribute( "autofocus" ) );
    CHECK_FALSE( document->GetElementById( "fps-120" )->HasAttribute( "autofocus" ) );
    settings.SetValue( "Graphics.MaxFrameRate", before );
    document->Close();
    rml.Frame();
}


TEST_CASE( "UISurface: a ray maps to the page's pixel through the face and the material's tiling" )
{
    const Vector2 resolution( 1000.f, 500.f );
    Vector2 pixel;
    float distance = 0.f;

    // A box 2 x 1 (half extents 1 x 0.5) at the origin, its -Z face toward a viewer at z = -10.
    const Matrix4 box( glm::scale( glm::mat4( 1.f ), glm::vec3( 1.f, 0.5f, 0.1f ) ) );
    // The face's centre is the page's centre.
    REQUIRE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( 0.f, 0.f, -10.f ), Vector3( 0.f, 0.f, 1.f ), pixel, &distance ) );
    CHECK( pixel.x == doctest::Approx( 500.f ) );
    CHECK( pixel.y == doctest::Approx( 250.f ) );
    CHECK( distance == doctest::Approx( 9.9f ) );

    // Towards the viewer's top right: u grows to +X. The Cube's -Z face has v = 0 at -Y, so the
    // top is v = 1 untiled, and v = 0 (the page's first row) with the flipping tiling.
    REQUIRE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( 0.75f, 0.25f, -10.f ), Vector3( 0.f, 0.f, 1.f ), pixel ) );
    CHECK( pixel.x == doctest::Approx( 875.f ) );
    CHECK( pixel.y == doctest::Approx( 375.f ) );
    REQUIRE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, -1.f ), Vector2( 0.f, 1.f ), resolution,
        Vector3( 0.75f, 0.25f, -10.f ), Vector3( 0.f, 0.f, 1.f ), pixel ) );
    CHECK( pixel.x == doctest::Approx( 875.f ) );
    CHECK( pixel.y == doctest::Approx( 125.f ) );

    // Off the face, from behind it, along it, and facing away.
    CHECK_FALSE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( 1.5f, 0.f, -10.f ), Vector3( 0.f, 0.f, 1.f ), pixel ) );
    CHECK_FALSE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( 0.f, 0.f, 10.f ), Vector3( 0.f, 0.f, -1.f ), pixel ) );
    CHECK_FALSE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( -10.f, 0.f, -1.f ), Vector3( 1.f, 0.f, 0.f ), pixel ) );
    CHECK_FALSE( UISurface::RayToPixel( box, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( 0.f, 0.f, -10.f ), Vector3( 0.f, 0.f, -1.f ), pixel ) );

    // Moved and turned: a box at (5, 0, 0) turned 90 degrees about Y shows its -Z face to -X.
    const Matrix4 turned( glm::rotate( glm::translate( glm::mat4( 1.f ), glm::vec3( 5.f, 0.f, 0.f ) ), glm::radians( 90.f ), glm::vec3( 0.f, 1.f, 0.f ) ) );
    REQUIRE( UISurface::RayToPixel( turned, UISurface::SurfaceFace::NegativeZ, Vector2( 1.f, 1.f ), Vector2( 0.f, 0.f ), resolution,
        Vector3( 0.f, 0.f, 0.f ), Vector3( 1.f, 0.f, 0.f ), pixel, &distance ) );
    CHECK( pixel.x == doctest::Approx( 500.f ) );
    CHECK( pixel.y == doctest::Approx( 250.f ) );
    CHECK( distance == doctest::Approx( 4.f ) );
}


TEST_CASE( "UISurface: settings survive a save and load" )
{
    UISurface surface;
    surface.Resolution = Vector2( 1280.f, 828.f );
    surface.Face = UISurface::SurfaceFace::PositiveY;
    surface.DpRatio = 1.5f;
    surface.ClearColor = Vector3( 0.1f, 0.2f, 0.3f );
    surface.Interactive = false;
    surface.ShowOnDiffuse = false;
    json saved;
    surface.OnSerialize( saved );

    UISurface loaded;
    loaded.OnDeserialize( saved );
    CHECK( loaded.Resolution.x == doctest::Approx( 1280.f ) );
    CHECK( loaded.Resolution.y == doctest::Approx( 828.f ) );
    CHECK( loaded.Face == UISurface::SurfaceFace::PositiveY );
    CHECK( loaded.DpRatio == doctest::Approx( 1.5f ) );
    CHECK( loaded.ClearColor.z == doctest::Approx( 0.3f ) );
    CHECK_FALSE( loaded.Interactive );
    CHECK_FALSE( loaded.ShowOnDiffuse );
    CHECK( loaded.ShowOnEmissive );
}

#endif

#include "PCH.h"
#include "Cores/UI/RmlUiCore.h"

#include "CLog.h"
#include "Components/Camera.h"
#include "Components/Graphics/Mesh.h"
#include "Components/Transform.h"
#include "Components/UI/UIDocument.h"
#include "Components/UI/UISurface.h"
#include "ECS/Entity.h"
#include "Graphics/Material.h"
#include "Graphics/Texture.h"
#include "Core/UpdateContext.h"
#include "Engine/Engine.h"
#include "Engine/Input.h"
#include "Events/AudioEvents.h"
#include "Events/EditorEvents.h"
#include "Events/SceneEvents.h"
#include "Renderer.h"
#include "RenderViews.h"

#if USING( ME_RMLUI )
#include "Resource/ResourceCache.h"
#include "VFS/VFS.h"
#include "UI/Rml/RmlInput.h"
#include "UI/Rml/RmlInterfaces.h"
#include "UI/Rml/RmlNavigation.h"
#include "UI/Rml/RmlElements.h"
#include "UI/Rml/RmlRenderInterface.h"
#include "UI/Rml/RmlScriptModels.h"
#include "UI/Rml/RmlSettings.h"
#include "UI/Rml/RmlTextWarmup.h"
#include "Engine/LoadingScreen.h"
#include "Engine/Localization.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <chrono>
#include <cstdio>
#include <Profiling/FrameStats.h>
#include <optick.h>
#include <RmlUi/Debugger.h>
#include <SDL_mouse.h>
#if USING( ME_EDITOR )
#include <imgui.h>
#endif

namespace
{
    // Interfaces must outlive every Rml::Initialise/Shutdown pair, so they live for the process.
    RmlSystemInterface s_systemInterface;
    RmlFileInterface s_fileInterface;
    RmlRenderInterface s_renderInterface;
    int s_rmlUsers = 0;
    int s_contextCounter = 0;


    // Inline event actions: menus and flows (ui-click) get common engine verbs without code.
    //   <button onclick="set-text:#target|New text">       replace an element's content
    //   <button onclick="load-scene:Assets/Main.lvl">        queue a scene load
    //   <button onclick="load-scene-async:Assets/Main.lvl">  load it under the loading screen
    //   <button onclick="play-sound:Assets/Sounds/Click.wav"> a 2D one-shot on the UI bus
    //   <button onclick="quit">                              leave the game (ignored in the editor)
    //   <button onclick="hide-document">                     hide this document (a menu's Back)
    //   <button onclick="show-document:Options">             show / toggle-document the UIDocument
    //                                                        on the entity with that name
    // Player settings verbs (setting:, rebind:, tab:...) are RmlSettings' (UI/Rml/RmlSettings.h).
    // Anything stateful belongs in a script view model (UI.Model, data-event-click).
    class RmlActionListener final
        : public Rml::EventListener
    {
    public:
        explicit RmlActionListener( const Rml::String& InValue )
            : m_value( InValue )
        {
        }

        void ProcessEvent( Rml::Event& InEvent ) override
        {
            const size_t colon = m_value.find( ':' );
            const Rml::String action = m_value.substr( 0, colon );
            const Rml::String rest = colon == Rml::String::npos ? Rml::String() : m_value.substr( colon + 1 );
            if( action == "load-scene" )
            {
                // Queued: a load tears the world (and this document) down, never mid-event.
                LoadSceneEvent evt;
                evt.Level = Path( rest ).GetLocalPath();
                evt.Queue();
                INFO( "UI", "UI: load-scene " + rest );
            }
            else if( action == "load-scene-async" )
            {
                LoadingScreen::Get().LoadSceneAsync( Path( rest ).GetLocalPathString() );
            }
            else if( action == "play-sound" )
            {
                PlayAudioEvent evt( rest );
                evt.Bus = AudioBus::UI;
                evt.Fire();
            }
            else if( action == "quit" )
            {
#if USING( ME_EDITOR )
                INFO( "UI", "UI: quit (ignored in the editor)" );
#else
                GetEngine().Quit();
#endif
            }
            else if( action == "hide-document" )
            {
                if( RmlUiCore* core = GetEngine().RmlUi )
                {
                    core->HideDocument( InEvent.GetTargetElement()->GetOwnerDocument() );
                }
            }
            else if( action == "show-document" || action == "toggle-document" )
            {
                RmlUiCore* core = GetEngine().RmlUi;
                const bool found = core && ( action == "show-document" ? core->SetDocumentVisible( rest, true ) : core->ToggleDocument( rest ) );
                if( !found )
                {
                    YIKES( "[UI] " + action + ": no UIDocument entity named '" + rest + "'" );
                }
            }
            else if( RmlSettings::HandleAction( action, rest, InEvent ) )
            {
            }
            else if( action == "set-text" )
            {
                const size_t bar = rest.find( '|' );
                if( bar == Rml::String::npos )
                {
                    return;
                }
                const Rml::String selector = rest.substr( 0, bar );
                const Rml::String text = rest.substr( bar + 1 );
                Rml::ElementDocument* document = InEvent.GetTargetElement()->GetOwnerDocument();
                if( Rml::Element* target = document ? document->QuerySelector( selector ) : nullptr )
                {
                    target->SetInnerRML( text );
                }
            }
        }

        void OnDetach( Rml::Element* ) override
        {
            delete this;
        }

    private:
        Rml::String m_value;
    };


    class RmlActionInstancer final
        : public Rml::EventListenerInstancer
    {
    public:
        Rml::EventListener* InstanceEventListener( const Rml::String& InValue, Rml::Element* ) override
        {
            return new RmlActionListener( InValue );
        }
    };

    RmlActionInstancer s_actionInstancer;


    // Clip masks need stencil. D24S8 is missing on AMD Vulkan (RADV), where D32FS8 is the stencil format.
    bgfx::TextureFormat::Enum GetStencilFormat()
    {
        for( bgfx::TextureFormat::Enum format : { bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D32FS8, bgfx::TextureFormat::D0S8 } )
        {
            if( bgfx::isTextureValid( 0, false, 1, format, BGFX_TEXTURE_RT_WRITE_ONLY ) )
            {
                return format;
            }
        }
        return bgfx::TextureFormat::D24S8;
    }


    // The render-target flag for a sample count (BGFX_TEXTURE_RT when single-sample).
    uint64_t GetTargetFlag( int InSamples )
    {
        switch( InSamples )
        {
        case 16: return BGFX_TEXTURE_RT_MSAA_X16;
        case 8: return BGFX_TEXTURE_RT_MSAA_X8;
        case 4: return BGFX_TEXTURE_RT_MSAA_X4;
        case 2: return BGFX_TEXTURE_RT_MSAA_X2;
        default: return BGFX_TEXTURE_RT;
        }
    }


    // The largest sample count up to InSamples that both attachments can be created with.
    int GetSupportedSamples( int InSamples, bgfx::TextureFormat::Enum InStencilFormat )
    {
        for( int samples = InSamples; samples > 1; samples /= 2 )
        {
            const uint64_t flag = GetTargetFlag( samples );
            if( bgfx::isTextureValid( 0, false, 1, bgfx::TextureFormat::RGBA8, flag )
                && bgfx::isTextureValid( 0, false, 1, InStencilFormat, flag | BGFX_TEXTURE_RT_WRITE_ONLY ) )
            {
                return samples;
            }
        }
        return 1;
    }
}
#endif

RmlUiCore::RmlUiCore( BGFXRenderer* InRenderer )
    : Base( ComponentFilter().Requires<UIDocument>() )
{
    SetIsSerializable( false );
#if USING( ME_RMLUI )
    m_renderer = InRenderer;
    m_models = std::make_unique<RmlScriptModels>();
    m_navigation = std::make_unique<RmlNavigation>();
#endif
}


RmlUiCore::~RmlUiCore()
{
    ReleaseRml();
}


void RmlUiCore::ReleaseRml()
{
#if USING( ME_RMLUI )
    if( !m_rmlInitialized )
    {
        return;
    }
    m_rmlInitialized = false;
    // The context owns the documents: the overlays reload into the next one.
    for( Overlay& overlay : m_overlays )
    {
        overlay.Document = nullptr;
    }
    for( std::unique_ptr<Surface>& surface : m_surfaces )
    {
        ReleaseSurface( *surface );
    }
    m_surfaces.clear();
    if( m_context != nullptr )
    {
        m_models->Forget( m_context );
        m_navigation->Forget( m_context );
        Rml::RemoveContext( m_contextName );
        m_context = nullptr;
    }
    if( bgfx::isValid( m_frameBuffer ) )
    {
        bgfx::destroy( m_frameBuffer );
        m_frameBuffer = BGFX_INVALID_HANDLE;
        m_colorTexture = BGFX_INVALID_HANDLE;
        m_targetWidth = 0;
        m_targetHeight = 0;
        m_targetRequest = -1;
        m_targetSamples = 0;
    }
    if( --s_rmlUsers == 0 )
    {
        Rml::Shutdown();
        // The renderer is still alive here (Engine::Shutdown order): release GPU handles now.
        s_renderInterface.Shutdown();
    }
#endif
}


void RmlUiCore::Init()
{
#if USING( ME_RMLUI )
    // Init runs once per AddCore, and the same core instance joins each new world.
    if( m_rmlInitialized )
    {
        return;
    }
    m_rmlInitialized = true;
    if( s_rmlUsers++ == 0 )
    {
        Rml::SetSystemInterface( &s_systemInterface );
        Rml::SetFileInterface( &s_fileInterface );
        Rml::SetRenderInterface( &s_renderInterface );
        if( m_renderer != nullptr )
        {
            s_renderInterface.Init();
        }
        Rml::Initialise();
        Rml::Factory::RegisterEventListenerInstancer( &s_actionInstancer );
        // <sprite>, <viewport>, <input-glyph> (UI-8).
        RmlElements::Register();
        // The engine font; a fallback face so plain documents always have glyphs.
        if( !Rml::LoadFontFace( "Assets/Fonts/Inter-Regular.ttf", true ) )
        {
            YIKES( "[UI] Failed to load the UI font." );
        }
        // Extra coverage (CJK, symbols): every face under Assets/Fonts/Fallback joins the
        // fallback chain, game files shadowing engine ones like any asset.
        VFS::Get().Enumerate( "Assets/Fonts/Fallback", false, []( const std::string& InPath, bool InIsDirectory )
        {
            if( !InIsDirectory && Rml::LoadFontFace( InPath, true ) )
            {
                INFO( "UI", "UI: fallback font " + InPath );
            }
        } );
        // Every other face in Assets/Fonts (the engine's and the game's): RCSS names it by its
        // family (font-family: "Permanent Marker").
        VFS::Get().Enumerate( "Assets/Fonts", false, []( const std::string& InPath, bool InIsDirectory )
        {
            const size_t dot = InPath.rfind( '.' );
            std::string extension = dot == std::string::npos ? std::string() : InPath.substr( dot );
            std::transform( extension.begin(), extension.end(), extension.begin(), []( unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            const bool face = extension == ".ttf" || extension == ".otf";
            if( !InIsDirectory && face && InPath.find( "Inter-Regular" ) == std::string::npos && Rml::LoadFontFace( InPath, false ) )
            {
                INFO( "UI", "UI: font " + InPath );
            }
        } );
    }

    // .rml/.rcss edits reload live; the event fires on the main thread.
    Listen<AssetsChangedEvent>( [this]( const AssetsChangedEvent& InEvent )
    {
        for( const std::string& path : InEvent.Paths )
        {
            const size_t dot = path.rfind( '.' );
            const std::string extension = dot == std::string::npos ? std::string() : path.substr( dot );
            if( extension == ".rml" || extension == ".rcss" )
            {
                m_changedUIFiles.push_back( path );
            }
        }
    } );
#endif
}


#if USING( ME_RMLUI )
void RmlUiCore::EnsureContext( const Vector2& InSize )
{
    const Rml::Vector2i size( static_cast<int>( InSize.x ), static_cast<int>( InSize.y ) );
    if( m_context == nullptr )
    {
        m_contextName = "world" + std::to_string( s_contextCounter++ );
        m_context = Rml::CreateContext( m_contextName, size );
        m_contextSize = InSize;
        m_context->SetDensityIndependentPixelRatio( m_textScale );
#if !USING( ME_RETAIL )
        Rml::Debugger::Initialise( m_context );
#endif
        return;
    }
    if( m_contextSize != InSize )
    {
        m_context->SetDimensions( size );
        m_contextSize = InSize;
    }
}


void RmlUiCore::EnsureRenderTarget( uint16_t InWidth, uint16_t InHeight )
{
    if( bgfx::isValid( m_frameBuffer ) && m_targetWidth == InWidth && m_targetHeight == InHeight && m_targetRequest == m_antialiasing )
    {
        return;
    }
    if( bgfx::isValid( m_frameBuffer ) )
    {
        bgfx::destroy( m_frameBuffer );
    }
    // A multisampled colour attachment resolves into its own single-sample texture, which is what
    // the composite samples; the stencil attachment has to match its sample count.
    const bgfx::TextureFormat::Enum stencilFormat = GetStencilFormat();
    const int samples = GetSupportedSamples( m_antialiasing, stencilFormat );
    const uint64_t targetFlag = GetTargetFlag( samples );
    const uint64_t colorFlags = targetFlag | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bgfx::TextureHandle attachments[2];
    attachments[0] = bgfx::createTexture2D( InWidth, InHeight, false, 1, bgfx::TextureFormat::RGBA8, colorFlags );
    attachments[1] = bgfx::createTexture2D( InWidth, InHeight, false, 1, stencilFormat, targetFlag | BGFX_TEXTURE_RT_WRITE_ONLY );
    m_frameBuffer = bgfx::createFrameBuffer( 2, attachments, true );
    m_colorTexture = attachments[0];
    m_targetWidth = InWidth;
    m_targetHeight = InHeight;
    m_targetRequest = m_antialiasing;
    m_targetSamples = samples > 1 ? samples : 0;
}


bool RmlUiCore::SetDocumentVisible( const std::string& InEntityName, bool InVisible )
{
    bool found = false;
    for( Entity& entity : GetEntities() )
    {
        if( entity.GetName() == InEntityName )
        {
            entity.GetComponent<UIDocument>().Visible = InVisible;
            found = true;
        }
    }
    return found;
}


std::vector<RmlUiCore::LoadedDocument> RmlUiCore::GetLoadedDocuments()
{
    std::vector<LoadedDocument> documents;
    for( Entity& entity : GetEntities() )
    {
        UIDocument& document = entity.GetComponent<UIDocument>();
        if( document.m_document != nullptr )
        {
            documents.push_back( { entity.GetName(), document.DocumentPath.GetLocalPathString(), static_cast<Rml::ElementDocument*>( document.m_document ) } );
        }
    }
    return documents;
}


void RmlUiCore::SetSourceOverride( const std::string& InPath, const std::string& InText )
{
    RmlFileInterface::SetOverride( InPath, InText );
    m_changedUIFiles.push_back( InPath );
}


void RmlUiCore::ClearSourceOverride( const std::string& InPath )
{
    RmlFileInterface::ClearOverride( InPath );
    m_changedUIFiles.push_back( InPath );
}


bool RmlUiCore::ToggleDocument( const std::string& InEntityName )
{
    return SetDocumentVisible( InEntityName, !IsDocumentVisible( InEntityName ) );
}


bool RmlUiCore::IsDocumentVisible( const std::string& InEntityName )
{
    for( Entity& entity : GetEntities() )
    {
        if( entity.GetName() == InEntityName && entity.GetComponent<UIDocument>().Visible )
        {
            return true;
        }
    }
    return false;
}


void RmlUiCore::HideDocument( const void* InDocument )
{
    for( Entity& entity : GetEntities() )
    {
        UIDocument& document = entity.GetComponent<UIDocument>();
        if( document.m_document != nullptr && document.m_document == InDocument )
        {
            document.Visible = false;
        }
    }
}


void RmlUiCore::ShowOverlay( const std::string& InPath, int InSortOrder )
{
    if( IsOverlayShown( InPath ) )
    {
        return;
    }
    Overlay overlay;
    overlay.Path = InPath;
    overlay.SortOrder = InSortOrder;
    m_overlays.push_back( std::move( overlay ) );
}


void RmlUiCore::HideOverlay( const std::string& InPath )
{
    for( auto it = m_overlays.begin(); it != m_overlays.end(); )
    {
        if( it->Path == InPath )
        {
            if( it->Document != nullptr )
            {
                it->Document->Close();
            }
            it = m_overlays.erase( it );
        }
        else
        {
            ++it;
        }
    }
}


bool RmlUiCore::IsOverlayShown( const std::string& InPath ) const
{
    return std::any_of( m_overlays.begin(), m_overlays.end(), [&]( const Overlay& InOverlay ) { return InOverlay.Path == InPath; } );
}


void RmlUiCore::LoadOverlays()
{
    for( Overlay& overlay : m_overlays )
    {
        if( overlay.Document != nullptr || overlay.Failed )
        {
            continue;
        }
        const Path path( overlay.Path );
        overlay.Document = path.Exists ? m_context->LoadDocument( path.GetLocalPathString() ) : nullptr;
        m_warmTextPending = m_warmTextPending || overlay.Document != nullptr;
        if( overlay.Document == nullptr )
        {
            YIKES( "[UI] Failed to load overlay: " + overlay.Path );
            overlay.Failed = true;
            continue;
        }
        overlay.Document->SetProperty( "z-index", std::to_string( overlay.SortOrder ) );
        RmlSettings::OnDocumentLoaded( *overlay.Document );
        overlay.Document->SetClass( "high-contrast", m_highContrast );
        overlay.Document->Show();
        INFO( "UI", "UI: overlay " + overlay.Path );
    }
}


void RmlUiCore::CloseOverlays()
{
    for( Overlay& overlay : m_overlays )
    {
        if( overlay.Document != nullptr )
        {
            overlay.Document->Close();
            overlay.Document = nullptr;
        }
    }
}


void RmlUiCore::LoadDocument( UIDocument& InDocument, Rml::Context* InContext )
{
    if( InDocument.m_document != nullptr || !InDocument.DocumentPath.Exists || InContext == nullptr )
    {
        return;
    }
    Rml::ElementDocument* document = InContext->LoadDocument( InDocument.DocumentPath.GetLocalPathString() );
    if( document == nullptr )
    {
        YIKES( "[UI] Failed to load document: " + InDocument.DocumentPath.GetLocalPathString() );
        return;
    }
    InDocument.m_document = document;
    InDocument.m_context = InContext;
    m_warmTextPending = true;
    // Sort order stacks documents without touching their stylesheets.
    document->SetProperty( "z-index", std::to_string( InDocument.SortOrder ) );
    RmlSettings::OnDocumentLoaded( *document );
    document->SetClass( "high-contrast", m_highContrast );
    if( InDocument.Visible )
    {
        document->Show();
    }
    INFO( "UI", "UI: loaded " + InDocument.DocumentPath.GetLocalPathString() );
}


void RmlUiCore::CloseDocument( UIDocument& InDocument )
{
    if( InDocument.m_document != nullptr )
    {
        static_cast<Rml::ElementDocument*>( InDocument.m_document )->Close();
        InDocument.m_document = nullptr;
    }
    InDocument.m_context = nullptr;
}


bool RmlUiCore::WantsMouse() const
{
    if( m_uiHidden )
    {
        return false;
    }
    return m_mouseOnSurface || ( m_context != nullptr && m_context->IsMouseInteracting() );
}


Rml::Context* RmlUiCore::GetInputContext() const
{
    const Surface* latest = nullptr;
    for( const std::unique_ptr<Surface>& surface : m_surfaces )
    {
        if( surface->Interactive && surface->Context != nullptr && ( latest == nullptr || surface->ShownOrder > latest->ShownOrder ) )
        {
            latest = surface.get();
        }
    }
    return latest != nullptr ? latest->Context : m_context;
}


int RmlUiCore::GetShownSurfaceCount() const
{
    return static_cast<int>( m_surfaces.size() );
}


void RmlUiCore::SetUIHidden( bool InHidden )
{
    if( m_uiHidden == InHidden )
    {
        return;
    }
    m_uiHidden = InHidden;
    if( InHidden )
    {
        // Nothing stays pressed or hovered under the hidden UI.
        for( int index = 0; index < 3; ++index )
        {
            if( m_mouseWasDown[index] && m_mouseDownContext[index] != nullptr )
            {
                m_mouseDownContext[index]->ProcessMouseButtonUp( index, 0 );
            }
            m_mouseWasDown[index] = false;
            m_mouseDownContext[index] = nullptr;
        }
        for( Rml::Context* context : GetContexts() )
        {
            context->ProcessMouseLeave();
        }
        m_mouseContext = nullptr;
        m_mouseOnSurface = false;
    }
}


void RmlUiCore::ProcessInput( Camera& InCamera )
{
    Input& gameInput = GetEngine().GetInput();

    int modifiers = 0;
    const bool shiftDown = gameInput.IsKeyDown( KeyCode::LeftShift ) || gameInput.IsKeyDown( KeyCode::RightShift );
    if( shiftDown )
    {
        modifiers |= Rml::Input::KM_SHIFT;
    }
    const bool ctrlDown = gameInput.IsKeyDown( KeyCode::LeftControl ) || gameInput.IsKeyDown( KeyCode::RightControl );
    if( ctrlDown )
    {
        modifiers |= Rml::Input::KM_CTRL;
    }
    const bool altDown = gameInput.IsKeyDown( KeyCode::LeftAlt ) || gameInput.IsKeyDown( KeyCode::RightAlt );
    if( altDown )
    {
        modifiers |= Rml::Input::KM_ALT;
    }

    // A "press a key" rebind owns the input until the frame after it ends.
    const bool held = RmlSettings::HoldsInput();

    // Gamepad navigation: the dpad moves focus (the documents' nav properties), South activates,
    // East is Back.
    if( gameInput.IsGamepadConnected() )
    {
        constexpr GamepadButton kNavButtons[6] = { GamepadButton::DPadUp, GamepadButton::DPadDown, GamepadButton::DPadLeft, GamepadButton::DPadRight, GamepadButton::South, GamepadButton::East };
        constexpr UiNavAction kNavActions[6] = { UiNavAction::Up, UiNavAction::Down, UiNavAction::Left, UiNavAction::Right, UiNavAction::Accept, UiNavAction::Back };
        for( int i = 0; i < 6; ++i )
        {
            const bool down = gameInput.IsGamepadButtonDown( kNavButtons[i] );
            if( down && !m_gamepadNavDown[i] && m_gamepadNavEnabled )
            {
                InjectUiNav( kNavActions[i] );
            }
            m_gamepadNavDown[i] = down;
        }
    }

    Vector2 mousePosition = gameInput.GetMousePosition();
#if USING( ME_EDITOR )
    // The game view lives inside the editor: map ImGui's mouse (absolute, so a Game View undocked
    // into its own window works) through where the Game View draws the image and its scale
    // (ME-262).
    const Input::GameViewMapping& view = gameInput.GetGameViewMapping();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool fireMouse = view.Valid && ImGui::IsMousePosValid( &mouse );
    mousePosition = Vector2( ( mouse.x - view.ScreenPos.x ) * view.Scale.x, ( mouse.y - view.ScreenPos.y ) * view.Scale.y );
#else
    const bool fireMouse = true;
#endif

    // The pointer's context: an interactive surface's page under the cursor (the nearest, by a
    // ray from the camera through it), else the screen's documents.
    Rml::Context* mouseContext = m_context;
    Vector2 contextPosition = mousePosition;
    bool onSurface = false;
    if( fireMouse && !m_surfaces.empty() )
    {
        Vector3 origin;
        Vector3 direction;
        if( InCamera.ScreenToRay( mousePosition, origin, direction ) )
        {
            float nearest = std::numeric_limits<float>::max();
            for( std::unique_ptr<Surface>& surface : m_surfaces )
            {
                Entity* entity = GameWorld != nullptr ? GameWorld->GetEntity( surface->Owner ).Get() : nullptr;
                if( !surface->Interactive || surface->Context == nullptr || entity == nullptr || !entity->HasComponent<Transform>() )
                {
                    continue;
                }
                Vector2 tiling( 1.f, 1.f );
                Vector2 offset( 0.f, 0.f );
                if( surface->Material )
                {
                    tiling = surface->Material->Tiling;
                    offset = surface->Material->Offset;
                }
                Vector2 pixel;
                float distance = 0.f;
                const UISurface& component = entity->GetComponent<UISurface>();
                if( UISurface::RayToPixel( entity->GetComponent<Transform>().GetLocalToWorldMatrix(), component.Face, tiling, offset, surface->Size,
                        origin, direction, pixel, &distance ) && distance < nearest )
                {
                    nearest = distance;
                    mouseContext = surface->Context;
                    contextPosition = pixel;
                    onSurface = true;
                }
            }
        }
    }
    if( !fireMouse )
    {
        mouseContext = nullptr;
    }
    // The context the pointer left forgets its hover.
    if( m_mouseContext != nullptr && m_mouseContext != mouseContext )
    {
        m_mouseContext->ProcessMouseLeave();
    }
    m_mouseContext = mouseContext;
    m_mouseOnSurface = onSurface;

    if( mouseContext != nullptr )
    {
        mouseContext->ProcessMouseMove( static_cast<int>( contextPosition.x ), static_cast<int>( contextPosition.y ), modifiers );
        const Vector2 scroll = gameInput.GetMouseScrollDelta();
        if( scroll.y != 0.f )
        {
            mouseContext->ProcessMouseWheel( Rml::Vector2f( 0.f, -scroll.y ), modifiers );
            m_navigation->NoteOtherInput();
        }
    }
    // A pointer that moves makes this a mouse user: the settle step leaves their focus alone.
    if( fireMouse )
    {
        const float moved = std::fabs( mousePosition.x - m_lastPointerPosition.x ) + std::fabs( mousePosition.y - m_lastPointerPosition.y );
        if( moved > 2.f )
        {
            m_navigation->NoteOtherInput();
        }
        m_lastPointerPosition = mousePosition;
    }
    // A press goes where the pointer is; its release goes where the press went, so a drag or a
    // click that slides off a surface still ends.
    const MouseButton buttons[3] = { MouseButton::Left, MouseButton::Right, MouseButton::Middle };
    for( int index = 0; index < 3; ++index )
    {
        const bool down = fireMouse && gameInput.IsMouseButtonDown( buttons[index] ) && !held;
        if( down && !m_mouseWasDown[index] && mouseContext != nullptr )
        {
            m_navigation->NoteOtherInput();
            mouseContext->ProcessMouseButtonDown( index, modifiers );
            m_mouseDownContext[index] = mouseContext;
        }
        else if( !down && m_mouseWasDown[index] )
        {
            if( m_mouseDownContext[index] != nullptr )
            {
                m_mouseDownContext[index]->ProcessMouseButtonUp( index, modifiers );
            }
            m_mouseDownContext[index] = nullptr;
        }
        m_mouseWasDown[index] = down && m_mouseDownContext[index] != nullptr;
    }

    // Keys go to the latest shown interactive surface while one is up.
    Rml::Context* keyContext = GetInputContext();
    for( const KeyPressEvent& keyEvent : gameInput.m_keyEventsThisFrame )
    {
        if( held && keyEvent.State != KeyState::Released )
        {
            continue;
        }
        const Rml::Input::KeyIdentifier key = RmlInput::ToKeyIdentifier( keyEvent.Key );
        if( keyEvent.State == KeyState::Released )
        {
            keyContext->ProcessKeyUp( key, modifiers );
            continue;
        }
#if !USING( ME_RETAIL )
        if( keyEvent.State == KeyState::Pressed && keyEvent.Key == static_cast<uint32_t>( KeyCode::F7 ) )
        {
            Rml::Debugger::SetVisible( !Rml::Debugger::IsVisible() );
            continue;
        }
#endif
        // Unmodified arrows and Return take the same path as injected navigation, so the keyboard
        // follows a document's focus scopes (RmlNavigation); without a scope they reach RmlUi
        // as before. Tab stays RmlUi's.
        if( modifiers == 0 )
        {
            RmlNavKey navKey = RmlNavKey::Back;
            switch( key )
            {
            case Rml::Input::KI_UP: navKey = RmlNavKey::Up; break;
            case Rml::Input::KI_DOWN: navKey = RmlNavKey::Down; break;
            case Rml::Input::KI_LEFT: navKey = RmlNavKey::Left; break;
            case Rml::Input::KI_RIGHT: navKey = RmlNavKey::Right; break;
            case Rml::Input::KI_RETURN: navKey = RmlNavKey::Accept; break;
            default: break;
            }
            if( navKey != RmlNavKey::Back && m_navigation->HandleKey( *keyContext, navKey ) )
            {
                continue;
            }
        }
        // Escape lets go of a grabbed value (nav-adjust), and only that.
        if( key == Rml::Input::KI_ESCAPE && keyEvent.State == KeyState::Pressed && m_navigation->GetAdjusting( *keyContext ) != nullptr )
        {
            m_navigation->StopAdjusting( *keyContext );
            m_backConsumed = true;
            continue;
        }
        if( key == Rml::Input::KI_TAB )
        {
            m_navigation->NoteOtherInput();
        }
        keyContext->ProcessKeyDown( key, modifiers );
        if( keyEvent.State == KeyState::Pressed && !ctrlDown && !altDown )
        {
            // Synthesized text until real SDL_TEXTINPUT routing (UI-4).
            if( const char character = RmlInput::ToCharacter( keyEvent.Key, shiftDown ) )
            {
                keyContext->ProcessTextInput( character );
            }
        }
    }
}


void RmlUiCore::ApplyRequestedCursor()
{
    if( GetEngine().GetWindow() == nullptr )
    {
        return;
    }
    const std::string& wanted = s_systemInterface.GetRequestedCursor();
    if( wanted == m_appliedCursor )
    {
        return;
    }
    m_appliedCursor = wanted;

    SDL_SystemCursor cursor = SDL_SYSTEM_CURSOR_ARROW;
    if( wanted == "pointer" ) { cursor = SDL_SYSTEM_CURSOR_HAND; }
    else if( wanted == "text" ) { cursor = SDL_SYSTEM_CURSOR_IBEAM; }
    else if( wanted == "move" ) { cursor = SDL_SYSTEM_CURSOR_SIZEALL; }
    else if( wanted == "resize" ) { cursor = SDL_SYSTEM_CURSOR_SIZENWSE; }
    else if( wanted == "cross" ) { cursor = SDL_SYSTEM_CURSOR_CROSSHAIR; }
    else if( wanted == "unavailable" ) { cursor = SDL_SYSTEM_CURSOR_NO; }

    static SDL_Cursor* s_cursors[SDL_NUM_SYSTEM_CURSORS] = {};
    if( s_cursors[cursor] == nullptr )
    {
        s_cursors[cursor] = SDL_CreateSystemCursor( cursor );
    }
    SDL_SetCursor( s_cursors[cursor] );
}


void RmlUiCore::HotReload()
{
    if( m_changedUIFiles.empty() )
    {
        return;
    }
    const std::vector<std::string> changed = std::move( m_changedUIFiles );
    m_changedUIFiles = {};

    bool stylesChanged = false;
    int reloadedDocuments = 0;
    for( const std::string& path : changed )
    {
        if( path.size() > 5 && path.compare( path.size() - 5, 5, ".rcss" ) == 0 )
        {
            stylesChanged = true;
            continue;
        }
        // An .rml edit reloads the documents that came from it (matched by cache identity,
        // so the watcher's absolute path meets the component's logical one).
        const std::string changedKey = ResourceCache::CacheKey( path );
        for( Entity& entity : GetEntities() )
        {
            UIDocument& document = entity.GetComponent<UIDocument>();
            if( document.m_document != nullptr && ResourceCache::CacheKey( document.DocumentPath ) == changedKey )
            {
                CloseDocument( document );
                LoadDocument( document, ContextFor( entity ) );
                ++reloadedDocuments;
            }
        }
    }

    if( stylesChanged )
    {
        Rml::Factory::ClearStyleSheetCache();
        for( Entity& entity : GetEntities() )
        {
            UIDocument& document = entity.GetComponent<UIDocument>();
            if( document.m_document != nullptr )
            {
                static_cast<Rml::ElementDocument*>( document.m_document )->ReloadStyleSheet();
                ++reloadedDocuments;
            }
        }
    }

    if( reloadedDocuments > 0 )
    {
        INFO( "UI", "UI: reloaded " + std::to_string( reloadedDocuments ) + " document(s)" );
    }
}


// --- Script view models (UI-3) ------------------------------------------------------------------

void RmlUiCore::ModelEnsure( const std::string& InModel )
{
    m_models->Ensure( InModel );
}


void RmlUiCore::ModelSetNumber( const std::string& InModel, const std::string& InKey, double InValue )
{
    m_models->SetNumber( InModel, InKey, InValue );
}


void RmlUiCore::ModelSetString( const std::string& InModel, const std::string& InKey, const std::string& InValue )
{
    m_models->SetString( InModel, InKey, InValue );
}


void RmlUiCore::ModelRegisterEvent( const std::string& InModel, const std::string& InKey )
{
    m_models->RegisterEvent( InModel, InKey );
}


void RmlUiCore::ModelSetListCount( const std::string& InModel, const std::string& InKey, int InCount )
{
    m_models->SetListCount( InModel, InKey, InCount );
}


int RmlUiCore::ModelGetListCount( const std::string& InModel, const std::string& InKey ) const
{
    return m_models->GetListCount( InModel, InKey );
}


void RmlUiCore::ModelSetItemNumber( const std::string& InModel, const std::string& InKey, int InIndex, const std::string& InField, double InValue )
{
    m_models->SetItemNumber( InModel, InKey, InIndex, InField, InValue );
}


void RmlUiCore::ModelSetItemString( const std::string& InModel, const std::string& InKey, int InIndex, const std::string& InField, const std::string& InValue )
{
    m_models->SetItemString( InModel, InKey, InIndex, InField, InValue );
}


double RmlUiCore::ModelGetNumber( const std::string& InModel, const std::string& InKey ) const
{
    return m_models->GetNumber( InModel, InKey );
}


std::string RmlUiCore::ModelGetString( const std::string& InModel, const std::string& InKey ) const
{
    return m_models->GetString( InModel, InKey );
}


std::vector<std::pair<std::string, std::string>> RmlUiCore::ModelListValues( const std::string& InModel ) const
{
    return m_models->ListValues( InModel );
}


std::string RmlUiCore::ModelPollEvent( const std::string& InModel )
{
    return m_models->PollEvent( InModel );
}


std::string RmlUiCore::ModelLastEventArgs( const std::string& InModel ) const
{
    return m_models->LastEventArgs( InModel );
}


void RmlUiCore::SyncModels()
{
    // Every context at once: a value changed this frame is dirtied in each of them.
    std::vector<RmlScriptModels::Materialized> materialized;
    m_models->Sync( GetContexts(), &materialized );

    // Documents resolve their data bindings at load: anything already loaded that predates the
    // model (play started after the scene loaded) reloads once to see it. Only the documents
    // that use what was new, in the context it was new in: a page opening its own model (a
    // surface's store, a HUD starting) doesn't rebuild the rest of the screen.
    const bool everything = m_modelsMaterialized;
    m_modelsMaterialized = false;
    if( everything || !materialized.empty() )
    {
        const auto reloads = [&]( Rml::ElementDocument* InDocument ) {
            if( everything )
            {
                return true;
            }
            for( const RmlScriptModels::Materialized& item : materialized )
            {
                if( item.Context != InDocument->GetContext() )
                {
                    continue;
                }
                const Rml::String selector = "[data-model=" + item.Model + "]";
                if( InDocument->GetAttribute<Rml::String>( "data-model", "" ) == item.Model || InDocument->QuerySelector( selector ) != nullptr )
                {
                    return true;
                }
            }
            return false;
        };
        int reloaded = 0;
        for( Entity& entity : GetEntities() )
        {
            UIDocument& document = entity.GetComponent<UIDocument>();
            if( document.m_document != nullptr && reloads( static_cast<Rml::ElementDocument*>( document.m_document ) ) )
            {
                CloseDocument( document );
                LoadDocument( document, ContextFor( entity ) );
                ++reloaded;
            }
        }
        bool overlaysReload = false;
        for( const Overlay& overlay : m_overlays )
        {
            if( overlay.Document != nullptr && reloads( overlay.Document ) )
            {
                overlaysReload = true;
            }
        }
        if( overlaysReload )
        {
            for( const Overlay& overlay : m_overlays )
            {
                reloaded += overlay.Document != nullptr ? 1 : 0;
            }
            CloseOverlays();
        }
        if( reloaded > 0 )
        {
            INFO( "UI", "UI: rebound " + std::to_string( reloaded ) + " document(s) to script models" );
        }
    }
}


// --- Text scale, language, key injection (UI-4) --------------------------------------------------

void RmlUiCore::SetAntialiasing( int InSamples )
{
    // Rounded down to a sample count bgfx has; the target is rebuilt on the next render.
    int samples = 0;
    for( int candidate : { 2, 4, 8, 16 } )
    {
        if( InSamples >= candidate )
        {
            samples = candidate;
        }
    }
    m_antialiasing = samples;
}


void RmlUiCore::SetHighContrast( bool InHighContrast )
{
    m_highContrast = InHighContrast;
    for( Rml::Context* context : GetContexts() )
    {
        for( int i = 0; i < context->GetNumDocuments(); ++i )
        {
            context->GetDocument( i )->SetClass( "high-contrast", m_highContrast );
        }
    }
}


void RmlUiCore::SetTextScale( float InScale )
{
    m_textScale = std::max( 0.25f, InScale );
    if( m_context != nullptr )
    {
        m_context->SetDensityIndependentPixelRatio( m_textScale );
    }
    for( std::unique_ptr<Surface>& surface : m_surfaces )
    {
        surface->Context->SetDensityIndependentPixelRatio( m_textScale * surface->DpRatio );
    }
    INFO( "UI", "UI: text scale " + std::to_string( m_textScale ) );
}


int RmlUiCore::WarmText( const std::string& InCharacters )
{
    // Kept for the documents that load after this call: a page opened later shows the same names.
    for( size_t i = 0; i < InCharacters.size(); )
    {
        // One UTF-8 character: its lead byte says how many bytes follow.
        const unsigned char lead = static_cast<unsigned char>( InCharacters[i] );
        const size_t length = lead < 0x80 ? 1 : ( lead >> 5 ) == 0x6 ? 2 : ( lead >> 4 ) == 0xE ? 3 : ( lead >> 3 ) == 0x1E ? 4 : 1;
        const std::string character = InCharacters.substr( i, length );
        i += length;
        // ASCII is in every face already.
        if( lead >= 0x80 && character.size() == length && m_warmCharacters.find( character ) == std::string::npos )
        {
            m_warmCharacters += character;
        }
    }
    if( m_context == nullptr )
    {
        return 0;
    }
    OPTICK_EVENT( "RmlUi::WarmText", Optick::Category::UI );
    const int before = s_renderInterface.GetGeneratedTextureCount();
    const uint64_t bytesBefore = s_renderInterface.GetGeneratedTextureBytes();
    const auto started = std::chrono::steady_clock::now();
    // The font engine's textures are shared, but each context's documents name their own sizes.
    RmlTextWarmup::Result result;
    for( Rml::Context* context : GetContexts() )
    {
        result.Styles += RmlTextWarmup::Warm( *context, m_warmCharacters ).Styles;
    }
    const int generated = s_renderInterface.GetGeneratedTextureCount() - before;
    if( generated > 0 )
    {
        const double milliseconds = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - started ).count();
        const double megabytes = static_cast<double>( s_renderInterface.GetGeneratedTextureBytes() - bytesBefore ) / ( 1024.0 * 1024.0 );
        char text[160];
        std::snprintf( text, sizeof( text ), "UI: warmed text, %d textures (%.1f MB) for %d font styles in %.1f ms", generated, megabytes, result.Styles, milliseconds );
        INFO( "UI", text );
    }
    return result.Styles;
}


void RmlUiCore::SetLanguage( const std::string& InCode )
{
    m_language = InCode;
    Localization::Get().SetLanguage( InCode );
    // Translation happens at document load: rebuild what's on screen.
    m_modelsMaterialized = true;
    INFO( "UI", "UI: language '" + InCode + "' (" + std::to_string( Localization::LoadTable( InCode ).size() ) + " strings)" );
}


void RmlUiCore::InjectUiKey( int InKeyIdentifier, int InModifiers )
{
    Rml::Context* context = GetInputContext();
    if( context == nullptr )
    {
        return;
    }
    const bool navigates = InKeyIdentifier == Rml::Input::KI_UP || InKeyIdentifier == Rml::Input::KI_DOWN
        || InKeyIdentifier == Rml::Input::KI_LEFT || InKeyIdentifier == Rml::Input::KI_RIGHT
        || InKeyIdentifier == Rml::Input::KI_RETURN;
    if( navigates && InModifiers == 0 )
    {
        // A focus scope takes the press whole: moving, landing and the text-field rule are its
        // own (RmlNavigation).
        const RmlNavKey navKey = InKeyIdentifier == Rml::Input::KI_UP ? RmlNavKey::Up
            : InKeyIdentifier == Rml::Input::KI_DOWN ? RmlNavKey::Down
            : InKeyIdentifier == Rml::Input::KI_LEFT ? RmlNavKey::Left
            : InKeyIdentifier == Rml::Input::KI_RIGHT ? RmlNavKey::Right
            : RmlNavKey::Accept;
        if( m_navigation->HandleKey( *context, navKey ) )
        {
            context->ProcessKeyUp( static_cast<Rml::Input::KeyIdentifier>( InKeyIdentifier ), InModifiers );
            return;
        }
        // Arrow keys do nothing with no focus to move from: land it first.
        Rml::Element* focus = context->GetFocusElement();
        // Nothing focused covers the leftovers too: when the focused element is hidden or
        // removed (a panel swapped by data-if), the focus falls back to a container.
        const bool focusUsable = focus != nullptr && focus != focus->GetOwnerDocument() && focus->IsVisible( true )
            && focus->GetComputedValues().tab_index() == Rml::Style::TabIndex::Auto;
        if( !focusUsable && FocusFirstElement( *context ) )
        {
            return;
        }
    }
    // A one-line text field takes Up and Down for its caret, where they do nothing, and so would
    // hold the focus for good. Navigation skips the field: the key goes to its parent, and the
    // document moves the focus from the field by its nav property as it would for any element.
    if( InModifiers == 0 && ( InKeyIdentifier == Rml::Input::KI_UP || InKeyIdentifier == Rml::Input::KI_DOWN ) )
    {
        Rml::Element* focus = context->GetFocusElement();
        if( focus != nullptr && focus->GetTagName() == "input" && focus->GetParentNode() != nullptr )
        {
            const Rml::String type = focus->GetAttribute<Rml::String>( "type", "text" );
            if( type == "text" || type == "password" )
            {
                Rml::Dictionary parameters;
                parameters["key_identifier"] = InKeyIdentifier;
                focus->GetParentNode()->DispatchEvent( Rml::EventId::Keydown, parameters );
                return;
            }
        }
    }
    context->ProcessKeyDown( static_cast<Rml::Input::KeyIdentifier>( InKeyIdentifier ), InModifiers );
    context->ProcessKeyUp( static_cast<Rml::Input::KeyIdentifier>( InKeyIdentifier ), InModifiers );
}


bool RmlUiCore::FocusFirstElement( Rml::Context& InContext )
{
    // A document with a focus scope lands in its active scope (RmlNavigation::Land). InjectUiKey
    // gives scoped documents to RmlNavigation first, so this is for any other caller.
    if( RmlNavigation::FindActiveScope( InContext ) != nullptr )
    {
        return m_navigation->Land( InContext );
    }
    // The topmost shown document that has something to focus; within it an autofocus element
    // wins, else the first in document order.
    for( int i = InContext.GetNumDocuments() - 1; i >= 0; --i )
    {
        Rml::ElementDocument* document = InContext.GetDocument( i );
        if( document == nullptr || !document->IsVisible() )
        {
            continue;
        }
        Rml::Element* first = nullptr;
        std::vector<Rml::Element*> pending = { document };
        while( !pending.empty() )
        {
            Rml::Element* element = pending.back();
            pending.pop_back();
            if( element != document )
            {
                if( !element->IsVisible() )
                {
                    continue;
                }
                const bool focusable = element->GetComputedValues().tab_index() == Rml::Style::TabIndex::Auto
                    && element->GetComputedValues().focus() == Rml::Style::Focus::Auto
                    && !element->IsPseudoClassSet( "disabled" );
                if( focusable )
                {
                    if( element->HasAttribute( "autofocus" ) )
                    {
                        first = element;
                        break;
                    }
                    if( first == nullptr )
                    {
                        first = element;
                    }
                }
            }
            // Pushed in reverse, so the walk is in document order.
            for( int child = element->GetNumChildren() - 1; child >= 0; --child )
            {
                pending.push_back( element->GetChild( child ) );
            }
        }
        if( first != nullptr && first->Focus( true ) )
        {
            return true;
        }
    }
    return false;
}


void RmlUiCore::InjectUiNav( UiNavAction InAction )
{
    // Not while a "press a key" rebind owns the input, nor while the UI is hidden.
    if( RmlSettings::HoldsInput() || m_uiHidden )
    {
        return;
    }
    switch( InAction )
    {
    case UiNavAction::Up: InjectUiKey( Rml::Input::KI_UP ); break;
    case UiNavAction::Down: InjectUiKey( Rml::Input::KI_DOWN ); break;
    case UiNavAction::Left: InjectUiKey( Rml::Input::KI_LEFT ); break;
    case UiNavAction::Right: InjectUiKey( Rml::Input::KI_RIGHT ); break;
    case UiNavAction::Accept: InjectUiKey( Rml::Input::KI_RETURN ); break;
    case UiNavAction::Back:
    {
        // A grabbed value (nav-adjust) lets go instead: the page must not close under it.
        Rml::Context* context = GetInputContext();
        if( context != nullptr && m_navigation->HandleKey( *context, RmlNavKey::Back ) )
        {
            m_backConsumed = true;
        }
        else
        {
            m_backPressed = true;
        }
        break;
    }
    }
}


bool RmlUiCore::WasUiBackConsumed()
{
    if( m_backConsumed )
    {
        return true;
    }
    // An Escape this frame that the UI has not read yet will let go of a grabbed value too.
    Rml::Context* context = GetInputContext();
    return !m_uiHidden && !RmlSettings::HoldsInput() && context != nullptr && m_navigation->GetAdjusting( *context ) != nullptr
        && GetEngine().GetInput().WasKeyPressed( KeyCode::Escape );
}
#endif


void RmlUiCore::OnEntityAdded( Entity& NewEntity )
{
    // Documents load lazily in Update: the context needs a sized output first.
}


void RmlUiCore::OnEntityRemoved( Entity& InEntity )
{
#if USING( ME_RMLUI )
    CloseDocument( InEntity.GetComponent<UIDocument>() );
    for( auto it = m_surfaces.begin(); it != m_surfaces.end(); ++it )
    {
        if( ( *it )->Owner == InEntity.GetId() )
        {
            ReleaseSurface( **it );
            m_surfaces.erase( it );
            break;
        }
    }
#endif
}


void RmlUiCore::Update( const UpdateContext& inUpdateContext )
{
#if USING( ME_RMLUI )
    // A Back lasts until here: one injected this frame was there for the game's cores, and the
    // gamepad's (read below) is there for them next frame.
    m_backPressed = false;
    m_backConsumed = false;
    // Queued navigation (QueueUiNav) happens now, so a Back among it lasts a whole round of the
    // cores' updates like any other.
    if( !m_queuedNav.empty() )
    {
        const std::vector<UiNavAction> queued = std::move( m_queuedNav );
        m_queuedNav.clear();
        for( const UiNavAction action : queued )
        {
            InjectUiNav( action );
        }
    }

    // The UI draws over its world's main camera (ME-297).
    Camera* mainCamera = Camera::GetMain( GameWorld );
    if( m_renderer == nullptr || mainCamera == nullptr )
    {
        return;
    }
    const Vector2 outputSize = mainCamera->OutputSize;
    if( outputSize.x < 1.f || outputSize.y < 1.f )
    {
        return;
    }

    s_systemInterface.AdvanceTime( inUpdateContext.GetUnscaledDeltaTime() );
    EnsureContext( outputSize );
    {
        // Surfaces whose pages were just shown get their contexts before the models bind, so
        // their documents load with the models in place; hidden ones are freed.
        OPTICK_EVENT( "RmlUi::Surfaces", Optick::Category::UI );
        UpdateSurfaces();
    }
    {
        OPTICK_EVENT( "RmlUi::HotReload", Optick::Category::UI );
        ME_STAT_SCOPE( "UI Hot Reload" );
        HotReload();
    }
    {
        // The C# data models' changed values into RmlUi (UI.Model(...).Set).
        OPTICK_EVENT( "RmlUi::SyncModels", Optick::Category::UI );
        ME_STAT_SCOPE( "UI Sync Models" );
        SyncModels();
    }

    OPTICK_EVENT( "RmlUi::Documents", Optick::Category::UI );
    ME_STAT_SCOPE( "UI Documents" );
    LoadOverlays();
    bool anyVisible = std::any_of( m_overlays.begin(), m_overlays.end(), []( const Overlay& InOverlay ) { return InOverlay.Document != nullptr; } );
    for( Entity& entity : GetEntities() )
    {
        UIDocument& document = entity.GetComponent<UIDocument>();
        // A document loaded where it no longer belongs (a UISurface added or removed in the
        // editor, a hidden surface's) closes first.
        Rml::Context* context = ContextFor( entity );
        if( document.m_document != nullptr && document.m_context != context )
        {
            CloseDocument( document );
        }
        LoadDocument( document, context );
        if( document.m_document != nullptr )
        {
            Rml::ElementDocument* loaded = static_cast<Rml::ElementDocument*>( document.m_document );
            if( document.Visible != loaded->IsVisible() )
            {
                OPTICK_EVENT( "RmlUi::ShowDocument", Optick::Category::UI );
                document.Visible ? loaded->Show() : loaded->Hide();
            }
            anyVisible |= document.Visible && context == m_context;
        }
    }

    // Settings-bound elements (RmlSettings) follow the player settings and rebinds.
    if( RmlSettings::ConsumeChanged() )
    {
        OPTICK_EVENT( "RmlUi::RefreshSettings", Optick::Category::UI );
        for( Entity& entity : GetEntities() )
        {
            UIDocument& document = entity.GetComponent<UIDocument>();
            if( document.m_document != nullptr )
            {
                RmlSettings::Refresh( *static_cast<Rml::ElementDocument*>( document.m_document ) );
            }
        }
        for( Overlay& overlay : m_overlays )
        {
            if( overlay.Document != nullptr )
            {
                RmlSettings::Refresh( *overlay.Document );
            }
        }
    }

    // Alt+Z hides the UI for screenshots, in every build; Alt+Z again or Escape shows it. Not
    // while a "press a key" rebind owns the input.
    if( !RmlSettings::HoldsInput() )
    {
        Input& gameInput = GetEngine().GetInput();
        const bool altDown = gameInput.IsKeyDown( KeyCode::LeftAlt ) || gameInput.IsKeyDown( KeyCode::RightAlt );
        if( altDown && gameInput.WasKeyPressed( KeyCode::Z ) )
        {
            SetUIHidden( !m_uiHidden );
        }
        else if( m_uiHidden && gameInput.WasKeyPressed( KeyCode::Escape ) )
        {
            SetUIHidden( false );
        }
    }

    if( anyVisible || !m_surfaces.empty() )
    {
        OPTICK_EVENT( "RmlUi::Input", Optick::Category::UI );
        ME_STAT_SCOPE( "UI Input" );
        if( !m_uiHidden )
        {
            ProcessInput( *mainCamera );
        }
        ApplyRequestedCursor();
    }

    {
        // RmlUi's own update: data bindings, styles, layout, animations, events.
        OPTICK_EVENT( "Rml::Context::Update", Optick::Category::UI );
        ME_STAT_SCOPE( "UI Context Update" );
        for( Rml::Context* context : GetContexts() )
        {
            context->Update();
        }
    }
    if( !m_uiHidden && !RmlSettings::HoldsInput() )
    {
        // Focus scopes: a focus a data-if swap hid is landed again now, for a navigating user,
        // so their next press moves instead of landing.
        OPTICK_EVENT( "RmlUi::SettleFocus", Optick::Category::UI );
        for( Rml::Context* context : GetContexts() )
        {
            m_navigation->Settle( *context );
        }
    }
    if( m_warmTextPending )
    {
        // A document loaded since the last update: its styles are resolved now. The frame is
        // already a loading frame, so this is where the fonts' textures get made.
        m_warmTextPending = false;
        if( m_warmTextOnLoad )
        {
            WarmText();
        }
    }

    Moonlight::CameraData* cameraData = GetEngine().GetRenderer().GetCameraCache().Get( mainCamera->GetCameraId() );
    if( anyVisible && !m_uiHidden )
    {
        const uint16_t width = static_cast<uint16_t>( outputSize.x );
        const uint16_t height = static_cast<uint16_t>( outputSize.y );
        OPTICK_EVENT( "Rml::Context::Render", Optick::Category::UI );
        ME_STAT_SCOPE( "UI Context Render" );
        EnsureRenderTarget( width, height );
        s_renderInterface.BeginFrame( Moonlight::RenderView::RmlUi, width, height, m_frameBuffer );
        m_context->Render();
        if( cameraData != nullptr )
        {
            cameraData->RmlTexture = m_colorTexture;
        }
    }
    else if( cameraData != nullptr )
    {
        cameraData->RmlTexture = BGFX_INVALID_HANDLE;
    }
    if( !m_surfaces.empty() )
    {
        // In-world pages: drawn into their own targets, shown by their meshes' materials (Alt+Z
        // leaves them up: they are part of the scene).
        OPTICK_EVENT( "RmlUi::RenderSurfaces", Optick::Category::UI );
        ME_STAT_SCOPE( "UI Surface Render" );
        RenderSurfaces();
    }
#endif
}


#if USING( ME_RMLUI )
// --- In-world surfaces (UISurface) ---------------------------------------------------------------

RmlUiCore::Surface* RmlUiCore::FindSurface( const EntityID& InOwner ) const
{
    for( const std::unique_ptr<Surface>& surface : m_surfaces )
    {
        if( surface->Owner == InOwner )
        {
            return surface.get();
        }
    }
    return nullptr;
}


Rml::Context* RmlUiCore::ContextFor( Entity& InEntity ) const
{
    if( !InEntity.HasComponent<UISurface>() )
    {
        return m_context;
    }
    const Surface* surface = FindSurface( InEntity.GetId() );
    return surface != nullptr ? surface->Context : nullptr;
}


std::vector<Rml::Context*> RmlUiCore::GetContexts() const
{
    std::vector<Rml::Context*> contexts;
    if( m_context != nullptr )
    {
        contexts.push_back( m_context );
    }
    for( const std::unique_ptr<Surface>& surface : m_surfaces )
    {
        if( surface->Context != nullptr )
        {
            contexts.push_back( surface->Context );
        }
    }
    return contexts;
}


void RmlUiCore::UpdateSurfaces()
{
    for( std::unique_ptr<Surface>& surface : m_surfaces )
    {
        surface->Seen = false;
    }
    for( Entity& entity : GetEntities() )
    {
        if( !entity.HasComponent<UISurface>() )
        {
            continue;
        }
        UIDocument& document = entity.GetComponent<UIDocument>();
        UISurface& component = entity.GetComponent<UISurface>();
        // Only a shown page has a context: hiding it frees the context, its target and the
        // document, and gives the mesh its own textures back.
        if( !document.Visible || !document.DocumentPath.Exists )
        {
            continue;
        }
        Surface* surface = FindSurface( entity.GetId() );
        if( surface == nullptr )
        {
            if( static_cast<int>( m_surfaces.size() ) >= Moonlight::RenderView::RmlSurfaceCount )
            {
                if( !m_surfaceLimitWarned )
                {
                    m_surfaceLimitWarned = true;
                    YIKES( "[UI] More than " + std::to_string( Moonlight::RenderView::RmlSurfaceCount ) + " UI surfaces shown at once; '" + entity.GetName() + "' waits for one to hide" );
                }
                continue;
            }
            auto created = std::make_unique<Surface>();
            created->Owner = entity.GetId();
            created->ContextName = "surface" + std::to_string( s_contextCounter++ );
            created->Size = Vector2( std::clamp( std::round( component.Resolution.x ), 16.f, 4096.f ), std::clamp( std::round( component.Resolution.y ), 16.f, 4096.f ) );
            created->Context = Rml::CreateContext( created->ContextName, Rml::Vector2i( static_cast<int>( created->Size.x ), static_cast<int>( created->Size.y ) ) );
            if( created->Context == nullptr )
            {
                YIKES( "[UI] Failed to make a UI surface context for '" + entity.GetName() + "'" );
                continue;
            }
            created->DpRatio = component.DpRatio;
            created->Context->SetDensityIndependentPixelRatio( m_textScale * created->DpRatio );
            created->ShownOrder = ++m_surfaceShowCounter;
            surface = created.get();
            m_surfaces.push_back( std::move( created ) );
            INFO( "UI", "UI: surface up on '" + entity.GetName() + "' (" + document.DocumentPath.GetLocalPathString() + ")" );
        }
        surface->Seen = true;
        surface->Interactive = component.Interactive;
        // The inspector's edits apply live.
        const Vector2 size( std::clamp( std::round( component.Resolution.x ), 16.f, 4096.f ), std::clamp( std::round( component.Resolution.y ), 16.f, 4096.f ) );
        if( size != surface->Size )
        {
            surface->Size = size;
            surface->Context->SetDimensions( Rml::Vector2i( static_cast<int>( size.x ), static_cast<int>( size.y ) ) );
        }
        if( component.DpRatio != surface->DpRatio )
        {
            surface->DpRatio = component.DpRatio;
            surface->Context->SetDensityIndependentPixelRatio( m_textScale * surface->DpRatio );
        }
    }
    // Hidden pages, removed surfaces and entities gone from this world.
    for( auto it = m_surfaces.begin(); it != m_surfaces.end(); )
    {
        if( ( *it )->Seen )
        {
            ++it;
            continue;
        }
        Entity* entity = GameWorld != nullptr ? GameWorld->GetEntity( ( *it )->Owner ).Get() : nullptr;
        if( entity != nullptr && entity->HasComponent<UIDocument>() )
        {
            CloseDocument( entity->GetComponent<UIDocument>() );
        }
        INFO( "UI", "UI: surface down" + ( entity != nullptr ? " on '" + entity->GetName() + "'" : std::string() ) );
        ReleaseSurface( **it );
        it = m_surfaces.erase( it );
    }
    for( Entity& entity : GetEntities() )
    {
        if( entity.HasComponent<UISurface>() )
        {
            entity.GetComponent<UISurface>().m_showing = FindSurface( entity.GetId() ) != nullptr;
        }
    }
}


void RmlUiCore::ReleaseSurface( Surface& InSurface )
{
    RestoreSurfaceMaterial( InSurface );
    for( int index = 0; index < 3; ++index )
    {
        if( m_mouseDownContext[index] == InSurface.Context )
        {
            m_mouseDownContext[index] = nullptr;
            m_mouseWasDown[index] = false;
        }
    }
    if( m_mouseContext == InSurface.Context )
    {
        m_mouseContext = nullptr;
        m_mouseOnSurface = false;
    }
    if( InSurface.Texture )
    {
        InSurface.Texture->SetExternalHandle( BGFX_INVALID_HANDLE, 0, 0 );
        InSurface.Texture = nullptr;
    }
    if( bgfx::isValid( InSurface.FrameBuffer ) )
    {
        bgfx::destroy( InSurface.FrameBuffer );
        InSurface.FrameBuffer = BGFX_INVALID_HANDLE;
        InSurface.ColorTexture = BGFX_INVALID_HANDLE;
    }
    if( InSurface.Context != nullptr )
    {
        m_models->Forget( InSurface.Context );
        m_navigation->Forget( InSurface.Context );
        Rml::RemoveContext( InSurface.ContextName );
        InSurface.Context = nullptr;
    }
}


void RmlUiCore::EnsureSurfaceTarget( Surface& InSurface )
{
    const uint16_t width = static_cast<uint16_t>( InSurface.Size.x );
    const uint16_t height = static_cast<uint16_t>( InSurface.Size.y );
    if( bgfx::isValid( InSurface.FrameBuffer ) && InSurface.TargetWidth == width && InSurface.TargetHeight == height && InSurface.TargetRequest == m_antialiasing )
    {
        return;
    }
    if( bgfx::isValid( InSurface.FrameBuffer ) )
    {
        bgfx::destroy( InSurface.FrameBuffer );
    }
    // As the screen's target (EnsureRenderTarget), with the player's UI multisampling.
    const bgfx::TextureFormat::Enum stencilFormat = GetStencilFormat();
    const uint64_t targetFlag = GetTargetFlag( GetSupportedSamples( m_antialiasing, stencilFormat ) );
    bgfx::TextureHandle attachments[2];
    attachments[0] = bgfx::createTexture2D( width, height, false, 1, bgfx::TextureFormat::RGBA8, targetFlag | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP );
    attachments[1] = bgfx::createTexture2D( width, height, false, 1, stencilFormat, targetFlag | BGFX_TEXTURE_RT_WRITE_ONLY );
    InSurface.FrameBuffer = bgfx::createFrameBuffer( 2, attachments, true );
    InSurface.ColorTexture = attachments[0];
    InSurface.TargetWidth = width;
    InSurface.TargetHeight = height;
    InSurface.TargetRequest = m_antialiasing;
    if( InSurface.Texture )
    {
        InSurface.Texture->SetExternalHandle( InSurface.ColorTexture, width, height );
    }
    else
    {
        InSurface.Texture = Moonlight::Texture::CreateExternal( InSurface.ContextName, InSurface.ColorTexture, width, height );
    }
}


void RmlUiCore::RenderSurfaces()
{
    // A target sampled by a mesh is read with the image's convention: where the backend's
    // targets start at the bottom, the page draws flipped so it shows the right way up.
    const bool flip = bgfx::getCaps()->originBottomLeft;
    bgfx::ViewId view = Moonlight::RenderView::RmlSurfaceFirst;
    for( std::unique_ptr<Surface>& surface : m_surfaces )
    {
        Entity* entity = GameWorld != nullptr ? GameWorld->GetEntity( surface->Owner ).Get() : nullptr;
        if( entity == nullptr || !entity->HasComponent<UISurface>() || surface->Context == nullptr )
        {
            continue;
        }
        UISurface& component = entity->GetComponent<UISurface>();
        EnsureSurfaceTarget( *surface );
        const auto channel = []( float InValue ) { return static_cast<uint32_t>( std::clamp( InValue, 0.f, 1.f ) * 255.f + 0.5f ); };
        const uint32_t clear = ( channel( component.ClearColor.x ) << 24 ) | ( channel( component.ClearColor.y ) << 16 ) | ( channel( component.ClearColor.z ) << 8 ) | 0xffu;
        s_renderInterface.BeginFrame( view++, surface->TargetWidth, surface->TargetHeight, surface->FrameBuffer, clear, flip );
        surface->Context->Render();
        ApplySurfaceMaterial( *surface, *entity, component );
    }
}


void RmlUiCore::ApplySurfaceMaterial( Surface& InSurface, Entity& InEntity, UISurface& InComponent )
{
    std::shared_ptr<Moonlight::Material> material;
    if( InEntity.HasComponent<Mesh>() )
    {
        material = InEntity.GetComponent<Mesh>().MeshMaterial;
    }
    // Another material, or other slots: put the old ones back first.
    if( material != InSurface.Material || InComponent.ShowOnDiffuse != InSurface.OnDiffuse || InComponent.ShowOnEmissive != InSurface.OnEmissive )
    {
        RestoreSurfaceMaterial( InSurface );
    }
    if( !material || !InSurface.Texture )
    {
        return;
    }
    InSurface.Material = material;
    InSurface.OnDiffuse = InComponent.ShowOnDiffuse;
    InSurface.OnEmissive = InComponent.ShowOnEmissive;
    // CoverTexture keeps what the material saves; covering again is a no-op.
    if( InSurface.OnDiffuse )
    {
        material->CoverTexture( Moonlight::TextureType::Diffuse, InSurface.Texture );
    }
    if( InSurface.OnEmissive )
    {
        material->CoverTexture( Moonlight::TextureType::Emissive, InSurface.Texture );
    }
}


void RmlUiCore::RestoreSurfaceMaterial( Surface& InSurface )
{
    if( InSurface.Material )
    {
        InSurface.Material->UncoverTexture( Moonlight::TextureType::Diffuse );
        InSurface.Material->UncoverTexture( Moonlight::TextureType::Emissive );
    }
    InSurface.Material = nullptr;
    InSurface.OnDiffuse = false;
    InSurface.OnEmissive = false;
}
#endif

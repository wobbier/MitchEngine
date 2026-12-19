#pragma once
#include "ECS/Core.h"
#include "Dementia.h"
#include "Events/EventReceiver.h"
#include "ECS/EntityID.h"
#include "Math/Vector2.h"

#include <bgfx/bgfx.h>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

class BGFXRenderer;
class Camera;
class Entity;
class RmlNavigation;
class RmlScriptModels;
class UIDocument;
class UISurface;

namespace Moonlight
{
    class Material;
    class Texture;
}

namespace Rml
{
    class Context;
    class ElementDocument;
}

// Shows UIDocument components through RmlUi, the engine's game UI. Documents render into an
// offscreen premultiplied target (RenderView::RmlUi, in the UI band before the cameras) that the
// renderer composites over the main camera (RenderView::UIComposite), so the editor's game
// view shows them too. Mouse, keyboard and synthesized text input feed the context, .rml and
// .rcss edits hot reload, and the RmlUi debugger toggles on F7 outside retail builds.
// A UIDocument on an entity with a UISurface shows on that entity's mesh instead: its own context
// and target (RenderView::RmlSurfaceFirst on), made while the document is shown.
// One step of menu navigation, whatever device it came from. The gamepad's dpad, South and East
// arrive as these; a game feeds its own devices through RmlUiCore::InjectUiNav.
enum class UiNavAction
{
    Up,
    Down,
    Left,
    Right,
    Accept,
    Back,
};

class RmlUiCore final
    : public Core<RmlUiCore>
    , public EventReceiver
{
public:
    explicit RmlUiCore( BGFXRenderer* InRenderer );
    ~RmlUiCore();

    virtual void Init() final;
    virtual void Update( const UpdateContext& inUpdateContext ) final;

    // Tears down the context and (for the last user) the Rml library and its GPU resources.
    // Engine::Shutdown calls it while the renderer is still alive; cores are never deleted.
    void ReleaseRml();

    virtual void OnEntityAdded( Entity& NewEntity ) final;
    virtual void OnEntityRemoved( Entity& InEntity ) final;

#if USING( ME_RMLUI )
    // Documents by their entity's name (the show-document / toggle-document actions, C#
    // UI.Show): false when no UIDocument entity has that name. Visibility applies next update.
    bool SetDocumentVisible( const std::string& InEntityName, bool InVisible );
    bool ToggleDocument( const std::string& InEntityName );
    bool IsDocumentVisible( const std::string& InEntityName );
    // The hide-document action: hides the UIDocument showing InDocument (an Rml::ElementDocument).
    void HideDocument( const void* InDocument );

    // The scene's loaded documents (UI-6, the editor's UI designer): entity name, .rml path.
    struct LoadedDocument
    {
        std::string EntityName;
        std::string Path;
        Rml::ElementDocument* Document = nullptr;
    };
    std::vector<LoadedDocument> GetLoadedDocuments();
    // The designer's live preview: documents and stylesheets read InText for InPath (an .rml or
    // .rcss) instead of the file, reloaded like a hot reload. Clearing reloads from the file.
    void SetSourceOverride( const std::string& InPath, const std::string& InText );
    void ClearSourceOverride( const std::string& InPath );

    // Engine-owned documents with no entity (loading screens, splashes): they stay up while the
    // scene changes under them. Shown from the next update; InSortOrder stacks them like a
    // UIDocument's SortOrder (above the scene's documents by default).
    void ShowOverlay( const std::string& InPath, int InSortOrder = 1000 );
    void HideOverlay( const std::string& InPath );
    bool IsOverlayShown( const std::string& InPath ) const;

    // The screen's context (in-world surfaces have their own).
    Rml::Context* GetContext() const { return m_context; }
    // True while the pointer is over (or dragging in) a document, or on an interactive surface's
    // page: game input should yield.
    bool WantsMouse() const;
    // The context the keys and navigation go to: the latest shown interactive surface's while one
    // is up, otherwise the screen's.
    Rml::Context* GetInputContext() const;
    // The in-world surfaces showing a page this frame.
    int GetShownSurfaceCount() const;

    // Script-owned view models (UI-3): values live here (not in C#), so they survive hot
    // reloads; the Rml data model binds lazily in Update and documents referencing a model
    // reload once when it first materializes. All calls are safe before the context exists.
    void ModelEnsure( const std::string& InModel );
    void ModelSetNumber( const std::string& InModel, const std::string& InKey, double InValue );
    void ModelSetString( const std::string& InModel, const std::string& InKey, const std::string& InValue );
    void ModelRegisterEvent( const std::string& InModel, const std::string& InKey );
    // ME-312: list keys for data-for, items of number / string fields (setting past the end grows it).
    void ModelSetListCount( const std::string& InModel, const std::string& InKey, int InCount );
    int ModelGetListCount( const std::string& InModel, const std::string& InKey ) const;
    void ModelSetItemNumber( const std::string& InModel, const std::string& InKey, int InIndex, const std::string& InField, double InValue );
    void ModelSetItemString( const std::string& InModel, const std::string& InKey, int InIndex, const std::string& InField, const std::string& InValue );
    double ModelGetNumber( const std::string& InModel, const std::string& InKey ) const;
    std::string ModelGetString( const std::string& InModel, const std::string& InKey ) const;
    // The model's values as text, by key (the UI designer's Bindings panel).
    std::vector<std::pair<std::string, std::string>> ModelListValues( const std::string& InModel ) const;
    // Pops the oldest queued data-event name ("" when none are waiting).
    std::string ModelPollEvent( const std::string& InModel );
    // ME-312: the arguments of the event ModelPollEvent last returned (data-event-click="pick(2)"),
    // as a JSON array.
    std::string ModelLastEventArgs( const std::string& InModel ) const;

    // UI-4: dp-unit text scale (the context's density-independent pixel ratio), the string
    // table language ("" = none; loads Assets/UI/Strings/<code>.json and reloads documents),
    // and key injection for gamepad navigation and the input-press automation command.
    void SetTextScale( float InScale );
    float GetTextScale() const { return m_textScale; }
    // PLAY-7: every document's body gets the high-contrast class (the stock styles honour it).
    void SetHighContrast( bool InHighContrast );
    bool GetHighContrast() const { return m_highContrast; }
    // Multisampling of the UI's render target, in samples: 0 or 1 (off), 2, 4, 8 or 16; anything
    // else rounds down. It smooths the edges of rotated and transformed boxes, borders and clip
    // masks, which are otherwise hard polygon edges (text is filtered either way). The backend
    // may give fewer samples than asked: GetActiveAntialiasing is what the target got.
    void SetAntialiasing( int InSamples );
    int GetAntialiasing() const { return m_antialiasing; }
    int GetActiveAntialiasing() const { return m_targetSamples; }
    void SetLanguage( const std::string& InCode );
    const std::string& GetLanguage() const { return m_language; }
    // An arrow key or Return with nothing focused (or the focus on something no longer shown)
    // focuses the first focusable element on screen instead: the first press lands the focus, the
    // next one moves it. In a document with a focus scope (nav-scope, UI/Rml/RmlNavigation.h)
    // unmodified arrows and Return follow the scope instead, as the keyboard's do.
    void InjectUiKey( int InKeyIdentifier, int InModifiers = 0 );
    // Menu navigation from any device. The directions move focus by the documents' nav
    // properties and Accept clicks the focused element, as the arrow keys and Return do. Back is
    // not a key: it raises WasUiBackPressed, which the game's pages read beside their own Escape.
    void InjectUiNav( UiNavAction InAction );
    // The same, applied when the UI next updates instead of now. For a caller that runs outside
    // the cores' update (editor automation): a Back injected there would be cleared by the UI's
    // update before any core had read WasUiBackPressed.
    void QueueUiNav( UiNavAction InAction ) { m_queuedNav.push_back( InAction ); }
    // A Back arrived since the UI last updated: injected earlier this frame, or the gamepad's
    // East last frame. One frame long.
    bool WasUiBackPressed() const { return m_backPressed; }
    // The UI used a Back itself this frame: it let go of a value grabbed in adjust mode
    // (nav-adjust, UI/Rml/RmlNavigation.h), from InjectUiNav( Back ), the gamepad's East or the
    // Escape key. WasUiBackPressed stays false for it, but a game that reads Escape itself
    // checks this before closing a page. One frame long, like WasUiBackPressed; an Escape
    // pressed this frame counts even before the UI has read it.
    bool WasUiBackConsumed();
    // Whether the gamepad's dpad, South and East navigate the UI (on by default). A game turns it
    // off while the pad is playing: a guitar's frets and strum bar are those same buttons. Held
    // buttons are still tracked, so turning it back on doesn't fire for one already down.
    // InjectUiNav is not affected.
    void SetGamepadNavEnabled( bool InEnabled ) { m_gamepadNavEnabled = InEnabled; }
    bool IsGamepadNavEnabled() const { return m_gamepadNavEnabled; }

    // Builds the glyph textures the loaded documents' text will need, shown or hidden, so text
    // that first shows later (a score popup, a subtitle) doesn't cost a frame when it does: RmlUi
    // makes them on first draw, a few milliseconds for each font size with a font-effect
    // (RmlTextWarmup.h). The core does this by itself after any document loads
    // (SetWarmTextOnLoad). Call it to add characters beyond ASCII that will be shown later and
    // aren't in a document yet: a song's lyrics, player names. Returns the font size and effect
    // combinations warmed.
    int WarmText( const std::string& InCharacters = {} );
    void SetWarmTextOnLoad( bool InEnabled ) { m_warmTextOnLoad = InEnabled; }
    bool GetWarmTextOnLoad() const { return m_warmTextOnLoad; }

    // Alt+Z, in every build: hides the whole UI (documents and overlays) for screenshots. Hidden
    // documents keep updating but draw nothing and take no input; Alt+Z again or Escape brings
    // them back. Stays set across scene changes.
    void SetUIHidden( bool InHidden );
    bool IsUIHidden() const { return m_uiHidden; }
#endif

private:
#if USING( ME_RMLUI )
    void EnsureContext( const Vector2& InSize );
    void EnsureRenderTarget( uint16_t InWidth, uint16_t InHeight );
    void LoadDocument( UIDocument& InDocument, Rml::Context* InContext );
    void CloseDocument( UIDocument& InDocument );
    void ProcessInput( Camera& InCamera );
    void ApplyRequestedCursor();
    void HotReload();
    void SyncModels();

    // The script view models (UI.Model): values, lists and queued events (UI/Rml/RmlScriptModels.h).
    std::unique_ptr<RmlScriptModels> m_models;
    // Focus scopes (nav-scope) and their remembered rows, per context (UI/Rml/RmlNavigation.h).
    std::unique_ptr<RmlNavigation> m_navigation;
    Vector2 m_lastPointerPosition;   // a pointer that moves is a mouse user
    struct Overlay
    {
        std::string Path;
        int SortOrder = 1000;
        Rml::ElementDocument* Document = nullptr;
        bool Failed = false;   // logged once, not retried every frame
    };
    std::vector<Overlay> m_overlays;
    void LoadOverlays();
    void CloseOverlays();
    bool m_modelsMaterialized = false;   // a model/variable appeared: reload loaded documents once
    float m_textScale = 1.f;
    bool m_highContrast = false;
    bool m_uiHidden = false;   // Alt+Z
    bool m_warmTextOnLoad = true;
    bool m_warmTextPending = false;   // a document loaded: warm after the context's next update
    std::string m_warmCharacters;     // every WarmText's characters, for documents that load later
    std::string m_language;
    bool m_gamepadNavDown[6] = {};   // dpad, south and east, for press transitions
    bool m_gamepadNavEnabled = true; // SetGamepadNavEnabled
    bool m_backPressed = false;      // WasUiBackPressed; cleared when the UI updates
    bool m_backConsumed = false;     // WasUiBackConsumed; cleared when the UI updates
    std::vector<UiNavAction> m_queuedNav; // QueueUiNav: applied at the start of the next update
    bool FocusFirstElement( Rml::Context& InContext );

    // In-world surfaces (UISurface): one per entity whose document is shown.
    struct Surface
    {
        EntityID Owner;
        Rml::Context* Context = nullptr;
        std::string ContextName;
        Vector2 Size;
        float DpRatio = 1.f;
        bgfx::FrameBufferHandle FrameBuffer = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle ColorTexture = BGFX_INVALID_HANDLE;
        uint16_t TargetWidth = 0;
        uint16_t TargetHeight = 0;
        int TargetRequest = -1;
        std::shared_ptr<Moonlight::Texture> Texture;
        // The material showing the page, and in which slots.
        std::shared_ptr<Moonlight::Material> Material;
        bool OnDiffuse = false;
        bool OnEmissive = false;
        uint64_t ShownOrder = 0;   // later shown surfaces take the keys
        bool Interactive = false;
        bool Seen = false;         // found again this update
    };
    std::vector<std::unique_ptr<Surface>> m_surfaces;
    uint64_t m_surfaceShowCounter = 0;
    bool m_surfaceLimitWarned = false;
    Surface* FindSurface( const EntityID& InOwner ) const;
    // Makes contexts for the surfaces whose documents are now shown and frees the rest.
    void UpdateSurfaces();
    void ReleaseSurface( Surface& InSurface );
    void EnsureSurfaceTarget( Surface& InSurface );
    void RenderSurfaces();
    void ApplySurfaceMaterial( Surface& InSurface, Entity& InEntity, UISurface& InComponent );
    void RestoreSurfaceMaterial( Surface& InSurface );
    // The context InEntity's document belongs in: its surface's (null until that exists) or the
    // screen's.
    Rml::Context* ContextFor( Entity& InEntity ) const;
    // Every live context: the screen's first.
    std::vector<Rml::Context*> GetContexts() const;
    // Mouse routing: the context that has the pointer this update and the ones each held
    // button went down in, so a release (and a drag) ends where it started.
    Rml::Context* m_mouseContext = nullptr;
    Rml::Context* m_mouseDownContext[3] = {};
    bool m_mouseOnSurface = false;

    BGFXRenderer* m_renderer = nullptr;
    Rml::Context* m_context = nullptr;
    bool m_rmlInitialized = false;
    Vector2 m_contextSize;
    std::string m_contextName;

    bgfx::FrameBufferHandle m_frameBuffer = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle m_colorTexture = BGFX_INVALID_HANDLE;
    uint16_t m_targetWidth = 0;
    uint16_t m_targetHeight = 0;
    int m_antialiasing = 4;     // requested samples
    int m_targetRequest = -1;   // the request the target was built for
    int m_targetSamples = 0;    // what the backend supported

    // Changed asset paths collected from AssetsChangedEvent, consumed in Update.
    std::vector<std::string> m_changedUIFiles;
    bool m_mouseWasDown[3] = {};
    std::string m_appliedCursor;
#endif
};

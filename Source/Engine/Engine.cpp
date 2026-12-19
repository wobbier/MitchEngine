#include "PCH.h"
#include "Engine.h"
#include "CLog.h"
#include "Config/EngineConfig.h"
#include "Events/EventManager.h"
#include "Cores/PhysicsCore.h"
#include "Cores/TerrainCore.h"
#include "Cores/Physics2DCore.h"
#include "Cores/NetCore.h"
#include "Components/Networking/SingletonInput.h"
#include "Cores/AnimationCore.h"
#include "Text/FontAtlas.h"
#include "Engine/LookPresets.h"
#include "Cores/SequenceCore.h"
#include "Cores/NavigationCore.h"
#include "Cores/Cameras/CameraCore.h"
#include "Cores/SceneCore.h"
#include "Cores/Rendering/RenderCore.h"
#include "Cores/Rendering/ParticleCore.h"
#include "Game.h"
#include "Window/IWindow.h"
#include "Input.h"
#include "Components/Transform.h"
#include "Dementia.h"
#include "Events/SceneEvents.h"
#include "Components/Camera.h"
#include "Components/Cameras/FlyingCamera.h"
#include "Cores/Cameras/FlyingCameraCore.h"
#include "Cores/AudioCore.h"
#include "Physics/CollisionRouter.h"
#include "Components/Graphics/Model.h"
#include "Audio/AudioOcclusion.h"
#include "Input/Gamepads.h"
#include "Cores/UI/RmlUiCore.h"
#include "Cores/Scripting/ScriptCore.h"
#include "Engine/QuitSignals.h"
#include "Components/Networking/SingletonKillcam.h"
#if USING( ME_SCRIPTING )
#include "Scripting/ScriptNet.h"
#endif

#if USING( ME_EDITOR_WIN64 )
#include "Utils/StringUtils.h"
#include <fileapi.h>
#endif
#include "Resource/ResourceCache.h"
#include "optick.h"
#include "Profiling/BasicFrameProfile.h"
#include "Profiling/FrameCapture.h"
#include "Renderer.h"
#include "Window/SDLWindow.h"
#if USING( ME_HEADLESS )
#include "Window/NullWindow.h"
#endif
#include "Path.h"
#include "VFS/VFS.h"
#include "SDL.h"
#include "SDL_video.h"
#include <imgui.h>
#if USING( ME_IMGUI )
#include <backends/imgui_impl_sdl2.h>
#include <Window/PlatformWindowHooks.h>
#endif
#include <Debug/DebugDrawer.h>
#include <Debug/DebugDraw.h>
#include "Engine/HardwareBudget.h"
#include "Engine/PlayerSettings.h"
#include "Engine/SaveGames.h"
#include "Engine/LoadingScreen.h"
#include "Engine/Project.h"
#include "Engine/ProjectSettings.h"
#include "Tools/Cook/CookDependencies.h"
#include "Resource/CookedAssets.h"
#include "Profiling/FrameStats.h"
#include "Jobs/BackgroundLane.h"
#include "Jobs/ThreadMode.h"
#include "Events/PlatformEvents.h"
#include "Scripting/ScriptEngine.h"
#include "Core/Assert.h"
#include "Events/EditorEvents.h"
#include "Core/CommandLine.h"
#include "Mods/Mods.h"
#include "Engine/DevConsole.h"
#include "Engine/DebugPanels.h"
#include "Engine/HeatmapOverlay.h"
#include "Core/CrashHandler.h"
#include "Resource/AssetMetaCache.h"
#include "Resource/FileWatcher.h"
#include "Graphics/ShaderDependencies.h"
#include "Resource/AssetDatabase.h"
#include "World/SceneSerializer.h"
#include <chrono>
#include <thread>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <bimg/decode.h>
#include <bx/allocator.h>

namespace
{
    // A Build Game output keeps its content in Game.mpak beside the executable; it serves the
    // game from any working directory without --pak.
    std::string FindShippedPak()
    {
#if USING( ME_PLATFORM_WINDOWS ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_LINUX )
        std::string pak;
        if( char* base = SDL_GetBasePath() )
        {
            pak = std::string( base ) + CookedAssets::kShippedPak;
            SDL_free( base );
        }
        std::error_code error;
        return !pak.empty() && std::filesystem::is_regular_file( pak, error ) ? pak : std::string();
#else
#error "FindShippedPak: where does a shipped build keep its pak on this platform?"
#endif
    }


#if !USING( ME_HEADLESS ) && ( USING( ME_PLATFORM_WIN64 ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_LINUX ) )
    // The product's window/taskbar icon (Project Settings > Product > Icon); the engine's own
    // stays when there is none. The cooker ships the icon's source bytes for this. Built where
    // Engine::Init creates a desktop window, its only caller.
    void ApplyProductIcon( IWindow* InWindow )
    {
        const std::string& icon = ProjectSettings::Get().ProductIcon;
        if( icon.empty() || !InWindow )
        {
            return;
        }
        std::vector<uint8_t> bytes;
        if( !VFS::Get().ReadBytes( icon, bytes ) )
        {
            BRUH( "Product icon not found: " + icon );
            return;
        }
        bx::DefaultAllocator allocator;
        bimg::ImageContainer* image = bimg::imageParse( &allocator, bytes.data(), static_cast<uint32_t>( bytes.size() ), bimg::TextureFormat::RGBA8 );
        if( !image )
        {
            BRUH( "Product icon failed to decode: " + icon );
            return;
        }
        InWindow->SetIcon( static_cast<const uint8_t*>( image->m_data ), static_cast<int>( image->m_width ), static_cast<int>( image->m_height ) );
        bimg::imageFree( image );
    }
#endif
}

Engine& GetEngine()
{
    return Engine::GetInstance();
}

Engine::Engine()
    : Running( true )
{
    Listen<LoadSceneEvent>( [this]( const LoadSceneEvent& InEvent ) {
        LoadScene( InEvent.Level );
        if( InEvent.Callback )
        {
            InEvent.Callback();
        }
    } );
    Listen<WindowMovedEvent>( [this]( const WindowMovedEvent& InEvent ) { engineConfig.WindowPosition = InEvent.NewPosition; } );
}

Engine::~Engine()
{
}

void Engine::Init( Game* game )
{
#if defined( ME_CHROMETRACE )
    // The main thread's lane, first and named in every capture (ME-321). Windows Optick names it
    // from OPTICK_FRAME; the OS name stays the process name.
    static ChromeTrace::ThreadScope s_mainThread( "Main Thread" );
#endif
    OPTICK_EVENT( "Engine::Init" );
    if( m_isInitialized || !game )
    {
        return;
    }

    m_game = game;
    // --job-workers N: the frame's job workers, before anything starts them (the default is a
    // worker per physical core but the main thread's; Jobs::JobSystem). 0: none, every job runs on
    // the main thread. --no-threads (Jobs::IsNoThreads) starts no engine thread at all.
    if( CommandLine::Has( "--job-workers" ) )
    {
        Jobs::JobSystem::SetDefaultWorkerCount( static_cast<uint32_t>( std::max( 0, CommandLine::GetInt( "--job-workers", 0 ) ) ) );
    }
    // --record-deps <file>: note every asset this run reads, for the cooker (written on exit).
    Cook::StartRecordingIfRequested();

#if USING( ME_RETAIL )
    // A shipped game writes nothing beside itself (install folders can be read-only, and Steam
    // verifies them; ME-263): the log and crash reports go under user:// once that's known
    // (below). Until then the log keeps its lines, and a crash reports to the temp directory.
    CLog::GetInstance().HoldUntilLogFile();
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Info );
    {
        std::error_code error;
        CrashHandler::Install( ( std::filesystem::temp_directory_path( error ) / "MitchEngine" / "Crashes" ).string() );
    }
#else
    CLog::GetInstance().SetLogFile( "Engine.txt" );
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Trace );
    CrashHandler::Install( ".tmp/Crashes" );
#endif
#if USING( ME_SCRIPTING )
    // .NET starts (and tools builds rebuild stale scripts) while the window and renderer come up;
    // ScriptCore's ScriptEngine::Init waits for it.
    ScriptEngine::StartInitAsync();
#endif
    CLog::GetInstance().Log( CLog::LogType::Info, "Starting the MitchEngine." );
    if( !Project::HasEmbeddedEngine() && Project::IsEngineDirectory( Project::GetEngineRoot() ) )
    {
        CLog::GetInstance().Log( CLog::LogType::Info, "Project: " + Project::GetRoot() + " (engine: " + Project::GetEngineRoot() + ")" );
        if( Project::IgnoresEmbeddedEngine() )
        {
            CLog::GetInstance().Log( CLog::LogType::Warning, "Project: its own Engine/ isn't used; this executable runs the engine it was built from (" + Project::GetEngineRoot() + ")" );
        }
    }
    if( Project::HasGameModule() && !Project::IsExecutableInProject() )
    {
        // Its components and cores live in its own builds; this executable has another game's.
        CLog::GetInstance().Log( CLog::LogType::Warning, "Project: " + Project::GetName() + " has C++ game code (Game.sharpmake.cs) that this executable wasn't built with; build its own editor and game to use it" );
    }

    // A packaged run: --pak <file.mpak> mounts the archive over the directory roots, so a
    // working directory with no Assets/ still serves every logical path (project settings and
    // the user:// naming below included). Without one, a shipped Game.mpak mounts the same way.
    std::string pakFile = CommandLine::GetString( "--pak" );
    if( pakFile.empty() )
    {
        pakFile = FindShippedPak();
    }
    if( !pakFile.empty() )
    {
        CLog::GetInstance().Log( CLog::LogType::Info, "Content: mounting " + pakFile );
        VFS::Get().MountPak( "", pakFile, 150 );
    }
    // A cooked tree (Havana --cook) indexes what it stripped: sources, .meta files, GUIDs.
    [[maybe_unused]] const bool cooked = CookedAssets::Get().Load();
#if USING( ME_RETAIL )
    AssetMetaCache::GetInstance().SetReadOnly( true );
#else
    AssetMetaCache::GetInstance().SetReadOnly( cooked || !pakFile.empty() );
#endif

    // Project settings load first: the product identity names the user:// root.
    ProjectSettings::Get().Load();
#if !USING( ME_EDITOR ) && !USING( ME_TOOLS )
#if USING( ME_PLATFORM_WIN64 ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_LINUX )
    // Shipped builds keep user state (Engine.cfg, saves, settings) in the OS per-user dir.
    // Unattended runs stay on the hermetic .tmp/User default, and SDL_GetPrefPath creates
    // the directory, so they must not even ask for it.
    if( !AutomationRunner::IsUnattendedRun() )
    {
        char* prefPath = SDL_GetPrefPath( ProjectSettings::Get().ProductOrg.c_str(), ProjectSettings::Get().ProductName.c_str() );
        if( prefPath )
        {
            VFS::Get().SetUserRoot( prefPath );
            SDL_free( prefPath );
        }
    }
#elif USING( ME_PLATFORM_UWP )
    // Keeps the default user root.
#else
#error "Engine::Init: where does a shipped build keep user state on this platform?"
#endif
#endif
    // --user-dir <folder>: user state for this run lives there (tests, two-launch flows). It also
    // opts an unattended run into the player's settings (see PlayerSettings).
    if( CommandLine::Has( "--user-dir" ) )
    {
        std::error_code error;
        const std::filesystem::path userDir = std::filesystem::absolute( CommandLine::GetString( "--user-dir" ), error );
        VFS::Get().SetUserRoot( userDir.generic_string() );
        CLog::GetInstance().Log( CLog::LogType::Info, "User state: " + userDir.generic_string() );
    }
    // MOD-1: mods mount over the game as VFS layers once user:// is known (user://Mods and the
    // player's user://Config/Mods.json). The editor mounts the project's own mods (<project>/Mods,
    // content the project ships as mods, edited in place) and the player's only with --mods.
    // --no-mods skips them all.
    if( !CommandLine::Has( "--no-mods" ) )
    {
#if USING( ME_EDITOR )
        ModManager::Get().Apply( "", !CommandLine::Has( "--mods" ) );
#else
        ModManager::Get().Apply();
#endif
    }
#if !USING( ME_RETAIL )
    // Dev builds report to .tmp/Crashes, or under a --user-dir (hermetic tests, PLAY-9).
    if( CommandLine::Has( "--user-dir" ) )
    {
        CrashHandler::SetDirectory( ( std::filesystem::path( VFS::Get().GetUserRoot() ) / "Crashes" ).string() );
    }
#endif
    // PLAY-9: the last session crashed. Say so once (a message box for a player, the log for
    // automation), keep the reports for the game (GetPreviousCrashReports: an upload hook), and
    // mark them seen.
    m_previousCrashReports = CrashHandler::FindNewReports();
    if( !m_previousCrashReports.empty() )
    {
        const std::string& report = m_previousCrashReports.back();
        CLog::GetInstance().Log( CLog::LogType::Warning, "Crash: the previous session crashed; its report is " + report );
#if !USING( ME_HEADLESS )
        if( !AutomationRunner::IsUnattendedRun() )
        {
            const std::string title = ProjectSettings::Get().ProductName + " closed unexpectedly";
            const std::string message = "The last session ended in a crash. A report was saved to:\n\n" + report
                + "\n\nIf it keeps happening, please send it to the developers.";
            SDL_ShowSimpleMessageBox( SDL_MESSAGEBOX_WARNING, title.c_str(), message.c_str(), nullptr );
        }
#endif
        CrashHandler::AcknowledgeReports();
    }
#if USING( ME_RETAIL )
    // The log and crash reports join the player's other state. Unattended runs (automation reads
    // stdout) keep no log file unless given a --user-dir.
    if( !AutomationRunner::IsUnattendedRun() || CommandLine::Has( "--user-dir" ) )
    {
        const std::filesystem::path userRoot( VFS::Get().GetUserRoot() );
        std::error_code error;
        std::filesystem::create_directories( userRoot / "Logs", error );
#if USING( ME_HEADLESS )
        // A dedicated server shares the player's user root: its own log, not the game's.
        CLog::GetInstance().SetLogFile( ( userRoot / "Logs" / "Server.txt" ).string() );
#else
        CLog::GetInstance().SetLogFile( ( userRoot / "Logs" / "Engine.txt" ).string() );
#endif
        CrashHandler::SetDirectory( ( userRoot / "Crashes" ).string() );
    }
    else
    {
        CLog::GetInstance().DropHeldLines();
    }
#endif

    Path engineCfg( "Assets\\Config\\Engine.cfg" );

#if USING( ME_EDITOR )
    if( engineCfg.FullPath.rfind( "Engine" ) != std::string::npos )
    {
        Path gameEngineCfgPath( "Assets\\Config\\Engine.cfg", true );
        if( !gameEngineCfgPath.Exists )
        {
#if USING( ME_PLATFORM_WIN64 )
            CreateDirectory( StringUtils::ToWString( std::string( gameEngineCfgPath.GetDirectory() ) ).c_str(), NULL );
#endif
            File gameEngineCfg = File( engineCfg );
            File newGameConfig( gameEngineCfgPath );
            newGameConfig.Write( gameEngineCfg.Read() );
        }
    }
#endif


    std::function<void( const Vector2& )> ResizeFunc = [this]( const Vector2& NewSize )
    {
        if( NewRenderer )
        {
            NewRenderer->WindowResized( NewSize );
        }
        // Remember the windowed size: going fullscreen and back restores it.
        if( !GameWindow || GameWindow->GetWindowMode() == WindowMode::Windowed )
        {
            engineConfig.WindowSize = NewSize;
        }
        WindowResizedEvent evt;
        evt.NewSize = NewSize;
        evt.Fire();
    };

    {
        OPTICK_EVENT( "Engine::Init::LoadConfig" );
        engineConfig = EngineConfig( engineCfg );
        engineConfig.OnLoadConfig( engineConfig.Root );
        engineConfig.LoadUserState();

        m_automation.Init();

        // Timing settings: Engine.cfg keys, overridable from the command line.
        const json& configRoot = engineConfig.Root;
        if( configRoot.contains( "FixedTimeStep" ) && configRoot["FixedTimeStep"].is_number() )
        {
            SetFixedTimeStep( configRoot["FixedTimeStep"].get<float>() );
        }
        if( configRoot.contains( "MaxFrameRate" ) && configRoot["MaxFrameRate"].is_number() )
        {
            SetMaxFrameRate( configRoot["MaxFrameRate"].get<float>() );
        }
        m_configuredMaxFrameRate = m_maxFrameRate;
        if( CommandLine::Has( "--fixed-step" ) )
        {
            SetFixedTimeStep( CommandLine::GetFloat( "--fixed-step", m_fixedTimeStep ) );
        }
        if( CommandLine::Has( "--frame-time" ) )
        {
            // Simulated time per frame, whatever the real frame took: repeatable automated captures.
            m_fixedFrameDelta = std::max( 0.f, CommandLine::GetFloat( "--frame-time", 0.f ) );
        }
        if( CommandLine::Has( "--max-fps" ) )
        {
            SetMaxFrameRate( CommandLine::GetFloat( "--max-fps", 0.f ) );
        }
        if( CommandLine::Has( "--width" ) && CommandLine::Has( "--height" ) )
        {
            engineConfig.WindowSize = Vector2( static_cast<float>( CommandLine::GetInt( "--width" ) ), static_cast<float>( CommandLine::GetInt( "--height" ) ) );
        }
        // Where the window opens (Tools/RunNetLocal.py tiles its clients); 0 centres it. Tiling
        // window managers and native Wayland place windows themselves.
        if( CommandLine::Has( "--window-x" ) )
        {
            engineConfig.WindowPosition.x = static_cast<float>( CommandLine::GetInt( "--window-x" ) );
        }
        if( CommandLine::Has( "--window-y" ) )
        {
            engineConfig.WindowPosition.y = static_cast<float>( CommandLine::GetInt( "--window-y" ) );
        }
#if USING( ME_HEADLESS )
        // Nothing waits on a display: without a cap a dedicated server would spin. One frame per
        // tick, unless --max-fps or the config's MaxFrameRate says otherwise (0 = uncapped).
        const bool frameRateGiven = CommandLine::Has( "--max-fps" ) || ( configRoot.contains( "MaxFrameRate" ) && configRoot["MaxFrameRate"].is_number() );
        if( !frameRateGiven )
        {
            SetMaxFrameRate( 1.f / m_fixedTimeStep );
        }
#endif
    }
#if USING( ME_HEADLESS )
    // A dedicated server: no window, no GPU (the renderer runs bgfx's Noop backend).
    GameWindow = new NullWindow( engineConfig.WindowSize );
#elif USING( ME_PLATFORM_WIN64 ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_LINUX )
    {
        OPTICK_EVENT( "Engine::Init::CreateWindow" );
        GameWindow = new SDLWindow( engineConfig.GetValue( "Title" ), ResizeFunc, engineConfig.WindowPosition.x, engineConfig.WindowPosition.y, engineConfig.WindowSize );
        ApplyProductIcon( GameWindow );
        // An automated run without --width/--height fits its window on the display (Xvfb's is
        // 1920x1080): the pointer can't be warped onto a part of the window past the screen's
        // edge, so editor flows would click short of their targets (ME-307).
        SDL_Window* handle = static_cast<SDLWindow*>( GameWindow )->WindowHandle;
        SDL_Rect bounds{};
        const bool sizeGiven = CommandLine::Has( "--width" ) && CommandLine::Has( "--height" );
        if( AutomationRunner::IsUnattendedRun() && !sizeGiven && handle && SDL_GetDisplayUsableBounds( std::max( SDL_GetWindowDisplayIndex( handle ), 0 ), &bounds ) == 0
            && ( engineConfig.WindowSize.x > bounds.w || engineConfig.WindowSize.y > bounds.h ) )
        {
            engineConfig.WindowSize = Vector2( std::min( engineConfig.WindowSize.x, static_cast<float>( bounds.w ) ), std::min( engineConfig.WindowSize.y, static_cast<float>( bounds.h ) ) );
            const int width = static_cast<int>( engineConfig.WindowSize.x );
            const int height = static_cast<int>( engineConfig.WindowSize.y );
            SDL_SetWindowSize( handle, width, height );
            SDL_SetWindowPosition( handle, bounds.x + ( bounds.w - width ) / 2, bounds.y + ( bounds.h - height ) / 2 );
            CLog::Log( CLog::LogType::Info, "Window: " + std::to_string( width ) + "x" + std::to_string( height ) + " to fit the display (unattended run)" );
        }
    }
#elif USING( ME_PLATFORM_UWP )
    int WindowWidth = 1280;
    int WindowHeight = 720;
    GameWindow = new SDLWindow( "MitchEngine", ResizeFunc, 500, 300, Vector2( WindowWidth, WindowHeight ) );
#else
#error "Engine::Init: no game window for this platform"
#endif
#if USING( ME_EDITOR_WIN64 )
    GameWindow->SetBorderless( true );
#endif

    CLog::GetInstance().Log( CLog::LogType::Info, "Starting the Renderer." );
    {
        OPTICK_EVENT( "Engine::Init::RendererCreate" );
        NewRenderer = new BGFXRenderer();
        RendererCreationSettings settings;
        settings.WindowPtr = GameWindow->GetWindowPtr();
#if USING( ME_HEADLESS )
        settings.Type = bgfx::RendererType::Noop;
#elif USING( ME_PLATFORM_LINUX )
        settings.DisplayPtr = static_cast<SDLWindow*>( GameWindow )->GetDisplayPtr();
        settings.WindowType = static_cast<SDLWindow*>( GameWindow )->GetWindowType();
#elif USING( ME_PLATFORM_WINDOWS ) || USING( ME_PLATFORM_MACOS )
        // The window handle is all bgfx needs.
#else
#error "Engine::Init: no renderer window settings for this platform"
#endif
        settings.InitialSize = engineConfig.WindowSize;
        // The render thread (Engine.cfg "RenderThread", --render-thread / --no-render-thread): on
        // for games, where the frame is then the longer of the game's work and the backend's, not
        // their sum. The editor keeps to one thread unless asked: its viewport windows and
        // picking were written against that.
        {
            const json& configRoot = engineConfig.Root;
#if USING( ME_EDITOR )
            bool threaded = false;
#else
            bool threaded = true;
#endif
            if( configRoot.contains( "RenderThread" ) && configRoot["RenderThread"].is_boolean() )
            {
                threaded = configRoot["RenderThread"].get<bool>();
            }
            if( CommandLine::Has( "--render-thread" ) )
            {
                threaded = true;
            }
            if( CommandLine::Has( "--no-render-thread" ) || Jobs::IsNoThreads() )
            {
                threaded = false;
            }
            settings.Threaded = threaded;
            // Frames queued ahead of the GPU (Engine.cfg "MaxFrameLatency", --max-frame-latency): 1 to 3.
            int frameLatency = 0;
            if( configRoot.contains( "MaxFrameLatency" ) && configRoot["MaxFrameLatency"].is_number() )
            {
                frameLatency = configRoot["MaxFrameLatency"].get<int>();
            }
            frameLatency = CommandLine::GetInt( "--max-frame-latency", frameLatency );
            settings.MaxFrameLatency = static_cast<uint8_t>( std::clamp( frameLatency, 0, 3 ) );
        }
        NewRenderer->Create( settings );
        NewRenderer->EnableUIComposite = !CommandLine::Has( "--no-ui" );
        // The project's target hardware: budgets, and its feature caps when enforced.
        HardwareBudget::Get().Init( *NewRenderer );
        // The project's look (LOOK-S0): texture import defaults and its cap layer.
        LookPresets::Get().Load();
        LookPresets::ApplyProjectDefaults( LookPresets::Get().Find( ProjectSettings::Get().Look ) );
    }
    CLog::GetInstance().Log( CLog::LogType::Info, "After the Renderer." );
#if USING( ME_IMGUI )
#if USING( ME_PLATFORM_WIN64 ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_LINUX )
    // Enable before SDL initialization so it installs its viewport platform interface. bgfx
    // creates the graphics surfaces itself, so SDL windows need no OpenGL/Vulkan context.
    if( ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasViewports )
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    ImGui_ImplSDL2_InitForOther( static_cast<SDLWindow*>( GameWindow )->WindowHandle );
    ImGui::InitHooks();
#endif
#endif
    //m_renderer = new Moonlight::Renderer();
    //m_renderer->WindowResized(GameWindow->GetSize());

    {
        OPTICK_EVENT( "Engine::Init::CreateCores" );
        GameWorld = MakeShared<World>();
        Cameras = new CameraCore();
        SceneNodes = new SceneCore();
        ModelRenderer = new RenderCore();
        Particles = new ParticleCore();
        Terrains = new TerrainCore();
        {
            OPTICK_EVENT( "Engine::Init::CreatePhysics" );
            Physics = new PhysicsCore();
            Physics2D = new Physics2DCore();
        }
        Net = new NetCore();
        Collisions = new CollisionRouter();
        Animation = new AnimationCore();
        Sequences = new SequenceCore();
        Navigation = new NavigationCore();
        // Automated runs (captures, editor scripts) and --no-audio never play through the speakers.
        const bool silentAudio = CommandLine::Has( "--no-audio" ) || ( AutomationRunner::IsUnattendedRun() && !CommandLine::Has( "--audio" ) );
        {
            OPTICK_EVENT( "Engine::Init::CreateAudio" );
            AudioThread = new AudioCore( silentAudio ? AudioOutput::Silent : AudioOutput::Device );
        }
        AudioThread->SetOcclusionQuery( [this]( const Vector3& InListener, const Vector3& InSource, Entity* InListenerEntity, Entity& InSourceEntity ) {
            return Physics ? CountAudioObstacles( *Physics, InListener, InSource, InListenerEntity, InSourceEntity ) : 0;
        } );
#if USING( ME_SCRIPTING )
        {
            OPTICK_EVENT( "Engine::Init::CreateScripts" );
            Scripts = new ScriptCore();
        }
#endif
        {
            OPTICK_EVENT( "Engine::Init::CreateUI" );
#if USING( ME_HEADLESS )
            // Nothing to draw UI into: without a renderer RmlUiCore never builds a context, so no
            // documents load (values set through UI.Model are kept, unread).
            RmlUi = new RmlUiCore( nullptr );
#else
            RmlUi = new RmlUiCore( NewRenderer );
#endif
        }
    }

    NewRenderer->SetGuizmoDrawCallback( [this]( DebugDrawer* drawer )
        {
            std::vector<BaseCore*> cores = GetWorld().lock()->GetAllCores();
            for( BaseCore* core : cores )
            {
                core->OnDrawGuizmo( drawer );
            }
        } );

#if USING( ME_GAME_TOOLS )
    m_debugTools.Init();
#endif
    m_debugOverlayVisible = CommandLine::Has( "--debug-overlay" ) && !CommandLine::Has( "--no-debug-overlay" );

    InitGame();
    // The player's settings (quality, volumes, rebinds, language), once the action map is loaded.
    // The pacer before the settings, which may change its mode. A threaded renderer always gets
    // at least the hand-off: without it a frame the main thread finishes early queues in front of
    // the render thread, a frame of latency a single-threaded renderer doesn't have.
    ApplyPlayerLowLatency( "Off" );
    PlayerSettings::Get().Init( { &m_input.GetActions(), AudioThread, RmlUi, &HardwareBudget::Get(),
        [this]( bool InVSync, float InMaxFrameRate ) { ApplyPlayerFrameLimits( InVSync, InMaxFrameRate ); },
        [this]( const std::string& InMode ) { ApplyPlayerLowLatency( InMode ); } } );

    ResizeFunc( engineConfig.WindowSize );

#if !USING( ME_EDITOR )
    // The player's window mode: --window-mode for this run, else the saved one (automated runs
    // stay windowed at their --width x --height unless asked).
    {
        WindowMode mode = engineConfig.Mode;
        m_windowModeFromCommandLine = CommandLine::Has( "--window-mode" );
        if( m_windowModeFromCommandLine )
        {
            if( !ParseWindowMode( CommandLine::GetString( "--window-mode" ), mode ) )
            {
                BRUH( "--window-mode: expected windowed, borderless or fullscreen" );
            }
        }
        else if( AutomationRunner::IsUnattendedRun() )
        {
            mode = WindowMode::Windowed;
        }
        if( !m_windowModeFromCommandLine && !AutomationRunner::IsUnattendedRun() )
        {
            GameWindow->MoveToDisplay( engineConfig.Display );
        }
        if( mode != WindowMode::Windowed )
        {
            GameWindow->SetWindowMode( mode, engineConfig.FullscreenResolution );
            CLog::Log( CLog::LogType::Info, std::string( "Window mode: " ) + ToString( mode ) );
        }
    }
#endif

    // Register systems
    {
        systemRegistry.RegisterSystem( this );
        systemRegistry.RegisterSystem( NewRenderer );
        systemRegistry.RegisterSystem( &Jobs::JobSystem::Get() );
    }
    updateContext.m_SystemRegistry = &systemRegistry;
    LogThreadInventory();

    m_isInitialized = true;
}

void Engine::InitGame()
{
    OPTICK_EVENT( "Engine::InitGame" );
    {
        OPTICK_EVENT( "Engine::InitGame::AddCores" );
        GameWorld->AddCore<CameraCore>( *Cameras );
        GameWorld->AddCore<SceneCore>( *SceneNodes );
        GameWorld->AddCore<RenderCore>( *ModelRenderer );
        GameWorld->AddCore<ParticleCore>( *Particles );
        GameWorld->AddCore<TerrainCore>( *Terrains );
        GameWorld->AddCore<PhysicsCore>( *Physics );
        GameWorld->AddCore<Physics2DCore>( *Physics2D );
        GameWorld->AddCore<NetCore>( *Net );
        GameWorld->AddCore<AnimationCore>( *Animation );
        GameWorld->AddCore<SequenceCore>( *Sequences );
        GameWorld->AddCore<NavigationCore>( *Navigation );
        GameWorld->AddCore<AudioCore>( *AudioThread );
        GameWorld->AddCore<RmlUiCore>( *RmlUi );
        if( Scripts )
        {
            GameWorld->AddCore<ScriptCore>( *Scripts );
        }
    }

    // The project's action map (a game can load another in OnInitialize).
    const std::string& actions = ProjectSettings::Get().InputActions;
    if( !actions.empty() && Path( actions ).Exists )
    {
        m_input.LoadActions( Path( actions ) );
    }

    {
        OPTICK_EVENT( "Engine::InitGame::OnInitialize" );
        m_game->OnInitialize();
    }
}

void Engine::StopGame()
{
    m_game->OnEnd();
}

int Engine::GetExitCode() const
{
    return m_netLaunch.GetExitCode();
}


void Engine::Run()
{
    BeginRun();
    while( Tick() )
    {
    }
    EndRun();
}


void Engine::BeginRun()
{
#if USING( ME_TOOLS )
    // Hot reload: watch the asset trees and reimport/reload changed assets at frame start.
    AssetDatabase::Get().Refresh( { "Assets", "Engine/Assets" } );
    // The folders the roots resolve to: the engine's may sit outside the project (Project.h).
    m_assetWatcher.Start( { Path( "Assets", true ).FullPath, Path( "Engine/Assets", true ).FullPath } );
#endif

    m_game->OnStart();

    if( CommandLine::Has( "--scene" ) )
    {
        LoadScene( CommandLine::GetString( "--scene" ) );
    }
#if !USING( ME_EDITOR )
    // The project's boot scene (Project Settings -> Project); --scene overrides it, and
    // the editor reopens its own last scene instead.
    else if( !ProjectSettings::Get().StartupScene.empty() )
    {
        LoadScene( ProjectSettings::Get().StartupScene );
    }
    // The splash plays over the boot scene; automated runs (captures) skip it unless --splash.
    if( !ProjectSettings::Get().Splash.empty() && ( !AutomationRunner::IsUnattendedRun() || CommandLine::Has( "--splash" ) ) )
    {
        LoadingScreen::Get().PlaySplash( ProjectSettings::Get().Splash );
    }
#endif

    // --server / --connect (NET-5): after the scene loads, since the handshake hashes its
    // networked entities. One tick per fixed step.
    GameWorld->Singleton<SingletonInput>().BuildCommandLayout( GetInput() );
    m_netLaunch.Start( *Net, static_cast<uint16_t>( std::lround( 1.0 / m_fixedTimeStep ) ), GameWindow, engineConfig.GetValue( "Title" ) );
    // ME-215: replay heatmaps over the world ("heatmap" in the console, the edscript's console line).
    HeatmapOverlay::RegisterCommands();
    HeatmapOverlay::Get().ApplyCommandLine();
    m_control.Init();
    // ME-323 phase 3: killcams the session receives play into a replay world of their own.
    m_killcam.SetPopulate( [this]( KillcamPlayer::ReplayWorld& InReplay, std::string& OutError ) { return PopulateKillcamWorld( InReplay, OutError ); } );
    m_killcamCapturePath = CommandLine::GetString( "--killcam-capture" );
    // "death": the kill as the killer saw it; negative: that long before it; else seconds in.
    m_killcamCaptureAtKill = CommandLine::GetString( "--killcam-capture-at" ) == "death";
    m_killcamCaptureAt = m_killcamCaptureAtKill ? 0.0 : CommandLine::GetFloat( "--killcam-capture-at", 2.f );
    m_killcamCaptureAtKill = m_killcamCaptureAtKill || m_killcamCaptureAt < 0.0;
#if USING( ME_EDITOR )
    // Havana's Game View picks its camera itself: killcams arrive (Net.Killcam) but don't play there yet.
    m_killcam.GetSettings().AutoPlay = false;
#endif

    GameClock.Reset();
    m_fixedAccumulator = 0.0;
    // Ctrl+C / SIGTERM reach the loop below (QuitSignals.h); without scripting nothing installed it yet.
    QuitSignals::Install();
}


bool Engine::Tick()
{
    OPTICK_FRAME( "MainLoop" );
    const auto frameStartTime = std::chrono::steady_clock::now();
    // Start this frame just in time for the GPU (FramePacer.h): the sleep comes before the
    // window's messages and input are read, so the frame is made from input that much newer.
    if( !m_hostPacesFrames )
    {
        OPTICK_EVENT( "Frame Pacing", Optick::Category::Wait );
        m_framePacer.Wait();
    }
    // Where this frame's simulation starts, for the renderer's latency statistics.
    NewRenderer->MarkFrameStart();
#if USING( ME_BASIC_PROFILER )
    FrameProfile::GetInstance().Start();
#endif
    // Check and call events
    GameWindow->ParseMessageQueue();
    // Ctrl+C / SIGTERM: through the same quit path as a closed window (QuitSignals.h).
    if( QuitSignals::Requested() && !m_forceQuit )
    {
        CLog::Log( CLog::LogType::Info, std::string( "Engine: " ) + QuitSignals::Name() + " received; shutting down" );
        Quit( true );
    }

    if( GameWindow->ShouldClose() )
    {
        if( m_forceQuit || m_game->OnQuitRequested() )
        {
            StopGame();
            return false;
        }
        GameWindow->CancelClose();
    }

    {
        OPTICK_EVENT( "EventManager", Optick::Category::Cloth );
        EventManager::GetInstance().FirePendingEvents();
    }
    // Console lines from the process driving this one (--control-stdin: the editor's PIE); its
    // pipe closing quits.
    if( m_control.IsActive() && m_control.Poll() && !m_forceQuit )
    {
        Quit( true );
    }
    // Network packets in (handshakes, commands, server reports) before the frame simulates.
    Net->Receive( NetSeconds() );

#if USING( ME_TOOLS )
    PollAssetChanges();
#if USING( ME_SCRIPTING )
    // A build that finished during a network session waits for it to end, unless the
    // inspector's button asked for it; a failed one is still reported (ME-311).
    ScriptEngine::PollReload( !m_scriptReloadGate.IsPaused() );
#endif
#endif

    // Additive scenes whose background read finished join the world now (deterministic runs
    // wait for them, so captures never depend on IO timing).
    for( uint16_t loaded : m_fixedFrameDelta > 0.f ? m_sceneStreaming.Wait( *GameWorld ) : m_sceneStreaming.Pump( *GameWorld ) )
    {
        AdditiveSceneEvent loadedEvent;
        loadedEvent.SceneId = loaded;
        loadedEvent.Path = m_sceneStreaming.GetPath( loaded );
        loadedEvent.Fire();
    }

    // Frame timing: clamp hitches (debugger breaks, loading) so the simulation never tries to
    // catch up on seconds of backlog, then apply pause / time scale.
    float frameSeconds = 0.f;
    float scaledSeconds = 0.f;
    // What the fixed steps get: the frame's time, except that a server catches up on a hitch past
    // the clamp (up to NetServer::kMaxCatchUpSeconds). Its clients' commands for those ticks are
    // waiting, and ticks it lost would read to them as their clocks running ahead (a resync each).
    double fixedSeconds = 0.0;
    {
        OPTICK_EVENT( "Clock" );
        GameClock.Update();
        frameSeconds = m_fixedFrameDelta > 0.f ? m_fixedFrameDelta : static_cast<float>( std::min( GameClock.GetDeltaSecondsPrecise(), static_cast<double>( m_maxFrameDelta ) ) );
        if( m_automation.IsCaptureFrozen() )
        {
            // The requested screenshot arrives a frame or more later: hold time still until then,
            // so the capture is the frame that was asked for, whatever the GPU's latency.
            frameSeconds = 0.f;
        }
        if( m_isPaused )
        {
            // Step Frame advances exactly one fixed step while paused.
            scaledSeconds = m_stepRequested ? m_fixedTimeStep : 0.f;
            m_stepRequested = false;
        }
        else
        {
            scaledSeconds = frameSeconds * m_timeScale;
        }
        fixedSeconds = scaledSeconds;
        if( Net->KeepsBacklog() && m_fixedFrameDelta <= 0.f && !m_isPaused && frameSeconds > 0.f )
        {
            fixedSeconds = std::min( GameClock.GetDeltaSecondsPrecise(), NetServer::kMaxCatchUpSeconds ) * m_timeScale;
        }
        DeltaTime = scaledSeconds;
        UnscaledDeltaTime = frameSeconds;
        updateContext.FixedDeltaTime = m_fixedTimeStep;
        updateContext.BeginFrame( scaledSeconds, frameSeconds, m_timeScale, m_isPaused );
    }

    GetInput().Update();
#if USING( ME_EDITOR )
    GetEditorInput().Update();
#endif

    {
#if USING( ME_IMGUI )
        {
#if USING( ME_EDITOR )
            Input& input = GetEditorInput();
#else
            Input& input = GetInput();
#endif

            ImGuiIO& io = ImGui::GetIO();
            Vector2 mousePos = input.GetMousePosition();
            if( io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable )
            {
                OPTICK_EVENT( "GetGlobalMousePosition" );
                // Multi-viewport mode: mouse position in OS absolute coordinates (io.MousePos is (0,0) when the mouse is on the upper-left of the primary monitor)
                mousePos = input.GetGlobalMousePosition();
            }
            m_frameRenderSettings.MousePosition = mousePos;
            m_frameRenderSettings.WasLeftPressed = input.WasMouseButtonPressed( MouseButton::Left );
            ImGui_ImplSDL2_NewFrame();

            NewRenderer->BeginFrame( mousePos, ( input.IsMouseButtonDown( MouseButton::Left ) ? 0x01 : 0 )
                | ( input.IsMouseButtonDown( MouseButton::Right ) ? 0x02 : 0 )
                | ( input.IsMouseButtonDown( MouseButton::Middle ) ? 0x04 : 0 )
                , (int32_t)input.GetMouseScrollOffset().y
                , GameWindow->GetSize()
                , -1
                , Moonlight::RenderView::ImGuiMain );
        }
#endif

        GameWorld->Simulate();

        if( m_frameRenderSettings.PickCompleted )
        {
            PickingEvent evt;
            evt.RawEntityID = m_frameRenderSettings.RequestedEntityID;
            evt.Fire();
            m_frameRenderSettings.RequestedEntityID = 0;
            m_frameRenderSettings.PickCompleted = false;
        }
        

    // F11: RenderDoc capture of the next frame (ME-61; a no-op unless RenderDoc is attached).
    // Whichever of the editor and the playing game has the keyboard.
    if( GetInput().WasKeyPressed( KeyCode::F11 )
#if USING( ME_EDITOR )
        || GetEditorInput().WasKeyPressed( KeyCode::F11 )
#endif
    )
    {
        GetRenderer().CaptureRenderDocFrame();
    }

#if ( USING( ME_PROFILING ) || USING( ME_EDITOR ) ) && !USING( ME_HEADLESS )
    // F9: a profiler capture of the next frames (FrameCapture.h), whichever of the editor and
    // the playing game has the keyboard. Game builds have it in Debug, Release and Profile.
    FrameCapture::Update( GetInput().WasKeyPressed( KeyCode::F9 )
#if USING( ME_EDITOR )
        || GetEditorInput().WasKeyPressed( KeyCode::F9 )
#endif
    );
#endif

#if !USING( ME_EDITOR ) && USING( ME_IMGUI )
    if( GetInput().WasKeyPressed( KeyCode::F3 ) && !CommandLine::Has( "--no-debug-overlay" ) )
    {
        m_debugOverlayVisible = !m_debugOverlayVisible;
    }
#endif
#if !USING( ME_EDITOR )
    // Alt+Enter: windowed <-> fullscreen (the saved fullscreen mode, borderless by default).
    if( GetInput().WasKeyPressed( KeyCode::Enter ) && ( GetInput().IsKeyDown( KeyCode::LeftAlt ) || GetInput().IsKeyDown( KeyCode::RightAlt ) ) )
    {
        if( GameWindow->GetWindowMode() == WindowMode::Windowed )
        {
            const WindowMode fullscreen = engineConfig.Mode == WindowMode::Fullscreen ? WindowMode::Fullscreen : WindowMode::Borderless;
            GameWindow->SetWindowMode( fullscreen, engineConfig.FullscreenResolution );
        }
        else
        {
            GameWindow->SetWindowMode( WindowMode::Windowed, engineConfig.WindowSize );
        }
    }
#endif
#if USING( ME_GAME_TOOLS )
    if( m_debugOverlayVisible )
    {
        m_debugTools.Render();
    }
#endif

        Terrains->Update( updateContext );

        // Fixed-step simulation (physics, deterministic gameplay): zero or more steps per frame.
        {
            OPTICK_EVENT( "FixedUpdate" );
            ME_FRAMEPROFILE_SCOPED( "Physics", ProfileCategory::Physics );
            ME_STAT_SCOPE( "Fixed Update" );
            // A networked client time-dilates (NET-2): ticks keep their length but come up to 5%
            // faster or slower, holding its commands just ahead of the server.
            m_fixedAccumulator += fixedSeconds * Net->GetClockScale();
            if( Net->KeepsBacklog() && m_fixedAccumulator > NetServer::kMaxCatchUpSeconds )
            {
                // A server keeps at most kMaxCatchUpSeconds of backlog (it can't keep up, or a hitch
                // ran past it): the rest is lost, in whole steps (a match replay notes them, ME-316).
                const double lost = std::ceil( ( m_fixedAccumulator - NetServer::kMaxCatchUpSeconds ) / m_fixedTimeStep );
                m_fixedAccumulator -= lost * m_fixedTimeStep;
                Net->NoteDroppedTicks( static_cast<uint32_t>( lost ) );
            }
            int steps = 0;
            const auto stepsStartTime = std::chrono::steady_clock::now();
            while( m_fixedAccumulator >= m_fixedTimeStep && steps < m_maxFixedStepsPerFrame )
            {
                updateContext.IsFixedStepActive = true;
                // Gameplay in a step sees each press and release once, whatever the frame rate.
                GetInput().BeginFixedStep();
                // The local player's networked actions (NET-6) into the tick's command, with
                // this step's edges (a tap between ticks still counts once). A client sends
                // it; offline it's C#'s Net.LocalCommand (the layout follows the map's hot
                // reloads until a session, or an offline recording (ME-215: one layout per
                // replay file), fixes it). A server has no local player.
                // The game world's SingletonInput (ME-297): a second world samples into its own.
                SingletonInput& worldInput = GameWorld->Singleton<SingletonInput>();
                if( !Net->IsActive() && !Net->IsRecordingOffline() )
                {
                    worldInput.RefreshCommandLayout( GetInput() );
                }
                if( worldInput.HasCommandLayout() && !Net->IsServer() )
                {
                    InputCommand command;
                    worldInput.SampleCommand( GetInput(), command );
                    worldInput.RecordLocalCommand( command );
                    if( Net->IsClient() )
                    {
                        Net->SetLocalCommand( command );
                    }
                }
                else
                {
                    // Nothing sampled (nothing networked any more, or the server): Net.LocalCommand
                    // reads invalid rather than the last command.
                    worldInput.ClearLocalCommand();
                }
                // A server catching up after a hitch measures its clients' slack against where
                // it will be, not against this step (NetServer caps it at kMaxCatchUpSeconds).
                Net->BeginTick( static_cast<uint32_t>( m_fixedAccumulator / m_fixedTimeStep ) - 1u );
                GameWorld->FixedUpdateLoadedCores( updateContext );
                if( Scripts )
                {
                    Scripts->FixedUpdate( updateContext );
                }
                m_game->OnFixedUpdate( updateContext );
                GetInput().EndFixedStep();
                // Gameplay applied its forces; now the world steps.
                Physics->FixedUpdate( updateContext );
                Physics2D->FixedUpdate( updateContext );
                Net->EndTick( NetSeconds() );
                updateContext.IsFixedStepActive = false;
                GameWorld->Simulate();
                m_fixedAccumulator -= m_fixedTimeStep;
                ++steps;
            }
            if( steps == 0 && scaledSeconds <= 0.0 )
            {
                // Paused: presses made now shouldn't fire once the simulation resumes.
                GetInput().DiscardFixedStepEdges();
            }
            if( steps == m_maxFixedStepsPerFrame && m_fixedAccumulator >= m_fixedTimeStep )
            {
                // Too far behind: drop the backlog rather than spiral. A server catches up instead
                // (after a hitch, every client's commands are waiting), but only while its steps run
                // faster than the time they cover: one that can't keep up would only hold its
                // clients' clocks ahead of what it simulates (their input latency) by the backlog.
                const double stepsSeconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - stepsStartTime ).count();
                if( !Net->KeepsBacklog() || ( m_fixedFrameDelta <= 0.f && stepsSeconds > steps * static_cast<double>( m_fixedTimeStep ) ) )
                {
                    Net->NoteDroppedTicks( static_cast<uint32_t>( m_fixedAccumulator / m_fixedTimeStep ) );
                    m_fixedAccumulator = std::fmod( m_fixedAccumulator, static_cast<double>( m_fixedTimeStep ) );
                }
            }
            updateContext.InterpolationAlpha = static_cast<float>( m_fixedAccumulator / m_fixedTimeStep );

            // Interpolated body poses land before gameplay reads them (cameras following bodies).
            Physics->Update( updateContext );
            Physics2D->Update( updateContext );
            // Replicated entities land after local physics poses, before gameplay reads them.
            Net->WriteInterpolated( scaledSeconds );
        }

        // Update Loaded Cores
        {
            ME_FRAMEPROFILE_SCOPED( "Game Cores", ProfileCategory::Game );
            ME_STAT_SCOPE( "Scene Cores" );
            GameWorld->UpdateLoadedCores( updateContext );
            if( Scripts )
            {
                Scripts->Update( updateContext );
            }
            GameWorld->Simulate();
        }

        // Update Cameras
        {
            OPTICK_EVENT( "SceneNodes->Update" );
            ME_FRAMEPROFILE_SCOPED( "SceneNodes", ProfileCategory::UI );
            ME_STAT_SCOPE( "Scene Graph" );
            SceneNodes->Update( updateContext );
        }

        // Update Game Application
        {
            ME_FRAMEPROFILE_SCOPED( "Game", ProfileCategory::Game );
            ME_STAT_SCOPE( "Game Update" );
            OPTICK_CATEGORY( "MainLoop::GameUpdate", Optick::Category::GameLogic );
            m_game->OnUpdate( updateContext );
            GameWorld->Simulate();
        }

        // Navigation (after gameplay set destinations, before animation reads agent motion)
        {
            ME_FRAMEPROFILE_SCOPED( "Navigation", ProfileCategory::Game );
            ME_STAT_SCOPE( "Navigation" );
            Navigation->Update( updateContext );
        }

        // Animation (after gameplay set its parameters, before render prep skins meshes)
        {
            ME_FRAMEPROFILE_SCOPED( "Animation", ProfileCategory::Game );
            ME_STAT_SCOPE( "Animation" );
            Animation->Update( updateContext );
            Sequences->Update( updateContext );
        }

        // Late update: game cores' LateUpdate and scripts' OnLateUpdate, after navigation and
        // animation moved things and before audio, particles and render prep read them (follow
        // cameras, IK targets, props on bones render this frame).
        {
            OPTICK_EVENT( "LateUpdate" );
            ME_FRAMEPROFILE_SCOPED( "Late Update", ProfileCategory::Game );
            ME_STAT_SCOPE( "Late Update" );
            GameWorld->LateUpdateLoadedCores( updateContext );
            if( Scripts )
            {
                Scripts->LateUpdate( updateContext );
            }
            GameWorld->Simulate();
        }

        // ME-323 phase 3: a killcam plays into its replay world beside this one, and while it does
        // that world is the one presented (cameras, render prep, the audio listener).
        {
            ME_FRAMEPROFILE_SCOPED( "Killcam", ProfileCategory::Game );
            ME_STAT_SCOPE( "Killcam" );
            UpdateKillcam( updateContext );
        }

        // NET-7: gameplay is done with the frame, so the predicted pawn is drawn where its
        // smoothed correction puts it (render-only: undone after Render) for audio, cameras and
        // render prep.
        Net->BeginPresentation();

        // Audio (after gameplay and animation moved this frame's listener and sources)
        {
            ME_STAT_SCOPE( "Audio" );
            AudioThread->Update( updateContext );
        }

        // Particles (simulated before render prep so this frame's particles draw)
        {
            ME_FRAMEPROFILE_SCOPED( "Particles", ProfileCategory::Rendering );
            ME_STAT_SCOPE( "Particles" );
            Particles->Update( updateContext );
            if( m_killcam.IsPlaying() )
            {
                // The game world's particles simulate on, out of sight (GPU systems still
                // dispatch their step; only the draw is hidden).
                for( Moonlight::ParticleBatch& batch : NewRenderer->GetParticleBatches() )
                {
                    batch.Instances.clear();
                    batch.GpuInstanceCount = 0;
                }
            }
        }

        // UI Update
        {
            OPTICK_CATEGORY( "RmlUiCore::Update", Optick::Category::Rendering )
            ME_FRAMEPROFILE_SCOPED( "UI", ProfileCategory::UI );
            ME_STAT_SCOPE( "UI Update" );
            if( RmlUi )
            {
                RmlUi->Update( updateContext );
            }
        }

        // Finish background loads (GPU uploads) before this frame's render commands are built.
        // Deterministic runs (--frame-time) wait for them, so captures never depend on IO timing.
        if( m_fixedFrameDelta > 0.f )
        {
            ResourceCache::GetInstance().WaitForAsyncLoads();
        }
        else
        {
            ResourceCache::GetInstance().PumpAsyncLoads();
        }
        Model::ExpandPendingModels();

        // Cameras and the engine's own late work (scene graph, listener, render and UI state)
        {
            OPTICK_EVENT( "EngineLateUpdate" );
            ME_STAT_SCOPE( "Cameras" );
            // ME-316: a replay viewer's free / follow / POV camera, over whatever the game placed.
            m_netLaunch.UpdateReplayCamera( *Net, updateContext.GetUnscaledDeltaTime() );
            Cameras->Update( updateContext );
            SceneNodes->LateUpdate( updateContext );
            Cameras->LateUpdate( updateContext );
            LateUpdateKillcam( updateContext );
            // ME-215: a replay heatmap over the ground, in every view (the editor's scene view too).
            HeatmapOverlay::Get().Draw( *GameWorld );
            AudioThread->LateUpdate( updateContext );
#if !USING( ME_HEADLESS )
            ModelRenderer->LateUpdate( updateContext );
#endif
        }

        // Prepare commands after uploads and camera late updates: visibility and terrain
        // bounds use this frame's camera snapshot, including cameras moved in LateUpdate.
        {
            ME_FRAMEPROFILE_SCOPED( "ModelRenderer", ProfileCategory::Rendering );
            ME_STAT_SCOPE( "Render Prep" );
            // Terrain also streams its colliders: a server keeps that. Mesh, sprite and text
            // commands are for drawing, which a dedicated server doesn't (ME-286).
            Terrains->Update( updateContext );
#if !USING( ME_HEADLESS )
            ModelRenderer->Update( updateContext );
            // Only the presented world's prepares anything (RenderCore::SetPresented): a kept replay
            // world's between killcams only empties its commands, once.
            if( RenderCore* replay = m_killcam.GetKeptWorld() ? m_killcam.GetKeptWorld()->GetCore<RenderCore>() : nullptr )
            {
                replay->Update( updateContext );
            }
#endif
        }

        // Render
        {
            OPTICK_EVENT( "Render" );
            m_game->PreRender();
#if !USING( ME_EDITOR )
            EditorCamera.OutputSize = GetWindow()->GetSize();
#if USING( ME_IMGUI )
            // PLAY-10: ~ opens the developer console.
            DevConsole::Get().UpdateAndDraw( GetInput().WasKeyPressed( KeyCode::Tilde ) );
#if USING( ME_DEBUG_PANELS )
            // F4: the debug panels overlay, the panels any code registered (DebugPanels.h).
            DebugPanels::Get().UpdateAndDraw( GetInput().WasKeyPressed( KeyCode::F4 ) );
#endif
            // ME-316: the replay viewer's windows while Player --replay plays.
            m_netLaunch.DrawReplayControls( *Net );
            // NET-7: the Net Debugger (--net-debugger, console "net debugger") for a client session.
            m_netLaunch.DrawNetDebugger( *Net );
            if( CommandLine::Has( "--budget-hud" ) )
            {
                // Top right. ImGui positions are in screen space (multi-viewport), so offset from the window.
                ImGuiViewport* viewport = ImGui::GetMainViewport();
                HardwareBudget::Get().DrawOverlay( ImGui::GetForegroundDrawList( viewport ), viewport->Pos.x + viewport->Size.x - 10.f, viewport->Pos.y + 10.f, false, true );
            }
#endif
#if USING( ME_BASIC_PROFILER )
            if( m_debugOverlayVisible )
            {
                FrameProfile::GetInstance().Render( { GameWindow->GetClientPosition().x + 10.f, ( GameWindow->GetClientPosition().y + GameWindow->GetClientSize().y - FrameProfile::kMinProfilerSize - 10.f ) }, { GameWindow->GetClientSize().x - 20, (float)FrameProfile::kMinProfilerSize } );
            }
#endif
#endif
            ME_FRAMEPROFILE_START( "Render", ProfileCategory::Rendering );
            {
                ME_STAT_SCOPE( "Render Submit" );
                NewRenderer->Render( EditorCamera, m_frameRenderSettings );
            }
            {
                // What this frame waited for decides when the next one starts.
                FrameStats::RenderStats& renderStats = FrameStats::Get().GetRenderStats();
                FramePacer::Input pacing;
                pacing.Threaded = NewRenderer->IsThreaded();
                pacing.SubmitAge = renderStats.SubmitAgeMilliseconds;
                pacing.Work = renderStats.FrameWorkMilliseconds;
                pacing.Gpu = renderStats.GpuMilliseconds;
                pacing.BackendCpu = renderStats.BackendCpuMilliseconds;
                pacing.BackendBlocked = renderStats.BackendBlockedMilliseconds;
                pacing.VSync = NewRenderer->IsVSyncEnabled();
                m_framePacer.Update( pacing );
                renderStats.PacingDelayMilliseconds = m_framePacer.GetSleptMilliseconds();
                // --frame-pacing-ab N: the pacer off and on in turns of N frames, starting off, so
                // one run's frame log holds both (its latency columns only compare within a run).
                static const int s_pacingTurn = CommandLine::GetInt( "--frame-pacing-ab", 0 );
                if( s_pacingTurn > 0 )
                {
                    static const FramePacer::Mode s_pacedMode = m_framePacer.GetMode();
                    static int s_pacingFrame = 0;
                    m_framePacer.SetMode( ( s_pacingFrame++ / s_pacingTurn ) % 2 == 0 ? FramePacer::Mode::Off : s_pacedMode );
                }
            }
            ME_FRAMEPROFILE_STOP( "Render" );
            DebugDraw::EndFrame( updateContext.GetUnscaledDeltaTime() );
            m_game->PostRender();
        }
        Net->EndPresentation();
        FrameStats::Get().EndFrame( std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - frameStartTime ).count() );
        HardwareBudget::Get().Update();
        PlayerSettings::Get().Update();
        // WEB-14: the window's placement and mode, saved once they hold still, not only at exit.
        SaveUserStateWhenSettled();
        // Playtime, and a queued save-game load (it replaces the scene, so never mid-frame).
        SaveGames::Get().Update( updateContext.GetUnscaledDeltaTime() );
        LoadingScreen::Get().Update( updateContext.GetUnscaledDeltaTime() );

        if( m_automation.IsActive() )
        {
            const double frameMs = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - frameStartTime ).count();
            if( m_automation.OnFrameEnd( *NewRenderer, frameMs ) )
            {
                StopGame();
                return false;
            }
        }
        // A session that couldn't start, or a server whose last client went (--net-exit-when-empty).
        if( m_netLaunch.Update( *Net ) )
        {
            StopGame();
            return false;
        }

#if USING( ME_BASIC_PROFILER )
        // This makes the profiler overview data to be delayed for a frame, but takes the renderer into account.
        {
            static float fpsTime = 0;
            fpsTime += frameSeconds;
            if( fpsTime > 1.f )
            {
                FrameProfile::GetInstance().Dump();
                fpsTime -= 1.f;
            }
        }
#endif

#if USING( ME_BASIC_PROFILER )
        FrameProfile::GetInstance().End( frameSeconds );
#endif
        GetInput().PostUpdate();
#if USING ( ME_EDITOR )
        GetEditorInput().PostUpdate();
#endif
    }
    ResourceCache::GetInstance().Dump();

    if( !m_deferredSubsystemsStarted )
    {
        // After the first frame, so the window shows up without waiting for them.
        m_deferredSubsystemsStarted = true;
        GameWindow->InitDeferredSubsystems();
    }

    // The client's packet of unconfirmed commands, once a frame.
    Net->Flush( NetSeconds() );
    // WEB-14: what this frame wrote under user:// reaches the platform's storage (natively nothing to do).
    VFS::Get().FlushUserWrites();
    if( !m_hostPacesFrames )
    {
        LimitFrameRate( frameStartTime );
    }
    return true;
}


void Engine::EndRun()
{
    // The net report and goodbyes, while the world the session mirrors is still up.
    m_netLaunch.Shutdown( *Net, NetSeconds() );
    if( m_automation.IsActive() )
    {
        m_automation.Shutdown();
    }
#if !USING( ME_EDITOR ) && !USING( ME_HEADLESS )
    if( !m_windowModeFromCommandLine )
    {
        engineConfig.Mode = GameWindow->GetWindowMode();
        engineConfig.Display = GameWindow->GetDisplay();
    }
#endif
    Cook::WriteRecordingIfRequested();
#if !USING( ME_HEADLESS )
    // Window placement and the open scene are per-user state (never written by unattended runs,
    // nor by a dedicated server: it has no window, and shares the player's user root).
    engineConfig.SaveUserState();
#endif
    if( PlayerSettings::Get().IsDirty() )
    {
        PlayerSettings::Get().Save();
    }
    SaveGames::Get().WaitForWrites();
    VFS::Get().FlushUserWrites();
    Shutdown();
}


#if USING( ME_TOOLS )
void Engine::PollAssetChanges()
{
    // Slow cooks (shaders, textures, models) recompile in the background and land here.
    for( const std::string& reloaded : ResourceCache::GetInstance().PumpReimports() )
    {
        CLog::Log( CLog::LogType::Info, "Hot reloaded: " + reloaded );
    }
#if USING( ME_SCRIPTING )
    // ME-311: script hot reload pauses while this process's network session is live (a .cs edit
    // would rebuild in every local peer and change the schema the handshake checks); an edit made
    // meanwhile rebuilds once the session ends. ME-215: and while an offline session records (a
    // replay file holds one script schema: its header's).
    if( m_scriptReloadGate.Update( Net && Net->IsSchemaFixed() ) )
    {
        ScriptEngine::RequestReload();
    }
#endif
    std::vector<FileWatcher::Change> changes = m_assetWatcher.ConsumeChanges();
    if( changes.empty() )
    {
        return;
    }
    OPTICK_EVENT( "Engine::PollAssetChanges" );
    std::vector<std::string> paths;
    AssetsChangedEvent changedEvent;
    for( const FileWatcher::Change& change : changes )
    {
        changedEvent.Paths.push_back( change.FullPath );
        if( change.Type != FileWatcher::ChangeType::Removed )
        {
            paths.push_back( change.FullPath );
        }
        if( change.FullPath.size() > 7 && change.FullPath.compare( change.FullPath.size() - 7, 7, ".prefab" ) == 0 )
        {
            SceneSerializer::ClearPrefabCache();
        }
#if USING( ME_SCRIPTING )
        // Game scripts: rebuild in the background and hot reload them.
        if( change.FullPath.size() > 3 && change.FullPath.compare( change.FullPath.size() - 3, 3, ".cs" ) == 0 )
        {
            if( m_scriptReloadGate.OnScriptChanged() )
            {
                ScriptEngine::RequestReload();
            }
        }
#endif
    }
    // Editing a shader include or varying file reloads every shader built from it.
    Moonlight::ExpandShaderChanges( paths );
    for( const std::string& reloaded : ResourceCache::GetInstance().OnFilesChanged( paths ) )
    {
        CLog::Log( CLog::LogType::Info, "Hot reloaded: " + reloaded );
    }
    // MitchTree recipes regenerate: rebuild every instance (models hold raw geometry pointers, so
    // instances are rebuilt from a fresh resource rather than updated in place).
    for( const std::string& path : paths )
    {
        if( GameWorld && path.size() > 6 && path.compare( path.size() - 6, 6, ".mtree" ) == 0 )
        {
            Model::ReloadAll( *GameWorld, path );
            CLog::Log( CLog::LogType::Info, "Regenerated tree: " + path );
        }
    }
    changedEvent.Fire();
}
#endif


void Engine::Shutdown()
{
    OPTICK_EVENT( "Engine::Shutdown" );
#if USING( ME_TOOLS )
    m_assetWatcher.Stop();
#endif
    CLog::Log( CLog::LogType::Info, "Shutting down." );

    // A killcam's replay world goes first (its cores share the renderer and the scripts), kept or playing.
    m_killcam.Release();
    AudioThread->SetListenerWorld( nullptr );
    // Components get OnDisable/OnDestroy while every engine system is still alive.
    if( GameWorld )
    {
        GameWorld->Stop();
        GameWorld->Destroy();
    }
    if( AudioThread )
    {
        AudioThread->Shutdown();
    }
    // World-text glyph atlases hold GPU textures: free them while the renderer is alive.
    FontAtlas::ReleaseAll();
#if USING( ME_SCRIPTING )
    if( RmlUi )
    {
        RmlUi->ReleaseRml();
    }
    ScriptEngine::Shutdown();
#endif
    Gamepads::Get().CloseAll();

    // GPU teardown: drop the cached assets, then the renderer and bgfx. GPU objects released after
    // this (static caches, the game object) skip their handles (Moonlight::IsGpuAlive).
    ResourceCache::GetInstance().ReleaseAll();
#if USING( ME_IMGUI )
    if( ImGui::GetCurrentContext() && ImGui::GetIO().BackendPlatformUserData )
        ImGui_ImplSDL2_Shutdown();
#endif
    if( NewRenderer )
    {
        NewRenderer->Destroy();
    }

    // Background work still queued (a save or replay write) lands before the process goes; a heatmap
    // build (ME-215, possibly many replays long) stops instead.
    HeatmapOverlay::Get().Cancel();
    Jobs::BackgroundLane::GetUnstarted().Shutdown();
    Jobs::JobSystem::Get().Shutdown();
    CLog::GetInstance().Flush();
}


void Engine::LogThreadInventory()
{
    // ME-319: every thread the engine starts, bounded: the job workers (physical cores - 1), the
    // background lane and the resource loaders (hardware threads / 4 each, at most 4), and in tools
    // builds the reimport pool and the file watcher. Script Runtime Init (startup) and Script Build
    // (tools, hot reload) come and go but count towards the bound; FMOD, .NET and driver threads
    // aren't the engine's.
    const uint32_t workers = Jobs::JobSystem::Get().GetWorkerCount();
    const uint32_t background = Jobs::BackgroundLane::Get().GetThreadCount();
    const uint32_t loaders = ResourceCache::GetPoolThreadCount();
    if( Jobs::IsNoThreads() )
    {
        // ME-447: the engine starts no thread of its own; these read 0 (Jobs::ThreadMode.h).
        CLog::Log( CLog::LogType::Info, "Threads: main 1 only (no-threads mode): job workers " + std::to_string( workers ) + ", background " + std::to_string( background )
            + ", resource loaders " + std::to_string( loaders ) + ", render thread " + std::to_string( NewRenderer && NewRenderer->IsThreaded() ? 1 : 0 ) );
        return;
    }
    uint32_t total = 1 + workers + background + loaders;
    std::string line = "Threads: main 1, job workers " + std::to_string( workers ) + ", background " + std::to_string( background )
        + ", resource loaders " + std::to_string( loaders );
    if( NewRenderer && NewRenderer->IsThreaded() )
    {
        // Moonlight::RenderThread: bgfx's backend (graphics API calls and the present).
        total += 1;
        line += ", render thread 1";
    }
#if USING( ME_TOOLS )
    const uint32_t reimport = ResourceCache::GetPoolThreadCount();
    total += reimport + 1;
    line += ", reimport " + std::to_string( reimport ) + ", file watcher 1";
#endif
#if USING( ME_SCRIPTING )
    total += 1;
    line += ", script init 1";
#if USING( ME_TOOLS )
    total += 1;
    line += ", script build 1";
#endif
#endif
    line += " = " + std::to_string( total ) + " at most (" + std::to_string( std::thread::hardware_concurrency() ) + " hardware threads)";
    CLog::Log( CLog::LogType::Info, line );
}


void Engine::SaveUserStateWhenSettled()
{
#if !USING( ME_HEADLESS )
    // Twice a second is enough to catch a window that stopped moving, and keeps it off every frame.
    const auto now = std::chrono::steady_clock::now();
    if( now < m_nextUserStateCheck )
    {
        return;
    }
    m_nextUserStateCheck = now + std::chrono::milliseconds( 500 );
#if !USING( ME_EDITOR )
    // The window's mode and display are the player's choice unless --window-mode set them (as at exit).
    if( !m_windowModeFromCommandLine )
    {
        const WindowMode mode = GameWindow->GetWindowMode();
        const int display = GameWindow->GetDisplay();
        engineConfig.SaveUserStateIfSettled( &mode, &display );
        return;
    }
#endif
    engineConfig.SaveUserStateIfSettled();
#endif
}


double Engine::NetSeconds() const
{
    return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}


void Engine::LimitFrameRate( std::chrono::steady_clock::time_point frameStart )
{
    if( m_maxFrameRate <= 0.f )
    {
        return;
    }
    OPTICK_EVENT( "FrameRateLimit" );
    const auto frameEnd = frameStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>( std::chrono::duration<double>( 1.0 / m_maxFrameRate ) );
    // Sleep most of the remainder, then spin for precision.
    const auto sleepUntil = frameEnd - std::chrono::milliseconds( 1 );
    if( std::chrono::steady_clock::now() < sleepUntil )
    {
        std::this_thread::sleep_until( sleepUntil );
    }
    while( std::chrono::steady_clock::now() < frameEnd )
    {
        std::this_thread::yield();
    }
}


void Engine::SetTimeScale( float InTimeScale )
{
    m_timeScale = std::max( 0.f, InTimeScale );
}


void Engine::SetPaused( bool InPaused )
{
    m_isPaused = InPaused;
    m_stepRequested = false;
}


void Engine::StepFrame()
{
    m_stepRequested = true;
}


void Engine::SetFixedTimeStep( float InSeconds )
{
    m_fixedTimeStep = std::clamp( InSeconds, 1.f / 1000.f, 1.f / 5.f );
}


void Engine::SetMaxFrameRate( float InFramesPerSecond )
{
    m_maxFrameRate = std::max( 0.f, InFramesPerSecond );
}


void Engine::ApplyPlayerFrameLimits( bool InVSync, float InMaxFrameRate )
{
#if USING( ME_EDITOR ) || USING( ME_HEADLESS )
    // The editor has its own (the renderer's VSync checkbox); a server has no display to wait on.
    (void)InVSync;
    (void)InMaxFrameRate;
#else
    if( NewRenderer )
    {
        NewRenderer->SetVSyncEnabled( InVSync );
    }
    if( !CommandLine::Has( "--max-fps" ) )
    {
        SetMaxFrameRate( InMaxFrameRate > 0.f ? InMaxFrameRate : m_configuredMaxFrameRate );
    }
#endif
}


void Engine::ApplyPlayerLowLatency( const std::string& InMode )
{
    const bool boost = InMode == "Boost";
    const bool on = boost || InMode == "On";
    FramePacer::Mode mode = FramePacer::Mode::Off;
#if !USING( ME_EDITOR ) && !USING( ME_HEADLESS )
    // The editor draws its own windows around the game's frame and a server draws nothing:
    // neither is paced unless a run asks for it below.
    mode = on ? FramePacer::Mode::Full : ( NewRenderer && NewRenderer->IsThreaded() ? FramePacer::Mode::HandOff : FramePacer::Mode::Off );
#endif
    // --frame-pacing off | handoff | full: this run's mode, whatever the settings say (A/B runs).
    if( CommandLine::Has( "--frame-pacing" ) )
    {
        const std::string asked = CommandLine::GetString( "--frame-pacing" );
        if( asked == "off" ) mode = FramePacer::Mode::Off;
        else if( asked == "handoff" ) mode = FramePacer::Mode::HandOff;
        else if( asked == "full" ) mode = FramePacer::Mode::Full;
        else BRUH( "--frame-pacing: expected off, handoff or full" );
    }
    m_framePacer.SetMode( mode );
    if( NewRenderer )
    {
        // The driver's own mode (NVIDIA Reflex), where the backend has it.
        NewRenderer->SetLowLatencyMode( boost ? LowLatencyMode::Boost : ( on ? LowLatencyMode::On : LowLatencyMode::Off ) );
    }
}


BGFXRenderer& Engine::GetRenderer() const
{
    return *NewRenderer;
}

std::weak_ptr<World> Engine::GetWorld() const
{
    return GameWorld;
}


Camera* Engine::GetMainCamera() const
{
    return Camera::GetMain( GameWorld.get() );
}

const bool Engine::IsInitialized() const
{
    return m_isInitialized;
}

bool Engine::IsRunning() const
{
    return true;
}

void Engine::Quit( bool InForce )
{
    m_forceQuit = m_forceQuit || InForce;
    GameWindow->Exit();
}

IWindow* Engine::GetWindow()
{
    return GameWindow;
}

Game* Engine::GetGame() const
{
    return m_game;
}

EngineConfig& Engine::GetConfig()
{
    return engineConfig;
}

Input& Engine::GetInput()
{
    return m_input;
}

Jobs::JobSystem& Engine::GetJobSystem()
{
    return Jobs::JobSystem::Get();
}


void Engine::LoadScene( const std::string& SceneFile )
{
    LoadSceneInternal( SceneFile, nullptr );
}


void Engine::LoadSceneFromData( const json& InData, const std::string& InFilePath )
{
    LoadSceneInternal( InFilePath, &InData );
}


uint16_t Engine::LoadSceneAdditive( const std::string& InPath, bool InAsync )
{
    if( InAsync )
    {
        return m_sceneStreaming.LoadAsync( InPath );
    }
    const uint16_t id = m_sceneStreaming.Load( *GameWorld, InPath );
    if( id != 0 )
    {
        AdditiveSceneEvent loadedEvent;
        loadedEvent.SceneId = id;
        loadedEvent.Path = InPath;
        loadedEvent.Fire();
    }
    return id;
}


bool Engine::UnloadAdditiveScene( uint16_t InSceneId )
{
    const std::string path = m_sceneStreaming.GetPath( InSceneId );
    const bool wasLoaded = m_sceneStreaming.GetState( InSceneId ) == SceneStreaming::State::Loaded;
    if( !m_sceneStreaming.Unload( *GameWorld, InSceneId ) )
    {
        return false;
    }
    if( wasLoaded )
    {
        AdditiveSceneEvent unloadedEvent;
        unloadedEvent.SceneId = InSceneId;
        unloadedEvent.Path = path;
        unloadedEvent.Loaded = false;
        unloadedEvent.Fire();
    }
    return true;
}


std::string Engine::GetEntityScenePath( const Entity& InEntity ) const
{
    const uint16_t sceneId = GameWorld ? GameWorld->GetEntityScene( InEntity.GetId() ) : 0;
    if( sceneId != 0 )
    {
        return m_sceneStreaming.GetPath( sceneId );
    }
    return CurrentScene ? CurrentScene->FilePath.GetLocalPathString() : std::string();
}


void Engine::LoadSceneInternal( const std::string& SceneFile, const json* InData )
{
    OPTICK_EVENT( "Engine::LoadScene" );
    // A killcam of the old scene can't play on, and the kept replay world is the old scene's (and shares
    // the mesh cache cleared below): it goes, and the next scene's is built for it (ME-343). The game
    // world is presented again now, not at the next UpdateKillcam: nothing may keep pointing into the
    // replay world that just went.
    m_killcam.Release();
    AudioThread->SetListenerWorld( nullptr );
    Cameras->SetPresented( true );
    ModelRenderer->SetPresented( true );
    // The next scene's file is read ahead for its killcams (UpdateKillcam), not this one's.
    m_killcamLevelPath.clear();
    m_killcamLevelRead = std::future<json>();
    m_killcamLevel = json();
    Cameras->Init();
    if( CurrentScene )
    {
        OPTICK_EVENT( "Engine::LoadScene::UnloadPrevious" );
        CurrentScene->UnLoad();
        delete CurrentScene;
        CurrentScene = nullptr;
    }

    {
        OPTICK_EVENT( "Engine::LoadScene::WorldUnload" );
        m_sceneStreaming.Reset();
        GameWorld->Unload();
    }
    SceneNodes->Init();
    CurrentScene = new Scene( SceneFile );
    if( InData )
    {
        CurrentScene->PreloadedData = *InData;
    }

    {
        OPTICK_EVENT( "Engine::LoadScene::ParseJSON" );
        if( !CurrentScene->Load( GameWorld ) && !CurrentScene->IsNewScene() && !InData )
        {
            ME_ASSERT_MSG( false, "Failed to load scene." );
        }
    }

#if USING( ME_SCRIPTING )
    ScriptEngine::SetWorld( GetWorld() );
#endif

    GameWorld->AddCore<RmlUiCore>(*RmlUi);

    GameWorld->Simulate();

    SceneLoadedEvent evt;
    evt.LoadedScene = CurrentScene;
    evt.Fire();
    // ME-215: a heatmap over the world finds this scene's ground again (the world is the same object).
    HeatmapOverlay::Get().OnSceneLoaded( CurrentScene->FilePath.GetLocalPathString() );

#if !USING( ME_EDITOR )
    GameWorld->Simulate();
    GameWorld->Start();
#endif
}

bool Engine::PopulateKillcamWorld( KillcamPlayer::ReplayWorld& InReplay, std::string& OutError )
{
    OPTICK_EVENT( "Engine::PopulateKillcamWorld" );
    ME_STAT_SCOPE( "Killcam Populate" );
    if( !CurrentScene || CurrentScene->IsNewScene() )
    {
        OutError = "there's no scene file to play it in";
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    World& world = *InReplay.Instance;
    // Its own presentation cores (the renderer's caches are shared, so they never clear them): the
    // scene graph, cameras and render prep, and [ReplayWorld] scripts.
    auto add = [&]( auto InCore ) -> decltype( *InCore )& {
        auto& core = *InCore;
        InReplay.Cores.push_back( std::move( InCore ) );
        world.AddCore( core );
        return core;
    };
    add( std::make_unique<SceneCore>() );
#if !USING( ME_HEADLESS )
    add( std::make_unique<CameraCore>() );
    auto render = std::make_unique<RenderCore>();
    render->SetSharesRenderer( true );
    add( std::move( render ) );
#endif
#if USING( ME_SCRIPTING )
    if( Scripts )
    {
        auto scripts = std::make_unique<ScriptCore>();
        scripts->SetPresentationOnly( true );
        add( std::move( scripts ) );
        InReplay.Net->SetScriptGlue( MakeScriptNetGlue() );
    }
#endif
    // The game world's scene again: its placed networked entities must be the recording's. Its file was
    // read and parsed once, on the background lane, when the session went live (UpdateKillcam); a copy
    // of that is loaded (waiting on the read only if a death beat it), else the file is read now.
    const std::string path = CurrentScene->FilePath.GetLocalPathString();
    Scene scene( path );
    bool readAhead = false;
    if( path == m_killcamLevelPath )
    {
        if( m_killcamLevelRead.valid() )
        {
            m_killcamLevel = m_killcamLevelRead.get();
        }
        if( !m_killcamLevel.is_null() )
        {
            scene.PreloadedData = m_killcamLevel;
            readAhead = true;
        }
    }
    if( !scene.Load( InReplay.Instance, false ) )
    {
        OutError = "its scene (" + path + ") didn't load";
        return false;
    }
    CLog::Log( CLog::LogType::Info, "Net: killcam world: " + path + ( readAhead ? " (read ahead)" : " (read now)" ) + ", " + std::to_string( world.GetEntityCount() )
        + " entities in " + std::to_string( static_cast<int>( std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count() ) ) + " ms" );
    return true;
}


void Engine::UpdateKillcam( const UpdateContext& InContext )
{
    OPTICK_EVENT( "Engine::UpdateKillcam" );
    // A client session's scene file, read and parsed on the background lane once, so a death only
    // builds its killcam's replay world (PopulateKillcamWorld) instead of reading the file too.
    if( m_killcam.GetSettings().AutoPlay && Net->GetClient() && Net->IsSessionLive() && CurrentScene && !CurrentScene->IsNewScene() )
    {
        const std::string path = CurrentScene->FilePath.GetLocalPathString();
        if( path != m_killcamLevelPath )
        {
            m_killcamLevelPath = path;
            m_killcamLevel = json();
            m_killcamLevelRead = Jobs::BackgroundLane::Get().Submit( "Killcam Scene Read", [path]() { return SceneStreaming::ReadScene( path ); } );
        }
        // ME-343: once the read has landed, the replay world is built (on a frame with no death in it) and kept for
        // the session's killcams; a death before then builds it. Prepare builds once a session: a world thrown away
        // later is the next killcam's to build, never a frame of live play's.
        else if( !m_killcam.GetKeptWorld() && !m_killcam.IsPlaying()
            && ( !m_killcamLevelRead.valid() || m_killcamLevelRead.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready ) )
        {
            ME_STAT_SCOPE( "Killcam Populate" );
            m_killcam.Prepare( *GameWorld );
        }
    }
    m_killcam.Update( *GameWorld, InContext.GetDeltaTime() );
    World* replay = m_killcam.GetWorld();
    // A kept replay world between killcams is off screen: its cameras neither main nor rendering, its meshes out.
    if( World* kept = m_killcam.GetKeptWorld() )
    {
        if( CameraCore* cameras = kept->GetCore<CameraCore>() )
        {
            cameras->SetPresented( replay != nullptr );
        }
        if( RenderCore* render = kept->GetCore<RenderCore>() )
        {
            render->SetPresented( replay != nullptr );
        }
    }
    if( replay )
    {
        // Its [ReplayWorld] scripts present it (ScriptCore::SetPresentationOnly).
        if( ScriptCore* scripts = replay->GetCore<ScriptCore>() )
        {
            scripts->Update( InContext );
            scripts->LateUpdate( InContext );
            replay->Simulate();
        }
    }
    // One world on screen a frame: the replay world's cameras and meshes while it plays, else the game
    // world's. The audio listener follows; the game world's sounds and UI stay.
    Cameras->SetPresented( replay == nullptr );
    ModelRenderer->SetPresented( replay == nullptr );
    AudioThread->SetListenerWorld( replay );

    // --killcam-capture: what the screen shows that far into the first killcam (every killcam's, a file each,
    // when the path has "{id}"), or at (before) the kill as the killer saw it: its tick at the death tick.
    const KillcamPlayer::Status& status = m_killcam.GetStatus();
    const size_t idAt = m_killcamCapturePath.find( "{id}" );
    const bool due = m_killcamCaptureAtKill ? status.HasView && status.KillerTick >= static_cast<double>( status.DeathTick ) + m_killcamCaptureAt * status.TickRate
                                            : status.Elapsed >= m_killcamCaptureAt;
    if( replay && !m_killcamCapturePath.empty() && status.Id != m_killcamCapturedId && ( m_killcamCapturedId == 0 || idAt != std::string::npos ) && due )
    {
        m_killcamCapturedId = status.Id;
        std::string path = m_killcamCapturePath;
        if( idAt != std::string::npos )
        {
            path.replace( idAt, 4, std::to_string( status.Id ) );
        }
        NewRenderer->RequestScreenshot( path );
        std::ostringstream line;
        line.precision( 2 );
        line << std::fixed << "Net: killcam " << status.Id << " capture at tick " << status.Tick << " (" << status.Elapsed << " s in): the replay world presented";
        const std::string view = m_killcam.DescribeView();
        if( !view.empty() )
        {
            line << ", " << view;
        }
        line << " -> " << path;
        CLog::Log( CLog::LogType::Info, line.str() );
    }
}


void Engine::LateUpdateKillcam( const UpdateContext& InContext )
{
    // A kept replay world's cameras update between killcams too, off screen (CameraCore::SetPresented).
    World* kept = m_killcam.GetKeptWorld();
    CameraCore* cameras = kept ? kept->GetCore<CameraCore>() : nullptr;
    if( !cameras )
    {
        return;
    }
    cameras->LateUpdate( InContext );
    World* replay = m_killcam.GetWorld();
    if( !replay )
    {
        return;
    }
    // The game's UI (RmlUi composites onto the game world's main camera) over the killcam.
    Camera* live = Camera::GetMain( GameWorld.get() );
    Camera* shown = Camera::GetMain( replay );
    CommandCache<Moonlight::CameraData>& cache = NewRenderer->GetCameraCache();
    Moonlight::CameraData* from = live ? cache.Get( live->GetCameraId() ) : nullptr;
    Moonlight::CameraData* to = shown ? cache.Get( shown->GetCameraId() ) : nullptr;
    if( from && to )
    {
        to->RmlTexture = from->RmlTexture;
    }
}

#if USING( ME_EDITOR )

Input& Engine::GetEditorInput()
{
    return m_editorInput;
}

#endif

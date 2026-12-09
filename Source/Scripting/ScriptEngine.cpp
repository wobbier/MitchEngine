#include "PCH.h"
#include <Profiling/ThreadName.h>
#include "ScriptEngine.h"
#include "ScriptHost.h"
#include "Engine/QuitSignals.h"

#if USING( ME_SCRIPTING )

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <thread>
#include "CLog.h"
#include "Core/CommandLine.h"
#include "Engine/Project.h"
#include "VFS/VFS.h"
#include "Generated/ScriptEngineAPI.generated.h"
#include "Generated/ScriptBridgeAPI.generated.h"
#include "Mods/Mods.h"
#include "Core/WorkStatus.h"
#if !USING( ME_PLATFORM_WINDOWS )
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

// per-domain binding registrars
#include "Bindings/BindingContext.h"
#include "Bindings/Entity.bindings.h"
#include "Bindings/ImGui.bindings.h"
#include "Bindings/Components/Transform.bindings.h"
#include "Bindings/Components/Camera.bindings.h"
#include "Bindings/Systems/World.bindings.h"
#include "Bindings/Systems/Input.bindings.h"
#include "Bindings/Systems/Gameplay.bindings.h"
#include "Bindings/Systems/Navigation.bindings.h"
#include "Bindings/Systems/UIModel.bindings.h"
#include "Bindings/Systems/Settings.bindings.h"
#include "Bindings/Systems/SaveGame.bindings.h"
#include "Bindings/Systems/Localization.bindings.h"
#include "Bindings/Systems/Asset.bindings.h"
#include "Bindings/Systems/Query.bindings.h"
#include "Bindings/Systems/Net.bindings.h"

namespace fs = std::filesystem;


static ScriptHost gScriptHost;


static void Eng_Log( const uint8_t* inMsg ) noexcept
{
    DBG( "{}", reinterpret_cast<const char*>( inMsg ) );
}
static float Eng_GetTime() noexcept
{
    // Seconds since the scripting runtime started (wall clock).
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<float>( std::chrono::steady_clock::now() - start ).count();
}


// The managed entry points: generated from ScriptBridge.def and filled in one call (ME-299).
static ScriptBridgeAPI gDotnetAPI;
static uint32_t gReloadGeneration = 0;

static bool LoadAPI( ScriptHost& inHost, const std::string& inCoreDll, ScriptBridgeAPI& outApi )
{
    int ( *getBridge )( ScriptBridgeAPI*, int, uint64_t ) = nullptr;
    if( !inHost.LoadFunction( inCoreDll, "ScriptCore.ScriptBridge, ScriptCore", "GetBridge", (void**)&getBridge ) || !getBridge )
    {
        YIKES( "ScriptCore.dll has no ScriptBridge.GetBridge (older than the engine?): rebuild ScriptCore" );
        return false;
    }
    const int result = getBridge( &outApi, static_cast<int>( sizeof( ScriptBridgeAPI ) ), kScriptBridgeAPIHash );
    if( result == -1 )
    {
        YIKES_NEW( "Script bridge mismatch: the engine was built against ScriptBridge.def {:016X} and ScriptCore.dll against another; rebuild ScriptCore (Engine/Tools/GenerateScriptAPI.py)", kScriptBridgeAPIHash );
    }
    else if( result != 0 )
    {
        YIKES( "ScriptCore.dll's ScriptBridgeAPI doesn't match the engine's (size): rebuild ScriptCore" );
    }
    return result == 0;
}

namespace
{
    bool gAvailable = false;
    std::string gGameDll;

    // Startup: StartInitAsync runs the runtime start on gInitThread; Init joins it. Either way the
    // start runs once and later calls return its result.
    std::thread gInitThread;
    std::mutex gInitMutex;
    int gInitResult = -1;   // -1 = not started

    // The last script build failed (Play waits until the scripts compile).
    std::atomic<bool> gHasBuildErrors{ false };
    // Its diagnostics (the startup build reports from the init thread, so behind a lock).
    std::mutex gDiagnosticsMutex;
    std::vector<ScriptEngine::BuildDiagnostic> gBuildDiagnostics;

#if USING( ME_TOOLS )
    void SetBuildDiagnostics( std::vector<ScriptEngine::BuildDiagnostic> InDiagnostics )
    {
        std::lock_guard<std::mutex> lock( gDiagnosticsMutex );
        gBuildDiagnostics = std::move( InDiagnostics );
    }


    // Logs each diagnostic as its own entry, "Assets/File.cs:line:col: error CODE: text", so the Log
    // panel shows and opens every one. Returns the number of errors; the summary line is the caller's.
    int LogBuildDiagnostics( const std::string& InOutput )
    {
        int errors = 0;
        std::vector<ScriptEngine::BuildDiagnostic> diagnostics = ScriptEngine::ParseBuildDiagnostics( InOutput, fs::current_path().generic_string() );
        for( const ScriptEngine::BuildDiagnostic& diagnostic : diagnostics )
        {
            const std::string text = diagnostic.File + ":" + std::to_string( diagnostic.Line ) + ":" + std::to_string( diagnostic.Column ) + ": "
                + ( diagnostic.IsError ? "error " : "warning " ) + diagnostic.Code + ": " + diagnostic.Message;
            CLog::Log( diagnostic.IsError ? CLog::LogType::Error : CLog::LogType::Warning, text );
            errors += diagnostic.IsError ? 1 : 0;
        }
        SetBuildDiagnostics( std::move( diagnostics ) );
        return errors;
    }


    // A failed build's report: each diagnostic, then a summary (the raw output when nothing parsed).
    void ReportBuildFailure( const std::string& InOutput, const std::string& InWhat )
    {
        gHasBuildErrors = true;
        const int errors = LogBuildDiagnostics( InOutput );
        if( errors > 0 )
        {
            CLog::Log( CLog::LogType::Error, "Scripts: " + InWhat + " (" + std::to_string( errors ) + ( errors == 1 ? " error" : " errors" ) + ", listed above)" );
        }
        else
        {
            CLog::Log( CLog::LogType::Error, "Scripts: " + InWhat + "\n" + InOutput );
        }
    }
#endif

    // Hot reload: a rebuild runs on a worker thread; the swap happens on the main thread.
    std::thread gBuildThread;
    std::atomic<bool> gBuildRunning{ false };
    std::atomic<bool> gBuildDone{ false };
#if USING( ME_TOOLS )
    bool gBuildSucceeded = false;
    bool gReloadQueued = false;
    // ME-311: the inspector's button asked (RequestReload( true )): its build swaps in even while
    // PollReload is told to hold builds (a network session); cleared once it has.
    bool gExplicitReload = false;
    bool gHeldBuildLogged = false;
#endif
    std::mutex gBuildMutex;
    std::string gBuildLog;

#if USING( ME_TOOLS )
    const char* BuildConfiguration()
    {
#if USING( ME_DEBUG )
        return "Debug";
#else
        return "Release";
#endif
    }


    // The running executable's name ("Havana", "Player").
    std::string ExecutableStem()
    {
        const std::vector<std::string>& args = CommandLine::GetArgs();
        const std::string stem = args.empty() ? std::string() : fs::path( args[0] ).stem().string();
        return stem.empty() ? std::string( "Game" ) : stem;
    }


    // A headless (dedicated server) build shares its executable's name with the game build, and
    // both run at once on one machine (a server and its clients): it builds into folders of its
    // own, so neither dotnet build writes over the other's.
    const char* BuildFlavour()
    {
#if USING( ME_HEADLESS )
        return "-Server";
#else
        return "";
#endif
    }
#endif


    // One script build at a time per project, across processes (ME-311). Every tools process of a
    // project writes .tmp/MitchEngine.props and a shared dotnet artifacts folder, and sibling
    // clients one output folder: peers building at once (clients whose session ended together,
    // clients started together) collide. Held for the whole dotnet build; released on exit or crash.
    class ScriptBuildLock
    {
    public:
        explicit ScriptBuildLock( const std::string& InPath )
        {
#if USING( ME_PLATFORM_WINDOWS )
            // Not inherited (no SECURITY_ATTRIBUTES), so dotnet's lingering build servers don't hold it.
            m_handle = CreateFileA( InPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
            if( m_handle == INVALID_HANDLE_VALUE )
            {
                return;
            }
            OVERLAPPED overlapped{};
            if( LockFileEx( m_handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped ) )
            {
                m_locked = true;
                return;
            }
            m_contended = true;
            CLog::Log( CLog::LogType::Info, "Scripts: waiting for another process's script build" );
            OVERLAPPED wait{};
            m_locked = LockFileEx( m_handle, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &wait ) != 0;
#else
            // O_CLOEXEC: dotnet (popen) and its lingering build servers mustn't inherit the lock.
            m_fd = open( InPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644 );
            if( m_fd < 0 )
            {
                return;
            }
            if( flock( m_fd, LOCK_EX | LOCK_NB ) == 0 )
            {
                m_locked = true;
                return;
            }
            m_contended = true;
            CLog::Log( CLog::LogType::Info, "Scripts: waiting for another process's script build" );
            int result = 0;
            do
            {
                result = flock( m_fd, LOCK_EX );
            } while( result != 0 && errno == EINTR );
            m_locked = result == 0;
#endif
        }

        ~ScriptBuildLock()
        {
#if USING( ME_PLATFORM_WINDOWS )
            if( m_handle != INVALID_HANDLE_VALUE )
            {
                if( m_locked )
                {
                    OVERLAPPED overlapped{};
                    UnlockFileEx( m_handle, 0, 1, 0, &overlapped );
                }
                CloseHandle( m_handle );
            }
#else
            if( m_fd >= 0 )
            {
                if( m_locked )
                {
                    flock( m_fd, LOCK_UN );
                }
                close( m_fd );
            }
#endif
        }

        ScriptBuildLock( const ScriptBuildLock& ) = delete;
        ScriptBuildLock& operator=( const ScriptBuildLock& ) = delete;

        // Another process held it when this one asked (and this one waited for it).
        bool WasContended() const { return m_contended; }

    private:
#if USING( ME_PLATFORM_WINDOWS )
        HANDLE m_handle = INVALID_HANDLE_VALUE;
#else
        int m_fd = -1;
#endif
        bool m_locked = false;
        bool m_contended = false;
    };


    // A shared executable's script folder records the engine it built against, so a project opened
    // by another checkout's editor rebuilds instead of loading a ScriptCore it can't talk to.
    constexpr const char* kEngineStamp = "Engine.stamp";


    std::string FindRuntimeConfig( const std::string& InAssemblyDir )
    {
        for( const std::string& candidate : { InAssemblyDir + "ScriptCore.runtimeconfig.json", Project::GetExecutableDirectory() + "ScriptCore.runtimeconfig.json",
                                              std::string( "ScriptCore.runtimeconfig.json" ), Project::GetEngineRoot() + "/Source/Scripting/ScriptCore.runtimeconfig.json" } )
        {
            std::error_code error;
            if( fs::exists( candidate, error ) )
            {
                return candidate;
            }
        }
        return "ScriptCore.runtimeconfig.json";
    }


    fs::file_time_type NewestSource( const std::vector<std::string>& InRoots )
    {
        fs::file_time_type newest = fs::file_time_type::min();
        for( const std::string& root : InRoots )
        {
            std::error_code error;
            if( fs::is_regular_file( root, error ) )
            {
                newest = std::max( newest, fs::last_write_time( root, error ) );
                continue;
            }
            for( fs::recursive_directory_iterator it( root, fs::directory_options::skip_permission_denied, error ), end; !error && it != end; it.increment( error ) )
            {
                const fs::path& path = it->path();
                if( path.extension() == ".cs" || path.extension() == ".csproj" )
                {
                    newest = std::max( newest, fs::last_write_time( path, error ) );
                }
            }
        }
        return newest;
    }


    const std::vector<std::string>& ScriptSources()
    {
        static const std::vector<std::string> sources = { "Assets", Project::GetEngineRoot() + "/Modules/ScriptCore/Source", ScriptEngine::kScriptProject, Project::GetEngineRoot() + "/Modules/ScriptCore/ScriptCore.csproj" };
        return sources;
    }
}


std::string ScriptEngine::GetAssemblyDirectory()
{
#if USING( ME_TOOLS )
    // A shared editor or Player (another checkout's build, an install) builds each project's
    // scripts into the project, so projects never overwrite each other's assemblies.
    std::error_code error;
    if( fs::exists( kScriptProject, error ) && !Project::IsExecutableInProject() )
    {
        // A folder per executable and configuration, since the editor and the Player can run the
        // project at once (as a project's own builds do from their .build/<config>/ folders), and
        // the dedicated server's own (<Exe>-Server-<Config>).
        return Project::GetRoot() + "/.tmp/Scripts/" + ExecutableStem() + BuildFlavour() + "-" + BuildConfiguration() + "/";
    }
#endif
    return Project::GetExecutableDirectory();
}


bool ScriptEngine::NeedsBuild()
{
    std::error_code error;
    if( !fs::exists( kScriptProject, error ) )
    {
        return false;   // no command-line project (Visual Studio builds the assemblies)
    }
    const std::string assemblyDir = GetAssemblyDirectory();
    const fs::path gameDll = assemblyDir + "Game.Script.dll";
    if( !fs::exists( gameDll, error ) )
    {
        return true;
    }
    if( assemblyDir != Project::GetExecutableDirectory() )
    {
        std::string stamp;
        if( !VFS::Get().ReadText( Path( assemblyDir + kEngineStamp, true ), stamp ) || stamp != Project::GetEngineRoot() )
        {
            return true;
        }
    }
    return NewestSource( ScriptSources() ) > fs::last_write_time( gameDll, error );
}


void ScriptEngine::WriteEngineProps()
{
    std::error_code error;
    const fs::path props = fs::path( Project::GetRoot() ) / ".tmp" / "MitchEngine.props";
    if( Project::HasEmbeddedEngine() )
    {
        // The project's own Engine/ is the script project's default; a props file another checkout's
        // editor or Player left behind would point IDE builds at that engine (ME-490).
        fs::remove( props, error );
        return;
    }
    fs::create_directories( props.parent_path(), error );
    std::ofstream stream( props, std::ios::trunc );
    stream << "<Project>\n  <!-- Written by the engine: the engine this project builds its scripts against. -->\n"
           << "  <PropertyGroup>\n    <MitchEngineDir>" << Project::GetEngineRoot() << "/</MitchEngineDir>\n  </PropertyGroup>\n</Project>\n";
}


bool ScriptEngine::BuildScripts( std::string* OutLog )
{
#if USING( ME_TOOLS ) && USING( ME_PROCESSES )
    std::error_code error;
    if( !fs::exists( kScriptProject, error ) )
    {
        return false;
    }
    // ME-311: take turns with the project's other processes. One that waited and finds its own
    // output already newer than the sources (a sibling client built the same folder) loads that.
    fs::create_directories( ".tmp", error );
    ScriptBuildLock buildLock( ".tmp/ScriptBuild.lock" );
    if( buildLock.WasContended() && !NeedsBuild() )
    {
        CLog::Log( CLog::LogType::Info, "Scripts: another process built them meanwhile; not building again" );
        if( OutLog )
        {
            OutLog->clear();
        }
        return true;
    }
    std::string outputDir = GetAssemblyDirectory();
    if( !outputDir.empty() && ( outputDir.back() == '/' || outputDir.back() == '\\' ) )
    {
        outputDir.pop_back();
    }
    // The script project finds ScriptCore through MitchEngineDir (default: the project's Engine/).
    // An engine outside the project is passed in, and written where IDEs pick it up too.
    const std::string engineDir = Project::GetEngineRoot() + "/";
    WriteEngineProps();
    // --artifacts-path keeps bin/obj out of the source tree (a headless build's apart: it may
    // build while a client does).
    const std::string command = std::string( "dotnet build \"" ) + kScriptProject + "\" -c " + BuildConfiguration() + " -o \"" + outputDir + "\" -p:MitchEngineDir=\"" + engineDir
        + "\" --artifacts-path .tmp/dotnet" + BuildFlavour() + " --nologo -v q -clp:NoSummary 2>&1";
    std::string output;
#if USING( ME_PLATFORM_WINDOWS )
    FILE* pipe = _popen( command.c_str(), "r" );
#else
    FILE* pipe = popen( command.c_str(), "r" );
#endif
    if( !pipe )
    {
        if( OutLog )
        {
            *OutLog = "could not run dotnet";
        }
        return false;
    }
    char buffer[512];
    while( fgets( buffer, sizeof( buffer ), pipe ) )
    {
        output += buffer;
    }
#if USING( ME_PLATFORM_WINDOWS )
    const int status = _pclose( pipe );
#else
    const int status = pclose( pipe );
#endif
    if( OutLog )
    {
        *OutLog = output;
    }
    if( status == 0 && outputDir + "/" != Project::GetExecutableDirectory() )
    {
        std::ofstream( outputDir + "/" + kEngineStamp, std::ios::trunc ) << Project::GetEngineRoot();
    }
    return status == 0;
#elif USING( ME_TOOLS )
    // Building scripts runs dotnet as a child process, which this build cannot start.
    static const char* kNoProcesses = "Scripts: not building them: this build cannot start processes (ME_PROCESSES is off), so it cannot run dotnet; build them with a build that can, or ship them prebuilt";
    CLog::Log( CLog::LogType::Warning, kNoProcesses );
    if( OutLog )
    {
        *OutLog = kNoProcesses;
    }
    return false;
#else
    return false;
#endif
}


// Starts .NET and loads the script assemblies (Init's body). Safe on a worker thread: nothing in
// it touches engine state, and the managed side keeps no thread affinity.
static int StartRuntime()
{
    if( gScriptHost.IsInitialized() )
    {
        DBG( "dotnet already up, skipping reinit" );
        return 0;
    }

    const std::string exeDir = Project::GetExecutableDirectory();
    const std::string assemblyDir = ScriptEngine::GetAssemblyDirectory();
    const std::string coreDll = assemblyDir + "ScriptCore.dll";
    gGameDll = assemblyDir + "Game.Script.dll";

#if USING( ME_TOOLS )
    // Tools builds compile the scripts when they're missing or older than their sources.
    if( ScriptEngine::NeedsBuild() )
    {
        CLog::Log( CLog::LogType::Info, "Scripts: building " + std::string( ScriptEngine::kScriptProject ) );
        std::string log;
        if( !ScriptEngine::BuildScripts( &log ) )
        {
            ReportBuildFailure( log, "build failed" );
        }
    }
#endif

    std::error_code error;
    if( !fs::exists( coreDll, error ) || !fs::exists( gGameDll, error ) )
    {
        BRUH( "Scripts: no ScriptCore.dll / Game.Script.dll in " + assemblyDir + "; scripting is off" );
        return 1;
    }

    // Build Game ships a private .NET install next to the executable (Docs/Building.md), so
    // players need none; without one the system's is used.
    std::string dotnetRoot = exeDir + "dotnet";
    if( !fs::is_directory( dotnetRoot + "/host/fxr", error ) )
    {
        dotnetRoot.clear();
    }
    if( !gScriptHost.Init( FindRuntimeConfig( assemblyDir ), dotnetRoot ) )
    {
        YIKES( "failed to init .NET runtime, scripting is dead" );
        return 1;
    }

    if( !LoadAPI( gScriptHost, coreDll, gDotnetAPI ) )
    {
        YIKES( "failed to load ScriptBridge API" );
        return 1;
    }

    // bind the engine side before any script can call into it
    ScriptEngineAPI engineApi{};
    engineApi.Log = Eng_Log;
    engineApi.GetTime = Eng_GetTime;
    Register_EntityBindings( engineApi );
    Register_TransformBindings( engineApi );
    Register_CameraBindings( engineApi );
    Register_ImGuiBindings( engineApi );
    Register_InputBindings( engineApi );
    Register_WorldBindings( engineApi );
    Register_GameplayBindings( engineApi );
    Register_NavigationBindings( engineApi );
    Register_UIModelBindings( engineApi );
    Register_SettingsBindings( engineApi );
    Register_SaveGameBindings( engineApi );
    Register_LocalizationBindings( engineApi );
    Register_AssetBindings( engineApi );
    Register_QueryBindings( engineApi );
    Register_NetBindings( engineApi );

    // Every slot of the generated table must be filled, or a script call would jump to null.
    static_assert( sizeof( ScriptEngineAPI ) % sizeof( void* ) == 0, "ScriptEngineAPI holds only function pointers" );
    const void* const* slots = reinterpret_cast<const void* const*>( &engineApi );
    for( size_t slot = 0; slot < sizeof( ScriptEngineAPI ) / sizeof( void* ); ++slot )
    {
        if( !slots[slot] )
        {
            YIKES_NEW( "Script API slot {} has no binding (see Source/Scripting/ScriptAPI.def)", slot );
            return 1;
        }
    }
    // Same manifest on both sides? A stale ScriptCore.dll beside a newer executable would otherwise
    // call slots with the wrong signatures (ME-298).
    uint64_t managedHash = 0;
    gDotnetAPI.GetEngineAPIHash( &managedHash );
    if( managedHash != kScriptEngineAPIHash )
    {
        YIKES_NEW( "Script API mismatch: the engine was built against {:016X}, ScriptCore.dll against {:016X}; rebuild ScriptCore (Engine/Tools/GenerateScriptAPI.py)", kScriptEngineAPIHash, managedHash );
        return 1;
    }
    if( gDotnetAPI.SetEngineAPI( &engineApi, sizeof( engineApi ) ) != 0 )
    {
        YIKES( "C# rejected our engine API (size or struct layout mismatch: see the [ScriptBridge] line above)" );
        return 1;
    }

    if( gDotnetAPI.LoadGameAssembly( reinterpret_cast<const uint8_t*>( gGameDll.c_str() ) ) != 0 )
    {
        YIKES_NEW( "failed to load game scripts from {}", gGameDll );
        return 1;
    }
    gAvailable = true;
    int scriptCount = gDotnetAPI.GetScriptCount();
    DBG( "dotnet ready: {} script(s) available", scriptCount );

    return 0;
}


void ScriptEngine::StartInitAsync()
{
    std::lock_guard<std::mutex> lock( gInitMutex );
    // The no-threads mode (Jobs::IsNoThreads) starts no init thread: Init starts the runtime itself.
    if( gInitResult >= 0 || gInitThread.joinable() || Jobs::IsNoThreads() )
    {
        return;
    }
    gInitThread = std::thread( []() {
        ME_PROFILE_THREAD( "Script Runtime Init" );
        OPTICK_EVENT( "ScriptEngine::StartRuntime" );
        const int result = StartRuntime();
        std::lock_guard<std::mutex> lock( gInitMutex );
        gInitResult = result;
    } );
}


namespace
{
    // MOD-2: each loaded mod's assemblies, in load order, each in its own context. On the main
    // thread once the runtime is up: the runtime starts before Engine::Init has applied the mods.
    bool gModsLoaded = false;

    void LoadModAssemblies()
    {
        if( gModsLoaded || !gAvailable )
        {
            return;
        }
        gModsLoaded = true;
        for( const ModManifest* mod : ModManager::Get().GetLoaded() )
        {
            for( const std::string& assembly : mod->Assemblies )
            {
                const std::string path = mod->Root + "/" + assembly;
                std::error_code error;
                if( !fs::exists( path, error ) )
                {
                    BRUH( "Scripts: mod " + mod->Id + " lists " + assembly + ", which isn't in its folder (build it into " + mod->Root + ")" );
                    continue;
                }
                const int scripts = gDotnetAPI.LoadModAssembly( reinterpret_cast<const uint8_t*>( path.c_str() ) );
                if( scripts >= 0 )
                {
                    CLog::Log( CLog::LogType::Info, "Scripts: mod " + mod->Id + ": " + std::to_string( scripts ) + " script(s) from " + assembly );
                }
            }
        }
    }
}


int ScriptEngine::Init()
{
    if( gInitThread.joinable() )
    {
        gInitThread.join();
    }
    std::lock_guard<std::mutex> lock( gInitMutex );
    if( gInitResult < 0 )
    {
        gInitResult = StartRuntime();
    }
    if( gInitResult == 0 )
    {
        LoadModAssemblies();
        // The runtime took SIGINT / SIGTERM on start; the engine's handler goes back in place (QuitSignals.h).
        QuitSignals::Install();
    }
    return gInitResult;
}


std::vector<ScriptEngine::BuildDiagnostic> ScriptEngine::ParseBuildDiagnostics( const std::string& InOutput, const std::string& InRoot )
{
    // "<path>(line,col): error|warning CODE: text [project]", once per diagnostic (MSBuild can repeat them).
    static const std::regex pattern( R"(^\s*(.+?\.cs)\((\d+),(\d+)\): (error|warning) (\w+): (.*?)( \[[^\]]*\])?\s*$)" );
    std::string root = InRoot;
    std::replace( root.begin(), root.end(), '\\', '/' );
    if( !root.empty() && root.back() != '/' )
    {
        root += '/';
    }
    std::vector<BuildDiagnostic> diagnostics;
    std::set<std::string> seen;
    std::istringstream lines( InOutput );
    std::string line;
    while( std::getline( lines, line ) )
    {
        std::smatch match;
        if( !std::regex_match( line, match, pattern ) || !seen.insert( match.str( 1 ) + match.str( 2 ) + match.str( 3 ) + match.str( 5 ) + match.str( 6 ) ).second )
        {
            continue;
        }
        BuildDiagnostic diagnostic;
        diagnostic.File = match.str( 1 );
        std::replace( diagnostic.File.begin(), diagnostic.File.end(), '\\', '/' );
        if( !root.empty() && diagnostic.File.rfind( root, 0 ) == 0 )
        {
            diagnostic.File = diagnostic.File.substr( root.size() );
        }
        diagnostic.Line = std::stoi( match.str( 2 ) );
        diagnostic.Column = std::stoi( match.str( 3 ) );
        diagnostic.IsError = match.str( 4 ) == "error";
        diagnostic.Code = match.str( 5 );
        diagnostic.Message = match.str( 6 );
        diagnostics.push_back( std::move( diagnostic ) );
    }
    return diagnostics;
}


bool ScriptEngine::HasBuildErrors()
{
    return gHasBuildErrors;
}


std::vector<ScriptEngine::BuildDiagnostic> ScriptEngine::GetBuildDiagnostics()
{
    std::lock_guard<std::mutex> lock( gDiagnosticsMutex );
    return gBuildDiagnostics;
}


size_t ScriptEngine::GetBuildErrorCount()
{
    std::lock_guard<std::mutex> lock( gDiagnosticsMutex );
    return static_cast<size_t>( std::count_if( gBuildDiagnostics.begin(), gBuildDiagnostics.end(), []( const BuildDiagnostic& InDiagnostic ) { return InDiagnostic.IsError; } ) );
}


bool ScriptEngine::IsAvailable()
{
    return gAvailable;
}


void ScriptEngine::RequestReload( bool InExplicit )
{
#if USING( ME_TOOLS )
    if( !gAvailable )
    {
        return;
    }
    if( InExplicit )
    {
        gExplicitReload = true;
    }
    if( gBuildRunning )
    {
        gReloadQueued = true;   // build again once this one finishes
        return;
    }
    if( gBuildThread.joinable() )
    {
        gBuildThread.join();
    }
    CLog::Log( CLog::LogType::Info, "Scripts: changed, rebuilding" );
    gBuildRunning = true;
    gBuildDone = false;
    auto build = []() {
        OPTICK_EVENT( "ScriptEngine::BuildScripts" );
        // ED-14: the editor's status shows the build while it runs.
        WorkStatus::Scope status( "Building scripts" );
        std::string log;
        const bool succeeded = BuildScripts( &log );
        {
            std::lock_guard<std::mutex> lock( gBuildMutex );
            gBuildSucceeded = succeeded;
            gBuildLog = log;
        }
        gBuildDone = true;
        gBuildRunning = false;
    };
    if( Jobs::IsNoThreads() )
    {
        // No build thread in the no-threads mode: the build runs here and PollReload swaps it in.
        build();
        return;
    }
    gBuildThread = std::thread( [build]() {
        ME_PROFILE_THREAD( "Script Build" );
        build();
    } );
#endif
}


bool ScriptEngine::PollReload( bool InMaySwap )
{
#if USING( ME_TOOLS )
    if( !gBuildDone )
    {
        return false;
    }
    if( !InMaySwap && !gExplicitReload )
    {
        // ME-311: a network session is live. A successful build stays built, unswapped, until
        // it ends (or the button asks); a failed one is reported now (nothing to swap anyway).
        bool succeeded = false;
        {
            std::lock_guard<std::mutex> lock( gBuildMutex );
            succeeded = gBuildSucceeded;
        }
        if( succeeded )
        {
            if( !gHeldBuildLogged )
            {
                CLog::Log( CLog::LogType::Info, "Scripts: built; the reload waits for the network session to end" );
                gHeldBuildLogged = true;
            }
            return false;
        }
    }
    gHeldBuildLogged = false;
    gBuildDone = false;
    if( gBuildThread.joinable() )
    {
        gBuildThread.join();
    }
    bool succeeded = false;
    std::string log;
    {
        std::lock_guard<std::mutex> lock( gBuildMutex );
        succeeded = gBuildSucceeded;
        log = gBuildLog;
    }
    bool reloaded = false;
    if( !succeeded )
    {
        ReportBuildFailure( log, "build failed; the running scripts are unchanged" );
        const size_t errors = GetBuildErrorCount();
        WorkStatus::Get().Notify( WorkStatus::Level::Error, "The scripts don't build (" + std::to_string( errors ) + ( errors == 1 ? " error)" : " errors)" ),
            "View.ErrorList", "Show errors" );
    }
    else
    {
        gHasBuildErrors = false;
        SetBuildDiagnostics( {} );
        reloaded = Reload();
    }
    if( gReloadQueued )
    {
        gReloadQueued = false;
        RequestReload();   // an explicit request waiting on it stays explicit
    }
    else
    {
        gExplicitReload = false;
    }
    return reloaded;
#else
    return false;
#endif
}


bool ScriptEngine::Reload()
{
    if( !gAvailable || !gDotnetAPI.ReloadGameAssembly )
    {
        return false;
    }
    const int restored = gDotnetAPI.ReloadGameAssembly( reinterpret_cast<const uint8_t*>( gGameDll.c_str() ) );
    if( restored < 0 )
    {
        YIKES( "Scripts: reload failed; the running scripts are unchanged" );
        return false;
    }
    ++gReloadGeneration;
    CLog::Log( CLog::LogType::Info, "Scripts: hot reloaded (" + std::to_string( restored ) + " live script(s) kept their fields)" );
    return true;
}


bool ScriptEngine::IsHandleAlive( int inHandle )
{
    return inHandle >= 0 && gDotnetAPI.IsHandleAlive && gDotnetAPI.IsHandleAlive( inHandle ) != 0;
}


void ScriptEngine::UseBridgeForTests( const ScriptBridgeAPI* InBridge )
{
    gDotnetAPI = InBridge ? *InBridge : ScriptBridgeAPI{};
    gAvailable = InBridge != nullptr;
}


void ScriptEngine::Shutdown()
{
    if( gInitThread.joinable() )
    {
        gInitThread.join();
    }
    if( gBuildThread.joinable() )
    {
        gBuildThread.join();
    }
    gAvailable = false;
    gScriptHost.Shutdown();
}


void ScriptEngine::SetWorld( WeakPtr<World> inWorld )
{
    ScriptBindings::SetWorld( inWorld );
}

int ScriptEngine::CreateScript( const std::string& inName, EntityID inEntity, uint32_t inWorld )
{
    return gDotnetAPI.CreateScript( reinterpret_cast<const uint8_t*>( inName.c_str() ), inEntity, static_cast<int>( inWorld ) );
}

std::string ScriptEngine::GetFieldsJson( int inHandle, bool InIncludeSaveFields )
{
    const auto getFields = InIncludeSaveFields ? gDotnetAPI.GetSaveFieldsJson : gDotnetAPI.GetFieldsJson;
    if( inHandle < 0 || !getFields )
    {
        return {};
    }

    // Try a small buffer first; the call reports the size it needs when that's not enough.
    std::string json( 1024, '\0' );
    int length = getFields( inHandle, reinterpret_cast<uint8_t*>( json.data() ), static_cast<int>( json.size() ) );
    if( length >= static_cast<int>( json.size() ) )
    {
        json.assign( static_cast<size_t>( length ) + 1, '\0' );
        length = getFields( inHandle, reinterpret_cast<uint8_t*>( json.data() ), static_cast<int>( json.size() ) );
    }
    json.resize( static_cast<size_t>( std::max( length, 0 ) ) );
    return json;
}

std::vector<std::string> ScriptEngine::GetDataAssetTypes()
{
    std::vector<std::string> types;
    if( !gDotnetAPI.GetDataAssetTypes )
    {
        return types;
    }
    std::string names( 1024, '\0' );
    int length = gDotnetAPI.GetDataAssetTypes( reinterpret_cast<uint8_t*>( names.data() ), static_cast<int>( names.size() ) );
    if( length >= static_cast<int>( names.size() ) )
    {
        names.assign( static_cast<size_t>( length ) + 1, '\0' );
        length = gDotnetAPI.GetDataAssetTypes( reinterpret_cast<uint8_t*>( names.data() ), static_cast<int>( names.size() ) );
    }
    names.resize( static_cast<size_t>( std::max( length, 0 ) ) );
    size_t start = 0;
    while( start < names.size() )
    {
        const size_t end = names.find( '\n', start );
        types.push_back( names.substr( start, end == std::string::npos ? std::string::npos : end - start ) );
        if( end == std::string::npos )
        {
            break;
        }
        start = end + 1;
    }
    return types;
}


void ScriptEngine::InspectDataAsset( const std::string& inPath )
{
    if( gDotnetAPI.InspectDataAsset )
    {
        gDotnetAPI.InspectDataAsset( reinterpret_cast<const uint8_t*>( inPath.c_str() ) );
    }
}


void ScriptEngine::SchedulerTick( float inDeltaTime, bool inReset )
{
    if( gDotnetAPI.SchedulerTick )
    {
        gDotnetAPI.SchedulerTick( inDeltaTime, inReset ? 1 : 0 );
    }
}


void ScriptEngine::DispatchEngineEvents( const std::string& inJsonArray )
{
    if( gDotnetAPI.DispatchEngineEvents && !inJsonArray.empty() )
    {
        gDotnetAPI.DispatchEngineEvents( 0, reinterpret_cast<const uint8_t*>( inJsonArray.c_str() ) );
    }
}


void ScriptEngine::SetFieldsJson( int inHandle, const std::string& inJson )
{
    if( inHandle < 0 || inJson.empty() || !gDotnetAPI.SetFieldsJson )
    {
        return;
    }

    gDotnetAPI.SetFieldsJson( inHandle, reinterpret_cast<const uint8_t*>( inJson.c_str() ) );
}

void ScriptEngine::ScriptOnStart( int inHandle )
{
    gDotnetAPI.ScriptOnStart( inHandle );
}

void ScriptEngine::ScriptOnUpdate( int inHandle, float inDt )
{
    gDotnetAPI.ScriptOnUpdate( inHandle, inDt );
}

void ScriptEngine::ScriptOnFixedUpdate( int inHandle, float inDt )
{
    gDotnetAPI.ScriptOnFixedUpdate( inHandle, inDt );
}


void ScriptEngine::ScriptOnLateUpdate( int inHandle, float inDt )
{
    gDotnetAPI.ScriptOnLateUpdate( inHandle, inDt );
}


uint32_t ScriptEngine::NetGetFlags( int inHandle )
{
    return inHandle >= 0 && gDotnetAPI.NetGetFlags ? static_cast<uint32_t>( std::max( 0, gDotnetAPI.NetGetFlags( inHandle ) ) ) : 0;
}


namespace
{
    // The script fills a fixed buffer (net state is small and fixed-size); it reports the size it
    // needs, so a bigger one is a retry.
    size_t CallNetWriter( int ( *InWrite )( int, uint8_t*, int ), int inHandle, std::vector<uint8_t>& outBytes )
    {
        if( inHandle < 0 || !InWrite )
        {
            return 0;
        }
        uint8_t buffer[1024];
        int needed = InWrite( inHandle, buffer, static_cast<int>( sizeof( buffer ) ) );
        if( needed <= 0 )
        {
            return 0;
        }
        if( needed <= static_cast<int>( sizeof( buffer ) ) )
        {
            outBytes.insert( outBytes.end(), buffer, buffer + needed );
            return static_cast<size_t>( needed );
        }
        std::vector<uint8_t> bigger( static_cast<size_t>( needed ) );
        needed = InWrite( inHandle, bigger.data(), static_cast<int>( bigger.size() ) );
        if( needed <= 0 || needed > static_cast<int>( bigger.size() ) )
        {
            return 0;
        }
        outBytes.insert( outBytes.end(), bigger.begin(), bigger.begin() + needed );
        return static_cast<size_t>( needed );
    }
}


size_t ScriptEngine::NetSavePredicted( int inHandle, std::vector<uint8_t>& outBytes )
{
    return CallNetWriter( gDotnetAPI.NetSavePredicted, inHandle, outBytes );
}


void ScriptEngine::NetRestorePredicted( int inHandle, const std::vector<uint8_t>& inBytes )
{
    if( inHandle >= 0 && gDotnetAPI.NetRestorePredicted && !inBytes.empty() )
    {
        gDotnetAPI.NetRestorePredicted( inHandle, inBytes.data(), static_cast<int>( inBytes.size() ) );
    }
}


size_t ScriptEngine::NetWriteReplicated( int inHandle, std::vector<uint8_t>& outBytes )
{
    return CallNetWriter( gDotnetAPI.NetWriteReplicated, inHandle, outBytes );
}


void ScriptEngine::NetReadReplicated( int inHandle, const std::vector<uint8_t>& inBytes, bool inSkipPredicted )
{
    if( inHandle >= 0 && gDotnetAPI.NetReadReplicated && !inBytes.empty() )
    {
        gDotnetAPI.NetReadReplicated( inHandle, inBytes.data(), static_cast<int>( inBytes.size() ), inSkipPredicted ? 1 : 0 );
    }
}


void ScriptEngine::NetDispatchRpc( int inHandle, int inRpcId, const uint8_t* inData, size_t inSize )
{
    if( inHandle >= 0 && gDotnetAPI.NetDispatchRpc )
    {
        gDotnetAPI.NetDispatchRpc( inHandle, inRpcId, inData, static_cast<int>( inSize ) );
    }
}


uint64_t ScriptEngine::NetSchemaHash()
{
    uint64_t hash = 0;
    if( gDotnetAPI.NetSchemaHash )
    {
        gDotnetAPI.NetSchemaHash( &hash );
    }
    return hash;
}


ScriptEngine::Schedule ScriptEngine::GetSchedule( int inHandle )
{
    Schedule schedule;
    if( inHandle < 0 || !gDotnetAPI.ScriptGetSchedule )
    {
        return schedule;
    }
    int order = 0;
    const int callbacks = gDotnetAPI.ScriptGetSchedule( inHandle, &order );
    if( callbacks >= 0 )
    {
        schedule.Order = order;
        schedule.Callbacks = static_cast<uint32_t>( callbacks );
    }
    return schedule;
}


int ScriptEngine::GetTypeCallbacks( const std::string& inName )
{
    if( !gDotnetAPI.GetScriptTypeCallbacks )
    {
        return -1;
    }
    return gDotnetAPI.GetScriptTypeCallbacks( reinterpret_cast<const uint8_t*>( inName.c_str() ) );
}


uint32_t ScriptEngine::GetReloadGeneration()
{
    return gReloadGeneration;
}

void ScriptEngine::ScriptOnCollision( int inHandle, CollisionCallback inKind, EntityID inOther, const Vector3& inPoint, const Vector3& inNormal )
{
    if( gDotnetAPI.ScriptOnCollision )
    {
        gDotnetAPI.ScriptOnCollision( inHandle, static_cast<int>( inKind ), inOther, &inPoint, &inNormal );
    }
}

void ScriptEngine::ScriptOnDestroy( int inHandle )
{
    gDotnetAPI.ScriptOnDestroy( inHandle );
}

void ScriptEngine::ScriptOnEditorInspect( int inHandle )
{
    gDotnetAPI.ScriptOnEditorInspect( inHandle );
}

int ScriptEngine::GetScriptCount()
{
    return gDotnetAPI.GetScriptCount ? gDotnetAPI.GetScriptCount() : 0;
}

std::string ScriptEngine::GetScriptName( int inIndex )
{
    uint8_t buf[256] = {};
    if( gDotnetAPI.GetScriptName )
    {
        gDotnetAPI.GetScriptName( inIndex, buf, sizeof( buf ) );
    }

    return reinterpret_cast<const char*>( buf );
}


std::string ScriptEngine::GetHandleTypeName( int inHandle )
{
    uint8_t buf[256] = {};
    if( gDotnetAPI.GetHandleTypeName )
    {
        gDotnetAPI.GetHandleTypeName( inHandle, buf, sizeof( buf ) );
    }
    return reinterpret_cast<const char*>( buf );
}


bool ScriptEngine::TakeScriptFault( EntityID& outEntity )
{
    outEntity = EntityID();
    return gDotnetAPI.TakeScriptFault && gDotnetAPI.TakeScriptFault( &outEntity ) != 0;
}

std::vector<std::pair<std::string, std::string>> ScriptEngine::GetConsoleCommands()
{
    std::vector<std::pair<std::string, std::string>> commands;
    if( !gAvailable || !gDotnetAPI.GetConsoleCommands )
    {
        return commands;
    }
    std::string text( 2048, '\0' );
    int length = gDotnetAPI.GetConsoleCommands( reinterpret_cast<uint8_t*>( text.data() ), static_cast<int>( text.size() ) );
    if( length >= static_cast<int>( text.size() ) )
    {
        text.assign( static_cast<size_t>( length ) + 1, '\0' );
        length = gDotnetAPI.GetConsoleCommands( reinterpret_cast<uint8_t*>( text.data() ), static_cast<int>( text.size() ) );
    }
    text.resize( static_cast<size_t>( std::max( length, 0 ) ) );
    std::istringstream lines( text );
    for( std::string line; std::getline( lines, line ); )
    {
        const size_t tab = line.find( '\t' );
        commands.emplace_back( line.substr( 0, tab ), tab == std::string::npos ? std::string() : line.substr( tab + 1 ) );
    }
    return commands;
}


bool ScriptEngine::RunConsoleCommand( const std::string& inLine, std::string& outText )
{
    if( !gAvailable || !gDotnetAPI.RunConsoleCommand )
    {
        return false;
    }
    std::string text( 4096, '\0' );
    const int length = gDotnetAPI.RunConsoleCommand( reinterpret_cast<const uint8_t*>( inLine.c_str() ), reinterpret_cast<uint8_t*>( text.data() ), static_cast<int>( text.size() ) );
    if( length < 0 )
    {
        return false;
    }
    text.resize( static_cast<size_t>( std::min<int>( length, static_cast<int>( text.size() ) - 1 ) ) );
    outText = text.c_str();
    return true;
}

#endif

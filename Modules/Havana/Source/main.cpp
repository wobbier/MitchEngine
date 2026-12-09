#include "EditorApp.h"
#include "Engine/Engine.h"
#include <Widgets/AssetBrowser.h>
#include "optick.h"
#include "Core/CommandLine.h"
#include "Resource/ResourceCache.h"
#include "Resource/MetaFile.h"
#include "CLog.h"
#include "Engine/Project.h"
#include "Engine/AutomationRunner.h"
#include "Engine/ProjectSettings.h"
#include "Hub/ProjectHub.h"
#include "Tools/Projects/ProjectLibrary.h"
#include "Utils/PlatformUtils.h"
#include "VFS/VFS.h"
#include "Tools/Build/BuildGame.h"
#include "Tools/Cook/Cooker.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

// --cook-textures [folder]: cooks every texture under the folder (default Assets) whose .dds is
// missing or stale, on every core, without opening the editor. The editor would cook them one
// by one as scenes load them; Engine/Tools/SetTextureFormat.py deletes the .dds of textures it
// changes, so this recooks them in one go. Only textures with an engine .meta are cooked: one
// without (or with a Unity YAML .meta) is left for the editor to import when it first loads it.
// Returns non-zero if any cook failed.
static int CookTextures( const std::string& InFolder )
{
    // The engine isn't initialized here, so the log has no verbosity yet: progress and errors.
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Info );
    struct Job
    {
        Path Source;
        SharedPtr<MetaBase> Meta;
    };
    std::vector<Job> jobs;
    std::error_code error;
    for( std::filesystem::recursive_directory_iterator it( Path( InFolder ).FullPath, error ), end; it != end; it.increment( error ) )
    {
        const std::string path = it->path().generic_string();
        if( !it->is_regular_file( error ) || AssetBrowserWidget::GetAssetType( path ) != AssetType::Texture )
        {
            continue;
        }
        std::ifstream metaFile( path + ".meta" );
        char first = 0;
        if( !( metaFile >> first ) || first != '{' )
        {
            continue;
        }
        Path source( path, true );
        SharedPtr<MetaBase> meta = ResourceCache::GetInstance().LoadMetadata( source );
        if( meta && ( meta->FlaggedForExport || !std::filesystem::exists( path + ".dds", error ) ) )
        {
            jobs.push_back( { source, meta } );
        }
    }

    const auto start = std::chrono::steady_clock::now();
    std::atomic<size_t> next{ 0 };
    std::atomic<int> failed{ 0 };
    std::vector<std::thread> workers;
    for( unsigned i = 0; i < std::max( 1u, std::thread::hardware_concurrency() ); ++i )
    {
        workers.emplace_back( [&]() {
            for( size_t job = next++; job < jobs.size(); job = next++ )
            {
                ResourceCache::GetInstance().ExportIfNeeded( jobs[job].Source, jobs[job].Meta, true );
                std::error_code exists;
                if( !std::filesystem::exists( jobs[job].Source.FullPath + ".dds", exists ) )
                {
                    ++failed;
                }
            }
        } );
    }
    for( std::thread& worker : workers )
    {
        worker.join();
    }
    const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
    CLog::Log( failed ? CLog::LogType::Error : CLog::LogType::Info, "Cooked " + std::to_string( jobs.size() - failed ) + " of " + std::to_string( jobs.size() )
        + " texture(s) in " + std::to_string( static_cast<int>( seconds ) ) + " s" + ( failed ? " (" + std::to_string( failed.load() ) + " failed)" : "" ) );
    return failed ? 1 : 0;
}


// --cook [--scene <lvl>]... [--deps <recording>]... [--out <dir>] [--platform linux|windows|macos]
//        [--pak <file.mpak>] [--game <exe> | --no-record] [--record-frames <n>]
// The dependency cooker (SHIP-2, Engine/Docs/Cooking.md) without opening the editor: cooks what
// the scenes (default: the project's Build scenes) need into a tree that runs without sources.
// Scenes are recorded through the game first (--record-deps) when a game build is found.
// Returns non-zero if anything failed.
static int CookProject()
{
    // The engine isn't initialized here, so the log has no verbosity yet: progress and errors.
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Info );
    ProjectSettings::Get().Load();

    Cook::Request request;
    const std::vector<std::string>& args = CommandLine::GetArgs();
    for( size_t i = 0; i + 1 < args.size(); ++i )
    {
        if( args[i] == "--scene" ) request.Scenes.push_back( args[i + 1] );
        else if( args[i] == "--deps" ) request.DependencyFiles.push_back( args[i + 1] );
    }
    request.OutputDirectory = CommandLine::GetString( "--out", request.OutputDirectory );
    request.PakFile = CommandLine::GetString( "--pak" );
    request.RecordFrames = CommandLine::GetInt( "--record-frames", request.RecordFrames );
    const std::string platform = CommandLine::GetString( "--platform", Cook::PlatformName( Cook::HostPlatform() ) );
    if( !Cook::ParsePlatform( platform, request.TargetPlatform ) )
    {
        CLog::Log( CLog::LogType::Error, "Cook: unknown platform '" + platform + "' (linux, windows, macos, web)" );
        return 2;
    }
    if( !CommandLine::Has( "--no-record" ) )
    {
        request.GameExecutable = CommandLine::GetString( "--game", BuildGame::FindRecordingExecutable() );
        if( request.GameExecutable.empty() )
        {
            CLog::Log( CLog::LogType::Warning, "Cook: no game build found to record the scenes with (pass --game <exe>); assets only scripts load by name won't ship" );
        }
    }
    const Cook::Report report = Cook::Run( request );
    return report.Success ? 0 : 1;
}


// --build-game [<profile> | --profile <file.json>] [--out <dir>] [--scene <lvl>]...
//              [--configuration Retail|Profile|Release|Debug] [--no-compile] [--loose] [--archive]
//              [--dedicated-server] [--game <exe> | --no-record] [--cancel-file <file>] [--verbose]
// Build Game (SHIP-3, Engine/Docs/Building.md) without opening the editor: a shippable build of
// the project from a build profile (the named one, one written to a file, else the first in Project
// Settings, else the defaults); the options override its settings. The build stops after its
// current step once --cancel-file exists (the editor's Build Game window cancels this way). --verbose prints every line of compiler and tool
// output (it always goes to .tmp/BuildGame/Staging/<profile>/Build.log). Returns non-zero on failure.
static int BuildGameCommand()
{
    // The engine isn't initialized here, so the log has no verbosity yet: progress and errors.
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Info );
    ProjectSettings::Get().Load();

    const std::string name = CommandLine::GetString( "--build-game" );
    const std::string profileFile = CommandLine::GetString( "--profile" );
    ProjectSettings::BuildProfile profile;
    if( !profileFile.empty() )
    {
        if( !ProjectSettings::ReadBuildProfile( profileFile, profile ) )
        {
            CLog::Log( CLog::LogType::Error, "Build Game: couldn't read the build profile " + profileFile );
            return 2;
        }
    }
    else if( const ProjectSettings::BuildProfile* found = ProjectSettings::Get().FindBuildProfile( name ) )
    {
        profile = *found;
    }
    else if( !name.empty() )
    {
        CLog::Log( CLog::LogType::Error, "Build Game: no build profile named '" + name + "' in Project Settings" );
        return 2;
    }
    std::vector<std::string> scenes;
    const std::vector<std::string>& args = CommandLine::GetArgs();
    for( size_t i = 0; i + 1 < args.size(); ++i )
    {
        if( args[i] == "--scene" ) scenes.push_back( args[i + 1] );
    }
    if( !scenes.empty() )
    {
        profile.Scenes = scenes;
    }
    profile.OutputDirectory = CommandLine::GetString( "--out", profile.OutputDirectory );
    profile.Configuration = CommandLine::GetString( "--configuration", profile.Configuration );
    profile.Pak = profile.Pak && !CommandLine::Has( "--loose" );
    profile.Archive = profile.Archive || CommandLine::Has( "--archive" );
    // The headless Server build of the executable, <Product>-Server (ME-308).
    profile.Server = profile.Server || CommandLine::Has( "--dedicated-server" );

    BuildGame::Request request;
    request.Profile = profile;
    request.Compile = !CommandLine::Has( "--no-compile" );
    request.Record = !CommandLine::Has( "--no-record" );
    request.RecordExecutable = CommandLine::GetString( "--game" );
    if( CommandLine::Has( "--verbose" ) )
    {
        request.OnLine = []( const std::string& InLine ) {
            std::printf( "%s\n", InLine.c_str() );
            std::fflush( stdout );
        };
    }
    // The cancel file is polled, so a build stops between steps without a signal (portable).
    std::atomic<bool> cancel{ false };
    std::atomic<bool> finished{ false };
    std::thread cancelWatch;
    const std::string cancelFile = CommandLine::GetString( "--cancel-file" );
    if( !cancelFile.empty() )
    {
        request.Cancel = &cancel;
        cancelWatch = std::thread( [&cancel, &finished, cancelFile]() {
            while( !finished.load() )
            {
                std::error_code error;
                if( std::filesystem::exists( cancelFile, error ) )
                {
                    cancel = true;
                }
                std::this_thread::sleep_for( std::chrono::milliseconds( 200 ) );
            }
        } );
    }
    const bool success = BuildGame::Run( request ).Success;
    finished = true;
    if( cancelWatch.joinable() )
    {
        cancelWatch.join();
    }
    return success ? 0 : 1;
}


// --new-project <template> --name <Name> [--in <folder>]: creates <folder>/<Name> (default: the
// working directory) from one of this executable's engine templates (Engine/Templates/<Id>/, by Id
// or Name), as the Hub's New Project does, without opening a window. Prints the new project's root.
// Returns non-zero if it failed.
static int NewProjectCommand()
{
    // The engine isn't initialized here, so the log has no verbosity yet.
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Info );
    const std::string engine = Project::FindExecutableEngine();
    const std::vector<ProjectLibrary::Template> templates = ProjectLibrary::ListTemplates( engine );
    const std::string templateName = CommandLine::GetString( "--new-project" );
    const ProjectLibrary::Template* found = ProjectLibrary::FindTemplate( templates, templateName );
    if( !found )
    {
        std::string names;
        for( const ProjectLibrary::Template& entry : templates )
        {
            names += ( names.empty() ? "" : ", " ) + entry.Id;
        }
        std::fprintf( stderr, "New Project: no template named '%s' in %s/Templates (%s)\n", templateName.c_str(), engine.c_str(), names.c_str() );
        return 2;
    }
    std::string error;
    const std::string root = ProjectLibrary::CreateProject( *found, CommandLine::GetString( "--in", "." ), CommandLine::GetString( "--name" ), error );
    if( root.empty() )
    {
        std::fprintf( stderr, "New Project: %s\n", error.c_str() );
        return 1;
    }
    std::printf( "%s\n", root.c_str() );
    return 0;
}


// --hub, or no project to open: the Project Hub (SHIP-5, Engine/Docs/Projects.md) picks one, then
// the editor opens it as `Havana --project <root>` with this run's other arguments. An interactive
// Hub starts that editor and exits; an unattended one (--editor-exec) runs it, passes its output
// through and returns its exit code, so one script drives the Hub and then the editor.
static int RunHub()
{
    // The engine isn't initialized here, so the log has no verbosity yet.
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Info );
    std::error_code error;
    if( Project::FindProjectRoot( Project::GetRoot() ).empty() )
    {
        // No project: the Hub runs on this executable's engine (its templates and fonts).
        const std::string engine = Project::FindExecutableEngine();
        if( engine.empty() )
        {
            std::fprintf( stderr, "Project Hub: no engine found at or above %s\n", Project::GetExecutableDirectory().c_str() );
            return 2;
        }
        VFS::Get().SetDefaultRoots( Project::GetRoot(), engine );
    }

    std::string chosen;
    bool failed = false;
    {
        ToolCreationFlags flags;
        flags.toolName = "Project Hub";
        flags.windowSize = Vector2( 1100.f, 680.f );
        ProjectHub hub( flags );
        hub.Start();
        chosen = hub.GetChosenProject();
        failed = hub.HasFailures();
    }
    if( failed || chosen.empty() )
    {
        return failed ? 1 : 0;
    }

    // Everything but --hub and --project, with file arguments made absolute: the editor runs in
    // the project's folder.
    std::vector<std::string> args = { "--project", chosen };
    const std::vector<std::string>& given = CommandLine::GetArgs();
    for( size_t i = 1; i < given.size(); ++i )
    {
        if( given[i] == "--hub" )
        {
            continue;
        }
        if( given[i] == "--project" )
        {
            ++i;
            continue;
        }
        args.push_back( given[i] );
        static const char* kFileArgs[] = { "--editor-exec", "--editor-exec-result", "--recent-projects", "--screenshot", "--perf-report", "--trace" };
        if( i + 1 < given.size() && std::find( std::begin( kFileArgs ), std::end( kFileArgs ), given[i] ) != std::end( kFileArgs ) )
        {
            args.push_back( std::filesystem::absolute( given[++i], error ).lexically_normal().generic_string() );
        }
    }
    const std::string command = ProjectHub::EditorCommand( args );
    if( !AutomationRunner::IsUnattendedRun() )
    {
        PlatformUtils::RunDetached( command );
        return 0;
    }
    CLog::Log( CLog::LogType::Info, "Project Hub: running " + command );
    CLog::GetInstance().Flush();
    return PlatformUtils::RunCommand( command, []( const std::string& InLine ) {
        std::printf( "%s\n", InLine.c_str() );
        std::fflush( stdout );
    } );
}


int main( int argc, char** argv )
{
    CommandLine::Set( argc, argv );
    // Before --project: the new project's folder is relative to where this was run.
    if( CommandLine::Has( "--new-project" ) )
    {
        return NewProjectCommand();
    }
    // --project <folder>: every mode below works on that project.
    if( !Project::InitFromCommandLine() )
    {
        return 2;
    }
    if( CommandLine::Has( "--cook-textures" ) )
    {
        return CookTextures( CommandLine::GetString( "--cook-textures", "Assets" ) );
    }
    if( CommandLine::Has( "--cook" ) )
    {
        return CookProject();
    }
    if( CommandLine::Has( "--build-game" ) )
    {
        return BuildGameCommand();
    }

    if( CommandLine::Has( "--hub" ) || Project::FindProjectRoot( Project::GetRoot() ).empty() )
    {
        return RunHub();
    }

    if( CommandLine::Has( "--capture-startup" ) )
    {
        OPTICK_START_CAPTURE();
    }
    EditorApp app( argc, argv );
    GetEngine().Init( &app );
    GetEngine().Run();
    return 0;
}

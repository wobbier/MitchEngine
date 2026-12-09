#include <doctest/doctest.h>
#include "Config/EngineConfig.h"
#include "Core/CommandLine.h"
#include "Engine/PlayerSettings.h"
#include "JSON.h"
#include "Path.h"
#include "VFS/VFS.h"
#include <filesystem>
#include <fstream>
#include <vector>

// WEB-14: user state and settings are saved shortly after they change (not only when the run
// ends, which a closed browser tab or a killed process never reaches), and every user:// write
// reaches the platform's flush hook.
namespace UserStateSaveTests
{
    std::string ReadFile( const std::filesystem::path& InPath )
    {
        std::ifstream in( InPath );
        return std::string( std::istreambuf_iterator<char>( in ), std::istreambuf_iterator<char>() );
    }


    // A fresh folder under the system's temp directory, removed again afterwards.
    struct ScratchFolder
    {
        explicit ScratchFolder( const char* InName )
            : Folder( std::filesystem::temp_directory_path() / InName )
        {
            std::filesystem::remove_all( Folder );
            std::filesystem::create_directories( Folder );
        }

        ~ScratchFolder()
        {
            std::error_code error;
            std::filesystem::remove_all( Folder, error );
        }

        std::filesystem::path Folder;
    };


    // Restores the test run's own command line (the cases below pretend to be other runs).
    struct ScopedCommandLine
    {
        ScopedCommandLine()
            : m_args( CommandLine::GetArgs() )
        {
        }

        ~ScopedCommandLine()
        {
            std::vector<char*> argv;
            for( std::string& arg : m_args )
            {
                argv.push_back( arg.data() );
            }
            CommandLine::Set( static_cast<int>( argv.size() ), argv.data() );
        }

        std::vector<std::string> m_args;
    };


    // Points user:// at a folder and counts the flushes; restores both afterwards.
    struct ScopedUserStorage
    {
        explicit ScopedUserStorage( const std::filesystem::path& InRoot )
            : m_previous( VFS::Get().GetUserRoot() )
        {
            VFS::Get().SetUserRoot( InRoot.generic_string() );
            VFS::Get().FlushUserWrites();
            VFS::Get().SetUserFlushHook( [this]() { ++Flushes; } );
        }

        ~ScopedUserStorage()
        {
            VFS::Get().SetUserFlushHook( nullptr );
            VFS::Get().SetUserRoot( m_previous );
        }

        int Flushes = 0;
        std::string m_previous;
    };
}


TEST_CASE( "User state: a change is saved once it holds still, not before and not again" )
{
    using namespace UserStateSaveTests;
    ScopedCommandLine restore;
    char program[] = "MitchEngine_Tests";
    char* argv[] = { program };
    CommandLine::Set( 1, argv );   // not an unattended run, so user state is written

    ScratchFolder scratch( "MitchEngineUserStateSave" );
    const std::filesystem::path projectPath = scratch.Folder / "Engine.cfg";
    const std::filesystem::path userPath = scratch.Folder / "User" / "Engine.user.cfg";
    std::ofstream( projectPath ) << R"({ "Title": "Game", "Window": { "Width": 800.0, "Height": 600.0 } })";

    EngineConfig config( Path( projectPath.generic_string(), true ), userPath.generic_string() );
    config.OnLoadConfig( config.Root );
    config.LoadUserState();

    // Nothing changed since the load: nothing to write.
    CHECK_FALSE( config.SaveUserStateIfSettled() );
    CHECK_FALSE( std::filesystem::exists( userPath ) );

    // A change is seen, but a window being dragged changes again: wait until it holds still.
    config.Mode = WindowMode::Borderless;
    CHECK_FALSE( config.SaveUserStateIfSettled() );
    config.Display = 2;
    CHECK_FALSE( config.SaveUserStateIfSettled() );
    CHECK_FALSE( std::filesystem::exists( userPath ) );
    // The same state two checks running: settled, written once.
    CHECK( config.SaveUserStateIfSettled() );
    REQUIRE( std::filesystem::exists( userPath ) );
    CHECK_FALSE( config.SaveUserStateIfSettled() );
    CHECK_FALSE( config.SaveUserStateIfSettled() );

    const json saved = json::parse( ReadFile( userPath ) );
    CHECK( saved["Window"]["Mode"] == "Borderless" );
    CHECK( saved["Window"]["Display"] == 2 );

    // An explicit save counts as saved: the next checks don't write it again.
    config.SetValue( "CurrentScene", "Assets/Scenes/Test.lvl" );
    config.SaveUserState();
    CHECK_FALSE( config.SaveUserStateIfSettled() );

    // A fresh run reads what was saved.
    EngineConfig fresh( Path( projectPath.generic_string(), true ), userPath.generic_string() );
    fresh.OnLoadConfig( fresh.Root );
    fresh.LoadUserState();
    CHECK( fresh.Mode == WindowMode::Borderless );
    CHECK( fresh.Display == 2 );
    CHECK( fresh.GetValue( "CurrentScene" ) == "Assets/Scenes/Test.lvl" );
    CHECK_FALSE( fresh.SaveUserStateIfSettled() );
}


TEST_CASE( "User state: unattended runs never write it, settled or not" )
{
    using namespace UserStateSaveTests;
    ScopedCommandLine restore;
    char program[] = "MitchEngine_Tests";
    char frames[] = "--frames";
    char count[] = "10";
    char* argv[] = { program, frames, count };
    CommandLine::Set( 3, argv );

    ScratchFolder scratch( "MitchEngineUserStateUnattended" );
    const std::filesystem::path projectPath = scratch.Folder / "Engine.cfg";
    const std::filesystem::path userPath = scratch.Folder / "Engine.user.cfg";
    std::ofstream( projectPath ) << R"({ "Title": "Game" })";
    EngineConfig config( Path( projectPath.generic_string(), true ), userPath.generic_string() );
    config.OnLoadConfig( config.Root );
    config.Mode = WindowMode::Fullscreen;
    CHECK_FALSE( config.SaveUserStateIfSettled() );
    CHECK_FALSE( config.SaveUserStateIfSettled() );
    CHECK_FALSE( std::filesystem::exists( userPath ) );
}


TEST_CASE( "User storage: writes under user:// reach the flush hook once per flush" )
{
    using namespace UserStateSaveTests;
    ScratchFolder scratch( "MitchEngineUserFlush" );
    ScopedUserStorage storage( scratch.Folder );

    // Nothing written: no flush.
    CHECK_FALSE( VFS::Get().FlushUserWrites() );
    CHECK( storage.Flushes == 0 );

    // Logical user:// writes, several before a flush: one flush.
    CHECK( VFS::Get().WriteText( std::string( "user://A.json" ), "{}" ) );
    CHECK( VFS::Get().WriteText( std::string( "user://Sub/B.json" ), "{}" ) );
    CHECK( VFS::Get().FlushUserWrites() );
    CHECK( storage.Flushes == 1 );
    CHECK_FALSE( VFS::Get().FlushUserWrites() );
    CHECK( storage.Flushes == 1 );

    // A Path that resolved into user:// (File::Write, EngineConfig's user state) counts too.
    CHECK( VFS::Get().WriteText( Path( "user://C.json" ), "{}" ) );
    CHECK( VFS::Get().FlushUserWrites() );
    CHECK( storage.Flushes == 2 );

    // Writes elsewhere don't.
    const std::filesystem::path outside = scratch.Folder.parent_path() / "MitchEngineUserFlushOutside.json";
    CHECK( VFS::Get().WriteText( Path( outside.generic_string(), true ), "{}" ) );
    CHECK_FALSE( VFS::Get().FlushUserWrites() );
    std::filesystem::remove( outside );

    // Code that changes user:// files directly (a rename over a file) notes it itself.
    VFS::Get().NoteUserWrite();
    CHECK( VFS::Get().FlushUserWrites() );
    CHECK( storage.Flushes == 3 );
}


TEST_CASE( "Player settings: a save reaches the user storage flush" )
{
    using namespace UserStateSaveTests;
    ScratchFolder scratch( "MitchEngineSettingsFlush" );
    ScopedUserStorage storage( scratch.Folder );

    PlayerSettings settings;
    settings.SetPath( PlayerSettings::kDefaultPath );
    settings.Load();
    REQUIRE( settings.SetValue( "Audio.Music", 0.25 ) );
    CHECK( settings.IsDirty() );
    CHECK( settings.Save() );
    CHECK( VFS::Get().FlushUserWrites() );
    CHECK( storage.Flushes == 1 );

    PlayerSettings fresh;
    fresh.SetPath( PlayerSettings::kDefaultPath );
    fresh.Load();
    CHECK( fresh.GetValue( "Audio.Music" ).get<double>() == doctest::Approx( 0.25 ) );
}

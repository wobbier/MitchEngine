#include <doctest/doctest.h>
#include "Path.h"
#include "VFS/VFS.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// ME-494: an engine asset's local path comes from the mount that answered it, not from finding
// its display spelling ("Engine/Assets/...") inside the physical path, which only worked when the
// engine's folder name happened to end in "Engine".
namespace PathEngineRootTest
{
    struct TempDir
    {
        explicit TempDir( const char* InRelative )
        {
            Absolute = std::filesystem::absolute( InRelative ).lexically_normal().generic_string();
            std::filesystem::remove_all( Absolute );
            std::filesystem::create_directories( Absolute );
        }

        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all( Absolute, ec );
        }

        std::string Absolute;
    };


    void WriteTextFile( const std::string& InPath, const std::string& InText )
    {
        std::filesystem::create_directories( std::filesystem::path( InPath ).parent_path() );
        std::ofstream stream( InPath );
        stream << InText;
    }


    struct ScopedRoots
    {
        ScopedRoots( const std::string& InGame, const std::string& InEngine )
            : m_game( VFS::Get().GetGameRoot() )
            , m_engine( VFS::Get().GetEngineRoot() )
        {
            VFS::Get().SetDefaultRoots( InGame, InEngine );
        }

        ~ScopedRoots()
        {
            VFS::Get().SetDefaultRoots( m_game, m_engine );
        }

        std::string m_game;
        std::string m_engine;
    };


    // Reads InLogical through a Path while recording, and returns what the recording noted.
    std::vector<std::string> RecordPathRead( const std::string& InLogical )
    {
        VFS::Get().ClearRecordedReads();
        VFS::Get().SetRecordingReads( true );
        std::string text;
        const bool read = VFS::Get().ReadText( Path( InLogical ), text );
        VFS::Get().SetRecordingReads( false );
        std::vector<std::string> recorded = VFS::Get().GetRecordedReads();
        VFS::Get().ClearRecordedReads();
        CHECK( read );
        return recorded;
    }


    // An engine checkout used as its own root (its unit tests, the editor started in it): the
    // game root and the engine root are the same folder, named InFolder.
    void CheckStandaloneEngineFolder( const char* InScratch, const std::string& InFolder )
    {
        TempDir dir( InScratch );
        const std::string engine = dir.Absolute + "/" + InFolder;
        WriteTextFile( engine + "/Assets/Config/HardwareProfiles.json", "{}" );
        WriteTextFile( engine + "/Assets/Fonts/Body.ttf", "font" );
        ScopedRoots roots( engine, engine );

        const Path font( "Engine/Assets/Fonts/Body.ttf" );
        CHECK( font.Exists );
        CHECK( font.FullPath == engine + "/Assets/Fonts/Body.ttf" );
        CHECK( font.GetLocalPathString() == "Engine/Assets/Fonts/Body.ttf" );
        CHECK( font.GetFileNameString() == "Body.ttf" );
        CHECK( font.GetFileNameString( false ) == "Body" );
        CHECK( std::string( font.GetExtension() ) == "ttf" );
        CHECK( font.GetDirectoryString() == engine + "/Assets/Fonts/" );
        CHECK( RecordPathRead( "Engine/Assets/Fonts/Body.ttf" ) == std::vector<std::string>{ "Assets/Fonts/Body.ttf" } );

        // The overlay spelling of the same file is unchanged.
        const Path profiles( "Assets/Config/HardwareProfiles.json" );
        CHECK( profiles.FullPath == engine + "/Assets/Config/HardwareProfiles.json" );
        CHECK( profiles.GetLocalPathString() == "Assets/Config/HardwareProfiles.json" );
        CHECK( RecordPathRead( "Assets/Config/HardwareProfiles.json" ) == std::vector<std::string>{ "Assets/Config/HardwareProfiles.json" } );

        // A copy keeps its local path.
        const Path copy = font;
        CHECK( copy.GetLocalPathString() == "Engine/Assets/Fonts/Body.ttf" );
    }
}


TEST_CASE( "Path: an engine checkout under a folder not named *Engine keeps engine local paths and records its reads (ME-494)" )
{
    PathEngineRootTest::CheckStandaloneEngineFolder( ".tmp/Tests/PathEngineRootEng", "eng" );
}


TEST_CASE( "Path: an engine checkout named MitchEngine keeps the same local paths (ME-494)" )
{
    PathEngineRootTest::CheckStandaloneEngineFolder( ".tmp/Tests/PathEngineRootMitch", "MitchEngine" );
}


TEST_CASE( "Path: an engine outside the project under any folder name answers Engine/ local paths (ME-494)" )
{
    using namespace PathEngineRootTest;
    TempDir dir( ".tmp/Tests/PathEngineRootShared" );
    const std::string game = dir.Absolute + "/Game";
    const std::string engine = dir.Absolute + "/Install/build-7";
    WriteTextFile( game + "/Assets/Scenes/Main.lvl", "{}" );
    WriteTextFile( engine + "/Assets/Config/LookPresets.json", "{}" );
    ScopedRoots roots( game, engine );

    const Path presets( "Engine/Assets/Config/LookPresets.json" );
    CHECK( presets.Exists );
    CHECK( presets.FullPath == engine + "/Assets/Config/LookPresets.json" );
    CHECK( presets.GetLocalPathString() == "Engine/Assets/Config/LookPresets.json" );
    CHECK( RecordPathRead( "Engine/Assets/Config/LookPresets.json" ) == std::vector<std::string>{ "Assets/Config/LookPresets.json" } );

    // A path that is not there yet: the literal engine location keeps its local spelling, and the
    // legacy rewrite still lands a missing engine path in the project.
    const Path missingRaw( "Engine/Assets/Config/NotYet.json", true );
    CHECK_FALSE( missingRaw.Exists );
    CHECK( missingRaw.FullPath == engine + "/Assets/Config/NotYet.json" );
    CHECK( missingRaw.GetLocalPathString() == "Engine/Assets/Config/NotYet.json" );
    const Path missing( "Engine/Assets/Config/NotYet.json" );
    CHECK( missing.FullPath == game + "/Assets/Config/NotYet.json" );
    CHECK( missing.GetLocalPathString() == "Assets/Config/NotYet.json" );

    // Game files and absolute paths are unchanged.
    CHECK( Path( "Assets/Scenes/Main.lvl" ).GetLocalPathString() == "Assets/Scenes/Main.lvl" );
    const Path absolute( engine + "/Assets/Config/LookPresets.json" );
    CHECK( absolute.GetLocalPathString() == "Assets/Config/LookPresets.json" );
}


TEST_CASE( "Path: a project's own Engine/ folder keeps its Assets/ local paths (ME-494)" )
{
    using namespace PathEngineRootTest;
    TempDir dir( ".tmp/Tests/PathEngineRootEmbedded" );
    const std::string game = dir.Absolute + "/Game";
    WriteTextFile( game + "/Engine/Assets/Fonts/Body.ttf", "font" );
    ScopedRoots roots( game, game + "/Engine" );

    const Path font( "Engine/Assets/Fonts/Body.ttf" );
    CHECK( font.FullPath == game + "/Engine/Assets/Fonts/Body.ttf" );
    CHECK( font.GetLocalPathString() == "Assets/Fonts/Body.ttf" );
    CHECK( font.LocalPathStorage.empty() );
    CHECK( RecordPathRead( "Engine/Assets/Fonts/Body.ttf" ) == std::vector<std::string>{ "Assets/Fonts/Body.ttf" } );
}

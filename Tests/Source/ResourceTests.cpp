#include <doctest/doctest.h>
#include "Jobs/ThreadMode.h"
#include "Path.h"
#include "Resource/Resource.h"
#include "Resource/ResourceCache.h"
#include "Resource/AssetDatabase.h"
#include "Resource/MetaFile.h"
#include "Resource/MetaRegistry.h"
#include "Graphics/Texture.h"
#include <bimg/bimg.h>
#include <bx/file.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace ResourceTest
{
    std::atomic<int> s_delayMs{ 0 };

    // Reads its file in the background; "fail" in the name makes the background part fail.
    class SlowResource
        : public Resource
    {
    public:
        explicit SlowResource( const Path& InPath )
            : Resource( InPath )
        {
        }

        bool SupportsAsyncLoad() const override
        {
            return true;
        }

        bool Load() override
        {
            return LoadAsync() && FinishAsyncLoad();
        }

        bool LoadAsync() override
        {
            std::this_thread::sleep_for( std::chrono::milliseconds( s_delayMs.load() ) );
            BackgroundThread = std::this_thread::get_id();
            std::ifstream file( FilePath.FullPath );
            std::getline( file, Contents );
            return FilePath.FullPath.find( "fail" ) == std::string::npos;
        }

        bool FinishAsyncLoad() override
        {
            FinishThread = std::this_thread::get_id();
            Finished = true;
            return true;
        }

        std::thread::id BackgroundThread;
        std::thread::id FinishThread;
        std::string Contents;
        bool Finished = false;
    };

    class PlainResource
        : public Resource
    {
    public:
        explicit PlainResource( const Path& InPath )
            : Resource( InPath )
        {
        }

        bool Load() override
        {
            Loaded = true;
            return true;
        }

        bool Loaded = false;
    };

    Path WriteAsset( const std::string& InName, const std::string& InContents )
    {
        std::filesystem::create_directories( ".tmp/Tests/Resources" );
        const std::string path = ".tmp/Tests/Resources/" + InName + ".testasset";
        std::ofstream( path ) << InContents;
        return Path( path );
    }

    // Pumps like the engine does each frame until the resource has loaded (or 5 s pass).
    bool PumpUntilLoaded( const SharedPtr<Resource>& InResource )
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
        while( InResource->IsLoading() && std::chrono::steady_clock::now() < deadline )
        {
            ResourceCache::GetInstance().PumpAsyncLoads();
            std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
        }
        return !InResource->IsLoading();
    }
}

using namespace ResourceTest;

TEST_CASE( "Resources: relative model textures share the direct asset cache key" )
{
    const std::string direct = "Assets/Scene/Textures/Sign.png";
    CHECK( ResourceCache::CacheKey( std::string( "Mods/Pack/Assets/Scene/Models/Set/../../Textures/./Sign.png" ) ) == direct );
    CHECK( ResourceCache::CacheKey( std::string( "Assets/Scene/Models/../Textures/Sign.png" ) ) == direct );
}


TEST_CASE( "Resources: async loads run on a loader thread and finish on the main thread" )
{
    if( Jobs::IsNoThreads() )
    {
        MESSAGE( "--no-threads: this case tests the loader and reimport threads (Tests/Source/NoThreadsModeTests.cpp covers the mode)" );
        return;
    }
    ResourceCache& cache = ResourceCache::GetInstance();
    s_delayMs = 20;
    const Path path = WriteAsset( "AsyncBasic", "hello" );
    SharedPtr<SlowResource> resource = cache.GetAsync<SlowResource>( path );
    REQUIRE( resource );
    CHECK( resource->IsLoading() );
    CHECK_FALSE( resource->Finished );
    CHECK( cache.GetPendingLoadCount() >= 1 );
    CHECK( cache.GetAsync<SlowResource>( path ) == resource );   // one instance per path

    REQUIRE( PumpUntilLoaded( resource ) );
    CHECK( resource->Finished );
    CHECK_FALSE( resource->HasLoadFailed() );
    CHECK( resource->Contents == "hello" );
    CHECK( resource->BackgroundThread != std::this_thread::get_id() );
    CHECK( resource->FinishThread == std::this_thread::get_id() );
    CHECK( cache.GetPendingLoadCount() == 0 );
    s_delayMs = 0;
}

TEST_CASE( "Resources: Get finishes a resource that is still loading" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    s_delayMs = 30;
    const Path path = WriteAsset( "AsyncThenGet", "ready" );
    SharedPtr<SlowResource> pending = cache.GetAsync<SlowResource>( path );
    REQUIRE( pending );
    SharedPtr<SlowResource> loaded = cache.Get<SlowResource>( path );
    CHECK( loaded == pending );
    CHECK_FALSE( loaded->IsLoading() );
    CHECK( loaded->Finished );
    CHECK( loaded->Contents == "ready" );
    s_delayMs = 0;
}

TEST_CASE( "Resources: async failures, budgets, waits and cancellation" )
{
    ResourceCache& cache = ResourceCache::GetInstance();

    // A failing background part marks the resource failed without finishing it.
    SharedPtr<SlowResource> failing = cache.GetAsync<SlowResource>( WriteAsset( "AsyncfailCase", "x" ) );
    cache.WaitForAsyncLoads();
    CHECK_FALSE( failing->IsLoading() );
    CHECK( failing->HasLoadFailed() );
    CHECK_FALSE( failing->Finished );

    // Types without async support load on the spot.
    SharedPtr<PlainResource> plain = cache.GetAsync<PlainResource>( WriteAsset( "AsyncPlain", "x" ) );
    CHECK( plain->Loaded );
    CHECK_FALSE( plain->IsLoading() );

    // A zero budget finishes one load per pump.
    std::vector<SharedPtr<SlowResource>> batch;
    for( int i = 0; i < 6; ++i )
    {
        batch.push_back( cache.GetAsync<SlowResource>( WriteAsset( "AsyncBatch" + std::to_string( i ), std::to_string( i ) ) ) );
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
    int finished = 0;
    while( finished < 6 && std::chrono::steady_clock::now() < deadline )
    {
        const int now = cache.PumpAsyncLoads( 0.0 );
        CHECK( now <= 1 );
        finished += now;
    }
    CHECK( finished == 6 );
    for( int i = 0; i < 6; ++i )
    {
        CHECK( batch[i]->Contents == std::to_string( i ) );
    }

    // WaitForAsyncLoads finishes everything.
    s_delayMs = 10;
    std::vector<SharedPtr<SlowResource>> waited;
    for( int i = 0; i < 6; ++i )
    {
        waited.push_back( cache.GetAsync<SlowResource>( WriteAsset( "AsyncWait" + std::to_string( i ), "w" ) ) );
    }
    cache.WaitForAsyncLoads();
    CHECK( cache.GetPendingLoadCount() == 0 );
    for( const SharedPtr<SlowResource>& resource : waited )
    {
        CHECK( resource->Finished );
    }

    // Releasing the cache cancels what's still queued; nothing is left loading.
    s_delayMs = 50;
    std::vector<SharedPtr<SlowResource>> cancelled;
    for( int i = 0; i < 8; ++i )
    {
        cancelled.push_back( cache.GetAsync<SlowResource>( WriteAsset( "AsyncCancel" + std::to_string( i ), "c" ) ) );
    }
    cache.ReleaseAll();
    CHECK( cache.GetPendingLoadCount() == 0 );
    for( const SharedPtr<SlowResource>& resource : cancelled )
    {
        CHECK_FALSE( resource->IsLoading() );
    }
    s_delayMs = 0;

    // The loader threads come back for the next load.
    SharedPtr<SlowResource> after = cache.GetAsync<SlowResource>( WriteAsset( "AsyncAfterRelease", "again" ) );
    REQUIRE( PumpUntilLoaded( after ) );
    CHECK( after->Contents == "again" );
}


TEST_CASE( "Resources: loading a path whose asset moved this session loads it from the new path" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    const Path moved = WriteAsset( "MovedNew", "moved here" );
    const std::string oldPath = ".tmp/Tests/Resources/MovedOld.testasset";
    std::filesystem::remove( oldPath );
    AssetDatabase::Get().Register( oldPath, 0x5eed0000000000b1ull );
    AssetDatabase::Get().Move( oldPath, moved.GetLocalPathString() );

    SharedPtr<SlowResource> resource = cache.Get<SlowResource>( Path( oldPath ) );
    REQUIRE( resource );
    CHECK( resource->GetPath().FullPath == moved.FullPath );
    CHECK( resource->Contents == "moved here" );
    AssetDatabase::Get().Unregister( moved.GetLocalPathString() );
}


#if USING( ME_TOOLS )
namespace ReimportTest
{
    std::atomic<int> s_exports{ 0 };
    std::atomic<int> s_exportDelayMs{ 0 };
    std::thread::id s_exportThread;

    // An asset whose cook is slow and runs off the main thread on hot reload (like a shader).
    struct SlowCookMeta
        : public MetaBase
    {
        explicit SlowCookMeta( const Path& InPath )
            : MetaBase( InPath )
        {
        }

        std::string GetExtension2() const override
        {
            return "slowcook";   // the source is its own "compiled" file
        }

        void OnSerialize( json& ) override
        {
        }

        void OnDeserialize( const json& ) override
        {
        }

        void Export() override
        {
            std::this_thread::sleep_for( std::chrono::milliseconds( s_exportDelayMs.load() ) );
            s_exportThread = std::this_thread::get_id();
            ++s_exports;
        }

        bool ExportsInBackground() const override
        {
            return true;
        }
    };

    class CookedResource
        : public Resource
    {
    public:
        explicit CookedResource( const Path& InPath )
            : Resource( InPath )
        {
        }

        void Reload() override
        {
            ++Reloads;
            ReloadThread = std::this_thread::get_id();
        }

        int Reloads = 0;
        std::thread::id ReloadThread;
    };
}

ME_REGISTER_METADATA( "slowcook", ReimportTest::SlowCookMeta );

TEST_CASE( "Resources: slow cooks recompile in the background on hot reload, then reload on the main thread" )
{
    if( Jobs::IsNoThreads() )
    {
        MESSAGE( "--no-threads: this case tests the loader and reimport threads (Tests/Source/NoThreadsModeTests.cpp covers the mode)" );
        return;
    }
    using namespace ReimportTest;
    ResourceCache& cache = ResourceCache::GetInstance();
    std::filesystem::create_directories( ".tmp/Tests/Resources" );
    const Path path( ".tmp/Tests/Resources/Thing.slowcook" );
    std::ofstream( path.FullPath ) << "v1";
    SharedPtr<CookedResource> resource = cache.Get<CookedResource>( path );
    REQUIRE( resource );
    const int exportsBefore = s_exports.load();

    // The change is queued, not reloaded, and the main thread keeps going.
    s_exportDelayMs = 40;
    CHECK( cache.OnFilesChanged( { path.FullPath } ).empty() );
    CHECK( cache.GetPendingReimportCount() == 1 );
    CHECK( resource->Reloads == 0 );
    const std::vector<std::string> reloaded = cache.WaitForReimports();
    REQUIRE( reloaded.size() == 1 );
    CHECK( reloaded[0] == path.FullPath );
    CHECK( resource->Reloads == 1 );
    CHECK( s_exports.load() == exportsBefore + 1 );
    CHECK( s_exportThread != std::this_thread::get_id() );
    CHECK( resource->ReloadThread == std::this_thread::get_id() );

    // Changed again while compiling: compiled again, reloaded once with the latest.
    CHECK( cache.OnFilesChanged( { path.FullPath } ).empty() );
    std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
    CHECK( cache.OnFilesChanged( { path.FullPath } ).empty() );
    cache.WaitForReimports();
    CHECK( s_exports.load() == exportsBefore + 3 );
    CHECK( resource->Reloads == 2 );
    CHECK( cache.GetPendingReimportCount() == 0 );
    s_exportDelayMs = 0;
}
#endif


namespace FirstCookTest
{
    std::atomic<int> s_exports{ 0 };
    std::atomic<bool> s_holdExport{ false };
    std::atomic<bool> s_exportStarted{ false };
    std::thread::id s_exportThread;
    std::thread::id s_loadThread;

    // An asset with a separate compiled file ("<source>.cooked"), written by its cook.
    struct CookMeta
        : public MetaBase
    {
        explicit CookMeta( const Path& InPath )
            : MetaBase( InPath )
        {
        }

        std::string GetExtension2() const override
        {
            return "cooked";
        }

        void OnSerialize( json& InJson ) override
        {
            InJson["Version"] = Version;
        }

        void OnDeserialize( const json& InJson ) override
        {
            Version = InJson.value( "Version", 1 );
        }

        void Export() override
        {
            s_exportStarted = true;
            while( s_holdExport.load() ) std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
            s_exportThread = std::this_thread::get_id();
            ++s_exports;
            std::ofstream( FilePath.FullPath + ".cooked" ) << ( Version == 1 ? "cooked" : "changed settings" );
        }

        bool ExportsInBackground() const override
        {
            return true;
        }

        int Version = 1;
    };

    class CookedAsset
        : public Resource
    {
    public:
        explicit CookedAsset( const Path& InPath )
            : Resource( InPath )
        {
        }

        bool SupportsAsyncLoad() const override
        {
            return true;
        }

        bool LoadAsync() override
        {
            s_loadThread = std::this_thread::get_id();
            std::ifstream file( FilePath.FullPath + ".cooked" );
            std::getline( file, Contents );
            return !Contents.empty();
        }

        bool FinishAsyncLoad() override
        {
            return true;
        }

        void Reload() override
        {
            ++Reloads;
            LoadAsync();
        }

        std::string Contents;
        int Reloads = 0;
    };
}

ME_REGISTER_METADATA( "firstcook", FirstCookTest::CookMeta );

#if USING( ME_TOOLS )
TEST_CASE( "Resources: a background load cooks a new asset on its loader thread" )
{
    if( Jobs::IsNoThreads() )
    {
        MESSAGE( "--no-threads: this case tests the loader and reimport threads (Tests/Source/NoThreadsModeTests.cpp covers the mode)" );
        return;
    }
    using namespace FirstCookTest;
    ResourceCache& cache = ResourceCache::GetInstance();
    std::filesystem::create_directories( ".tmp/Tests/Resources" );
    const std::string source = ".tmp/Tests/Resources/Fresh.firstcook";
    std::filesystem::remove( source + ".cooked" );
    std::filesystem::remove( source + ".meta" );
    std::ofstream( source ) << "source";
    const int exportsBefore = s_exports.load();

    SharedPtr<CookedAsset> asset = cache.GetAsync<CookedAsset>( Path( source ) );
    REQUIRE( asset );
    // Pump (not WaitForAsyncLoads, which runs queued loads on this thread) until a loader is done.
    for( int i = 0; i < 5000 && asset->IsLoading(); ++i )
    {
        cache.PumpAsyncLoads();
        std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
    }
    CHECK_FALSE( asset->IsLoading() );
    CHECK_FALSE( asset->HasLoadFailed() );
    CHECK( asset->Contents == "cooked" );
    CHECK( s_exports.load() == exportsBefore + 1 );
    CHECK( s_exportThread != std::this_thread::get_id() );
    CHECK( s_exportThread == s_loadThread );
    CHECK( std::filesystem::exists( source + ".meta" ) );
}

TEST_CASE( "Resources: an unreadable .meta falls back to defaults and is kept aside" )
{
    using namespace FirstCookTest;
    std::filesystem::create_directories( ".tmp/Tests/Resources" );
    const std::string source = ".tmp/Tests/Resources/Unity.firstcook";
    std::filesystem::remove( source + ".meta.invalid" );
    std::ofstream( source ) << "source";
    // A Unity sidecar shipped with an asset pack.
    std::ofstream( source + ".meta" ) << "fileFormatVersion: 2\nguid: 0123456789abcdef\n";

    SharedPtr<MetaBase> meta = ResourceCache::GetInstance().LoadMetadata( Path( source ) );
    REQUIRE( meta );
    CHECK( static_cast<CookMeta&>( *meta ).Version == 1 );
    CHECK( std::filesystem::exists( source + ".meta.invalid" ) );
}

TEST_CASE( "Resources: metadata notifications during a first cook never block the main thread" )
{
    if( Jobs::IsNoThreads() )
    {
        MESSAGE( "--no-threads: this case tests the loader and reimport threads (Tests/Source/NoThreadsModeTests.cpp covers the mode)" );
        return;
    }
    using namespace FirstCookTest;
    ResourceCache& cache = ResourceCache::GetInstance();
    const std::string source = ".tmp/Tests/Resources/Deferred.firstcook";
    std::filesystem::create_directories( ".tmp/Tests/Resources" );
    std::filesystem::remove( source + ".cooked" );
    std::filesystem::remove( source + ".meta" );
    std::ofstream( source ) << "source";
    s_holdExport = true;
    s_exportStarted = false;
    const int exportsBefore = s_exports.load();

    // The watchdog releases a regressed, blocking implementation so the test can fail cleanly.
    std::thread watchdog( [] { std::this_thread::sleep_for( std::chrono::milliseconds( 500 ) ); s_holdExport = false; } );
    SharedPtr<CookedAsset> asset = cache.GetAsync<CookedAsset>( Path( source ) );
    for( int i = 0; i < 200 && !s_exportStarted.load(); ++i ) std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
    CHECK( s_exportStarted.load() );
    CHECK( cache.OnFilesChanged( { Path( source + ".meta" ).FullPath } ).empty() );
    CHECK( s_holdExport.load() ); // the notification returned before the background cook completed
    CHECK( cache.PumpReimports().empty() );
    CHECK( s_holdExport.load() );
    s_holdExport = false;
    watchdog.join();
    REQUIRE( asset );
    REQUIRE( ResourceTest::PumpUntilLoaded( asset ) );
    cache.WaitForReimports();
    CHECK( s_exports.load() == exportsBefore + 1 ); // own .meta does not trigger a second cook
    CHECK( asset->Reloads == 0 );
    CHECK( cache.GetPendingReimportCount() == 0 );

    // A real settings edit during a later first cook is retained and compiled after it finishes.
    const std::string edited = ".tmp/Tests/Resources/DeferredEdit.firstcook";
    std::filesystem::remove( edited + ".cooked" );
    std::filesystem::remove( edited + ".meta" );
    std::ofstream( edited ) << "source";
    s_holdExport = true;
    s_exportStarted = false;
    std::thread editWatchdog( [] { std::this_thread::sleep_for( std::chrono::milliseconds( 500 ) ); s_holdExport = false; } );
    auto changed = cache.GetAsync<CookedAsset>( Path( edited ) );
    for( int i = 0; i < 200 && !s_exportStarted.load(); ++i ) std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
    CHECK( s_exportStarted.load() );
    CookMeta newSettings{ Path( edited ) };
    newSettings.Version = 2;
    newSettings.GUID = changed->GetMetadata()->GUID;
    newSettings.Save();
    CHECK( cache.OnFilesChanged( { Path( edited + ".meta" ).FullPath } ).empty() );
    CHECK( s_holdExport.load() );
    s_holdExport = false;
    editWatchdog.join();
    REQUIRE( ResourceTest::PumpUntilLoaded( changed ) );
    cache.WaitForReimports();
    CHECK( changed->Reloads == 1 );
    CHECK( changed->Contents == "changed settings" );
    CHECK( cache.GetPendingReimportCount() == 0 );
}
#else
TEST_CASE( "Resources: runtime loads compiled assets without running a cook" )
{
    using namespace FirstCookTest;
    ResourceCache& cache = ResourceCache::GetInstance();
    std::filesystem::create_directories( ".tmp/Tests/Resources" );
    const std::string source = ".tmp/Tests/Resources/Runtime.firstcook";
    std::ofstream( source ) << "source";
    std::ofstream( source + ".cooked" ) << "packaged";
    CookMeta metadata{ Path( source ) };
    metadata.Save();
    const int exportsBefore = s_exports.load();

    SharedPtr<CookedAsset> asset = cache.GetAsync<CookedAsset>( Path( source ) );
    REQUIRE( asset );
    REQUIRE( ResourceTest::PumpUntilLoaded( asset ) );
    CHECK_FALSE( asset->HasLoadFailed() );
    CHECK( asset->Contents == "packaged" );
    CHECK( s_exports.load() == exportsBefore );
}
#endif


TEST_CASE( "Textures: Auto picks BC5 for normal maps, BC3 for transparency, BC1 otherwise" )
{
    using Format = TextureResourceMetadata::OutputTextureFormat;
    CHECK( TextureResourceMetadata::LooksLikeNormalMap( "Assets/Textures/T_Brick_Wall_101_4K_TGA_Normal.tga" ) );
    CHECK( TextureResourceMetadata::LooksLikeNormalMap( "Generic_Rock_Normals.png" ) );
    CHECK( TextureResourceMetadata::LooksLikeNormalMap( "sponza_column_a_ddn.tga" ) );
    CHECK( TextureResourceMetadata::LooksLikeNormalMap( "Wall_NRM.png" ) );
    CHECK_FALSE( TextureResourceMetadata::LooksLikeNormalMap( "Generic_Decal_Letter_N.png" ) );
    CHECK_FALSE( TextureResourceMetadata::LooksLikeNormalMap( "Brick_Albedo.png" ) );
    CHECK( TextureResourceMetadata::ChooseAutoFormat( true, true, false ) == Format::BC5 );
    CHECK( TextureResourceMetadata::ChooseAutoFormat( false, true, false ) == Format::BC3 );
    CHECK( TextureResourceMetadata::ChooseAutoFormat( false, false, false ) == Format::BC1 );
    CHECK( TextureResourceMetadata::ChooseAutoFormat( false, false, true ) == Format::None );

    // The cook reads the image: a single translucent pixel is enough for BC3.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "MitchTextureFormatTest";
    std::filesystem::remove_all( folder );
    std::filesystem::create_directories( folder );
    auto writePng = [&folder]( const std::string& InName, uint8_t InFirstAlpha ) {
        std::vector<uint8_t> pixels( 8 * 8 * 4, 200 );
        for( size_t i = 3; i < pixels.size(); i += 4 )
        {
            pixels[i] = 255;
        }
        pixels[3] = InFirstAlpha;
        const std::string path = ( folder / InName ).generic_string();
        bx::FileWriter writer;
        bx::Error error;
        if( bx::open( &writer, path.c_str(), false, &error ) )
        {
            bimg::imageWritePng( &writer, 8, 8, 8 * 4, pixels.data(), bimg::TextureFormat::RGBA8, false, &error );
            bx::close( &writer );
        }
        return path;
    };
    TextureResourceMetadata opaque( Path( writePng( "Opaque.png", 255 ), true ) );
    TextureResourceMetadata cutout( Path( writePng( "Cutout.png", 0 ), true ) );
    TextureResourceMetadata normal( Path( writePng( "Rock_Normal.png", 0 ), true ) );
    CHECK( opaque.ResolveOutputFormat() == Format::BC1 );
    CHECK( cutout.ResolveOutputFormat() == Format::BC3 );
    CHECK( normal.ResolveOutputFormat() == Format::BC5 );
    opaque.OutputFormat = Format::None;
    CHECK( opaque.ResolveOutputFormat() == Format::None );
    // A source caught mid-rewrite (truncated to nothing) is unreadable, so it keeps alpha
    // instead of crashing the parse.
    const std::string emptyPath = ( folder / "Empty.png" ).generic_string();
    std::ofstream( emptyPath, std::ios::binary ).close();
    TextureResourceMetadata empty( Path( emptyPath, true ) );
    CHECK( empty.ResolveOutputFormat() == Format::BC3 );
    std::filesystem::remove_all( folder );
}

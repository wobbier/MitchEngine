#include <doctest/doctest.h>
#include "Dementia.h"
#include "Jobs/BackgroundLane.h"
#include "Jobs/JobSystem.h"
#include "Jobs/ThreadMode.h"
#include "Profiling/ThreadName.h"
#include "Resource/ResourceCache.h"
#include "Graphics/DefaultTextures.h"
#include "Graphics/ModelResource.h"
#include "Graphics/Texture.h"
#include "Graphics/ShaderStructures.h"
#include "Utils/BGFXUtils.h"
#include "Path.h"
#include <bgfx/bgfx.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// The no-threads mode (ME-447..ME-450): Jobs::IsNoThreads, the job system with zero workers, the
// background lane and resource loads on the calling thread, and the check that no engine thread
// starts. The whole suite also runs under --no-threads (Tools/RunChecks.sh, "No threads").

namespace NoThreadsTest
{
    // Turns the mode on for one test case, and back to what the run had afterwards.
    struct ScopedNoThreads
    {
        ScopedNoThreads() { Jobs::SetNoThreads( true ); }
        ~ScopedNoThreads() { Jobs::SetNoThreads( m_previous ); }

    private:
        bool m_previous = Jobs::IsNoThreads();
    };


    // Threads in this process right now (Linux: /proc/self/task); 0 where the platform won't say.
    size_t ProcessThreadCount()
    {
#if USING( ME_PLATFORM_LINUX )
        size_t count = 0;
        std::error_code error;
        for( std::filesystem::directory_iterator it( "/proc/self/task", error ), end; !error && it != end; it.increment( error ) )
        {
            ++count;
        }
        return count;
#elif USING( ME_PLATFORM_WINDOWS ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_WEB )
        return 0;
#else
#error "No branch for this platform: name it (Tools/LintPlatformBranches.py)"
#endif
    }


    // bgfx's Noop renderer, single-threaded (renderFrame before init): real handles, nothing drawn,
    // no render thread.
    struct NoopGpu
    {
        NoopGpu()
        {
            ResourceCache::GetInstance().WaitForAsyncLoads();
            bgfx::renderFrame();
            bgfx::Init init;
            init.type = bgfx::RendererType::Noop;
            Started = bgfx::init( init );
            if( !Started )
            {
                return;
            }
            Moonlight::SetGpuAlive( true );
            // The vertex layouts a model's meshes use (the renderer sets them up at its start).
            Moonlight::PosNormTexTanBiVertex::Init();
            Moonlight::SkinWeightsVertex::Init();
            Moonlight::WindVertex::Init();
            m_previousGrey = Moonlight::GetDefaultTexture( Moonlight::DefaultTexture::Gray );
            const uint8_t grey[4] = { 128, 128, 128, 255 };
            m_grey = bgfx::createTexture2D( 1, 1, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE, bgfx::copy( grey, sizeof( grey ) ) );
            Moonlight::SetDefaultTexture( Moonlight::DefaultTexture::Gray, m_grey );
        }

        ~NoopGpu()
        {
            if( !Started )
            {
                return;
            }
            Moonlight::SetDefaultTexture( Moonlight::DefaultTexture::Gray, m_previousGrey );
            if( bgfx::isValid( m_grey ) )
            {
                bgfx::destroy( m_grey );
            }
            for( int i = 0; i < 3; ++i )
            {
                bgfx::frame();
            }
            Moonlight::SetGpuAlive( false );
            bgfx::shutdown();
        }

        bool Started = false;

    private:
        bgfx::TextureHandle m_grey = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_previousGrey = BGFX_INVALID_HANDLE;
    };
}

using namespace NoThreadsTest;


TEST_CASE( "No threads (ME-447): the mode starts no job workers and every job runs on the caller" )
{
    ScopedNoThreads mode;
    REQUIRE( Jobs::IsNoThreads() );
    const std::thread::id self = std::this_thread::get_id();

    Jobs::JobSystem jobs;
    jobs.Init( 4 );   // asked for workers: the mode wins
    CHECK( jobs.GetWorkerCount() == 0 );
    CHECK( jobs.GetThreadCount() == 1 );

    Jobs::Counter counter;
    std::thread::id ranOn;
    jobs.Run( counter, [&ranOn]() { ranOn = std::this_thread::get_id(); }, "No Threads Run" );
    CHECK( counter.IsDone() );   // ran inline, before Run returned
    jobs.Wait( counter );
    CHECK( ranOn == self );

    std::vector<uint32_t> values( 1000, 0 );
    std::atomic<bool> elsewhere{ false };
    jobs.ParallelFor( "No Threads ParallelFor", static_cast<uint32_t>( values.size() ), 1, [&]( uint32_t InBegin, uint32_t InEnd ) {
        elsewhere = elsewhere || std::this_thread::get_id() != self;
        for( uint32_t i = InBegin; i < InEnd; ++i )
        {
            values[i] = i * 2;
        }
    } );
    CHECK_FALSE( elsewhere );
    bool all = true;
    for( uint32_t i = 0; i < values.size(); ++i )
    {
        all = all && values[i] == i * 2;
    }
    CHECK( all );

    uint32_t submitted = 0;
    Jobs::Counter raw;
    jobs.Submit( raw, []( void* InContext, uint32_t InBegin, uint32_t InEnd ) { *static_cast<uint32_t*>( InContext ) = InEnd - InBegin; }, &submitted, 3, 10, "No Threads Submit" );
    CHECK( raw.IsDone() );
    CHECK( submitted == 7 );
    jobs.Shutdown();
}


TEST_CASE( "No threads (ME-447): zero workers on request, and a Wait in the mode never sleeps" )
{
    // --job-workers 0 (Init( 0 )) now means none: the old clamp to one is gone.
    Jobs::JobSystem jobs;
    jobs.Init( 0 );
    CHECK( jobs.GetWorkerCount() == 0 );
    Jobs::Counter counter;
    int ran = 0;
    jobs.Run( counter, [&ran]() { ++ran; } );
    CHECK( ran == 1 );
    CHECK( counter.IsDone() );

    // A counter nothing can finish: in the mode no other thread could, so Wait reports it and
    // returns at once instead of sleeping forever (the browser's main thread may not block).
    ScopedNoThreads mode;
    Jobs::Counter stuck;
    stuck.Pending.store( 1 );
    const auto start = std::chrono::steady_clock::now();
    jobs.Wait( stuck );
    CHECK( std::chrono::steady_clock::now() - start < std::chrono::seconds( 1 ) );
    jobs.Shutdown();
}


TEST_CASE( "No threads (ME-447): under --no-threads the process starts no job, lane or loader threads" )
{
    if( !Jobs::IsNoThreads() )
    {
        MESSAGE( "Threaded run: this case checks the suite run with --no-threads" );
        return;
    }
    CHECK( Jobs::JobSystem::Get().GetWorkerCount() == 0 );
    CHECK( Jobs::BackgroundLane::Get().GetThreadCount() == 0 );
    CHECK_FALSE( Jobs::BackgroundLane::Get().IsRunning() );
    CHECK( ResourceCache::GetPoolThreadCount() == 0 );
    CHECK( Jobs::GetThreadsStartedInNoThreadsMode() == 0 );
    MESSAGE( "No threads: job workers " << Jobs::JobSystem::Get().GetWorkerCount() << ", background " << Jobs::BackgroundLane::Get().GetThreadCount()
                                        << ", resource loaders " << ResourceCache::GetPoolThreadCount() );
}


TEST_CASE( "No threads (ME-448): the background lane runs tasks, loops and serial queues on the caller" )
{
    ScopedNoThreads mode;
    const std::thread::id self = std::this_thread::get_id();

    Jobs::BackgroundLane lane;
    lane.Init( 2 );
    CHECK_FALSE( lane.IsRunning() );
    CHECK( lane.GetThreadCount() == 0 );

    std::future<std::thread::id> where = lane.Submit( "No Threads Task", []() { return std::this_thread::get_id(); } );
    REQUIRE( where.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready );   // ran inside Submit
    CHECK( where.get() == self );

    std::future<int> failing = lane.Submit( "No Threads Throw", []() -> int { throw std::runtime_error( "expected" ); } );
    CHECK_THROWS( failing.get() );

    int posted = 0;
    lane.Post( "No Threads Post", [&posted]() { ++posted; } );
    CHECK( posted == 1 );
    CHECK( lane.GetQueuedCount() == 0 );

    std::vector<int> seen( 64, 0 );
    bool elsewhere = false;
    lane.ParallelFor( "No Threads Loop", static_cast<uint32_t>( seen.size() ), [&]( uint32_t InIndex ) {
        elsewhere = elsewhere || std::this_thread::get_id() != self;
        ++seen[InIndex];
    } );
    CHECK_FALSE( elsewhere );
    CHECK( std::count( seen.begin(), seen.end(), 1 ) == static_cast<long>( seen.size() ) );

    // The process-wide lane, as the engine's callers use it, and a serial queue (which runs on it):
    // inline when it never started. A threaded suite has started it in an earlier case, and a pool
    // that started keeps its threads (ThreadMode.h), so this part is for the --no-threads run.
    if( Jobs::BackgroundLane::GetUnstarted().IsRunning() )
    {
        MESSAGE( "The process-wide lane already runs (threaded suite): its inline part is checked under --no-threads" );
        return;
    }
    std::future<int> global = Jobs::BackgroundLane::Get().Submit( "No Threads Global", []() { return 7; } );
    CHECK( global.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready );
    CHECK( global.get() == 7 );

    std::vector<int> order;
    {
        Jobs::SerialQueue queue( "No Threads Serial" );
        for( int i = 0; i < 20; ++i )
        {
            queue.Submit( [&order, i]() { order.push_back( i ); } );
        }
        CHECK( queue.GetPending() == 0 );   // each ran as it was submitted
        queue.Flush();
    }
    REQUIRE( order.size() == 20 );
    bool inOrder = true;
    for( int i = 0; i < 20; ++i )
    {
        inOrder = inOrder && order[i] == i;
    }
    CHECK( inOrder );
}


TEST_CASE( "No threads (ME-448): a texture and a model load on the main thread, over frames, with no thread created" )
{
    ResourceCache& cache = ResourceCache::GetInstance();
    // Joins any loader threads an earlier (threaded) case started, so the loads below can only run
    // where the mode puts them.
    cache.ReleaseAll();
    ScopedNoThreads mode;
    NoopGpu gpu;
    REQUIRE( gpu.Started );
    const size_t threadsBefore = ProcessThreadCount();
    const uint32_t startedBefore = Jobs::GetThreadsStartedInNoThreadsMode();

    SharedPtr<Moonlight::Texture> texture = cache.GetAsync<Moonlight::Texture>( Path( "Assets/default.png" ) );
    SharedPtr<ModelResource> model = cache.GetAsync<ModelResource>( Path( "Assets/cube.obj" ) );
    REQUIRE( texture );
    REQUIRE( model );
    // Queued, not loaded inline: the frames finish them.
    CHECK( texture->IsLoading() );
    CHECK( model->IsLoading() );
    CHECK( cache.GetPendingLoadCount() >= 2 );

    int frames = 0;
    while( ( texture->IsLoading() || model->IsLoading() ) && frames < 1000 )
    {
        cache.PumpAsyncLoads();
        bgfx::frame();
        ++frames;
    }
    MESSAGE( "Loaded over " << frames << " pumps" );
    CHECK( frames >= 1 );
    CHECK_FALSE( texture->IsLoading() );
    CHECK_FALSE( texture->HasLoadFailed() );
    CHECK( bgfx::isValid( texture->TexHandle ) );
    CHECK_FALSE( model->IsLoading() );
    CHECK_FALSE( model->HasLoadFailed() );
    CHECK_FALSE( model->GetAllMeshes().empty() );
    // Whatever the model asked for in turn (its materials' textures) finishes too.
    cache.WaitForAsyncLoads();
    CHECK( cache.GetPendingLoadCount() == 0 );

    CHECK( Jobs::GetThreadsStartedInNoThreadsMode() == startedBefore );
    CHECK( ResourceCache::GetPoolThreadCount() == 0 );
#if USING( ME_PLATFORM_LINUX )
    // No more threads than before (an earlier case's thread may have exited meanwhile).
    CHECK( ProcessThreadCount() <= threadsBefore );
#endif

    const std::string texturePath = texture->GetPath().FullPath;
    const std::string modelPath = model->GetPath().FullPath;
    texture.reset();
    model.reset();
    cache.Evict( texturePath );
    cache.Evict( modelPath );
}


TEST_CASE( "No threads (ME-450): an engine thread that starts while the mode is on is reported" )
{
    ScopedNoThreads mode;
    const uint32_t before = Jobs::GetThreadsStartedInNoThreadsMode();
    std::thread rogue( []() { ME_PROFILE_THREAD( "NoThreads Rogue" ); } );
    rogue.join();
    CHECK( Jobs::GetThreadsStartedInNoThreadsMode() == before + 1 );
    const std::vector<std::string> names = Jobs::GetThreadNamesStartedInNoThreadsMode();
    CHECK( std::find( names.begin(), names.end(), "NoThreads Rogue" ) != names.end() );
    // Started on purpose: it mustn't fail the run's own check (TestMain).
    Jobs::ForgetThreadStartedInNoThreadsMode( "NoThreads Rogue" );
    CHECK( Jobs::GetThreadsStartedInNoThreadsMode() == before );

    // Outside the mode a thread is nothing to report.
    Jobs::SetNoThreads( false );
    std::thread named( []() { ME_PROFILE_THREAD( "NoThreads Allowed" ); } );
    named.join();
    CHECK( Jobs::GetThreadsStartedInNoThreadsMode() == before );
}

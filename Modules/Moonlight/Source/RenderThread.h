#pragma once
#include <bgfx/bgfx.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include "Profiling/ThreadCpuTime.h"
#include "Profiling/ThreadName.h"

namespace Moonlight
{
    // The thread bgfx's backend runs on when the renderer is threaded (BGFXRenderer::Create).
    //
    // bgfx splits a frame in two: the API thread records draws (everything BGFXRenderer::Render
    // submits) and bgfx::frame() hands them over; the render thread turns them into graphics API
    // calls and presents. Single-threaded, bgfx::frame() does both, so the main thread also pays
    // for the backend and sits in the present whenever the GPU is the limit. Threaded, it only
    // waits for the render thread to finish the frame before, then starts the next frame while
    // this thread works.
    //
    // The engine pumps bgfx::renderFrame() on a thread of its own instead of letting bgfx start
    // one, so the thread has a profiler lane and a name like every other engine thread (ME-321).
    // bgfx latches whichever thread first calls renderFrame() as its render thread for the life of
    // the process, so there is one of these: it parks between contexts and serves the next.
    class RenderThread
    {
    public:
        static RenderThread& Get()
        {
            static RenderThread instance;
            return instance;
        }

        // Call right before bgfx::init, on the thread that calls it (the API thread). Returns once
        // this thread is bgfx's render thread and pumping.
        void BeginContext()
        {
            std::unique_lock<std::mutex> lock( m_mutex );
            if( !m_thread.joinable() )
            {
                m_thread = std::thread( [this]() { Main(); } );
            }
            ++m_requested;
            m_wake.notify_all();
            m_state.wait( lock, [this]() { return m_latched; } );
        }

        // Call after bgfx::shutdown (or a failed bgfx::init): the thread parks until the next context.
        void EndContext()
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            m_ended = m_requested;
            m_wake.notify_all();
        }

        // The last frame this thread rendered: how long its bgfx::renderFrame() call took, and how
        // much of that the thread was blocked rather than running (-1 where thread CPU time can't
        // be read). Blocked covers the wait for the API thread's frame (bgfx's waitSubmit
        // statistic, which the reader takes off) and every wait on the GPU: the swap chain image,
        // the frames in flight, the present. Read from the API thread; a frame or so behind.
        int64_t GetLastFrameNanoseconds() const { return m_lastFrameNanoseconds.load( std::memory_order_relaxed ); }
        int64_t GetLastBlockedNanoseconds() const { return m_lastBlockedNanoseconds.load( std::memory_order_relaxed ); }
        // The CPU time that frame's call used: the backend's own work (-1 as above).
        int64_t GetLastCpuNanoseconds() const { return m_lastCpuNanoseconds.load( std::memory_order_relaxed ); }

        RenderThread( const RenderThread& ) = delete;
        RenderThread& operator=( const RenderThread& ) = delete;

    private:
        RenderThread() = default;

        ~RenderThread()
        {
            {
                std::lock_guard<std::mutex> lock( m_mutex );
                m_quit = true;
                m_ended = m_requested;
            }
            m_wake.notify_all();
            if( m_thread.joinable() )
            {
                m_thread.join();
            }
        }

        void Main()
        {
            ME_PROFILE_THREAD( "Render Thread" );
            // No context exists yet, so this draws nothing: it marks this thread as the render
            // thread, which is what makes the bgfx::init that follows multithreaded.
            bgfx::renderFrame();
            {
                std::lock_guard<std::mutex> lock( m_mutex );
                m_latched = true;
            }
            m_state.notify_all();

            uint64_t served = 0;
            for( ;; )
            {
                {
                    std::unique_lock<std::mutex> lock( m_mutex );
                    m_wake.wait( lock, [this, served]() { return m_quit || m_requested != served; } );
                    if( m_quit )
                    {
                        return;
                    }
                    served = m_requested;
                }
                Pump( served );
            }
        }

        // One context's frames: until bgfx::shutdown hands back Exiting, or the context never came.
        void Pump( uint64_t InContext )
        {
            for( ;; )
            {
                bgfx::RenderFrame::Enum result;
                const auto wallStart = std::chrono::steady_clock::now();
                const int64_t cpuStart = Profiling::ThreadCpuNanoseconds();
                {
                    // The wait for the API thread's next frame is inside this zone too; bgfx's
                    // statistics tell the two apart (FrameStats' render thread time).
                    OPTICK_EVENT( "Render Thread Frame", Optick::Category::Rendering );
                    result = bgfx::renderFrame( kPumpTimeoutMilliseconds );
                }
                if( result == bgfx::RenderFrame::Exiting )
                {
                    return;
                }
                if( result == bgfx::RenderFrame::Render )
                {
                    const int64_t wall = std::chrono::duration_cast<std::chrono::nanoseconds>( std::chrono::steady_clock::now() - wallStart ).count();
                    const int64_t cpuEnd = Profiling::ThreadCpuNanoseconds();
                    m_lastFrameNanoseconds.store( wall, std::memory_order_relaxed );
                    const bool measured = cpuStart >= 0 && cpuEnd >= cpuStart;
                    m_lastCpuNanoseconds.store( measured ? cpuEnd - cpuStart : -1, std::memory_order_relaxed );
                    m_lastBlockedNanoseconds.store( measured ? ( wall > cpuEnd - cpuStart ? wall - ( cpuEnd - cpuStart ) : 0 ) : -1, std::memory_order_relaxed );
                }
                if( result == bgfx::RenderFrame::NoContext )
                {
                    // bgfx::init hasn't made the context yet, or it failed and EndContext said so.
                    {
                        std::lock_guard<std::mutex> lock( m_mutex );
                        if( m_quit || m_ended >= InContext )
                        {
                            return;
                        }
                    }
                    std::this_thread::sleep_for( std::chrono::microseconds( 200 ) );
                }
                else if( result == bgfx::RenderFrame::Timeout )
                {
                    // No frame came: the process may be exiting without a bgfx::shutdown (a crash
                    // path, a test that leaks its renderer); don't hold its exit up.
                    std::lock_guard<std::mutex> lock( m_mutex );
                    if( m_quit )
                    {
                        return;
                    }
                }
            }
        }

        // How long one renderFrame waits for the API thread before it comes back to check for a quit.
        static constexpr int32_t kPumpTimeoutMilliseconds = 100;

        std::atomic<int64_t> m_lastFrameNanoseconds{ 0 };
        std::atomic<int64_t> m_lastBlockedNanoseconds{ -1 };
        std::atomic<int64_t> m_lastCpuNanoseconds{ -1 };
        std::thread m_thread;
        std::mutex m_mutex;
        std::condition_variable m_wake;
        std::condition_variable m_state;
        uint64_t m_requested = 0;
        uint64_t m_ended = 0;
        bool m_latched = false;
        bool m_quit = false;
    };
}

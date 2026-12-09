#include "JobSystem.h"
#include "CLog.h"
#include "Dementia.h"
#include "Jobs/ThreadMode.h"
#include "optick.h"
#include "Profiling/ThreadName.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>
#include <string>
#include <utility>

#if USING( ME_PLATFORM_WINDOWS )
#include <Windows.h>
#include <intrin.h>
#elif USING( ME_PLATFORM_MACOS )
#include <sys/sysctl.h>
#elif USING( ME_PLATFORM_LINUX )
// /sys topology files, read with <fstream>.
#else
#error "No branch for this platform: name it (Tools/LintPlatformBranches.py)"
#endif
#if defined( __x86_64__ ) || defined( __i386__ )
#include <immintrin.h>
#endif

namespace Jobs
{
    namespace
    {
        thread_local uint32_t s_threadIndex = 0;
        // Job bodies running on this thread right now (nested jobs run inside a helping Wait).
        thread_local int s_jobDepth = 0;
        // Time this thread's current outermost job spent idle inside nested Waits (other threads were
        // running what it waited for): its timer leaves that out of the lane's busy time.
        thread_local uint64_t s_nestedIdleNanoseconds = 0;

        int64_t NowNanoseconds()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count();
        }

        // Set before first use (--job-workers); kDefaultWorkers = physical cores - 1.
        std::atomic<uint32_t> s_defaultWorkerCount{ JobSystem::kDefaultWorkers };

        // How long a worker with nothing to do, and a thread waiting on a counter, keep looking
        // before they give the core up: long enough to catch the next loop of a busy stretch of the
        // frame, short enough that idle workers aren't a load of their own.
        constexpr std::chrono::microseconds kWorkerSpin( 20 );
        constexpr std::chrono::microseconds kWaitSpin( 200 );
        // Clock reads are the expensive part of a spin: one every this many looks.
        constexpr uint32_t kSpinsPerClockRead = 64;

        // Tells the core this is a spin loop: saves power and gives the core's other thread room.
        inline void CpuRelax()
        {
#if defined( _M_X64 ) || defined( _M_IX86 ) || defined( __x86_64__ ) || defined( __i386__ )
            _mm_pause();
#elif defined( __aarch64__ ) || defined( _M_ARM64 )
#if USING( ME_PLATFORM_WINDOWS )
            __yield();
#elif USING( ME_PLATFORM_LINUX ) || USING( ME_PLATFORM_MACOS )
            __asm__ __volatile__( "yield" );
#else
#error "No branch for this platform: name it (Tools/LintPlatformBranches.py)"
#endif
#else
            std::this_thread::yield();
#endif
        }
    }


    uint32_t GetPhysicalCoreCount()
    {
        const uint32_t hardware = std::max( 1u, std::thread::hardware_concurrency() );
#if USING( ME_PLATFORM_LINUX )
        // One (package, core) pair per core, whichever of its threads reports it.
        std::set<std::pair<int, int>> cores;
        for( uint32_t cpu = 0; cpu < hardware * 4 && cpu < 4096; ++cpu )
        {
            const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string( cpu ) + "/topology/";
            std::ifstream coreFile( base + "core_id" );
            std::ifstream packageFile( base + "physical_package_id" );
            int core = -1;
            int package = 0;
            if( !( coreFile >> core ) )
            {
                continue;
            }
            packageFile >> package;
            cores.insert( { package, core } );
        }
        return cores.empty() ? hardware : std::min( hardware, static_cast<uint32_t>( cores.size() ) );
#elif USING( ME_PLATFORM_WINDOWS )
        DWORD length = 0;
        GetLogicalProcessorInformationEx( RelationProcessorCore, nullptr, &length );
        if( length == 0 )
        {
            return hardware;
        }
        std::string buffer( length, '\0' );
        if( !GetLogicalProcessorInformationEx( RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>( buffer.data() ), &length ) )
        {
            return hardware;
        }
        uint32_t cores = 0;
        for( DWORD offset = 0; offset < length; )
        {
            const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>( buffer.data() + offset );
            if( info->Size == 0 )
            {
                break;
            }
            cores += info->Relationship == RelationProcessorCore ? 1u : 0u;
            offset += info->Size;
        }
        return cores == 0 ? hardware : std::min( hardware, cores );
#elif USING( ME_PLATFORM_MACOS )
        int cores = 0;
        size_t size = sizeof( cores );
        if( sysctlbyname( "hw.physicalcpu", &cores, &size, nullptr, 0 ) != 0 || cores <= 0 )
        {
            return hardware;
        }
        return std::min( hardware, static_cast<uint32_t>( cores ) );
#else
#error "No branch for this platform: name it (Tools/LintPlatformBranches.py)"
#endif
    }


    void JobSystem::SetDefaultWorkerCount( uint32_t InWorkerCount )
    {
        s_defaultWorkerCount.store( InWorkerCount, std::memory_order_relaxed );
    }


    JobSystem& JobSystem::GetUnstarted()
    {
        static JobSystem instance;
        return instance;
    }


    JobSystem& JobSystem::Get()
    {
        JobSystem& instance = GetUnstarted();
        instance.EnsureStarted();
        return instance;
    }


    JobSystem::JobTimer::JobTimer( JobSystem& InSystem )
        : m_system( InSystem )
        , m_outermost( s_jobDepth++ == 0 )
    {
        if( m_outermost )
        {
            m_start = NowNanoseconds();
            s_nestedIdleNanoseconds = 0;
        }
    }


    JobSystem::JobTimer::~JobTimer()
    {
        --s_jobDepth;
        if( !m_system.m_lanes )
        {
            return;
        }
        LaneCounters& lane = m_system.m_lanes[s_threadIndex < m_system.m_queueCount ? s_threadIndex : 0];
        lane.Jobs.fetch_add( 1, std::memory_order_relaxed );
        if( m_outermost )
        {
            const uint64_t elapsed = static_cast<uint64_t>( NowNanoseconds() - m_start );
            const uint64_t idle = s_nestedIdleNanoseconds;
            s_nestedIdleNanoseconds = 0;
            lane.BusyNanoseconds.fetch_add( elapsed > idle ? elapsed - idle : 0, std::memory_order_relaxed );
        }
    }


    JobSystem::~JobSystem()
    {
        Shutdown();
    }


    uint32_t JobSystem::GetCurrentThreadIndex()
    {
        return s_threadIndex;
    }


    void JobSystem::EnsureStarted()
    {
        if( !m_started.load( std::memory_order_acquire ) )
        {
            Init( kDefaultWorkers );
        }
    }


    void JobSystem::Init( uint32_t workerCount )
    {
        std::lock_guard<std::mutex> lock( m_startMutex );
        if( m_started.load( std::memory_order_acquire ) )
        {
            return;
        }

        if( workerCount == kDefaultWorkers )
        {
            workerCount = s_defaultWorkerCount.load( std::memory_order_relaxed );
        }
        if( workerCount == kDefaultWorkers )
        {
            // A worker per core but the calling thread's: none on a single core.
            const uint32_t cores = GetPhysicalCoreCount();
            workerCount = cores > 0 ? cores - 1 : 0;
        }
        if( IsNoThreads() )
        {
            // ME-447: no workers. Push runs every job inline and ParallelFor runs on the caller.
            workerCount = 0;
        }

        m_queueCount = workerCount + 1;
        m_queues.reset( new Queue[m_queueCount] );
        m_lanes.reset( new LaneCounters[m_queueCount] );
        m_waitNanoseconds.store( 0, std::memory_order_relaxed );
        m_laneNames.clear();
        m_laneNames.reserve( m_queueCount );
        m_laneNames.emplace_back( "Main" );
        for( uint32_t i = 1; i < m_queueCount; ++i )
        {
            m_laneNames.push_back( "Job Worker " + std::to_string( i ) );
        }
        m_running.store( true, std::memory_order_release );

        m_workers.reserve( workerCount );
        for( uint32_t i = 0; i < workerCount; ++i )
        {
            m_workers.emplace_back( [this, i]() { WorkerMain( i + 1 ); } );
        }
        m_started.store( true, std::memory_order_release );
    }


    void JobSystem::Shutdown()
    {
        std::lock_guard<std::mutex> lock( m_startMutex );
        if( !m_started.load( std::memory_order_acquire ) )
        {
            return;
        }

        m_running.store( false, std::memory_order_seq_cst );
        m_wake.release( static_cast<std::ptrdiff_t>( m_workers.size() ) );
        for( std::thread& worker : m_workers )
        {
            if( worker.joinable() )
            {
                worker.join();
            }
        }
        m_workers.clear();

        // Drop anything that was never run.
        for( uint32_t i = 0; i < m_queueCount; ++i )
        {
            for( Job& job : m_queues[i].Jobs )
            {
                if( job.DeleteContext )
                {
                    job.DeleteContext( job.Context );
                }
                if( job.Owner )
                {
                    job.Owner->Pending.fetch_sub( 1, std::memory_order_release );
                }
            }
            m_queues[i].Jobs.clear();
            m_queues[i].Count.store( 0, std::memory_order_relaxed );
        }
        m_queuedJobs.store( 0 );
        m_started.store( false, std::memory_order_release );
    }


    void JobSystem::Submit( Counter& counter, RangeFunction function, void* context, uint32_t begin, uint32_t end, const char* InName )
    {
        EnsureStarted();
        Job job;
        job.Function = function;
        job.Context = context;
        job.Begin = begin;
        job.End = end;
        job.Owner = &counter;
        job.Name = InName;
        counter.Pending.fetch_add( 1, std::memory_order_relaxed );
        Push( &job, 1 );
    }


    void JobSystem::Push( const Job* jobs, size_t count )
    {
        EnsureStarted();
        if( m_workers.empty() )
        {
            // No workers (shut down): run inline so callers never hang.
            for( size_t i = 0; i < count; ++i )
            {
                Job job = jobs[i];
                Execute( job );
            }
            return;
        }

        Queue& queue = m_queues[s_threadIndex < m_queueCount ? s_threadIndex : 0];
        {
            std::lock_guard<std::mutex> lock( queue.Lock );
            queue.Jobs.insert( queue.Jobs.end(), jobs, jobs + count );
            queue.Count.store( static_cast<uint32_t>( queue.Jobs.size() ), std::memory_order_release );
        }
        // Sequentially consistent with the sleeping count below and with a worker's own pair (it
        // counts itself asleep, then reads this): one of the two always sees the other.
        m_queuedJobs.fetch_add( static_cast<int32_t>( count ), std::memory_order_seq_cst );
        // Waking a sleeping thread costs the waker a few microseconds each, so the pusher wakes
        // one worker and gets on with its own batches; each worker that wakes to find more queued
        // wakes two more (WorkerMain). A big loop is at full strength in four rounds, and a small
        // one is over before the second.
        WakeWorkers( 1 );
    }


    void JobSystem::WakeWorkers( uint32_t InCount )
    {
        // A worker counts itself asleep and then looks at the queued count once more; this runs
        // after the queued count moved. One of the two always sees the other, so a job queued as a
        // worker goes to sleep is either seen by it or gets it a wake-up here. A count released
        // for a worker that didn't sleep after all wakes one later for nothing, once.
        const int32_t sleeping = m_sleepingWorkers.load( std::memory_order_seq_cst );
        if( sleeping <= 0 )
        {
            return;
        }
        m_wake.release( static_cast<std::ptrdiff_t>( InCount < static_cast<uint32_t>( sleeping ) ? InCount : static_cast<uint32_t>( sleeping ) ) );
    }


    bool JobSystem::TryPop( uint32_t threadIndex, Job& outJob )
    {
        if( m_queuedJobs.load( std::memory_order_acquire ) <= 0 )
        {
            return false;
        }

        // Own queue first, newest job first (cache-warm).
        {
            Queue& own = m_queues[threadIndex];
            if( own.Count.load( std::memory_order_acquire ) != 0 )
            {
                std::lock_guard<std::mutex> lock( own.Lock );
                if( !own.Jobs.empty() )
                {
                    outJob = own.Jobs.back();
                    own.Jobs.pop_back();
                    own.Count.store( static_cast<uint32_t>( own.Jobs.size() ), std::memory_order_release );
                    m_queuedJobs.fetch_sub( 1, std::memory_order_acq_rel );
                    return true;
                }
            }
        }

        // Steal the oldest job from someone else. A queue that says it is empty isn't touched.
        for( uint32_t offset = 1; offset < m_queueCount; ++offset )
        {
            Queue& victim = m_queues[( threadIndex + offset ) % m_queueCount];
            if( victim.Count.load( std::memory_order_acquire ) == 0 )
            {
                continue;
            }
            std::unique_lock<std::mutex> lock( victim.Lock, std::try_to_lock );
            if( !lock.owns_lock() )
            {
                // Busy; try it again on the next pass rather than contend.
                continue;
            }
            if( !victim.Jobs.empty() )
            {
                outJob = victim.Jobs.front();
                victim.Jobs.pop_front();
                victim.Count.store( static_cast<uint32_t>( victim.Jobs.size() ), std::memory_order_release );
                m_queuedJobs.fetch_sub( 1, std::memory_order_acq_rel );
                return true;
            }
        }
        return false;
    }


    void JobSystem::RunRange( void* InTask, uint32_t, uint32_t )
    {
        RangeTask& task = *static_cast<RangeTask*>( InTask );
        for( ;; )
        {
            const uint32_t batch = task.Next.fetch_add( 1, std::memory_order_relaxed );
            if( batch >= task.BatchCount )
            {
                return;
            }
            const uint32_t begin = batch * task.BatchSize;
            const uint32_t end = begin + task.BatchSize < task.Count ? begin + task.BatchSize : task.Count;
            // Each batch is a job in the lane's count, as when batches were queued one by one.
            JobTimer timer( *task.System );
            task.Invoke( task.Callable, begin, end );
        }
    }


    void JobSystem::Execute( Job& job )
    {
        if( job.Range )
        {
            // A ParallelFor helper: one zone for all the batches it claims; RunRange times each.
            OPTICK_EVENT_DYNAMIC( job.Name ? job.Name : "Job" );
            job.Function( job.Context, job.Begin, job.End );
        }
        else
        {
            // Each job's zone, on whichever thread runs it (a worker, or a thread helping in Wait).
            OPTICK_EVENT_DYNAMIC( job.Name ? job.Name : "Job" );
            JobTimer timer( *this );
            job.Function( job.Context, job.Begin, job.End );
        }
        if( job.DeleteContext )
        {
            job.DeleteContext( job.Context );
        }
        if( job.Owner )
        {
            job.Owner->Pending.fetch_sub( 1, std::memory_order_release );
        }
    }


    bool JobSystem::TryRunOne( uint32_t threadIndex )
    {
        Job job;
        if( !TryPop( threadIndex, job ) )
        {
            return false;
        }
        Execute( job );
        return true;
    }


    void JobSystem::Wait( Counter& counter )
    {
        if( counter.IsDone() )
        {
            return;
        }
        const uint32_t threadIndex = s_threadIndex < m_queueCount ? s_threadIndex : 0;
        if( m_workers.empty() && IsNoThreads() )
        {
            // No other thread can finish it in the no-threads mode: run whatever is queued here
            // and never sleep. (With zero workers otherwise, another thread may still be running
            // a job of this counter inline, so the loop below waits for it.)
            while( !counter.IsDone() && m_queueCount > 0 && TryRunOne( threadIndex ) )
            {
            }
            if( !counter.IsDone() )
            {
                CLog::Log( CLog::LogType::Error, "JobSystem::Wait: a counter with no workers to finish it (" + std::to_string( counter.Pending.load() ) + " pending); not waiting" );
            }
            return;
        }
        // Idle stretches (nothing left to run, the rest is on other threads) are timed: the main
        // thread's top-level waits report them as "waiting on jobs", and a wait inside a job takes
        // them out of that job's busy time. Jobs run while helping are neither.
        const bool timeMainWait = s_threadIndex == 0 && s_jobDepth == 0;
        const bool timeIdle = timeMainWait || s_jobDepth > 0;
        uint64_t idleNanoseconds = 0;
        int64_t idleSince = 0;
        int64_t spinSince = 0;
        uint32_t idleSpins = 0;
        while( !counter.IsDone() )
        {
            if( m_queueCount > 0 && TryRunOne( threadIndex ) )
            {
                if( idleSince != 0 )
                {
                    idleNanoseconds += static_cast<uint64_t>( NowNanoseconds() - idleSince );
                    idleSince = 0;
                }
                idleSpins = 0;
                spinSince = 0;
                continue;
            }
            // The remaining jobs are running on other threads. Most are done within a fraction of a
            // millisecond: look again without giving the core up, and only then start sleeping (a
            // sleep comes back tens of microseconds late, on every one of a frame's loops).
            if( idleSpins++ % kSpinsPerClockRead == 0 )
            {
                const int64_t now = NowNanoseconds();
                if( timeIdle && idleSince == 0 )
                {
                    idleSince = now;
                }
                if( spinSince == 0 )
                {
                    spinSince = now;
                }
                else if( now - spinSince > std::chrono::duration_cast<std::chrono::nanoseconds>( kWaitSpin ).count() )
                {
                    std::this_thread::sleep_for( std::chrono::microseconds( 50 ) );
                    continue;
                }
            }
            CpuRelax();
        }
        if( idleSince != 0 )
        {
            idleNanoseconds += static_cast<uint64_t>( NowNanoseconds() - idleSince );
        }
        if( timeMainWait )
        {
            m_waitNanoseconds.fetch_add( idleNanoseconds, std::memory_order_relaxed );
        }
        else if( s_jobDepth > 0 )
        {
            s_nestedIdleNanoseconds += idleNanoseconds;
        }
    }


    void JobSystem::TakeUtilization( Utilization& OutUtilization )
    {
        std::lock_guard<std::mutex> lock( m_startMutex );
        if( !m_started.load( std::memory_order_acquire ) || !m_lanes )
        {
            OutUtilization.Lanes.clear();
            OutUtilization.WaitNanoseconds = 0;
            return;
        }
        OutUtilization.Lanes.resize( m_queueCount );
        for( uint32_t i = 0; i < m_queueCount; ++i )
        {
            LaneUtilization& lane = OutUtilization.Lanes[i];
            lane.Kind = i == 0 ? LaneKind::Main : LaneKind::Worker;
            lane.Name = m_laneNames[i].c_str();
            lane.BusyNanoseconds = m_lanes[i].BusyNanoseconds.exchange( 0, std::memory_order_relaxed );
            lane.Jobs = m_lanes[i].Jobs.exchange( 0, std::memory_order_relaxed );
        }
        OutUtilization.WaitNanoseconds = m_waitNanoseconds.exchange( 0, std::memory_order_relaxed );
    }


    void JobSystem::WorkerMain( uint32_t threadIndex )
    {
        s_threadIndex = threadIndex;
        ME_PROFILE_THREAD( m_laneNames[threadIndex].c_str() );

        uint32_t idleSpins = 0;
        int64_t spinSince = 0;
        while( m_running.load( std::memory_order_acquire ) )
        {
            if( TryRunOne( threadIndex ) )
            {
                idleSpins = 0;
                spinSince = 0;
                continue;
            }

            // Nothing to run: keep looking for a moment (the next loop of a busy stretch finds this
            // worker ready), without the system call a yield is.
            if( idleSpins++ % kSpinsPerClockRead == 0 )
            {
                const int64_t now = NowNanoseconds();
                if( spinSince == 0 )
                {
                    spinSince = now;
                }
                else if( now - spinSince > std::chrono::duration_cast<std::chrono::nanoseconds>( kWorkerSpin ).count() )
                {
                    // Nothing for a while: sleep until work arrives (see WakeWorkers for why a job
                    // queued right now isn't missed; the timeout is only a guard).
                    OPTICK_EVENT( "Worker Sleep", Optick::Category::WaitEmpty );
                    m_sleepingWorkers.fetch_add( 1, std::memory_order_seq_cst );
                    if( m_queuedJobs.load( std::memory_order_seq_cst ) <= 0 && m_running.load( std::memory_order_seq_cst ) )
                    {
                        (void)m_wake.try_acquire_for( std::chrono::milliseconds( 100 ) );
                    }
                    m_sleepingWorkers.fetch_sub( 1, std::memory_order_seq_cst );
                    // Woken with more queued than this worker will take: pass the wake-up on.
                    if( m_queuedJobs.load( std::memory_order_seq_cst ) > 1 )
                    {
                        WakeWorkers( 2 );
                    }
                    idleSpins = 0;
                    spinSince = 0;
                    continue;
                }
            }
            CpuRelax();
        }
    }
}

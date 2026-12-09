#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <semaphore>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "Core/ISystem.h"

namespace Jobs
{
    // Tracks outstanding jobs. JobSystem::Wait() runs other jobs while it waits, so waiting from a
    // worker (nested parallelism) never deadlocks.
    struct Counter
    {
        std::atomic<int32_t> Pending{ 0 };

        bool IsDone() const { return Pending.load( std::memory_order_acquire ) == 0; }
    };

    // Who ran jobs in a frame (ME-320). Lane 0 is the main thread (and any other thread that isn't a
    // worker: they share it), running ParallelFor's first batch and jobs it picks up while waiting;
    // lanes 1..N are Job Worker 1..N. A lane kind per entry so another pool reports its own lanes
    // next to these: BackgroundLane::AppendUtilization adds Background 1..N (ME-319).
    enum class LaneKind : uint8_t
    {
        Main,
        Worker,
        Background,
    };

    struct LaneUtilization
    {
        LaneKind Kind = LaneKind::Worker;
        const char* Name = "";             // stable until the job system shuts down
        // Wall time running jobs. A job nested in another on the same thread is inside the outer one's
        // time, and a job's idle time inside a nested Wait (its inner jobs running elsewhere) is left
        // out, so lanes never count the same work twice.
        uint64_t BusyNanoseconds = 0;
        uint32_t Jobs = 0;                 // jobs run, nested ones included
    };

    struct Utilization
    {
        std::vector<LaneUtilization> Lanes;
        // Time the main thread spent inside Wait (ParallelFor's included) with nothing to run: it was
        // waiting for jobs other threads were running. Waits inside a job aren't counted here
        // (they come off that job's busy time instead).
        uint64_t WaitNanoseconds = 0;
    };

    // Cores, not hardware threads: two threads of one core share its caches and most of its speed.
    // Falls back to the hardware thread count where the platform won't say.
    uint32_t GetPhysicalCoreCount();

    // Work-stealing job system: one queue per thread (callers that aren't workers share queue 0),
    // workers pop their own queue newest-first and steal oldest-first from the others, and sleep
    // when there is nothing to do.
    //
    // ParallelFor doesn't queue its batches: it queues a few helpers that, with the caller, claim
    // batches from one shared counter. A loop of a hundred batches is then a handful of queue
    // operations, and a helper that arrives after the work is gone costs nothing.
    class JobSystem
        : public ISystem
    {
    public:
        ME_SYSTEM_ID( JobSystem );

        // Init's worker count meaning "the default": physical cores - 1, or none in the no-threads
        // mode.
        static constexpr uint32_t kDefaultWorkers = 0xFFFFFFFFu;

        // Process-wide instance, started on first use with (physical cores - 1) workers: the calling
        // thread is the last core's. The second hardware thread of each core is left to the threads
        // that aren't the frame's (the render thread, audio, the driver, loaders), and to the main
        // thread's own core, which a spinning sibling would slow. A single core gets no workers, and
        // the no-threads mode (Jobs::IsNoThreads, --no-threads) never has any: every job then runs
        // inline on the thread that queues it.
        static JobSystem& Get();
        // The worker count Get() starts with instead (kDefaultWorkers: the default above; 0: no
        // workers). Call before first use (--job-workers N).
        static void SetDefaultWorkerCount( uint32_t InWorkerCount );

        JobSystem() = default;
        ~JobSystem();
        JobSystem( const JobSystem& ) = delete;
        JobSystem& operator=( const JobSystem& ) = delete;

        // kDefaultWorkers = the default worker count (see Get); 0 = no workers. The no-threads mode
        // starts none whatever is asked.
        void Init( uint32_t workerCount = kDefaultWorkers );
        void Shutdown();

        uint32_t GetWorkerCount() const { return static_cast<uint32_t>( m_workers.size() ); }
        // Workers plus the calling thread: the useful amount of parallelism.
        uint32_t GetThreadCount() const { return GetWorkerCount() + 1; }

        // 0 on threads that aren't workers (e.g. the main thread), 1..N on workers.
        static uint32_t GetCurrentThreadIndex();

        // Runs fn() on some thread. The counter is incremented now and decremented when fn returns.
        // InName labels the job's profiler zone (a string literal: it's kept by pointer).
        template<typename Fn>
        void Run( Counter& counter, Fn&& fn, const char* InName = "Job" );

        // Blocks until the counter reaches zero, executing queued jobs meanwhile. In the no-threads
        // mode it never sleeps: it runs what is queued and returns (a counter nothing can finish is
        // logged).
        void Wait( Counter& counter );

        // Calls fn( begin, end ) over [0, count) split into batches of at least minBatchSize, on all
        // threads including the caller. Returns when every batch is done. No allocations.
        template<typename Fn>
        void ParallelFor( uint32_t count, uint32_t minBatchSize, Fn&& fn, const char* InName = "Job" );
        // The same, its jobs' profiler zones named (a string literal: it's kept by pointer).
        template<typename Fn>
        void ParallelFor( const char* InName, uint32_t count, uint32_t minBatchSize, Fn&& fn )
        {
            ParallelFor( count, minBatchSize, std::forward<Fn>( fn ), InName );
        }

        // Process-wide instance without starting it (Get() starts it).
        static JobSystem& GetUnstarted();

        // Copies the utilization counted since the previous call into OutUtilization and zeroes the
        // counters (FrameStats::EndFrame calls it once a frame on the main thread). Empty lanes when
        // the system isn't running. Reuses OutUtilization's storage: no allocations once sized.
        void TakeUtilization( Utilization& OutUtilization );

        // Low level: enqueue a raw range job (used by physics task callbacks).
        using RangeFunction = void ( * )( void* context, uint32_t begin, uint32_t end );
        void Submit( Counter& counter, RangeFunction function, void* context, uint32_t begin, uint32_t end, const char* InName = "Job" );

    private:
        struct Job
        {
            RangeFunction Function = nullptr;
            void* Context = nullptr;
            void ( *DeleteContext )( void* context ) = nullptr;
            uint32_t Begin = 0;
            uint32_t End = 0;
            Counter* Owner = nullptr;
            const char* Name = "Job";
            // A ParallelFor helper: it counts each batch it claims as a job itself (RunRange).
            bool Range = false;
        };

        struct alignas( 64 ) Queue
        {
            std::mutex Lock;
            std::deque<Job> Jobs;
            // Jobs in the queue, readable without the lock: a thief skips an empty queue instead
            // of taking (and bouncing) its mutex.
            std::atomic<uint32_t> Count{ 0 };
        };

        // One ParallelFor: the batches not yet claimed, shared by the caller and its helpers.
        struct RangeTask
        {
            JobSystem* System = nullptr;
            void* Callable = nullptr;
            RangeFunction Invoke = nullptr;
            uint32_t Count = 0;
            uint32_t BatchSize = 0;
            uint32_t BatchCount = 0;
            // The caller runs batch 0 itself.
            alignas( 64 ) std::atomic<uint32_t> Next{ 1 };
        };

        // Claims and runs batches of a RangeTask (the context) until none are left.
        static void RunRange( void* InTask, uint32_t, uint32_t );

        // One per lane (thread index), written with relaxed atomics: a worker writes only its own.
        struct alignas( 64 ) LaneCounters
        {
            std::atomic<uint64_t> BusyNanoseconds{ 0 };
            std::atomic<uint32_t> Jobs{ 0 };
        };

        // Counts one job body run on this thread for its lane: a job, and its time unless it runs
        // inside another job on this thread (then the outer one's time already covers it). The
        // outermost one leaves out its idle time inside nested Waits.
        class JobTimer
        {
        public:
            explicit JobTimer( JobSystem& InSystem );
            ~JobTimer();
            JobTimer( const JobTimer& ) = delete;
            JobTimer& operator=( const JobTimer& ) = delete;

        private:
            JobSystem& m_system;
            int64_t m_start = 0;
            bool m_outermost = false;
        };

        void Push( const Job* jobs, size_t count );
        void WakeWorkers( uint32_t InCount );
        bool TryRunOne( uint32_t threadIndex );
        bool TryPop( uint32_t threadIndex, Job& outJob );
        void Execute( Job& job );
        void WorkerMain( uint32_t threadIndex );
        void EnsureStarted();

        std::vector<std::thread> m_workers;
        std::unique_ptr<Queue[]> m_queues;
        uint32_t m_queueCount = 0;
        std::unique_ptr<LaneCounters[]> m_lanes;
        std::vector<std::string> m_laneNames;
        std::atomic<uint64_t> m_waitNanoseconds{ 0 };
        std::atomic<bool> m_running{ false };
        std::atomic<bool> m_started{ false };
        std::mutex m_startMutex;
        // Read by every idle worker on every spin and written by every push and pop: on a line of
        // its own, so those writes don't invalidate the members around it.
        alignas( 64 ) std::atomic<int32_t> m_queuedJobs{ 0 };

        // Sleeping workers wait on this: a push releases one count per job, which wakes that many
        // of them in one system call, each on its own (a condition variable would hand them one
        // mutex to queue on first).
        alignas( 64 ) std::counting_semaphore<> m_wake{ 0 };
        std::atomic<int32_t> m_sleepingWorkers{ 0 };
    };

    // ---------------------------------------------------------------------------------------------

    template<typename Fn>
    void JobSystem::Run( Counter& counter, Fn&& fn, const char* InName )
    {
        using Callable = std::decay_t<Fn>;
        Job job;
        job.Context = new Callable( std::forward<Fn>( fn ) );
        job.Function = []( void* context, uint32_t, uint32_t ) { ( *static_cast<Callable*>( context ) )(); };
        job.DeleteContext = []( void* context ) { delete static_cast<Callable*>( context ); };
        job.Owner = &counter;
        job.Name = InName;
        counter.Pending.fetch_add( 1, std::memory_order_relaxed );
        Push( &job, 1 );
    }


    template<typename Fn>
    void JobSystem::ParallelFor( uint32_t count, uint32_t minBatchSize, Fn&& fn, const char* InName )
    {
        if( count == 0 )
        {
            return;
        }
        EnsureStarted();

        minBatchSize = minBatchSize == 0 ? 1 : minBatchSize;
        // A few batches per thread smooths out uneven work.
        const uint32_t targetBatches = GetThreadCount() * 4;
        uint32_t batchSize = ( count + targetBatches - 1 ) / targetBatches;
        batchSize = batchSize < minBatchSize ? minBatchSize : batchSize;
        const uint32_t batchCount = ( count + batchSize - 1 ) / batchSize;

        if( batchCount <= 1 || m_workers.empty() )
        {
            fn( 0u, count );
            return;
        }

        using Callable = std::remove_reference_t<Fn>;
        RangeTask task;
        task.System = this;
        task.Callable = const_cast<void*>( static_cast<const void*>( &fn ) );
        task.Invoke = []( void* context, uint32_t begin, uint32_t end ) { ( *static_cast<Callable*>( context ) )( begin, end ); };
        task.Count = count;
        task.BatchSize = batchSize;
        task.BatchCount = batchCount;

        // One helper per batch beyond the caller's own, and no more than there are workers: each
        // claims batches until none are left, so a late one finds nothing and returns.
        const uint32_t helpers = batchCount - 1 < GetWorkerCount() ? batchCount - 1 : GetWorkerCount();
        Counter counter;
        counter.Pending.store( static_cast<int32_t>( helpers ), std::memory_order_relaxed );

        constexpr uint32_t kChunk = 64;
        Job jobs[kChunk];
        uint32_t queued = 0;
        for( uint32_t helper = 0; helper < helpers; ++helper )
        {
            Job& job = jobs[queued++];
            job = Job();
            job.Function = &JobSystem::RunRange;
            job.Context = &task;
            job.Owner = &counter;
            job.Name = InName;
            job.Range = true;
            if( queued == kChunk )
            {
                Push( jobs, queued );
                queued = 0;
            }
        }
        if( queued > 0 )
        {
            Push( jobs, queued );
        }

        // The first batch here, right away; then whatever the helpers haven't claimed.
        {
            JobTimer timer( *this );
            fn( 0u, batchSize < count ? batchSize : count );
        }
        RunRange( &task, 0u, 0u );
        // Every helper has to have come and gone before the task (on this stack) does.
        Wait( counter );
    }
}

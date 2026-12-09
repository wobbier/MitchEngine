#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Jobs
{
    // The no-threads mode (ME-447..ME-450, the WebAssembly epic's single-threaded base): the engine
    // starts no thread of its own and everything runs on the calling (main) thread.
    //
    //   - JobSystem runs with zero workers: Run, Submit and ParallelFor execute inline.
    //   - BackgroundLane never starts: tasks run inline when submitted, futures are ready at once.
    //   - ResourceCache starts no loader or reimport threads: PumpAsyncLoads runs queued loads'
    //     background parts itself, within its time budget.
    //   - The render thread, the file watcher and the script runtime's init thread stay off.
    //
    // On with --no-threads on the command line, or SetNoThreads( true ) before anything starts a
    // thread; always on in the browser build (ME_PLATFORM_WEB), where the main thread may not block.
    bool IsNoThreads();
    // Overrides the command line (tests, tools). Call before any thread site runs: a pool that
    // already started keeps its threads.
    void SetNoThreads( bool InNoThreads );
    // Forgets a SetNoThreads override: the command line (or the platform) decides again.
    void ClearNoThreadsOverride();

    // The no-threads check (ME-450): every engine thread names itself first (ME_PROFILE_THREAD),
    // which reports here. A thread that starts while the mode is on is a bug: it is logged as an
    // error ("No threads: thread '<name>' started") and counted.
    void NoteThreadStarted( const char* InName );
    // Threads that started while the mode was on, since the process started.
    uint32_t GetThreadsStartedInNoThreadsMode();
    std::vector<std::string> GetThreadNamesStartedInNoThreadsMode();
    // Forgets the ones named InName (a test that starts one on purpose).
    void ForgetThreadStartedInNoThreadsMode( const std::string& InName );
}

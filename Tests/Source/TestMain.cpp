#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "CLog.h"
#include "Core/CommandLine.h"
#include "Engine/Project.h"
#include "Jobs/BackgroundLane.h"
#include "Jobs/JobSystem.h"
#include "Jobs/ThreadMode.h"
#include "Resource/ResourceCache.h"
#include <cstdio>

int main( int argc, char** argv )
{
    CommandLine::Set( argc, argv );
    // --no-threads holds for the whole run: some tests set a command line of their own.
    Jobs::SetNoThreads( Jobs::IsNoThreads() );
    // The VFS roots, as every executable sets them: the working directory and its engine (a
    // game checkout's Engine/, or an engine checkout itself).
    if( !Project::InitFromCommandLine() )
    {
        return 1;
    }

    // Keep test output readable: only warnings and errors from the engine reach the console.
    CLog::GetInstance().SetLogVerbosity( CLog::LogType::Warning );

    doctest::Context context;
    context.applyCommandLine( argc, argv );
    int result = context.run();

    // --no-threads (ME-447..ME-450): the whole suite on the main thread. The run fails if an
    // engine thread started anyway (Jobs::NoteThreadStarted, from ME_PROFILE_THREAD).
    if( Jobs::IsNoThreads() && !context.shouldExit() )
    {
        const std::vector<std::string> started = Jobs::GetThreadNamesStartedInNoThreadsMode();
        std::printf( "[no-threads] job workers %u, background %u, resource loaders %u, engine threads started %zu\n",
            Jobs::JobSystem::GetUnstarted().GetWorkerCount(), Jobs::BackgroundLane::GetUnstarted().GetThreadCount(),
            ResourceCache::GetPoolThreadCount(), started.size() );
        for( const std::string& name : started )
        {
            std::printf( "[no-threads] FAILED: thread '%s' started in the no-threads mode\n", name.c_str() );
        }
        if( !started.empty() && result == 0 )
        {
            result = 1;
        }
    }
    return result;
}

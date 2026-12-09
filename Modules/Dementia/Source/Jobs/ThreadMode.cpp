#include "ThreadMode.h"
#include "CLog.h"
#include "Core/CommandLine.h"
#include "Dementia.h"
#include <algorithm>
#include <atomic>
#include <mutex>

// An undefined ME_THREADS would read as off below and put every run in the no-threads mode.
#if !defined( ME_THREADS )
#error "Dementia.h predates ME_THREADS: a stale precompiled header"
#endif

namespace Jobs
{
    namespace
    {
        // -1: no override (the command line, or the platform, decides); 0 / 1: SetNoThreads.
        std::atomic<int> s_override{ -1 };

        std::mutex& StartedLock()
        {
            static std::mutex lock;
            return lock;
        }


        std::vector<std::string>& StartedNames()
        {
            static std::vector<std::string> names;
            return names;
        }
    }


    bool IsNoThreads()
    {
#if USING( ME_PLATFORM_WEB ) || !USING( ME_THREADS )
        // The browser's main thread may not block and the first web build has no threads at all;
        // a native target without HasThreads (ME_THREADS off) is its twin.
        return true;
#else
        const int forced = s_override.load( std::memory_order_acquire );
        if( forced >= 0 )
        {
            return forced == 1;
        }
        // Read every time rather than cached: CommandLine::Set runs first thing in main(), and a
        // static initializer that asks before then mustn't fix the answer for the whole run.
        return CommandLine::Has( "--no-threads" );
#endif
    }


    void SetNoThreads( bool InNoThreads )
    {
        s_override.store( InNoThreads ? 1 : 0, std::memory_order_release );
    }


    void ClearNoThreadsOverride()
    {
        s_override.store( -1, std::memory_order_release );
    }


    void NoteThreadStarted( const char* InName )
    {
        if( !IsNoThreads() )
        {
            return;
        }
        const std::string name = InName ? InName : "?";
        {
            std::lock_guard<std::mutex> lock( StartedLock() );
            StartedNames().push_back( name );
        }
        CLog::Log( CLog::LogType::Error, "No threads: thread '" + name + "' started while the no-threads mode is on" );
    }


    uint32_t GetThreadsStartedInNoThreadsMode()
    {
        std::lock_guard<std::mutex> lock( StartedLock() );
        return static_cast<uint32_t>( StartedNames().size() );
    }


    std::vector<std::string> GetThreadNamesStartedInNoThreadsMode()
    {
        std::lock_guard<std::mutex> lock( StartedLock() );
        return StartedNames();
    }


    void ForgetThreadStartedInNoThreadsMode( const std::string& InName )
    {
        std::lock_guard<std::mutex> lock( StartedLock() );
        std::vector<std::string>& names = StartedNames();
        names.erase( std::remove( names.begin(), names.end(), InName ), names.end() );
    }
}

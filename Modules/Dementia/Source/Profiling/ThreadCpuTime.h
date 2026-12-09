#pragma once
#include "Dementia.h"
#include <cstdint>

#if USING( ME_PLATFORM_WIN64 )
#include <Windows.h>
#include <intrin.h>
#elif USING( ME_PLATFORM_POSIX )
#include <time.h>
#elif USING( ME_PLATFORM_UWP )
#else
#error "No branch for this platform: name it (Tools/LintPlatformBranches.py)"
#endif

namespace Profiling
{
    // CPU time the calling thread has run for, in nanoseconds, or -1 where it can't be read. The
    // difference between two reads, taken from the wall time between them, is how long the thread
    // sat blocked (a wait on the GPU, a semaphore, the display): what the frame pacer measures.
    // Cheap enough for a few calls a frame, not for a scope macro.
    inline int64_t ThreadCpuNanoseconds()
    {
#if USING( ME_PLATFORM_POSIX )
        timespec now;
        if( clock_gettime( CLOCK_THREAD_CPUTIME_ID, &now ) != 0 )
        {
            return -1;
        }
        return static_cast<int64_t>( now.tv_sec ) * 1000000000ll + static_cast<int64_t>( now.tv_nsec );
#elif USING( ME_PLATFORM_WIN64 ) && ( defined( _M_X64 ) || defined( _M_IX86 ) )
        // QueryThreadCycleTime counts timestamp-counter cycles while the thread runs (GetThreadTimes
        // only moves at the scheduler's tick). The counter's rate comes from the first two calls at
        // least 20 ms apart, measured against the performance counter; until then: unknown.
        struct Calibration
        {
            LARGE_INTEGER Frequency{};
            LARGE_INTEGER StartCounter{};
            unsigned __int64 StartCycles = 0;
            double NanosecondsPerCycle = 0.0;
        };
        static Calibration s_calibration = []() {
            Calibration calibration;
            QueryPerformanceFrequency( &calibration.Frequency );
            QueryPerformanceCounter( &calibration.StartCounter );
            calibration.StartCycles = __rdtsc();
            return calibration;
        }();
        // Benign race: every thread computes the same value from the same start.
        if( s_calibration.NanosecondsPerCycle <= 0.0 )
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter( &now );
            const double seconds = static_cast<double>( now.QuadPart - s_calibration.StartCounter.QuadPart ) / static_cast<double>( s_calibration.Frequency.QuadPart );
            const unsigned __int64 cycles = __rdtsc() - s_calibration.StartCycles;
            if( seconds < 0.02 || cycles == 0 )
            {
                return -1;
            }
            s_calibration.NanosecondsPerCycle = seconds * 1e9 / static_cast<double>( cycles );
        }
        ULONG64 threadCycles = 0;
        if( !QueryThreadCycleTime( GetCurrentThread(), &threadCycles ) )
        {
            return -1;
        }
        return static_cast<int64_t>( static_cast<double>( threadCycles ) * s_calibration.NanosecondsPerCycle );
#elif USING( ME_PLATFORM_WINDOWS )
        // UWP, and Win64 on ARM: no cycle counter to calibrate.
        return -1;
#else
#error "No branch for this platform: name it (Tools/LintPlatformBranches.py)"
#endif
    }
}

#include <doctest/doctest.h>
#include "Engine/FramePacer.h"
#include <algorithm>
#include <chrono>
#include <cmath>

// The pacer against a model of the pipeline it paces, on a clock the test owns: a main thread that
// works for Work milliseconds, a backend that records for Backend milliseconds and then can't
// reach the swap chain before the GPU finished the frame before, and a GPU that takes Gpu
// milliseconds a frame. No sleeping, no real time: every number below is exact arithmetic.
namespace FramePacerTests
{
    struct Pipeline
    {
        double Work = 3.0;
        double Backend = 2.0;
        double Gpu = 10.0;
        // The backend's work after the swap chain is acquired (the present pass and the submit).
        double Tail = 0.2;
        // The main thread's work swings by this much, frame to frame.
        double WorkSwing = 0.0;
        bool VSync = false;
    };

    struct Outcome
    {
        // Averages over the second half of the run, in milliseconds.
        double Period = 0.0;
        // From a frame's start to the GPU finishing it.
        double Latency = 0.0;
        // The backend's wait on the GPU.
        double Blocked = 0.0;
        double Delay = 0.0;
        // The GPU's idle time a frame: what pacing must not add.
        double GpuIdle = 0.0;
    };

    Outcome Run( FramePacer::Mode InMode, const Pipeline& InPipeline, int InFrames = 600 )
    {
        using Clock = FramePacer::Clock;
        const Clock::time_point origin{ std::chrono::seconds( 1000 ) };
        auto at = [&origin]( double InMilliseconds ) {
            return origin + std::chrono::duration_cast<Clock::duration>( std::chrono::duration<double, std::milli>( InMilliseconds ) );
        };

        FramePacer pacer;
        pacer.SetMode( InMode );

        double now = 0.0;            // the main thread's time
        double backendDone = 0.0;    // when the backend finished submitting the frame before
        double gpuDone = 0.0;        // when the GPU finished the frame before
        double lastBlocked = 0.0;
        double delay = 0.0;
        Outcome sums;
        int counted = 0;
        for( int frame = 0; frame < InFrames; ++frame )
        {
            // A fixed pattern, so a run is the same every time.
            const double work = InPipeline.Work + InPipeline.WorkSwing * ( ( frame * 7 ) % 5 - 2 ) / 2.0;
            const double start = now + delay;
            const double handOff = start + work;
            // bgfx::frame() returns once the backend finished the frame before.
            const double returned = std::max( handOff, backendDone );
            // The backend records the frame, then waits for the GPU to finish the frame before.
            const double atSwapChain = returned + InPipeline.Backend;
            const double blocked = std::max( 0.0, gpuDone - atSwapChain );
            const double submitted = std::max( atSwapChain, gpuDone ) + InPipeline.Tail;
            const double idle = std::max( 0.0, submitted - gpuDone );
            const double done = submitted + InPipeline.Gpu;

            // What the statistics say when this bgfx::frame() returns: the frame before.
            FramePacer::Input input;
            input.Threaded = true;
            input.SubmitAge = returned - backendDone;
            input.Work = work;
            input.Gpu = InPipeline.Gpu;
            input.BackendCpu = InPipeline.Backend + InPipeline.Tail;
            input.BackendBlocked = lastBlocked;
            input.VSync = InPipeline.VSync;
            pacer.Update( input, at( returned ) );
            delay = pacer.PlanDelay( at( returned ) );

            if( frame >= InFrames / 2 )
            {
                sums.Period += done - gpuDone;
                sums.Latency += done - start;
                sums.Blocked += blocked;
                sums.Delay += delay;
                sums.GpuIdle += idle;
                ++counted;
            }
            now = returned;
            backendDone = submitted;
            gpuDone = done;
            lastBlocked = blocked;
        }
        sums.Period /= counted;
        sums.Latency /= counted;
        sums.Blocked /= counted;
        sums.Delay /= counted;
        sums.GpuIdle /= counted;
        return sums;
    }
}


TEST_CASE( "Frame pacer: off never waits" )
{
    using namespace FramePacerTests;
    const Outcome off = Run( FramePacer::Mode::Off, Pipeline() );
    CHECK( off.Delay == doctest::Approx( 0.0 ) );
    // The GPU is the limit: its period, and two periods of queue in front of it.
    CHECK( off.Period == doctest::Approx( 10.2 ) );
    CHECK( off.Latency == doctest::Approx( 30.6 ).epsilon( 0.02 ) );
}


TEST_CASE( "Frame pacer: a GPU-bound frame starts just in time, at the same frame rate" )
{
    using namespace FramePacerTests;
    const Pipeline pipeline;
    const Outcome off = Run( FramePacer::Mode::Off, pipeline );
    const Outcome handOff = Run( FramePacer::Mode::HandOff, pipeline );
    const Outcome full = Run( FramePacer::Mode::Full, pipeline );

    // Hand-off: the frame no longer waits in front of the backend, which still waits on the GPU.
    CHECK( handOff.Period == doctest::Approx( off.Period ).epsilon( 0.005 ) );
    CHECK( handOff.Latency < off.Latency - 5.0 );
    CHECK( handOff.Blocked > 5.0 );

    // Full: the backend reaches the swap chain as the GPU comes free. Work + backend + GPU, and
    // the margin: nothing queued.
    CHECK( full.Period == doctest::Approx( off.Period ).epsilon( 0.005 ) );
    CHECK( full.GpuIdle == doctest::Approx( off.GpuIdle ).epsilon( 0.05 ) );
    CHECK( full.Latency < handOff.Latency - 5.0 );
    CHECK( full.Latency < pipeline.Work + pipeline.Backend + pipeline.Gpu + pipeline.Tail + 1.0 );
    CHECK( full.Blocked > 0.1 );
    CHECK( full.Blocked < 1.0 );
}


TEST_CASE( "Frame pacer: uneven frames keep a margin instead of starving the GPU" )
{
    using namespace FramePacerTests;
    Pipeline pipeline;
    pipeline.WorkSwing = 1.5;
    const Outcome off = Run( FramePacer::Mode::Off, pipeline );
    const Outcome full = Run( FramePacer::Mode::Full, pipeline );
    // A frame that runs long may arrive a little late: no more than a percent of frame rate.
    CHECK( full.Period < off.Period * 1.01 );
    CHECK( full.Latency < off.Latency - 8.0 );
}


TEST_CASE( "Frame pacer: a CPU-bound frame is left alone" )
{
    using namespace FramePacerTests;
    Pipeline pipeline;
    pipeline.Work = 8.0;
    pipeline.Backend = 1.0;
    pipeline.Gpu = 3.0;
    const Outcome off = Run( FramePacer::Mode::Off, pipeline );
    const Outcome full = Run( FramePacer::Mode::Full, pipeline );
    CHECK( off.Period == doctest::Approx( 8.0 ) );
    CHECK( full.Period == doctest::Approx( off.Period ) );
    CHECK( full.Delay == doctest::Approx( 0.0 ) );
}


TEST_CASE( "Frame pacer: a small gain isn't worth a wait" )
{
    using namespace FramePacerTests;
    // The main thread is the limit by a hair and the backend barely waits on the GPU: there is
    // under a fifth of a period to gain, so the pacer stays out of it.
    Pipeline pipeline;
    pipeline.Work = 4.0;
    pipeline.Backend = 3.6;
    pipeline.Gpu = 4.1;
    const Outcome off = Run( FramePacer::Mode::Off, pipeline );
    const Outcome full = Run( FramePacer::Mode::Full, pipeline );
    CHECK( full.Delay == doctest::Approx( 0.0 ) );
    CHECK( full.Period == doctest::Approx( off.Period ) );
}


TEST_CASE( "Frame pacer: a stall forgets the plan" )
{
    using Clock = FramePacer::Clock;
    FramePacer pacer;
    pacer.SetMode( FramePacer::Mode::HandOff );
    Clock::time_point now{ std::chrono::seconds( 1000 ) };
    FramePacer::Input input;
    input.Threaded = true;
    input.Work = 3.0;
    for( int frame = 0; frame < 20; ++frame )
    {
        now += std::chrono::milliseconds( 10 );
        input.SubmitAge = 0.5;
        pacer.Update( input, now );
    }
    CHECK( pacer.GetPeriodMilliseconds() == doctest::Approx( 10.0 ) );
    CHECK( pacer.PlanDelay( now ) > 5.0 );

    // A loading hitch: half a second of work.
    now += std::chrono::milliseconds( 500 );
    input.Work = 500.0;
    pacer.Update( input, now );
    CHECK( pacer.GetPeriodMilliseconds() == doctest::Approx( 0.0 ) );
    CHECK( pacer.PlanDelay( now ) == doctest::Approx( 0.0 ) );
}

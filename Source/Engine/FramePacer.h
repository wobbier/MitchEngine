#pragma once
#include "Dementia.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <thread>

// Starts each frame just in time (the engine's own low latency mode).
//
// When the GPU or the display is the limit, a frame the CPU finishes early only waits: in front of
// the render thread, for a swap chain image, behind the frame the GPU is still drawing. Every
// millisecond it waits is a millisecond between the input the frame read and the picture on
// screen. The pacer sleeps at the top of the frame instead, before input is read, so the frame
// reaches the GPU as the GPU comes free: the frame rate stays what the GPU allows, and the frame
// is made from input that much newer.
//
// How it knows when: the backend's submit of each frame ends at a known time (bgfx reports it),
// and those times tick at the pipeline's own period. From the last one, the next frame's start is
//
//     last submit + periods until this frame's turn + lead - this frame's own work - margin
//
// (a frame handed to a backend that sat waiting for it is submitted the backend's CPU time later
// instead, whatever the last submit was: Update's "turn").
//
// HandOff leads by nothing: the frame arrives as the backend finishes the frame before (what a
// single-threaded renderer does by construction). Full adds the time the backend would otherwise
// sit blocked on the GPU: the GPU's time for a frame less the backend's own CPU time. A small
// feedback term trims the lead until the backend's measured wait on the GPU is the margin.
//
// The sleep is anchored on real submit times every frame, so it cannot wind up: a frame that runs
// long simply starts the next one sooner. Nothing here knows a GPU vendor. Where the driver has
// its own low latency mode (NVIDIA Reflex, BGFXRenderer::SetLowLatencyMode) it does the same job
// from inside the driver, and the pacer then finds no wait left to take.
class FramePacer
{
public:
    enum class Mode : uint8_t
    {
        // Never sleeps.
        Off,
        // Arrive as the backend finishes the frame before: a threaded renderer then has the
        // latency a single-threaded one has, with nothing risked.
        HandOff,
        // Arrive as the GPU finishes the frame before.
        Full
    };

    // One frame's measurements (FrameStats::RenderStats, filled by BGFXRenderer), in milliseconds.
    struct Input
    {
        // The backend runs on a render thread: the statistics are then for the frame before the
        // one just handed over.
        bool Threaded = false;
        // How long ago the backend finished submitting the newest frame the statistics cover.
        double SubmitAge = 0.0;
        // From this frame's start (the end of Wait) to its hand-off to the renderer.
        double Work = 0.0;
        // The GPU's time for a recent frame (0: not reported).
        double Gpu = 0.0;
        // CPU time the backend used for a frame, and how long it sat blocked on the GPU or the
        // display (-1: can't be measured here; Full then paces as HandOff).
        double BackendCpu = -1.0;
        double BackendBlocked = -1.0;
        // The display's refresh is waited for (a late frame then costs a whole refresh).
        bool VSync = false;
    };

    void SetMode( Mode InMode )
    {
        if( m_mode != InMode )
        {
            m_mode = InMode;
            Reset();
        }
    }
    Mode GetMode() const { return m_mode; }

    using Clock = std::chrono::steady_clock;

    // How long the frame starting at InNow should wait first, in milliseconds (0: start now).
    // Wait calls it; tests call it with their own clock.
    double PlanDelay( Clock::time_point InNow )
    {
        if( m_mode == Mode::Off || !m_hasTarget )
        {
            return 0.0;
        }
        m_hasTarget = false;
        const double planned = ToMilliseconds( m_target - InNow );
        if( !m_engaged || planned < kMinSleep )
        {
            return 0.0;
        }
        // Never longer than a few periods, whatever was planned: a plan made from a bad sample
        // must not stall the game.
        return std::min( planned, std::min( kMaxSleep, 3.0 * std::max( m_period, 1.0 ) ) );
    }

    // At the top of a frame, before the window's messages and input are read. Returns the
    // milliseconds slept.
    double Wait()
    {
        const Clock::time_point now = Clock::now();
        m_slept = 0.0;
        const double delay = PlanDelay( now );
        if( delay > 0.0 )
        {
            const Clock::time_point until = now + ToDuration( delay );
            // Sleep most of it, then yield to the instant: an OS sleep wakes late by its timer's grain.
            const Clock::time_point coarse = until - ToDuration( kSleepGrain );
            if( Clock::now() < coarse )
            {
                std::this_thread::sleep_until( coarse );
            }
            while( Clock::now() < until )
            {
                std::this_thread::yield();
            }
            m_slept = ToMilliseconds( Clock::now() - now );
        }
        return m_slept;
    }

    // After the frame was handed to the renderer and its statistics gathered: plans the next start.
    void Update( const Input& InInput )
    {
        Update( InInput, Clock::now() );
    }

    // The same with the time given (tests).
    void Update( const Input& InInput, Clock::time_point InNow )
    {
        m_hasTarget = false;
        if( m_mode == Mode::Off )
        {
            return;
        }
        const Clock::time_point now = InNow;
        if( InInput.Work > kHitch || InInput.SubmitAge > kHitch || InInput.SubmitAge < 0.0 )
        {
            // A load or a stall: what was measured says nothing about the next frame.
            Reset();
            return;
        }
        const Clock::time_point submit = now - ToDuration( InInput.SubmitAge );

        // The pipeline's period: the time between submits, smoothed.
        if( m_hasSubmit && submit > m_lastSubmit )
        {
            const double interval = ToMilliseconds( submit - m_lastSubmit );
            if( interval < kHitch )
            {
                m_period = m_period <= 0.0 ? interval : m_period + ( interval - m_period ) * 0.2;
            }
        }
        m_lastSubmit = submit;
        m_hasSubmit = true;
        if( m_period <= 0.0 )
        {
            return;
        }

        // This thread's work per frame, and how uneven it usually is: the margin covers the frame
        // that runs a little long. The rare frame that runs very long (a spawn, a load) counts for
        // no more than a few times the usual: a margin wide enough for it would give up the gain
        // on every other frame, and that frame arrives late whatever the margin.
        if( m_work <= 0.0 )
        {
            m_work = InInput.Work;
        }
        const double deviation = std::min( std::abs( InInput.Work - m_work ), 3.0 * m_workJitter + 0.5 );
        m_work += ( std::clamp( InInput.Work, m_work - 3.0 * m_workJitter - 0.5, m_work + 3.0 * m_workJitter + 0.5 ) - m_work ) * 0.15;
        m_workJitter += ( deviation - m_workJitter ) * 0.05;
        double margin = kMargin + 2.0 * m_workJitter;
        if( InInput.VSync )
        {
            margin = std::max( margin, kVSyncMargin );
        }

        if( InInput.BackendCpu >= 0.0 )
        {
            m_backendCpu = m_backendCpu <= 0.0 ? InInput.BackendCpu : m_backendCpu + ( InInput.BackendCpu - m_backendCpu ) * 0.2;
        }

        // Full: lead by the time the backend would otherwise wait on the GPU.
        double lead = 0.0;
        const bool full = m_mode == Mode::Full && InInput.BackendCpu >= 0.0 && InInput.BackendBlocked >= 0.0;
        if( full )
        {
            if( InInput.Gpu > 0.0 )
            {
                m_gpu = m_gpu <= 0.0 ? InInput.Gpu : m_gpu + ( InInput.Gpu - m_gpu ) * 0.2;
            }
            // What prediction leaves over shows as the backend's measured wait: more than the
            // margin, it arrived early (lead more); none, it arrived late (lead less, and faster:
            // late costs frame rate, early only latency).
            // Only while the pacer is engaged: with no sleep taken the wait says nothing about the lead.
            const double error = InInput.BackendBlocked - margin;
            if( m_engaged )
            {
                m_trim += error > 0.0 ? std::min( error, 2.0 ) * 0.15 : std::max( error, -2.0 ) * 0.4;
            }
            else
            {
                m_trim *= 0.9;
            }
            // Up to a period and a half over: a display's refresh can hold a frame that long.
            m_trim = std::clamp( m_trim, -m_period, 1.5 * m_period );
            lead = std::max( 0.0, m_gpu - m_backendCpu + m_trim );
        }
        else
        {
            m_trim = 0.0;
        }

        // Worth doing? What pacing would take off the latency is the time this thread has to spare
        // each period plus the lead (without the trim, which only moves while engaged). A gain
        // that is a small part of the period isn't worth the risk of a late frame: engage at a
        // fair share of it, let go at half that.
        const double gain = ( m_period - m_work - margin ) + ( full ? std::max( 0.0, m_gpu - m_backendCpu ) : 0.0 );
        const double engage = std::max( kMinGain, kMinGainOfPeriod * m_period );
        m_engaged = gain >= ( m_engaged ? engage * 0.5 : engage );

        // When the backend finishes the frame just handed over: the next frame's turn comes then.
        // Single-threaded it just did. Threaded, the newest submit known is the frame before:
        // a backend kept busy finishes this one a period after that, and one that sat waiting for
        // it (this frame ran long, or this thread is the limit) its own CPU time from now. Without
        // the second case a frame after a hitch is planned from a submit that is long gone: it
        // starts at once, right behind the late frame, the one after it has to wait out both, and
        // frames go on starting in pairs.
        Clock::time_point turn = submit;
        if( InInput.Threaded )
        {
            turn = std::max( submit + ToDuration( m_period ), now + ToDuration( std::max( 0.0, m_backendCpu ) ) );
        }
        m_target = turn + ToDuration( lead - m_work - margin );
        m_hasTarget = true;
    }

    double GetSleptMilliseconds() const { return m_slept; }
    // What the plan is made of, for the profiler and tests.
    double GetPeriodMilliseconds() const { return m_period; }
    double GetLeadTrimMilliseconds() const { return m_trim; }
    bool IsEngaged() const { return m_engaged; }

private:
    static Clock::duration ToDuration( double InMilliseconds )
    {
        return std::chrono::duration_cast<Clock::duration>( std::chrono::duration<double, std::milli>( InMilliseconds ) );
    }

    static double ToMilliseconds( Clock::duration InDuration )
    {
        return std::chrono::duration<double, std::milli>( InDuration ).count();
    }

    void Reset()
    {
        m_hasTarget = false;
        m_hasSubmit = false;
        m_period = 0.0;
        m_work = 0.0;
        m_workJitter = 0.0;
        m_gpu = 0.0;
        m_backendCpu = 0.0;
        m_trim = 0.0;
        m_engaged = false;
    }

    // Kept in hand whatever the jitter, and what a waited-for refresh gets at least.
    static constexpr double kMargin = 0.4;
    static constexpr double kVSyncMargin = 1.5;
    // The least latency gain worth pacing for: this much, or this share of the period if more.
    static constexpr double kMinGain = 0.75;
    static constexpr double kMinGainOfPeriod = 0.2;
    static constexpr double kMinSleep = 0.05;
    static constexpr double kMaxSleep = 100.0;
    static constexpr double kHitch = 250.0;
#if USING( ME_PLATFORM_WINDOWS )
    // Windows sleeps to its timer's resolution, a millisecond at best.
    static constexpr double kSleepGrain = 1.5;
#else
    static constexpr double kSleepGrain = 0.2;
#endif

    Mode m_mode = Mode::Off;
    bool m_hasTarget = false;
    bool m_hasSubmit = false;
    bool m_engaged = false;
    Clock::time_point m_target;
    Clock::time_point m_lastSubmit;
    double m_slept = 0.0;
    double m_period = 0.0;
    double m_work = 0.0;
    double m_workJitter = 0.0;
    double m_gpu = 0.0;
    double m_backendCpu = 0.0;
    double m_trim = 0.0;
};

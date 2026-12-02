#include "PCH.h"
#include <cstdio>
#include "AutomationRunner.h"
#include "Core/CommandLine.h"
#include "Core/CrashHandler.h"
#include "Engine/HardwareBudget.h"
#include "Profiling/FrameStats.h"
#include "Renderer.h"
#include "CLog.h"
#include "JSON.h"
#include "optick.h"
#include <algorithm>
#include <fstream>
#include <numeric>

namespace
{
    // Screenshots are resolved by bgfx a couple of frames after the request.
    constexpr int kMaxFramesToWaitForScreenshot = 30;
}


bool AutomationRunner::IsUnattendedRun()
{
    return CommandLine::Has( "--frames" ) || CommandLine::Has( "--screenshot" ) || CommandLine::Has( "--perf-report" )
        || CommandLine::Has( "--trace" ) || CommandLine::Has( "--frame-log" ) || CommandLine::Has( "--editor-exec" ) || CommandLine::Has( "--transient" );
}


void AutomationRunner::Init()
{
    m_targetFrames = CommandLine::GetInt( "--frames", -1 );
    m_warmupFrames = CommandLine::GetInt( "--warmup", 30 );
    m_screenshotPath = CommandLine::GetString( "--screenshot" );
    m_sequenceEvery = CommandLine::GetInt( "--screenshot-every", 0 );
    m_perfReportPath = CommandLine::GetString( "--perf-report" );
    m_tracePath = CommandLine::GetString( "--trace" );
    m_frameLogPath = CommandLine::GetString( "--frame-log" );
    if( !m_frameLogPath.empty() || !m_perfReportPath.empty() )
    {
        // GPU times, the frame's and each view's, need bgfx's profiler queries (they read 0.0
        // without them).
        FrameStats::Get().DetailedGpuTimings = true;
    }

    m_isActive = m_targetFrames > 0 || !m_screenshotPath.empty() || !m_perfReportPath.empty() || !m_tracePath.empty() || !m_frameLogPath.empty();
    if( m_isActive )
    {
        m_frameTimes.reserve( m_targetFrames > 0 ? m_targetFrames : 4096 );
        CLog::Log( CLog::LogType::Info, "Automation run: frames=" + std::to_string( m_targetFrames ) + " screenshot='" + m_screenshotPath + "' perf='" + m_perfReportPath + "'" );
    }
}


bool AutomationRunner::OnFrameEnd( BGFXRenderer& renderer, double frameMilliseconds )
{
    if( !m_isActive )
    {
        return false;
    }

    ++m_frameIndex;
    m_rendererThreaded = renderer.IsThreaded();
    m_maxFrameLatency = renderer.GetMaxFrameLatency();
    // PLAY-9: --crash-test crashes once the first frames are up (window, renderer, .NET).
    if( m_frameIndex == 2 && CommandLine::Has( "--crash-test" ) )
    {
        CrashHandler::CrashForTest();
    }
    const double nowSeconds = std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count();
    if( m_lastFrameEndSeconds >= 0.0 && m_frameIndex > static_cast<uint64_t>( m_warmupFrames ) && !m_screenshotRequested )
    {
        m_wallFrameTimes.push_back( ( nowSeconds - m_lastFrameEndSeconds ) * 1000.0 );
    }
    m_lastFrameEndSeconds = nowSeconds;
    if( m_frameIndex == static_cast<uint64_t>( m_warmupFrames ) )
    {
        // Budget peaks cover the measured frames only, not loading.
        HardwareBudget::Get().ResetPeaks();
    }
    if( !m_tracePath.empty() && !m_isTracing && m_frameIndex == static_cast<uint64_t>( m_warmupFrames ) )
    {
        OPTICK_START_CAPTURE();
        m_isTracing = true;
    }
    // --screenshot-every N: a numbered frame every N frames after the warmup, next to the final
    // screenshot (shot.png -> shot_0001.png, ...), for checking motion.
    if( m_sequenceEvery > 0 && !m_screenshotPath.empty() && !m_screenshotRequested && m_frameIndex > static_cast<uint64_t>( m_warmupFrames )
        && ( m_frameIndex - static_cast<uint64_t>( m_warmupFrames ) ) % static_cast<uint64_t>( m_sequenceEvery ) == 0 )
    {
        const size_t dot = m_screenshotPath.find_last_of( '.' );
        const std::string stem = dot == std::string::npos ? m_screenshotPath : m_screenshotPath.substr( 0, dot );
        const std::string extension = dot == std::string::npos ? std::string( ".png" ) : m_screenshotPath.substr( dot );
        char number[16];
        std::snprintf( number, sizeof( number ), "_%04u", ++m_sequenceCount );
        renderer.RequestScreenshot( stem + number + extension );
    }
    if( m_frameIndex > static_cast<uint64_t>( m_warmupFrames ) && !m_screenshotRequested )
    {
        m_frameTimes.push_back( frameMilliseconds );
        AccumulateJobStats( FrameStats::Get().GetJobStats(), frameMilliseconds );
        m_textureCameraRenders += FrameStats::Get().GetRenderStats().TextureCameras;
        m_waitRenderTotal += FrameStats::Get().GetRenderStats().WaitRenderMilliseconds;
        m_renderThreadTotal += FrameStats::Get().GetRenderStats().RenderThreadMilliseconds;
        m_renderSubmitTotal += FrameStats::Get().GetRenderStats().RenderSubmitMilliseconds;
        for( const FrameStats::GpuView& view : FrameStats::Get().GetRenderStats().Views )
        {
            ViewTotal& total = m_viewTotals[view.Name];
            total.CpuMilliseconds += view.CpuMilliseconds;
            total.GpuMilliseconds += view.GpuMilliseconds;
            ++total.Frames;
        }
        m_gpuTotal += FrameStats::Get().GetRenderStats().GpuMilliseconds;
        m_backendBlockedTotal += std::max( 0.0, FrameStats::Get().GetRenderStats().BackendBlockedMilliseconds );
        m_pacingDelayTotal += FrameStats::Get().GetRenderStats().PacingDelayMilliseconds;
        if( !m_frameLogPath.empty() )
        {
            // The renderer's numbers are the frame bgfx just finished (GPU times a frame or two older).
            const FrameStats::RenderStats& render = FrameStats::Get().GetRenderStats();
            char line[320];
            std::snprintf( line, sizeof( line ), "%llu,%.3f,%.3f,%.3f,%u,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,", static_cast<unsigned long long>( m_frameIndex ), frameMilliseconds,
                render.GpuMilliseconds, render.RenderThreadMilliseconds, render.DrawCalls, static_cast<unsigned long long>( render.Triangles ),
                render.WaitRenderMilliseconds, render.WaitSubmitMilliseconds, render.BackendBlockedMilliseconds, render.PacingDelayMilliseconds,
                render.FrameStartClockMilliseconds, render.FrameReturnClockMilliseconds, render.SubmitEndClockMilliseconds );
            std::string text = line;
            for( const FrameStats::GpuView& view : render.Views )
            {
                if( view.CpuMilliseconds >= 0.05 || view.GpuMilliseconds >= 0.05 )
                {
                    std::snprintf( line, sizeof( line ), "%s=%.2f/%.2f;", view.Name.c_str(), view.CpuMilliseconds, view.GpuMilliseconds );
                    text += line;
                }
            }
            m_frameLog.push_back( std::move( text ) );
        }
    }

    if( m_targetFrames <= 0 || m_frameIndex < static_cast<uint64_t>( m_targetFrames ) )
    {
        return false;
    }

    if( m_screenshotPath.empty() )
    {
        return true;
    }

    if( !m_screenshotRequested )
    {
        m_screenshotBaseline = renderer.GetScreenshotCount();
        renderer.RequestScreenshot( m_screenshotPath );
        m_screenshotRequested = true;
        return false;
    }

    ++m_framesSinceScreenshotRequest;
    if( renderer.GetScreenshotCount() > m_screenshotBaseline )
    {
        return true;
    }

    if( m_framesSinceScreenshotRequest > kMaxFramesToWaitForScreenshot )
    {
        CLog::Log( CLog::LogType::Error, "Automation run: screenshot was never delivered by the renderer." );
        return true;
    }
    return false;
}


void AutomationRunner::Shutdown()
{
    if( m_isTracing )
    {
        OPTICK_STOP_CAPTURE();
        OPTICK_SAVE_CAPTURE( m_tracePath.c_str() );
        m_isTracing = false;
    }
    if( !m_perfReportPath.empty() )
    {
        WritePerfReport();
    }
    if( !m_frameLogPath.empty() )
    {
        WriteFrameLog();
    }
}


void AutomationRunner::WriteFrameLog() const
{
    std::ofstream out( m_frameLogPath );
    out << "frame,frame_ms,gpu_ms,submit_ms,draws,triangles,wait_render_ms,wait_submit_ms,backend_blocked_ms,pacing_delay_ms,frame_start_clock_ms,frame_return_clock_ms,submit_end_clock_ms,views(name=cpu_ms/gpu_ms)\n";
    for( const std::string& line : m_frameLog )
    {
        out << line << "\n";
    }
    CLog::Log( CLog::LogType::Info, "Wrote frame log: " + m_frameLogPath );
}


void AutomationRunner::AccumulateJobStats( const FrameStats::JobStats& InStats, double InFrameMilliseconds )
{
    // Lanes are stable while the job system runs; start over if they ever change.
    if( m_jobTotals.Lanes.size() != InStats.Lanes.size() )
    {
        m_jobTotals = InStats;
        m_jobFrames = 1;
        m_jobFrameMilliseconds = InFrameMilliseconds;
        return;
    }
    for( size_t i = 0; i < InStats.Lanes.size(); ++i )
    {
        m_jobTotals.Lanes[i].BusyMilliseconds += InStats.Lanes[i].BusyMilliseconds;
        m_jobTotals.Lanes[i].Jobs += InStats.Lanes[i].Jobs;
    }
    m_jobTotals.Jobs += InStats.Jobs;
    m_jobTotals.WorkerBusyMilliseconds += InStats.WorkerBusyMilliseconds;
    m_jobTotals.MainBusyMilliseconds += InStats.MainBusyMilliseconds;
    m_jobTotals.MainJobs += InStats.MainJobs;
    m_jobTotals.WaitMilliseconds += InStats.WaitMilliseconds;
    m_jobTotals.BackgroundJobs += InStats.BackgroundJobs;
    m_jobTotals.BackgroundBusyMilliseconds += InStats.BackgroundBusyMilliseconds;
    m_jobTotals.BackgroundQueued += InStats.BackgroundQueued;
    m_jobFrameMilliseconds += InFrameMilliseconds;
    ++m_jobFrames;
}


void AutomationRunner::WritePerfReport() const
{
    json report;
    report["Frames"] = m_frameTimes.size();
    report["WarmupFrames"] = m_warmupFrames;

    if( !m_frameTimes.empty() )
    {
        std::vector<double> sorted = m_frameTimes;
        std::sort( sorted.begin(), sorted.end() );
        auto percentile = [&sorted]( double p ) {
            const size_t index = std::min( sorted.size() - 1, static_cast<size_t>( p * static_cast<double>( sorted.size() - 1 ) + 0.5 ) );
            return sorted[index];
        };
        const double total = std::accumulate( sorted.begin(), sorted.end(), 0.0 );
        const double average = total / static_cast<double>( sorted.size() );

        report["AverageMs"] = average;
        report["AverageFps"] = average > 0.0 ? 1000.0 / average : 0.0;
        report["MinMs"] = sorted.front();
        report["MaxMs"] = sorted.back();
        report["P50Ms"] = percentile( 0.50 );
        report["P95Ms"] = percentile( 0.95 );
        report["P99Ms"] = percentile( 0.99 );
    }

    if( !m_wallFrameTimes.empty() )
    {
        const double wallTotal = std::accumulate( m_wallFrameTimes.begin(), m_wallFrameTimes.end(), 0.0 );
        const double wallAverage = wallTotal / static_cast<double>( m_wallFrameTimes.size() );
        report["WallAverageMs"] = wallAverage;
        report["WallAverageFps"] = wallAverage > 0.0 ? 1000.0 / wallAverage : 0.0;
    }

    // Last frame's per-view breakdown: where the time and triangles go.
    const FrameStats::RenderStats& render = FrameStats::Get().GetRenderStats();
    report["DrawCalls"] = render.DrawCalls;
    report["Triangles"] = render.Triangles;
    report["SpriteBatches"] = render.SpriteBatches;
    report["DroppedParticles"] = render.DroppedParticles;
    // Render texture camera renders over the measured frames (feeds skip off-turn and unseen frames).
    report["TextureCameraRenders"] = m_textureCameraRenders;
    // The renderer over the measured frames: GPU time, the backend's time (the render thread's
    // when threaded, else inside the frame), the main thread's wait for the render thread, and
    // the time the backend sat blocked on the GPU and the pacer's delay (FrameStats::RenderStats).
    if( !m_frameTimes.empty() )
    {
        const double frames = static_cast<double>( m_frameTimes.size() );
        report["Renderer"] = { { "Threaded", m_rendererThreaded }, { "MaxFrameLatency", m_maxFrameLatency },
            { "GpuMs", m_gpuTotal / frames }, { "BackendMs", m_renderThreadTotal / frames },
            { "RenderThreadMs", m_renderThreadTotal / frames }, { "RenderSubmitMs", m_renderSubmitTotal / frames },
            { "WaitRenderMs", m_waitRenderTotal / frames }, { "BackendBlockedMs", m_backendBlockedTotal / frames },
            { "PacingDelayMs", m_pacingDelayTotal / frames } };
    }
    json views = json::array();
    for( const FrameStats::GpuView& view : render.Views )
    {
        // Averaged over the frames the view appeared in; Triangles is the last frame's.
        const auto total = m_viewTotals.find( view.Name );
        const double count = total != m_viewTotals.end() && total->second.Frames > 0 ? static_cast<double>( total->second.Frames ) : 1.0;
        const double gpu = total != m_viewTotals.end() ? total->second.GpuMilliseconds / count : view.GpuMilliseconds;
        const double cpu = total != m_viewTotals.end() ? total->second.CpuMilliseconds / count : view.CpuMilliseconds;
        views.push_back( { { "Name", view.Name }, { "GpuMs", gpu }, { "CpuMs", cpu }, { "Triangles", view.Triangles } } );
    }
    report["Views"] = views;
    // The job workers, averaged over the measured frames (same shape as a profile frame's).
    if( m_jobFrames > 0 )
    {
        const double frames = static_cast<double>( m_jobFrames );
        FrameStats::JobStats average = m_jobTotals;
        for( FrameStats::JobLane& lane : average.Lanes )
        {
            lane.BusyMilliseconds /= frames;
            lane.Jobs = static_cast<uint32_t>( lane.Jobs / frames + 0.5 );
        }
        average.Jobs = static_cast<uint32_t>( average.Jobs / frames + 0.5 );
        average.MainJobs = static_cast<uint32_t>( average.MainJobs / frames + 0.5 );
        average.WorkerBusyMilliseconds /= frames;
        average.MainBusyMilliseconds /= frames;
        average.WaitMilliseconds /= frames;
        average.BackgroundJobs = static_cast<uint32_t>( average.BackgroundJobs / frames + 0.5 );
        average.BackgroundBusyMilliseconds /= frames;
        average.BackgroundQueued = static_cast<uint32_t>( average.BackgroundQueued / frames + 0.5 );
        report["Workers"] = FrameStats::ToJson( average, m_jobFrameMilliseconds / frames );
    }
    // The hardware profile's budgets: last frame's values, and peaks over the measured frames.
    if( HardwareBudget::Get().GetActiveProfile() )
    {
        report["Budgets"] = HardwareBudget::Get().ToJson();
    }

    std::ofstream out( m_perfReportPath );
    out << report.dump( 4 ) << std::endl;
    CLog::Log( CLog::LogType::Info, "Wrote perf report: " + m_perfReportPath );
}

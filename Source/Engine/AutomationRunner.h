#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <chrono>
#include "Profiling/FrameStats.h"

class BGFXRenderer;

// Drives unattended runs from the command line:
//   --frames N            run N frames then exit (or screenshot then exit)
//   --screenshot <png>    capture the backbuffer after --frames and save it
//   --perf-report <json>  record per-frame CPU times and write a summary on exit (with the job
//                         workers' average busy ms, jobs and main-thread wait per frame: "Workers")
//   --warmup N            frames to ignore at the start of the perf report (default 30)
//   --trace <path>        record a profiler capture of the measured frames (Chrome trace JSON on Linux)
//   --exit                exit once the above finish (implied by --frames)
//   --frame-time S        every frame advances S seconds of game time (repeatable captures; Engine)
//   --hardware-profile N  budget against hardware profile N; the perf report gains its "Budgets"
//   --enforce-profile     apply that profile's feature caps (HardwareBudget)
//   --no-profile-enforcement  never apply them, whatever the project or --enforce-profile asks
//                         (screenshot captures pass it; Tools/ScreenshotRegression.py)
class AutomationRunner
{
public:
    void Init();

    bool IsActive() const { return m_isActive; }
    // A screenshot has been requested and not delivered yet: the engine holds time still meanwhile.
    bool IsCaptureFrozen() const { return m_screenshotRequested; }

    // True for any unattended run (frame-limited runs, captures, editor scripts, --transient).
    // Such runs must not write the user's settings (Engine.cfg window state, editor prefs, layout).
    static bool IsUnattendedRun();

    // Called once per frame after rendering. Returns true when the engine should quit.
    bool OnFrameEnd( BGFXRenderer& renderer, double frameMilliseconds );

    void Shutdown();

private:
    void WritePerfReport() const;
    void AccumulateJobStats( const FrameStats::JobStats& InStats, double InFrameMilliseconds );

    bool m_isActive = false;
    int m_targetFrames = -1;
    int m_warmupFrames = 30;
    uint64_t m_frameIndex = 0;
    std::string m_screenshotPath;
    std::string m_perfReportPath;
    std::string m_tracePath;
    // --frame-log: a CSV line per measured frame (frame, GPU and submit times, draws, per-view
    // times), for finding which frames of a run are slow and where.
    std::string m_frameLogPath;
    std::vector<std::string> m_frameLog;
    void WriteFrameLog() const;
    bool m_isTracing = false;
    bool m_screenshotRequested = false;
    uint32_t m_screenshotBaseline = 0;
    int m_framesSinceScreenshotRequest = 0;
    // --screenshot-every: frames between numbered sequence shots (0: none), and how many so far.
    int m_sequenceEvery = 0;
    uint32_t m_sequenceCount = 0;
    std::vector<double> m_frameTimes;
    // Time between consecutive frame ends (includes frame limiting / vsync waits).
    std::vector<double> m_wallFrameTimes;
    double m_lastFrameEndSeconds = -1.0;
    // The measured frames' job system totals (FrameStats::GetJobStats summed), for "Workers".
    FrameStats::JobStats m_jobTotals;
    uint64_t m_jobFrames = 0;
    uint64_t m_textureCameraRenders = 0;
    // Renderer totals over the measured frames, for the perf report's "Renderer" block.
    double m_waitRenderTotal = 0.0;
    double m_renderThreadTotal = 0.0;
    double m_renderSubmitTotal = 0.0;
    struct ViewTotal
    {
        double CpuMilliseconds = 0.0;
        double GpuMilliseconds = 0.0;
        uint64_t Frames = 0;
    };
    std::unordered_map<std::string, ViewTotal> m_viewTotals;
    double m_gpuTotal = 0.0;
    double m_backendBlockedTotal = 0.0;
    double m_pacingDelayTotal = 0.0;
    bool m_rendererThreaded = false;
    int m_maxFrameLatency = 0;
    double m_jobFrameMilliseconds = 0.0;
};

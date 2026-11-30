#pragma once
// Per-frame performance numbers for in-engine display (editor stats overlay, profiler window,
// game debug tools): named CPU scopes recorded on the main thread, frame time history, the
// renderer's GPU/draw statistics and how busy the job workers were (ME-320).
//
//   { ME_STAT_SCOPE( "Physics" ); ... }
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace Jobs
{
    enum class LaneKind : uint8_t;
}

class FrameStats
{
public:
    static FrameStats& Get();

    struct Scope
    {
        std::string Name;
        double Milliseconds = 0.0;
        double Smoothed = 0.0;   // exponential moving average, for readable displays
        int Depth = 0;
    };

    struct GpuView
    {
        std::string Name;
        double CpuMilliseconds = 0.0;
        double GpuMilliseconds = 0.0;
        // Mesh triangles the renderer submitted to this view (fullscreen and UI passes not counted).
        uint64_t Triangles = 0;
    };

    struct RenderStats
    {
        double GpuMilliseconds = 0.0;
        double RenderThreadMilliseconds = 0.0;
        // What the frame pacer reads (Engine/FramePacer.h), all for a recent frame:
        // - WaitRender: threaded, how long bgfx::frame() waited for the render thread to finish
        //   the frame before (the main thread was done early).
        // - WaitSubmit: threaded, how long the render thread waited for the main thread's frame
        //   (the main thread was late).
        // - BackendBlocked: how long the backend sat blocked on the GPU or the display (the swap
        //   chain image, frames in flight, the present). -1: not measurable on this platform.
        double WaitRenderMilliseconds = 0.0;
        double WaitSubmitMilliseconds = 0.0;
        double BackendBlockedMilliseconds = -1.0;
        // - BackendCpu: CPU time the backend used for that frame (-1 as above).
        // - SubmitAge: how long before these statistics were gathered the backend finished
        //   submitting the newest frame whose end is known (the frame just handed over
        //   single-threaded, the one before it threaded).
        // - FrameWork: from the frame's start (BGFXRenderer::MarkFrameStart) to its hand-off.
        double BackendCpuMilliseconds = -1.0;
        double SubmitAgeMilliseconds = 0.0;
        double FrameWorkMilliseconds = 0.0;
        // Measured latency of the frame the GPU last reported, from the start of its simulation
        // (BGFXRenderer::MarkFrameStart) to the GPU finishing it, and the part of that it spent
        // queued between its hand-off (bgfx::frame) and the GPU starting it, over the least any
        // frame has. GPU timestamps are tied to the CPU clock by that least-queued frame, so both
        // read low until some frame has gone straight through (a menu, a loading screen), and the
        // minimum backend time is not in them. 0 until the backend reports GPU frames.
        double SimToGpuDoneMilliseconds = 0.0;
        double PipelineQueueMilliseconds = 0.0;
        // The pacer's delay before this frame's simulation started.
        double PacingDelayMilliseconds = 0.0;
        // Absolute times on one clock, in milliseconds, for working out latency bounds from a
        // frame log: when this frame started, when its bgfx::frame() returned, and when the
        // backend finished submitting the frame before this one (bgfx's statistics are a frame
        // behind). The backend can't start a frame's swap chain pass, or its Nth frame after,
        // before the GPU finished the one it waits on.
        double FrameStartClockMilliseconds = 0.0;
        double FrameReturnClockMilliseconds = 0.0;
        double SubmitEndClockMilliseconds = 0.0;
        uint32_t DrawCalls = 0;
        uint32_t Triangles = 0;
        uint32_t Instances = 0;
        int64_t GpuMemoryUsed = 0;
        int64_t GpuMemoryMax = 0;
        // bgfx's estimates of texture and render-target memory (every backend reports these).
        int64_t TextureMemoryUsed = 0;
        int64_t RenderTargetMemoryUsed = 0;
        // Vertex and index buffers of loaded meshes.
        int64_t MeshMemoryUsed = 0;
        // Mesh draws and triangles for the game's cameras and their shadows. The editor's own views
        // are left out unless nothing else rendered this frame (then the scene view counts).
        uint32_t SceneDrawCalls = 0;
        // Sprite batches drawn (every camera): one per run of sprites sharing a texture and state.
        uint32_t SpriteBatches = 0;
        // CPU particle instances that did not fit bgfx's transient instance buffer this frame (every camera): not drawn.
        uint32_t DroppedParticles = 0;
        // Render texture cameras that rendered this frame (the rest skipped: interval or unseen, ME-406).
        uint32_t TextureCameras = 0;
        uint64_t SceneTriangles = 0;
        // Output size of the main game camera (else the scene view), and this frame's lights.
        uint32_t SceneWidth = 0;
        uint32_t SceneHeight = 0;
        uint32_t Lights = 0;
        std::vector<GpuView> Views;
    };

    // One thread lane's share of the frame's jobs (Jobs::JobSystem::TakeUtilization).
    struct JobLane
    {
        Jobs::LaneKind Kind{};
        std::string Name;
        double BusyMilliseconds = 0.0;
        double Smoothed = 0.0;
        uint32_t Jobs = 0;
    };

    // The job system over the last frame (EndFrame to EndFrame).
    struct JobStats
    {
        // Main first, then Job Worker 1..N, then Background 1..N (the ME-319 background lane).
        std::vector<JobLane> Lanes;
        uint32_t WorkerCount = 0;
        uint32_t Jobs = 0;                     // the frame lanes (Main and the workers)
        double WorkerBusyMilliseconds = 0.0;   // summed over the workers
        double MainBusyMilliseconds = 0.0;     // jobs the main thread ran itself
        uint32_t MainJobs = 0;
        double WaitMilliseconds = 0.0;         // main thread in Wait/ParallelFor with nothing to run
        // The background lane (Jobs::BackgroundLane): its threads, the tasks they finished and their
        // summed task time this frame (a long task counts in every frame it runs through), and the
        // tasks waiting for a thread at the end of the frame.
        uint32_t BackgroundCount = 0;
        uint32_t BackgroundJobs = 0;
        double BackgroundBusyMilliseconds = 0.0;
        uint32_t BackgroundQueued = 0;
        // Exponential moving averages, for readable displays.
        double SmoothedWorkerBusy = 0.0;
        double SmoothedWait = 0.0;
        double SmoothedJobs = 0.0;
    };

    static constexpr size_t kHistory = 240;

    // Main thread. Scopes nest; times are wall clock.
    void BeginScope( const char* InName );
    void EndScope();

    // Called by the engine once per frame (after rendering). Also takes the job system's counters.
    void EndFrame( double InFrameMilliseconds );

    const std::vector<Scope>& GetScopes() const { return m_lastScopes; }
    const std::vector<float>& GetFrameHistory() const { return m_frameHistory; }
    const std::vector<float>& GetGpuHistory() const { return m_gpuHistory; }
    size_t GetHistoryOffset() const { return m_historyOffset; }
    double GetFrameMilliseconds() const { return m_frameMilliseconds; }
    double GetSmoothedFrameMilliseconds() const { return m_smoothedFrame; }
    double GetFramesPerSecond() const { return m_smoothedFrame > 0.0 ? 1000.0 / m_smoothedFrame : 0.0; }

    const JobStats& GetJobStats() const { return m_jobs; }
    // The "Workers" block of profile and perf-report JSON:
    //   { Count, BusyMs: [per worker], Jobs, WaitMs, MainBusyMs, MainJobs, JobsPerWorker: [...], Utilization,
    //     Background: { Count, BusyMs: [per thread], Jobs, Queued, Utilization } }
    // Utilization = worker busy / (workers * InFrameMilliseconds), 0..1 (0 when no frame time is given);
    // Background's is the same over its threads.
    static nlohmann::json ToJson( const JobStats& InStats, double InFrameMilliseconds );

    RenderStats& GetRenderStats() { return m_render; }
    const RenderStats& GetRenderStats() const { return m_render; }

    // When true the renderer gathers per-view GPU timings (costs a little).
    bool DetailedGpuTimings = false;

private:
    FrameStats();

    struct OpenScope
    {
        std::string Name;
        std::chrono::steady_clock::time_point Start;
        int Depth = 0;
    };

    std::vector<OpenScope> m_open;
    std::vector<Scope> m_currentScopes;
    std::vector<Scope> m_lastScopes;
    std::vector<float> m_frameHistory;
    std::vector<float> m_gpuHistory;
    size_t m_historyOffset = 0;
    double m_frameMilliseconds = 0.0;
    double m_smoothedFrame = 0.0;
    RenderStats m_render;
    JobStats m_jobs;
};

class ScopedFrameStat
{
public:
    explicit ScopedFrameStat( const char* InName ) { FrameStats::Get().BeginScope( InName ); }
    ~ScopedFrameStat() { FrameStats::Get().EndScope(); }
    ScopedFrameStat( const ScopedFrameStat& ) = delete;
    ScopedFrameStat& operator=( const ScopedFrameStat& ) = delete;
};

#define ME_STAT_CONCAT_IMPL( a, b ) a##b
#define ME_STAT_CONCAT( a, b ) ME_STAT_CONCAT_IMPL( a, b )
#define ME_STAT_SCOPE( name ) ScopedFrameStat ME_STAT_CONCAT( s_meFrameStat_, __LINE__ )( name )

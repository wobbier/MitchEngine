#pragma once
#include <memory>

class Game;

// WEB-13: the application's run, owned past main. ME_APPLICATION_MAIN makes the game on the heap
// and hands it here, so nothing the engine uses lives on main's stack: a host that drives frames
// from its own callback (a browser's frame callback) can let main return while the game runs on.
//
// Two ways to run:
// - Run: the engine's own loop (Engine::Run). What every native build does by default.
// - Start, then Frame once per frame from the host until it returns false: Engine::BeginRun, one
//   Engine::Tick per call, Engine::EndRun after the last. The host paces the frames
//   (Engine::SetHostPacesFrames: no FramePacer::Wait, no frame-rate limiter).
//
// --callback-loop runs a native build the second way, with a plain loop standing in for the host:
// Start has returned before the first Frame, as it would with a browser driving the frames.
namespace AppHost
{
    // Runs InGame to the end; what main returns (Engine::GetExitCode).
    int Run( std::unique_ptr<Game> InGame );

    // Inits the engine on InGame (kept until the run ends) and begins the run, with the host pacing
    // the frames.
    void Start( std::unique_ptr<Game> InGame );
    // One frame. False once the run has ended (the engine is shut down and the game destroyed); later
    // calls return false.
    bool Frame();
    // Between Start and the Frame that returned false.
    bool IsRunning();
    // The run's exit code, once Frame returned false.
    int GetExitCode();
}

#include "PCH.h"
#include "Engine/AppHost.h"
#include "CLog.h"
#include "Core/CommandLine.h"
#include "Engine/Engine.h"
#include "Game.h"

namespace
{
    // The game for the whole run, past main when a host drives the frames. A plain pointer, deleted
    // when the run ends: a process that exits mid-run (std::exit) skips it, as it skipped the game
    // on main's stack, instead of destroying it among the static destructors.
    Game* gGame = nullptr;
    int gExitCode = 0;
}


int AppHost::Run( std::unique_ptr<Game> InGame )
{
    if( CommandLine::Has( "--callback-loop" ) )
    {
        Start( std::move( InGame ) );
        // The host's frame callback, natively: a plain loop, after Start has returned.
        while( Frame() )
        {
        }
        return gExitCode;
    }
    gGame = InGame.release();
    GetEngine().Init( gGame );
    GetEngine().Run();
    gExitCode = GetEngine().GetExitCode();
    delete gGame;
    gGame = nullptr;
    return gExitCode;
}


void AppHost::Start( std::unique_ptr<Game> InGame )
{
    gGame = InGame.release();
    GetEngine().Init( gGame );
    GetEngine().SetHostPacesFrames( true );
    CLog::Log( CLog::LogType::Info, "AppHost: the host drives the frames (Engine::Tick per callback, no engine pacing)" );
    GetEngine().BeginRun();
}


bool AppHost::Frame()
{
    if( !gGame )
    {
        return false;
    }
    if( GetEngine().Tick() )
    {
        return true;
    }
    GetEngine().EndRun();
    gExitCode = GetEngine().GetExitCode();
    delete gGame;
    gGame = nullptr;
    return false;
}


bool AppHost::IsRunning()
{
    return gGame != nullptr;
}


int AppHost::GetExitCode()
{
    return gExitCode;
}

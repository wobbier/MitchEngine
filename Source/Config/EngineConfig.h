#pragma once
#include "Config.h"
#include "Window/IWindow.h"
#include <stdio.h>

class EngineConfig
    : public ConfigFile
{
public:
    EngineConfig() = default;
    // InUserStatePath: where the per-user state lives (tests point it elsewhere).
    EngineConfig( const Path& inPath, const std::string& InUserStatePath = DefaultUserStatePath() );

    // The editor keeps user state repo-local; shipped builds write it under user://, the only
    // place an installed game can write.
    static const char* DefaultUserStatePath();

    virtual void OnSave( json& outJson ) final;

    virtual void OnLoadConfig( const json& inJson ) final;

    // Per-user state (the window placement and the scene the editor reopens) lives in
    // .tmp/Engine.user.cfg, layered over the project's Engine.cfg, so running the editor or the
    // game never rewrites a tracked file. Unattended runs read it but never write it.
    void LoadUserState();
    void SaveUserState();
    // WEB-14: for calling every half second or so while the game runs. Writes the user state when it
    // differs from what was last loaded or saved and has held still since the previous call (a
    // window being resized writes once, after it stops). InMode / InDisplay: the window's mode and
    // display right now, when they are the player's choice (the config's own Mode and Display
    // are what the window started with). True when it wrote. Never writes in unattended runs.
    bool SaveUserStateIfSettled( const WindowMode* InMode = nullptr, const int* InDisplay = nullptr );
    // Writes InValues into the project's Engine.cfg, keeping its other keys and none of the user state.
    void SaveProjectValues( const json& InValues );

    // The windowed size (fullscreen sizes aren't saved over it).
    Vector2 WindowSize = { 1280.f, 720.f };
    Vector2 WindowPosition = { 0.f, 0.f };
    std::string WindowTitle;
    // The player's window mode, fullscreen resolution (zero = the desktop's) and display.
    WindowMode Mode = WindowMode::Windowed;
    Vector2 FullscreenResolution = { 0.f, 0.f };
    int Display = 0;

private:
    // The user state's document (the kUserKeys of Root), with the window's mode and display when given.
    json BuildUserState( const WindowMode* InMode, const int* InDisplay );
    // False when the file couldn't be written.
    bool WriteUserState( const json& InUser );

    std::string m_userStatePath = ".tmp/Engine.user.cfg";
    // What the user state file holds (last loaded or written), and what the previous
    // SaveUserStateIfSettled saw.
    json m_savedUserState;
    json m_seenUserState;
};
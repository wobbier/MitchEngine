#include "PCH.h"
#include "EngineConfig.h"
#include "CLog.h"
#include "Engine/AutomationRunner.h"
#include "VFS/VFS.h"
#include <cstring>

namespace
{
    // The Engine.cfg keys that belong to the user rather than the project.
    constexpr const char* kUserKeys[] = { "CurrentScene", "Window" };
}

EngineConfig::EngineConfig( const Path& inPath, const std::string& InUserStatePath )
    : ConfigFile( inPath )
    , WindowTitle( "MitchEngine" )
    , m_userStatePath( InUserStatePath )
{
}


const char* EngineConfig::DefaultUserStatePath()
{
#if USING( ME_EDITOR )
    return ".tmp/Engine.user.cfg";
#else
    return "user://Engine.cfg";
#endif
}

void EngineConfig::OnSave( json& outJson )
{
    json& window = outJson["Window"];
    window["Width"] = WindowSize.x;
    window["Height"] = WindowSize.y;
    window["X"] = Mathf::Min( 0.f, WindowPosition.x );
    window["Y"] = Mathf::Min( 0.f, WindowPosition.y );
    window["Title"] = WindowTitle;
    window["Mode"] = ToString( Mode );
    window["FullscreenWidth"] = FullscreenResolution.x;
    window["FullscreenHeight"] = FullscreenResolution.y;
    window["Display"] = Display;
}

void EngineConfig::OnLoadConfig( const json& inJson )
{
    if( inJson.contains( "Window" ) )
    {
        const json& WindowConfig = GetJsonObject( "Window" );

        if( WindowConfig.contains( "X" ) )
        {
            WindowPosition.x = WindowConfig["X"];
        }

        if( WindowConfig.contains( "Y" ) )
        {
            WindowPosition.y = WindowConfig["Y"];
        }

        if( WindowConfig.contains( "Width" ) )
        {
            WindowSize.x = WindowConfig["Width"];
        }

        if( WindowConfig.contains( "Height" ) )
        {
            WindowSize.y = WindowConfig["Height"];
        }

        if( WindowConfig.contains( "Title" ) )
        {
            WindowTitle = WindowConfig["Title"];
        }

        if( WindowConfig.contains( "Mode" ) && WindowConfig["Mode"].is_string() )
        {
            ParseWindowMode( WindowConfig["Mode"].get<std::string>(), Mode );
        }
        FullscreenResolution.x = WindowConfig.value( "FullscreenWidth", FullscreenResolution.x );
        FullscreenResolution.y = WindowConfig.value( "FullscreenHeight", FullscreenResolution.y );
        Display = WindowConfig.value( "Display", Display );
    }
}


void EngineConfig::LoadUserState()
{
#if !USING( ME_EDITOR )
    // Automated game runs stay deterministic: whatever the player's machine has saved under
    // user:// must not leak into captures. The editor keeps reading its repo-local state.
    if( AutomationRunner::IsUnattendedRun() )
    {
        return;
    }
#endif
    // Nothing saved yet: what the config holds now is the baseline SaveUserStateIfSettled compares to.
    m_savedUserState = BuildUserState( nullptr, nullptr );
    m_seenUserState = m_savedUserState;
    Path userPath( m_userStatePath, true );
    if( !userPath.Exists )
    {
        return;
    }
    File userFile( userPath );
    const json user = json::parse( userFile.Read(), nullptr, false );
    if( !user.is_object() )
    {
        return;
    }
    // ... but not the window the user last left it at: automated editor runs open at the project's
    // size, or a window sized for a big monitor overhangs Xvfb's screen and the flows' pointer
    // warps get clamped short of what they aim at (ME-307).
    const bool unattended = AutomationRunner::IsUnattendedRun();
    for( const char* key : kUserKeys )
    {
        if( unattended && std::strcmp( key, "Window" ) == 0 )
        {
            continue;
        }
        if( user.contains( key ) )
        {
            Root[key] = user[key];
        }
    }
    OnLoadConfig( Root );
    m_savedUserState = BuildUserState( nullptr, nullptr );
    m_seenUserState = m_savedUserState;
}


void EngineConfig::SaveUserState()
{
    if( AutomationRunner::IsUnattendedRun() )
    {
        return;
    }
    WriteUserState( BuildUserState( nullptr, nullptr ) );
}


bool EngineConfig::SaveUserStateIfSettled( const WindowMode* InMode, const int* InDisplay )
{
    if( AutomationRunner::IsUnattendedRun() )
    {
        return false;
    }
    json user = BuildUserState( InMode, InDisplay );
    if( user == m_savedUserState )
    {
        m_seenUserState = std::move( user );
        return false;
    }
    // Changed: wait for one call without a further change.
    if( user != m_seenUserState )
    {
        m_seenUserState = std::move( user );
        return false;
    }
    return WriteUserState( user );
}


json EngineConfig::BuildUserState( const WindowMode* InMode, const int* InDisplay )
{
    // From a copy: a check leaves Root as it is.
    json root = Root;
    OnSave( root );
    json user = json::object();
    for( const char* key : kUserKeys )
    {
        if( root.contains( key ) )
        {
            user[key] = root[key];
        }
    }
    if( InMode )
    {
        user["Window"]["Mode"] = ToString( *InMode );
    }
    if( InDisplay )
    {
        user["Window"]["Display"] = *InDisplay;
    }
    return user;
}


bool EngineConfig::WriteUserState( const json& InUser )
{
    // WriteText creates missing directories through the VFS (user:// paths resolve there). A failed
    // write isn't recorded as saved, so the next check tries again.
    if( !VFS::Get().WriteText( Path( m_userStatePath, true ), InUser.dump( 4 ) ) )
    {
        YIKES( "EngineConfig: can't write " + m_userStatePath );
        return false;
    }
    m_savedUserState = InUser;
    m_seenUserState = InUser;
    return true;
}


void EngineConfig::SaveProjectValues( const json& InValues )
{
    json project = json::parse( m_configFile.Read(), nullptr, false );
    if( !project.is_object() )
    {
        project = json::object();
    }
    for( const auto& [key, value] : InValues.items() )
    {
        project[key] = value;
        Root[key] = value;
    }
    m_configFile.Write( project.dump( 4 ) );
}

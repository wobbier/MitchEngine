#include "PCH.h"

#include "ScriptComponent.h"
#include "imgui.h"
#include "Cores/Scripting/ScriptCore.h"
#include "Scripting/ScriptEngine.h"
#include "Components/Transform.h"
#include "Components/Camera.h"
#include "Engine/Engine.h"
#include <Web/HttpDownload.h>
#include "File.h"
#include "Utils/HavanaUtils.h"
#include "Engine/World.h"

ScriptComponent::ScriptComponent()
    : Component( "ScriptComponent" )
{
}


ScriptComponent::~ScriptComponent()
{
}


void ScriptComponent::Init()
{
#if USING( ME_SCRIPTING )
    // Created now so the inspector shows live fields; ScriptCore starts it with the world.
    m_initialised = true;
    EnsureCreated();
#endif
}


#if USING( ME_SCRIPTING )
void ScriptComponent::EnsureCreated()
{
    if( m_dotnetHandle >= 0 && !ScriptEngine::IsHandleAlive( m_dotnetHandle ) )
    {
        m_dotnetHandle = -1;   // its class went away in a hot reload
        m_started = false;
    }
    if( m_dotnetHandle >= 0 || ScriptName.empty() || !ScriptEngine::IsAvailable() )
    {
        return;
    }
    // A replay world (ME-323: a killcam's) has only [ReplayWorld] scripts: the rest never exist there,
    // so their OnStart / OnDestroy never touch the game's state beside it.
    if( Parent && Parent.GetWorld() && Parent.GetWorld()->IsReplayWorld )
    {
        const int callbacks = ScriptEngine::GetTypeCallbacks( ScriptName );
        if( callbacks < 0 || !( callbacks & ScriptEngine::ReplayWorldCallback ) )
        {
            return;
        }
    }
    m_dotnetHandle = ScriptEngine::CreateScript( ScriptName, Parent.GetID(), Parent.GetWorld() ? Parent.GetWorld()->GetId() : 0u );
    m_started = false;
    if( m_dotnetHandle >= 0 )
    {
        // A renamed class ([FormerName]) answers to the old name; adopt the new one so it's saved.
        const std::string typeName = ScriptEngine::GetHandleTypeName( m_dotnetHandle );
        if( !typeName.empty() && typeName != ScriptName )
        {
            CLog::Log( CLog::LogType::Info, "Script '" + ScriptName + "' is now '" + typeName + "'" );
            ScriptName = typeName;
        }
        // restore inspector/serialized values before the script runs
        if( !m_savedFields.empty() )
        {
            ScriptEngine::SetFieldsJson( m_dotnetHandle, m_savedFields );
        }
    }
    else
    {
        BRUH_NEW( "dotnet: couldn't create script '{}', is it in the game dll?", ScriptName );
    }
}


void ScriptComponent::DestroyInstance()
{
    if( m_dotnetHandle >= 0 )
    {
        ScriptEngine::ScriptOnDestroy( m_dotnetHandle );
        m_dotnetHandle = -1;
    }
    m_started = false;
}
#endif


#if USING( ME_EDITOR )

void ScriptComponent::OnEditorInspect()
{
#if USING( ME_SCRIPTING )
    if( m_dotnetHandle < 0 )
    {
        int count = ScriptEngine::GetScriptCount();
        HavanaUtils::Label( "Script Name" );
        if( ImGui::BeginCombo( "##ScriptName", ScriptName.empty() ? "" : ScriptName.c_str() ) )
        {
            for( int i = 0; i < count; ++i )
            {
                std::string name = ScriptEngine::GetScriptName( i );
                if( ImGui::Selectable( name.c_str(), ScriptName == name ) )
                {
                    ScriptName = name;
                    m_savedFields.clear();
                    EnsureCreated();
                }
            }
            ImGui::EndCombo();
        }
    }
    else
    {
        HavanaUtils::Label( "Script" );
        ImGui::Text( "%s (handle %d)", ScriptName.c_str(), m_dotnetHandle );
        ScriptEngine::ScriptOnEditorInspect( m_dotnetHandle );
    }
#endif
}

#endif

void ScriptComponent::OnSerialize( json& outJson )
{
    outJson["ScriptName"] = ScriptName;

#if USING( ME_SCRIPTING )
    // serialize script for saving
    if( m_dotnetHandle >= 0 && ScriptEngine::IsHandleAlive( m_dotnetHandle ) )
    {
        // A save game's snapshot carries the [Save] fields too, but never into m_savedFields:
        // the scene's own copy stays public fields only.
        if( s_includeSaveFields )
        {
            outJson["ScriptFields"] = ScriptEngine::GetFieldsJson( m_dotnetHandle, true );
            return;
        }
        m_savedFields = ScriptEngine::GetFieldsJson( m_dotnetHandle );
    }

    if( !m_savedFields.empty() )
    {
        outJson["ScriptFields"] = m_savedFields;
    }
#endif
}


void ScriptComponent::OnDeserialize( const json& inJson )
{
#if USING( ME_SCRIPTING )
    const std::string previousName = ScriptName;
#endif
    ScriptName = inJson["ScriptName"];

#if USING( ME_SCRIPTING )
    // The state is the whole component: no fields means none were saved.
    m_savedFields = inJson.contains( "ScriptFields" ) ? inJson["ScriptFields"].get<std::string>() : std::string();

    // A set-up component takes the state at once (ME-361: undo / redo, paste, prefab revert):
    // another script, or a state without fields, gets a new instance; the same script gets the
    // fields written into its live one. Otherwise the next Serialize would read the old values back.
    const bool alive = m_dotnetHandle >= 0 && ScriptEngine::IsHandleAlive( m_dotnetHandle );
    if( m_initialised && ( ScriptName != previousName || ( alive && m_savedFields.empty() ) ) )
    {
        DestroyInstance();
        EnsureCreated();
    }
    else if( alive && !m_savedFields.empty() )
    {
        ScriptEngine::SetFieldsJson( m_dotnetHandle, m_savedFields );
    }
#endif
}

#include "PCH.h"
#include <doctest/doctest.h>
#include "Dementia.h"

#if USING( ME_SCRIPTING )
#include "Components/Scripting/ScriptComponent.h"
#include "Engine/World.h"
#include "Scripting/Generated/ScriptBridgeAPI.generated.h"
#include "Scripting/ScriptEngine.h"
#include "../../Modules/Havana/Source/Editor/UndoStack.h"
#include <cstring>
#include <map>
#include <memory>

// ME-361 without .NET: a C++ stand-in for the managed side holds each instance's public fields, so
// the engine half of an inspector edit (capture, undo, redo, a recreated instance) is proven.
namespace ScriptFieldUndoTest
{
    const char* kDefaults = R"({"Label":"start","Speed":1.0})";
    std::map<int, json> s_instances;
    int s_nextHandle = 1;
    int s_destroyed = 0;

    int CreateScript( const uint8_t* InType, EntityID, int )
    {
        if( std::strcmp( reinterpret_cast<const char*>( InType ), "Probe" ) != 0 )
        {
            return -1;
        }
        s_instances[s_nextHandle] = json::parse( kDefaults );
        return s_nextHandle++;
    }

    int IsHandleAlive( int InHandle ) { return s_instances.count( InHandle ) ? 1 : 0; }

    void GetHandleTypeName( int InHandle, uint8_t* OutName, int InSize )
    {
        std::snprintf( reinterpret_cast<char*>( OutName ), static_cast<size_t>( InSize ), "%s", IsHandleAlive( InHandle ) ? "Probe" : "" );
    }

    void ScriptOnDestroy( int InHandle )
    {
        s_destroyed += static_cast<int>( s_instances.erase( InHandle ) );
    }

    int GetFieldsJson( int InHandle, uint8_t* OutJson, int InSize )
    {
        const auto found = s_instances.find( InHandle );
        if( found == s_instances.end() )
        {
            return 0;
        }
        const std::string text = found->second.dump();
        if( static_cast<int>( text.size() ) < InSize )
        {
            std::memcpy( OutJson, text.c_str(), text.size() + 1 );
        }
        return static_cast<int>( text.size() );
    }

    // ScriptSerializer.Deserialize sets the fields the JSON names and leaves the rest.
    void SetFieldsJson( int InHandle, const uint8_t* InJson )
    {
        const auto found = s_instances.find( InHandle );
        if( found != s_instances.end() )
        {
            found->second.merge_patch( json::parse( reinterpret_cast<const char*>( InJson ) ) );
        }
    }

    // What Inspector.cs does when a field's widget changes: writes the managed object directly.
    void InspectorEdit( const ScriptComponent& InScript, const char* InField, const json& InValue )
    {
        s_instances[InScript.GetHandle()][InField] = InValue;
    }

    json Field( const ScriptComponent& InScript, const char* InField )
    {
        return s_instances[InScript.GetHandle()][InField];
    }

    json Capture( ScriptComponent& InScript )
    {
        json state;
        InScript.Serialize( state );
        return state;
    }

    // Installs the stand-in for one test and gives it an entity with a live Probe script.
    struct Fixture
    {
        std::shared_ptr<World> TestWorld = std::make_shared<World>();
        EntityHandle Owner;
        ScriptComponent* Script = nullptr;

        Fixture()
        {
            s_instances.clear();
            s_destroyed = 0;
            ScriptBridgeAPI bridge;
            bridge.CreateScript = &CreateScript;
            bridge.IsHandleAlive = &IsHandleAlive;
            bridge.GetHandleTypeName = &GetHandleTypeName;
            bridge.ScriptOnDestroy = &ScriptOnDestroy;
            bridge.GetFieldsJson = &GetFieldsJson;
            bridge.SetFieldsJson = &SetFieldsJson;
            ScriptEngine::UseBridgeForTests( &bridge );

            Owner = TestWorld->CreateEntity( "Scripted" );
            Script = &Owner->AddComponent<ScriptComponent>();
            Script->Deserialize( json{ { "ScriptName", "Probe" } } );
            Script->Init();
        }

        ~Fixture()
        {
            ScriptEngine::UseBridgeForTests( nullptr );
            s_instances.clear();
        }
    };
}

using namespace ScriptFieldUndoTest;

TEST_CASE( "Script fields (ME-361): restoring a captured state reaches the live instance, both ways" )
{
    Fixture fixture;
    ScriptComponent& script = *fixture.Script;
    REQUIRE( script.GetHandle() >= 0 );

    const json before = Capture( script );
    InspectorEdit( script, "Speed", 5.0 );
    InspectorEdit( script, "Label", "edited" );
    const json after = Capture( script );
    REQUIRE( after != before );

    // Undo: the live object is back, and serializing again doesn't read the edit back.
    script.Deserialize( before );
    CHECK( Field( script, "Speed" ) == 1.0 );
    CHECK( Field( script, "Label" ) == "start" );
    CHECK( Capture( script ) == before );

    // Redo.
    script.Deserialize( after );
    CHECK( Field( script, "Speed" ) == 5.0 );
    CHECK( Field( script, "Label" ) == "edited" );
    CHECK( Capture( script ) == after );
    CHECK( s_destroyed == 0 );
}


TEST_CASE( "Script fields (ME-361): undo after the instance was recreated (hot reload, Stop)" )
{
    Fixture fixture;
    ScriptComponent& script = *fixture.Script;
    const json before = Capture( script );
    InspectorEdit( script, "Speed", 7.0 );
    const json after = Capture( script );
    const int oldHandle = script.GetHandle();

    // The class went away and came back: Init makes a new instance carrying the edited fields.
    s_instances.erase( oldHandle );
    script.Init();
    REQUIRE( script.GetHandle() >= 0 );
    CHECK( script.GetHandle() != oldHandle );
    CHECK( Field( script, "Speed" ) == 7.0 );

    script.Deserialize( before );
    CHECK( Field( script, "Speed" ) == 1.0 );
    script.Deserialize( after );
    CHECK( Field( script, "Speed" ) == 7.0 );

    // Restored while no instance exists: the next one starts with the restored values.
    s_instances.erase( script.GetHandle() );
    script.Deserialize( before );
    script.Init();
    CHECK( Field( script, "Speed" ) == 1.0 );
}


TEST_CASE( "Script fields (ME-361): restoring another script name replaces the instance" )
{
    Fixture fixture;
    ScriptComponent& script = *fixture.Script;
    const json picked = Capture( script );

    // Undoing the pick of a script in the inspector: no script, no instance.
    script.Deserialize( json{ { "ScriptName", "" } } );
    CHECK( script.GetHandle() < 0 );
    CHECK( s_destroyed == 1 );
    CHECK_FALSE( Capture( script ).contains( "ScriptFields" ) );

    // Redo picks it again: a fresh instance with the captured fields, as undo applies it (no Init).
    script.Deserialize( picked );
    REQUIRE( script.GetHandle() >= 0 );
    CHECK( Field( script, "Speed" ) == 1.0 );
    CHECK( Capture( script ) == picked );
}


TEST_CASE( "Script fields (ME-361): a state without fields for the same script gives a fresh instance" )
{
    Fixture fixture;
    ScriptComponent& script = *fixture.Script;
    InspectorEdit( script, "Speed", 6.0 );
    const int oldHandle = script.GetHandle();
    script.Deserialize( json{ { "ScriptName", "Probe" } } );
    REQUIRE( script.GetHandle() >= 0 );
    CHECK( script.GetHandle() != oldHandle );
    CHECK( Field( script, "Speed" ) == 1.0 );
}


#if USING( ME_EDITOR )
namespace ScriptFieldUndoTest
{
    // A stand-in for EditorOps' ComponentStateCommand (which needs the editor's world): before / after
    // component states, merged under one key. The inspector itself records a gesture once, at its end.
    class ScriptEdit final
        : public UndoCommand
    {
    public:
        ScriptEdit( ScriptComponent& InScript, json InBefore, json InAfter, uint64_t InKey )
            : Script( InScript ), Before( std::move( InBefore ) ), After( std::move( InAfter ) ), Key( InKey ) {}
        void Undo() override { Script.Deserialize( Before ); }
        void Redo() override { Script.Deserialize( After ); }
        std::string GetName() const override { return "Edit ScriptComponent"; }
        bool MergeWith( const UndoCommand& InNext ) override
        {
            const ScriptEdit* next = dynamic_cast<const ScriptEdit*>( &InNext );
            if( !next || Key == 0 || next->Key != Key )
            {
                return false;
            }
            After = next->After;
            return true;
        }
    private:
        ScriptComponent& Script;
        json Before;
        json After;
        uint64_t Key;
    };
}


TEST_CASE( "Script fields (ME-361): merged before / after states of one gesture undo and redo the live values through UndoStack" )
{
    Fixture fixture;
    ScriptComponent& script = *fixture.Script;
    UndoStack stack;

    // A drag: each frame changes the field; the frames of one gesture share a key.
    json previous = Capture( script );
    for( double speed : { 2.0, 3.0, 4.0 } )
    {
        InspectorEdit( script, "Speed", speed );
        json now = Capture( script );
        stack.Push( std::make_unique<ScriptEdit>( script, previous, now, 42 ) );
        previous = now;
    }
    CHECK( stack.GetHistory().size() == 1 );

    stack.Undo();
    CHECK( Field( script, "Speed" ) == 1.0 );
    stack.Redo();
    CHECK( Field( script, "Speed" ) == 4.0 );
    stack.Undo();
    CHECK( Field( script, "Speed" ) == 1.0 );
}
#endif

#endif

#pragma once

#include "Path.h"

#if USING( ME_SCRIPTING )

#include <string>
#include <vector>
#include "Pointers.h"
#include "ECS/EntityID.h"
#include "Math/Vector3.h"

class World;

class ScriptEngine
{
public:
    // The command-line project of the game's scripts (references ScriptCore.csproj).
    static constexpr const char* kScriptProject = "Project/Game.Script.csproj";

    // Starts .NET and loads ScriptCore + Game.Script from GetAssemblyDirectory(); tools builds
    // first rebuild them when their sources changed. Returns 0 on success. The start runs once:
    // later calls return its result, waiting for a StartInitAsync still under way.
    static int Init();
    // Where the script assemblies live, with a trailing slash: next to the executable (shipped
    // builds, and a project's own builds in <project>/.build/<config>/), or for a shared editor or
    // Player running a project with a script project, <project>/.tmp/Scripts/<Executable>-<Debug|Release>/
    // (<Executable>-Server-<Debug|Release>/ for a headless build: a dedicated server beside its clients).
    static std::string GetAssemblyDirectory();
    // Runs the start on a worker thread, so .NET comes up while the window and renderer are created.
    static void StartInitAsync();
    static bool IsAvailable();
    // The last script build failed: its errors are in the log, and the editor won't Play until they're fixed.
    static bool HasBuildErrors();

    // One compiler diagnostic from dotnet build's output, its path relative to the project root.
    struct BuildDiagnostic
    {
        std::string File;
        int Line = 0;
        int Column = 0;
        bool IsError = false;
        std::string Code;
        std::string Message;
    };
    // Every diagnostic in a build's output, once each, with paths under InRoot made relative to it.
    static std::vector<BuildDiagnostic> ParseBuildDiagnostics( const std::string& InOutput, const std::string& InRoot );
    // ME-233: the last failed build's diagnostics (the editor's Error List); empty once a build succeeds.
    static std::vector<BuildDiagnostic> GetBuildDiagnostics();
    static size_t GetBuildErrorCount();
    static void Shutdown();

    // dotnet build of kScriptProject into GetAssemblyDirectory() (tools builds).
    static bool NeedsBuild();
    static bool BuildScripts( std::string* OutLog = nullptr );
    // <project>/.tmp/MitchEngine.props, which points IDE builds of the script project at an engine
    // outside the project; removed when the project's own Engine/ is the engine. BuildScripts calls it.
    static void WriteEngineProps();
    // Hot reload: RequestReload rebuilds on a worker thread; PollReload (every frame, main thread)
    // swaps the assembly in when the build finishes. Live scripts keep their handles and fields.
    // ME-311: with InMaySwap false (a network session is live) a successful build waits, unswapped,
    // unless it was asked for explicitly (InExplicit: the inspector's button); failures still report.
    static void RequestReload( bool InExplicit = false );
    static bool PollReload( bool InMaySwap = true );
    static bool Reload();
    static bool IsHandleAlive( int inHandle );
    // Tests without .NET: every managed call goes to InBridge, a C++ stand-in, and IsAvailable()
    // is true; nullptr removes it. Never while .NET is running.
    static void UseBridgeForTests( const struct ScriptBridgeAPI* InBridge );

    // active world
    static void        SetWorld( WeakPtr<World> inWorld );

    // InWorld: the entity's World::GetId (ME-343: C#'s Scripts.All and Entity.GetScript keep to a world); 0 unknown.
    static int         CreateScript( const std::string& inName, EntityID inEntity, uint32_t inWorld );

    // public-field serialization; InIncludeSaveFields adds non-public [Save] fields (save games)
    static std::string GetFieldsJson( int inHandle, bool InIncludeSaveFields = false );
    static void        SetFieldsJson( int inHandle, const std::string& inJson );
    // CS-8: engine events for C#'s EventBus, a JSON array of { "Type": ..., fields }.
    static void        DispatchEngineEvents( const std::string& inJsonArray );
    // CS-6: advances C#'s awaits, coroutines, timers and tweens (reset: Stop drops them).
    static void        SchedulerTick( float inDeltaTime, bool inReset = false );
    // CS-7: the game's DataAsset class names, and the asset details pane's inspector for one.
    static std::vector<std::string> GetDataAssetTypes();
    static void        InspectDataAsset( const std::string& inPath );
    static void        ScriptOnStart( int inHandle );
    static void        ScriptOnUpdate( int inHandle, float inDt );
    static void        ScriptOnFixedUpdate( int inHandle, float inDt );
    static void        ScriptOnLateUpdate( int inHandle, float inDt );
    // How a live script is scheduled: its [ExecutionOrder] and which update callbacks its class
    // implements (ScheduleCallback bits), so the engine only calls those.
    enum ScheduleCallback : uint32_t
    {
        FixedUpdateCallback = 1,
        UpdateCallback = 2,
        LateUpdateCallback = 4,
        // ME-323: the class is [ReplayWorld]: it runs in replay worlds too, presentation only.
        ReplayWorldCallback = 8,
    };
    struct Schedule
    {
        int Order = 0;
        uint32_t Callbacks = 0;     // none for a dead handle
    };
    static Schedule    GetSchedule( int inHandle );
    // ME-323: a script class's ScheduleCallback bits by name, before any instance exists (a replay
    // world creates only [ReplayWorld] scripts); -1 for no such class.
    static int         GetTypeCallbacks( const std::string& inName );
    // Bumped by each hot reload: script classes (so their schedules) may have changed.
    static uint32_t    GetReloadGeneration();
    // Physics callbacks (OnCollisionEnter / Exit, OnTriggerEnter / Exit in C#).
    enum class CollisionCallback : int
    {
        CollisionEnter = 0,
        CollisionExit,
        TriggerEnter,
        TriggerExit,
    };
    static void        ScriptOnCollision( int inHandle, CollisionCallback inKind, EntityID inOther, const Vector3& inPoint, const Vector3& inNormal );
    static void        ScriptOnDestroy( int inHandle );
    static void        ScriptOnEditorInspect( int inHandle );
    static int         GetScriptCount();
    static std::string GetScriptName( int inIndex );
    // The class of a live script: differs from the name it was created with when the class was
    // renamed with [FormerName]. Empty for dead handles.
    static std::string GetHandleTypeName( int inHandle );
    // ME-234: whether a script callback threw since the last call, and the entity whose script
    // it was (invalid when it wasn't one). The editor pauses Play on it when asked to.
    static bool        TakeScriptFault( EntityID& outEntity );
    // PLAY-10: the C# [ConsoleCommand]s (name, help), and running a console line through them
    // (false when its first word isn't one).
    static std::vector<std::pair<std::string, std::string>> GetConsoleCommands();
    static bool        RunConsoleCommand( const std::string& inLine, std::string& outText );

    // NET-6: a script's networked state (generated by the NetGenerator: [Replicated], [Predicted],
    // RPCs). NetFlags bits (0 when it has none); the byte calls return what they wrote, or 0.
    enum NetFlag : uint32_t
    {
        NetScript = 1,
        NetPredicted = 2,
        NetReplicated = 4,
        NetRpcs = 8,
    };
    static uint32_t    NetGetFlags( int inHandle );
    static size_t      NetSavePredicted( int inHandle, std::vector<uint8_t>& outBytes );
    static void        NetRestorePredicted( int inHandle, const std::vector<uint8_t>& inBytes );
    static size_t      NetWriteReplicated( int inHandle, std::vector<uint8_t>& outBytes );
    static void        NetReadReplicated( int inHandle, const std::vector<uint8_t>& inBytes, bool inSkipPredicted );
    static void        NetDispatchRpc( int inHandle, int inRpcId, const uint8_t* inData, size_t inSize );
    // Every networked script class's schema (fields, kinds, RPCs), for the handshake; 0 when none.
    static uint64_t    NetSchemaHash();
};

#endif
#pragma once

#define forever for(;;)

#define ME_DISABLE_COPY_CONSTRUCTOR(Class)		\
Class(const Class&) = delete;

#define ME_DISABLE_COPY_ASSIGNMENT(Class)		\
Class& operator=(const Class&) = delete;

#define ME_DISABLE_MOVE_CONSTRUCTOR(Class)		\
Class(Class&&) = delete;

#define ME_DISABLE_MOVE_ASSIGNMENT(Class)		\
Class& operator=(Class&&) = delete;

#define ME_NONCOPYABLE(Class) ME_DISABLE_COPY_CONSTRUCTOR(Class); ME_DISABLE_COPY_ASSIGNMENT(Class);

#define ME_NONMOVABLE(Class) ME_DISABLE_MOVE_CONSTRUCTOR(Class); ME_DISABLE_MOVE_ASSIGNMENT(Class);

#define ME_HARDSTUCK(Class) ME_NONCOPYABLE(Class); ME_NONMOVABLE(Class);

#ifndef IN_USE
#define IN_USE 1
#endif /* IN_USE */

#ifndef NOT_IN_USE
#define NOT_IN_USE 0
#endif /* NOT_IN_USE */

#ifndef USE_IF
#define USE_IF(x) ((x) ? 1 : 0)
#endif /* USE_IF */

#ifndef USING
#define USING(x) (x)
#endif /* USING */

#if defined( _MSC_VER )
#define ME_COMPILER_MSVC IN_USE
#else
#define ME_COMPILER_MSVC NOT_IN_USE
#endif

#if defined( __clang__ )
#define ME_COMPILER_CLANG IN_USE
#else
#define ME_COMPILER_CLANG NOT_IN_USE
#endif

// Clang (and Emscripten's em++) defines __GNUC__ too: GCC is only GCC.
#if defined( __GNUC__ ) && !defined( __clang__ )
#define ME_COMPILER_GCC IN_USE
#else
#define ME_COMPILER_GCC NOT_IN_USE
#endif

#if USING ( ME_COMPILER_MSVC )
#define DISABLE_OPTIMIZATION __pragma( optimize( "", off ) )
#define ENABLE_OPTIMIZATION __pragma( optimize( "", on ) )
#elif USING ( ME_COMPILER_GCC )
#define DISABLE_OPTIMIZATION \
        _Pragma( "GCC push_options" ) \
        _Pragma( "GCC optimize (\"O0\")" )
#define ENABLE_OPTIMIZATION _Pragma( "GCC pop_options" )
#elif USING ( ME_COMPILER_CLANG )
#define DISABLE_OPTIMIZATION _Pragma( "clang optimize off" )
#define ENABLE_OPTIMIZATION _Pragma( "clang optimize on" )
#else
#error Unknown Compiler
#endif

#if defined( DEFINE_ME_HEADLESS )
#define ME_HEADLESS IN_USE
#else
#define ME_HEADLESS NOT_IN_USE
#endif

#if DEFINE_ME_OPTICK
#define ME_OPTICK IN_USE
#else
#define ME_OPTICK NOT_IN_USE
#endif

#if defined( DEFINE_ME_PLATFORM_WIN64 )
#define ME_PLATFORM_WIN64 IN_USE
#else
#define ME_PLATFORM_WIN64 NOT_IN_USE
#endif

#if defined( DEFINE_ME_PLATFORM_UWP )
#define ME_PLATFORM_UWP IN_USE
#else
#define ME_PLATFORM_UWP NOT_IN_USE
#endif

#if defined( DEFINE_ME_PLATFORM_MACOS )
#define ME_PLATFORM_MACOS IN_USE
#else
#define ME_PLATFORM_MACOS NOT_IN_USE
#endif

#if defined( DEFINE_ME_PLATFORM_LINUX )
#define ME_PLATFORM_LINUX IN_USE
#else
#define ME_PLATFORM_LINUX NOT_IN_USE
#endif

// The browser build (WebAssembly through Emscripten; ME-435). No configuration defines it yet.
#if defined( DEFINE_ME_PLATFORM_WEB )
#define ME_PLATFORM_WEB IN_USE
#else
#define ME_PLATFORM_WEB NOT_IN_USE
#endif

#if defined( DEFINE_ME_EDITOR )
#define ME_EDITOR IN_USE
#else
#define ME_EDITOR NOT_IN_USE
#endif

#if defined( DEFINE_ME_TOOLS )
#define ME_TOOLS USE_IF( USING( ME_EDITOR ) || USING( IN_USE ) )
#else
#define ME_TOOLS USE_IF( USING( ME_EDITOR ) || USING( NOT_IN_USE ) )
#endif

#if defined( DEFINE_ME_FMOD )
#define ME_FMOD USE_IF( USING ( IN_USE ) && !USING( ME_HEADLESS ) )
#else
#define ME_FMOD USE_IF( USING ( NOT_IN_USE ) && !USING( ME_HEADLESS ) )
#endif

#ifdef _DEBUG
#define ME_DEBUG IN_USE
#else
#define ME_DEBUG NOT_IN_USE
#endif

#if defined( DEFINE_ME_RELEASE )
#define ME_RELEASE IN_USE
#else
#define ME_RELEASE NOT_IN_USE
#endif

#if defined( DEFINE_ME_RETAIL )
#define ME_RETAIL IN_USE
#else
#define ME_RETAIL NOT_IN_USE
#endif

// The Profile build (config=game_*_profile): Retail's code generation (ME_RETAIL is in use too)
// with ME_PROFILING kept on, so the F3 frame profiler and F9 captures work; no ME_TOOLS.
#if defined( DEFINE_ME_PROFILE )
#define ME_PROFILE IN_USE
#else
#define ME_PROFILE NOT_IN_USE
#endif

#if defined( DEFINE_ME_DOTNET )
#define ME_DOTNET IN_USE
#else
#define ME_DOTNET NOT_IN_USE
#endif

#if defined( DEFINE_ME_PHYSICS_3D )
#define ME_PHYSICS_3D IN_USE
#else
#define ME_PHYSICS_3D NOT_IN_USE
#endif

// Build capabilities (Docs/Build-System.md): on unless the target lacks them (the Lean flavor; the
// browser build has no raw sockets or child processes either). ME_SOCKETS: the UDP transport
// (Net/NetTransportFactory.h). ME_PROCESSES: starting child processes (Utils/PlatformUtils.h).
#if defined( DEFINE_ME_NO_SOCKETS )
#define ME_SOCKETS NOT_IN_USE
#else
#define ME_SOCKETS IN_USE
#endif

#if defined( DEFINE_ME_NO_PROCESSES )
#define ME_PROCESSES NOT_IN_USE
#else
#define ME_PROCESSES IN_USE
#endif

// ME_THREADS: the engine may start threads of its own. Off (a target without HasThreads), the build
// is always in the no-threads mode (Jobs::IsNoThreads, Jobs/ThreadMode.h).
#if defined( DEFINE_ME_NO_THREADS )
#define ME_THREADS NOT_IN_USE
#else
#define ME_THREADS IN_USE
#endif

// RenderDoc's in-app API (Moonlight/Source/Debug/RenderDocManager.h; F11 captures). Windows: on
// when the generator found RenderDoc installed. Linux: compiled in outside Retail, and in the
// Profile build (Retail with the profilers). Compiled in is not loaded: librenderdoc.so is
// dlopen'd at start-up only for --renderdoc (or ME_RENDERDOC=1), or attached when launched from
// qrenderdoc, because once loaded it wraps every graphics call.
#if defined( DEFINE_ME_RENDERDOC ) || ( defined( DEFINE_ME_PLATFORM_LINUX ) && ( !defined( DEFINE_ME_RETAIL ) || defined( DEFINE_ME_PROFILE ) ) )
#define ME_ENABLE_RENDERDOC IN_USE
#else
#define ME_ENABLE_RENDERDOC NOT_IN_USE
#endif

#if defined( DEFINE_ME_RMLUI )
#define ME_RMLUI IN_USE
#else
#define ME_RMLUI NOT_IN_USE
#endif

// A game checkout's C++ game module (Game/Source) is linked into Havana. The engine's own solution
// builds Havana without one, for C#-only projects (Docs/Projects.md).
#if defined( DEFINE_ME_GAME_MODULE )
#define ME_GAME_MODULE IN_USE
#else
#define ME_GAME_MODULE NOT_IN_USE
#endif

#define ME_PLATFORM_WINDOWS USE_IF( USING( ME_PLATFORM_WIN64 ) || USING( ME_PLATFORM_UWP ) )
// A POSIX C library (unistd, pthreads, clock_gettime, localtime_r). Not a promise of signals,
// backtraces or /proc: branches using those name their platforms (Tools/LintPlatformBranches.py).
#define ME_PLATFORM_POSIX   USE_IF( USING( ME_PLATFORM_LINUX ) || USING( ME_PLATFORM_MACOS ) || USING( ME_PLATFORM_WEB ) )
#define ME_EDITOR_WIN64     USE_IF( USING( ME_EDITOR ) && USING( ME_PLATFORM_WIN64 ) )
#define ME_EDITOR_MACOS     USE_IF( USING( ME_EDITOR ) && USING( ME_PLATFORM_MACOS ) )
#define ME_SCRIPTING        USE_IF( USING( ME_DOTNET ) )
#define ME_PROFILING        USE_IF( USING( ME_DEBUG ) || USING( ME_RELEASE ) || USING( ME_PROFILE ) )
// I'm currently using some ImGui stuff in debug for profiling, TOOLS needs it even that it's currently bundled with the editor.
// Headless builds (dedicated servers) have no window to draw ImGui into, so none of it.
#define ME_IMGUI            USE_IF( ( USING( ME_EDITOR ) || USING( ME_TOOLS ) || USING( ME_PROFILING ) ) && !USING( ME_HEADLESS ) )
#define ME_BASIC_PROFILER   USE_IF( USING( ME_IMGUI ) && USING( ME_PROFILING ) )
#define ME_GAME_TOOLS       USE_IF( USING( ME_TOOLS ) && !USING( ME_EDITOR ) && !USING( ME_HEADLESS ) )
// The debug panels overlay (Engine/DebugPanels.h: F4 in game builds, View > Debug Panels in the
// editor). Never in Retail, the Profile build included.
#define ME_DEBUG_PANELS     USE_IF( USING( ME_IMGUI ) && !USING( ME_RETAIL ) )
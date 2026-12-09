#pragma once
#include <string>
#include <vector>

// bgfx shaderc, run as a child process. Thread safe: hot reload, the shader graph previews and the
// unit tests call it from worker threads.
namespace Moonlight::ShaderCompiler
{
    enum class Stage
    {
        Vertex,
        Fragment,
        Compute
    };

    // A shaderc --platform / -p pair.
    struct Profile
    {
        std::string Platform;
        std::string Name;
    };

    struct Request
    {
        std::string SourcePath;
        std::string OutputPath;
        // Empty: <source dir>/<source base name>.var, the engine's convention. Unused by compute shaders.
        std::string VaryingDefPath;
        Stage ShaderStage = Stage::Fragment;
        // Empty: the running renderer's profile (GetRunningProfile).
        Profile TargetProfile;
        // Engine/Assets/Shaders is always searched.
        std::vector<std::string> IncludeDirs;
        // Writes <output>.d for include tracking.
        bool WriteDepends = false;
        // Preprocessor defines ("NAME" or "NAME=value"), passed as shaderc --define.
        std::vector<std::string> Defines;
    };

    struct Result
    {
        bool Success = false;
        // shaderc's combined stdout/stderr.
        std::string Log;
    };

    // shaderc runs as a child process: false in a build without them (ME_PROCESSES off, the Lean
    // flavor), where Compile fails and says so in its Log.
    bool IsAvailable();

    Result Compile( const Request& InRequest );

    // The profile matching Moonlight::GetPlatformString() on this OS.
    Profile GetRunningProfile();

    // Profiles shaderc can produce on this OS for every stage, compute included (the dx11 profiles
    // need Windows' D3D compiler).
    std::vector<Profile> GetPortableProfiles();

    // GetPortableProfiles() plus, for vertex and fragment stages, the web profile (GetWebProfile):
    // every graphics stage must also build for GLSL ES 3.00.
    std::vector<Profile> GetPortableProfiles( Stage InStage );

    // GLSL ES 3.00 for WebGL2 (shaderc --platform asm.js -p 300_es). Vertex and fragment stages only.
    Profile GetWebProfile();

    // The stage for a .vert / .comp path; anything else (.frag, shader graph previews) is Fragment.
    Stage StageFromPath( const std::string& InPath );
}

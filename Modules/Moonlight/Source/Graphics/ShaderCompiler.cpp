#include "ShaderCompiler.h"
#include "Path.h"
#include "Utils/BGFXUtils.h"
#include "Utils/PlatformUtils.h"
#include "CLog.h"
#include "Dementia.h"

namespace Moonlight::ShaderCompiler
{
    namespace
    {
        std::string Quote( const std::string& InText )
        {
            return "\"" + InText + "\"";
        }


        std::string CompilerPath()
        {
#if USING( ME_PLATFORM_WIN64 )
            return Path( "Engine/Tools/Win64/shaderc.exe" ).FullPath;
#elif USING( ME_PLATFORM_MACOS )
            return Path( "Engine/Tools/macOS/shaderc" ).FullPath;
#else
            // Uses the SDK's matching shaderc and works around stale Nix loaders.
            return Path( "Engine/Tools/RunShaderCompiler.sh" ).FullPath;
#endif
        }


        std::string HostPlatform()
        {
#if USING( ME_PLATFORM_WIN64 )
            return "windows";
#elif USING( ME_PLATFORM_MACOS )
            return "osx";
#else
            return "linux";
#endif
        }


        std::string DefaultVaryingDef( const std::string& InSourcePath )
        {
            const size_t slash = InSourcePath.find_last_of( "/\\" );
            const std::string directory = slash == std::string::npos ? std::string() : InSourcePath.substr( 0, slash + 1 );
            const std::string fileName = slash == std::string::npos ? InSourcePath : InSourcePath.substr( slash + 1 );
            return directory + fileName.substr( 0, fileName.rfind( '.' ) ) + ".var";
        }
    }


    bool IsAvailable()
    {
        return USING( ME_PROCESSES );
    }


    Result Compile( const Request& InRequest )
    {
        if( !IsAvailable() )
        {
            Result refused;
            refused.Log = "Shader compiler: can't compile " + InRequest.SourcePath + ": this build starts no child processes (ME_PROCESSES is off), so it has no shaderc";
            CLog::Log( CLog::LogType::Error, refused.Log );
            return refused;
        }
        const Profile profile = InRequest.TargetProfile.Name.empty() ? GetRunningProfile() : InRequest.TargetProfile;
        const std::string varyingDef = InRequest.VaryingDefPath.empty() ? DefaultVaryingDef( InRequest.SourcePath ) : InRequest.VaryingDefPath;

        std::string command = Quote( CompilerPath() );
        command += " -f " + Quote( InRequest.SourcePath );
        command += " -o " + Quote( InRequest.OutputPath );
        if( InRequest.ShaderStage != Stage::Compute )
        {
            command += " --varyingdef " + Quote( varyingDef );
        }
        command += " -i " + Quote( Path( "Engine/Assets/Shaders" ).FullPath );
        for( const std::string& include : InRequest.IncludeDirs )
        {
            command += " -i " + Quote( include );
        }
        command += " --platform " + profile.Platform + " -p " + profile.Name;
        if( !InRequest.Defines.empty() )
        {
            std::string defines;
            for( const std::string& define : InRequest.Defines )
            {
                defines += ( defines.empty() ? "" : ";" ) + define;
            }
            command += " --define " + Quote( defines );
        }
        const char* stageName = "fragment";
        if( InRequest.ShaderStage == Stage::Vertex )
        {
            stageName = "vertex";
        }
        else if( InRequest.ShaderStage == Stage::Compute )
        {
            stageName = "compute";
        }
        command += std::string( " --type " ) + stageName;
        if( InRequest.WriteDepends )
        {
            command += " --depends";
        }

        Result result;
        result.Success = PlatformUtils::RunCommand( command, result.Log ) == 0;
        return result;
    }


    Profile GetRunningProfile()
    {
        const std::string renderer = Moonlight::GetPlatformString();
        if( renderer == "dx11" )
        {
            return { HostPlatform(), "s_5_0" };
        }
        if( renderer == "glsl" )
        {
            return { HostPlatform(), "430" };
        }
        if( renderer == "metal" )
        {
            return { HostPlatform(), "metal" };
        }
        if( renderer == "essl" )
        {
            // GLSL ES 3.00: what WebGL2 and every GLES 3 device run.
            return { HostPlatform(), "300_es" };
        }
        return { HostPlatform(), "spirv" };
    }


    std::vector<Profile> GetPortableProfiles()
    {
        std::vector<Profile> profiles = { { "linux", "spirv" }, { "linux", "430" }, { "osx", "metal" } };
#if USING( ME_PLATFORM_WIN64 )
        profiles.push_back( { "windows", "s_5_0" } );
#endif
        return profiles;
    }


    std::vector<Profile> GetPortableProfiles( Stage InStage )
    {
        std::vector<Profile> profiles = GetPortableProfiles();
        // GLSL ES 3.00 has no compute (WebGL2 neither): compute stages rely on the non-compute fallbacks.
        if( InStage != Stage::Compute )
        {
            profiles.push_back( GetWebProfile() );
        }
        return profiles;
    }


    Profile GetWebProfile()
    {
        return { "asm.js", "300_es" };
    }


    Stage StageFromPath( const std::string& InPath )
    {
        const size_t dot = InPath.rfind( '.' );
        if( dot != std::string::npos )
        {
            if( InPath.compare( dot, std::string::npos, ".vert" ) == 0 )
            {
                return Stage::Vertex;
            }
            if( InPath.compare( dot, std::string::npos, ".comp" ) == 0 )
            {
                return Stage::Compute;
            }
        }
        return Stage::Fragment;
    }
}

using System.IO;
using Sharpmake;
using static CommonTarget;

public abstract class BaseProject : Project
{
    public BaseProject()
        : base(typeof(CommonTarget))
    {
        Name = "BaseProject";
        SourceRootPath = @"Source";
        IsFileNameToLower = false;
        IsTargetFileNameToLower = false;
        BlobPragmaMessageEnabled = false; // no "#pragma message" per file in unity blobs
        AddTargets(CommonTarget.GetDefaultTargets());
    }

    public static class ConfigurePriorities
    {
        public const int All = -75;
        public const int Platform = -50;
        public const int Optimization = -25;
        /*     SHARPMAKE DEFAULT IS 0     */
        public const int Blobbing = 10;
        public const int BuildSystem = 30;
    }

    // Unity ("blob") builds: Sharpmake writes .blob.cpp files that #include batches of this
    // project's .cpp files and compiles those instead, so heavy headers are parsed once per
    // batch rather than once per file. Off unless MITCH_UNITY=1 at generation time: it's for
    // clean builds (CI, fresh clones, release). Measured on Linux, 32 cores, editor_debug
    // (2026-11-25): a clean Havana build went 109 s -> 85 s wall (2083 s -> 1234 s CPU), but a
    // one-file edit went 5 s -> 15 s, since the whole blob recompiles. Projects opt in here.
    protected virtual bool UseUnityBuild => false;

    // Compile these files (paths relative to the source root, '/'-separated) on their own,
    // outside the unity blobs. For files whose file-local names (anonymous-namespace helpers,
    // statics) match a neighbour's, or whose includes leak macros (Xlib through SDL_syswm.h).
    // Renaming the clashing helpers is the way to bring a file back.
    protected void CompileOutsideUnityBlobs(params string[] files)
    {
        foreach (string file in files)
            SourceFilesBlobExcludeRegex.Add(@"[\\/]" + System.Text.RegularExpressions.Regex.Escape(file).Replace("/", @"[\\/]") + "$");
    }

    // A capability that needs an SDK (CommonTarget capabilities) is used when the target has it and
    // the SDK was found at generation time: a missing SDK only turns it off.
    public static bool UsesFmod(CommonTarget target)
    {
        if (!target.HasAudio)
            return false;
        switch (target.SubPlatform)
        {
            case SubPlatformType.Win64: return Directory.Exists(Globals.FMOD_Win64_Dir);
            case SubPlatformType.UWP: return Directory.Exists(Globals.FMOD_UWP_Dir);
            case SubPlatformType.macOS: return Directory.Exists(Globals.FMOD_macOS_Dir);
            case SubPlatformType.linux: return Directory.Exists(Globals.FMOD_Linux_Dir);
            default: return false;
        }
    }

    // .NET scripting has no macOS host yet.
    public static bool UsesDotnet(CommonTarget target)
    {
        if (!target.HasScripting)
            return false;
        switch (target.SubPlatform)
        {
            case SubPlatformType.Win64:
            case SubPlatformType.UWP: return Directory.Exists(Globals.DOTNET_Win64_Dir);
            case SubPlatformType.linux: return Directory.Exists(Globals.DOTNET_Linux_Dir);
            default: return false;
        }
    }

    // The Linux Assimp archives for this target (CommonTarget.HasModelImport), relative to the
    // engine project's folder (the engine checkout, or a game's Engine/).
    public static string AssimpLinuxLibDir(CommonTarget target)
    {
        return Path.Combine("[project.SharpmakeCsPath]", "ThirdParty/Lib/Assimp/linux/" + (target.HasModelImport ? "Release" : "Runtime"));
    }

    [ConfigurePriority(ConfigurePriorities.Blobbing)]
    [Configure]
    public virtual void ConfigureBlobbing(Configuration conf, CommonTarget target)
    {
        if (!UseUnityBuild || System.Environment.GetEnvironmentVariable("MITCH_UNITY") != "1")
            return;

        conf.IsBlobbed = true;
        conf.IncludeBlobbedSourceFiles = false;
        conf.BlobPath = Path.Combine("[project.SharpmakeCsPath]", ".tmp/blob/[project.Name]");
        // ~6 files a blob: enough blobs to keep every core busy, and an edited .cpp only
        // recompiles a handful of neighbours. Sharpmake's default packs a project into 1-2 blobs.
        conf.BlobSize = 48 * 1024;
    }

    [ConfigurePriority(ConfigurePriorities.All)]
    [Configure]
    public virtual void ConfigureAll(Project.Configuration conf, CommonTarget target)
    {
        conf.ProjectPath = Path.Combine("[project.SharpmakeCsPath]", ".tmp/project");

        //conf.Options.Add(Sharpmake.Project.Configuration.LocalDebuggerWorkingDirectory.Vc.Compiler.Exceptions.Enable);
        conf.VcxprojUserFile = new Configuration.VcxprojUserFileSettings();
        //conf.VcxprojUserFile.LocalDebuggerWorkingDirectory = Globals.RootDir;
        conf.VcxprojUserFile.OverwriteExistingFile = true;
        conf.ProjectFileName = @"[project.Name]_[target.Platform]";
        conf.TargetPath = "[project.SharpmakeCsPath]/.build/[target.Name]/";
        conf.LibraryPaths.Add("[project.SharpmakeCsPath]/.build/[target.Name]/");

        // RmlUi + FreeType (the game UI) build from source on every platform.
        conf.Defines.Add("DEFINE_ME_RMLUI");

        // RenderDoc DLL
        // TODO: Is this a chocolatey package? cross platform?
        // Shitty detection atm, but it works without this?
        if (File.Exists("C:/Program Files/RenderDoc/renderdoc.dll"))
        {
            conf.Defines.Add("DEFINE_ME_RENDERDOC");
            conf.IncludePaths.Add("C:/Program Files/RenderDoc/");
            // If we have RenderDoc installed, it better be the same version 😤
            var copyDirBuildStep = new Configuration.BuildStepCopy(
                $@"[project.SharpmakeCsPath]/ThirdParty/RenderDoc",
                Globals.RootDir + "/.build/[target.Name]");

            copyDirBuildStep.IsFileCopy = false;
            copyDirBuildStep.CopyPattern = "*.dll";
            conf.EventPostBuildExe.Add(copyDirBuildStep);
        }
        conf.Options.Add(
            new Options.Vc.Compiler.DisableSpecificWarnings(
                "4267",
                "4244"
                )
        );
        //conf.Options.Add(Options.Vc.General.TreatWarningsAsErrors.Enable);
        if (target.SelectedMode == CommonTarget.Mode.Editor)
        {
            conf.Defines.Add("DEFINE_ME_EDITOR");
        }
        if (target.HasTools)
        {
            conf.Defines.Add("DEFINE_ME_TOOLS");
        }
        // Dedicated servers: no window, no GPU, no ImGui (Debug/Release keep ME_TOOLS: scripts build).
        if (target.SelectedMode == CommonTarget.Mode.Server)
        {
            conf.Defines.Add("DEFINE_ME_HEADLESS");
        }

        conf.Defines.Add("NOMINMAX");
        // MSVC flags portable C calls (strncpy, sscanf) as deprecated (C4996), which warnings-as-errors
        // turns into build breaks for code that compiles clean on Linux and macOS.
        conf.Defines.Add("_CRT_SECURE_NO_WARNINGS");

        if (Directory.Exists(Globals.FMOD_Win64_Dir) || Directory.Exists(Globals.FMOD_UWP_Dir))
        {
            conf.Defines.Add("_DISABLE_EXTENDED_ALIGNED_STORAGE");
        }

        if (target.Optimization == Optimization.Debug)
        {
            conf.Defines.Add("BX_CONFIG_DEBUG=1");
        }
        else
        {
            conf.Defines.Add("BX_CONFIG_DEBUG=0");
        }


        // Profile (CommonTarget.Flavor): Retail's code generation with the profilers kept in.
        if (target.IsProfile)
        {
            conf.Defines.Add("DEFINE_ME_PROFILE");
        }

        // Capabilities without an SDK of their own (CommonTarget): only a target without one says so.
        if (!target.HasSockets)
        {
            conf.Defines.Add("DEFINE_ME_NO_SOCKETS");
        }
        if (!target.HasHttp)
        {
            conf.Defines.Add("DEFINE_ME_NO_HTTP");
        }
        if (!target.HasProcesses)
        {
            conf.Defines.Add("DEFINE_ME_NO_PROCESSES");
        }
        if (!target.HasThreads)
        {
            conf.Defines.Add("DEFINE_ME_NO_THREADS");
        }

        // Optick (Profile keeps it)
        if (target.Optimization == Optimization.Retail && !target.IsProfile)
        {
            conf.Defines.Add("USE_OPTICK=0");
        }
        else
        {
            // TODO: Update macOS libs for Optick? Does Optick even have macOS exe's?
            if (target.SubPlatform == SubPlatformType.Win64)
            {
                conf.Defines.Add("DEFINE_ME_OPTICK");
                conf.Defines.Add("USE_OPTICK=1");

                // Optick DLL
                if (target.SubPlatform == SubPlatformType.Win64 || target.SubPlatform == SubPlatformType.UWP)
                {
                    var copyDirBuildStep = new Configuration.BuildStepCopy(
                        Path.Combine(Globals.EngineDir, $"ThirdParty/Lib/Optick/Win64/{CommonTarget.GetThirdPartyOptimization(target.Optimization)}"),
                        Globals.RootDir + "/.build/[target.Name]");
                    copyDirBuildStep.IsFileCopy = false;
                    copyDirBuildStep.CopyPattern = "OptickCore.dll";
                    conf.EventPostBuildExe.Add(copyDirBuildStep);
                }
            }
            else if (target.SubPlatform == SubPlatformType.linux)
            {
                conf.Defines.Add("USE_OPTICK=0");
            }
            else
            {
                conf.Defines.Add("USE_OPTICK=0");
            }
        }

        conf.Options.Add(Options.Vc.General.WarningLevel.Level3);
        conf.Options.Add(Options.Vc.General.TreatWarningsAsErrors.Enable);
        conf.Options.Add(Options.Vc.Compiler.ConformanceMode.Enable);
    }

    #region Platfoms

    [ConfigurePriority(ConfigurePriorities.Platform)]
    [Configure(SubPlatformType.Win64)]
    public virtual void ConfigureWin64(Configuration conf, CommonTarget target)
    {
        conf.Options.Add(Options.Vc.Compiler.CppLanguageStandard.CPP20);
        conf.Options.Add(Options.Vc.Compiler.RTTI.Enable);
        conf.Options.Add(Options.Vc.General.CharacterSet.Unicode);
        conf.Options.Add(Options.Vc.Compiler.Exceptions.Enable);
        conf.AdditionalCompilerOptions.Add("/Zc:preprocessor");

        // Hot-Reloading
        {
            conf.Options.Add(Options.Vc.General.DebugInformation.ProgramDatabaseEnC);
            conf.Options.Add(Options.Vc.Compiler.FunctionLevelLinking.Enable);
            conf.Options.Add(Options.Vc.Linker.Incremental.Enable);
        }

        conf.Defines.Add("DEFINE_ME_PLATFORM_WIN64");

        conf.Options.Add(
            new Options.Vc.Compiler.DisableSpecificWarnings(
                "4201",
                "4100",
                "5104",
                "5105"
                )
        );

        if (UsesFmod(target))
        {
            conf.Defines.Add("DEFINE_ME_FMOD");
        }
        if (UsesDotnet(target))
        {
            conf.Defines.Add("DEFINE_ME_DOTNET");
        }
    }

    [ConfigurePriority(ConfigurePriorities.Platform)]
    [Configure(SubPlatformType.UWP)]
    public virtual void ConfigureUWP(Configuration conf, CommonTarget target)
    {
        conf.Options.Add(Options.Vc.Compiler.CppLanguageStandard.CPP20);
        conf.Options.Add(Options.Vc.Compiler.RTTI.Enable);
        conf.Options.Add(Options.Vc.General.CharacterSet.Unicode);
        conf.Options.Add(Options.Vc.Compiler.Exceptions.Enable);

        conf.Defines.Add("DEFINE_ME_PLATFORM_UWP");

        conf.LibraryPaths.Add("C:\\Program Files (x86)\\Windows Kits\\10\\UnionMetadata");

        conf.Options.Add(
            new Options.Vc.Compiler.DisableSpecificWarnings(
                "4201",
                "4100"
                )
        );

        if (UsesFmod(target))
        {
            conf.Defines.Add("DEFINE_ME_FMOD");
        }
        if (UsesDotnet(target))
        {
            conf.Defines.Add("DEFINE_ME_DOTNET");
        }
    }

    [ConfigurePriority(ConfigurePriorities.Platform)]
    [Configure(SubPlatformType.macOS)]
    public virtual void ConfigureMac(Configuration conf, CommonTarget target)
    {
        conf.Options.Add(Options.XCode.Compiler.OnlyActiveArch.Enable);
        conf.Options.Add(Options.XCode.Compiler.CppLanguageStandard.GNU20);
        // Ventura is the newest macOS on some supported Intel Macs; the SDK default would target the SDK's OS.
        conf.Options.Add(new Options.XCode.Compiler.MacOSDeploymentTarget("13.3"));
        // Xcode 15's libc++ (16) only exposes std::format behind -fexperimental-library.
        conf.AdditionalCompilerOptions.Add("-fexperimental-library");
        conf.AdditionalLinkerOptions.Add("-fexperimental-library");
        conf.Options.Add(Options.XCode.Compiler.RTTI.Enable);
        conf.Options.Add(Options.XCode.Compiler.CppExceptions.Enable);
        conf.Options.Add(Options.XCode.Compiler.ObjCExceptions.Enable);
        //conf.Options.Add(new Options.XCode.Compiler.SystemFrameworks("Foundation"));
        conf.XcodeSystemFrameworks.Add("Cocoa", "Metal", "IOKit", "ForceFeedback", "Carbon", "CoreVideo", "Quartz", "AudioToolbox", "CoreAudio", "CoreHaptics", "GameController", "CoreMedia", "VideoToolbox");
        conf.LibraryFiles.Add("iconv");
        conf.Options.Add(new Options.XCode.Compiler.OnlyActiveArch());

        conf.Defines.Add("DEFINE_ME_PLATFORM_MACOS");
    }

    [ConfigurePriority(ConfigurePriorities.Platform)]
    [Configure(SubPlatformType.linux)]
    public virtual void ConfigureLinux(Configuration conf, CommonTarget target)
    {
        conf.Options.Add(Options.Makefile.Compiler.CppLanguageStandard.GnuCpp2a);
        conf.Options.Add(Options.Makefile.Compiler.TreatWarningsAsErrors.Disable);
        conf.Options.Add(Options.Makefile.Compiler.Rtti.Enable);
        conf.Options.Add(Options.Makefile.Compiler.Exceptions.Enable);
        //conf.AdditionalCompilerOptions.Add("-Wall");
        // Wrap all of LDLIBS in -Wl,--start-group/--end-group so ld re-scans the archives
        // until every cross-reference resolves — this removes ld.bfd's left-to-right
        // ordering fragility, letting the modules/libs come in via the dependency graph and
        // LibraryFiles in any order. Requires IsLinkerInvokedViaCompiler=true (set in
        // SharpmakeMain) so the group flags are emitted as -Wl,-- and not bare (see the
        // Sharpmake 0.20.0 regression noted there).
        conf.Options.Add(Options.Makefile.Linker.LibGroup.Enable);
        conf.AdditionalCompilerOptions.Add("`pkg-config --cflags sdl2`");
        conf.AdditionalLinkerOptions.Add("`pkg-config --libs sdl2`");
        if (target.HasHttp)
        {
            conf.AdditionalCompilerOptions.Add("`pkg-config --cflags libcurl`");
            conf.AdditionalLinkerOptions.Add("`pkg-config --libs libcurl`");
        }

        conf.Defines.Add("DEFINE_ME_PLATFORM_LINUX");
        conf.Defines.Add("BGFX_PLATFORM_SUPPORTS_DXBC=0");
        conf.Defines.Add("BGFX_PLATFORM_SUPPORTS_WGSL=0");
        conf.Defines.Add("UNICODE");
        conf.Defines.Add("_UNICODE");

        conf.AdditionalCompilerOptions.Add("-fPIC");
        conf.AdditionalCompilerOptions.Add("-frtti");
        //conf.AdditionalCompilerOptions.Add("-fexceptions");
        //conf.AdditionalCompilerOptions.Add("-Wextra");
        //conf.AdditionalCompilerOptions.Add("-Werror");
        conf.AdditionalCompilerOptions.Add("-Wno-unused-parameter");
        conf.AdditionalCompilerOptions.Add("-Wno-format-security");

        if (target.Optimization == Optimization.Debug)
        {
            conf.AdditionalCompilerOptions.Add("-g3");               // full debug info + macros
            conf.AdditionalCompilerOptions.Add("-fno-omit-frame-pointer"); // GDB stack unwinding
            conf.AdditionalCompilerOptions.Add("-fno-inline-functions");   // don't inline, step cleanly
            conf.AdditionalCompilerOptions.Add("-O0");               // no optimisation
            // The Nix gcc wrapper's hardening defines _FORTIFY_SOURCE, which needs optimisation:
            // at -O0 glibc warns once per file. Debug drops it; Release keeps it (ME-240).
            conf.AdditionalCompilerOptions.Add("-U_FORTIFY_SOURCE");
        }

        if (UsesFmod(target))
        {
            conf.Defines.Add("DEFINE_ME_FMOD");
            // Bake the fmod lib dir into the binary's RPATH so it loads without LD_LIBRARY_PATH
            string fmodLibDir = Path.Combine(Globals.FMOD_Linux_Dir, "api/core/lib/x86_64");
            conf.AdditionalLinkerOptions.Add($"-Wl,-rpath,{fmodLibDir}");
        }

        if (UsesDotnet(target))
        {
            conf.Defines.Add("DEFINE_ME_DOTNET");
        }
        conf.LibraryPaths.Add(AssimpLinuxLibDir(target));
        conf.LibraryPaths.Add(Path.Combine(
            "[project.SharpmakeCsPath]",
            $"ThirdParty/Lib/BGFX/linux/{CommonTarget.GetThirdPartyOptimization(target.Optimization)}"
        ));
        //conf.LibraryPaths.Add(Path.Combine(
        //    "[project.SharpmakeCsPath]",
        //    $"ThirdParty/Lib/SDL/linux/Release"
        //));
        // Optick library path removed — ChromeTrace is header-only on Linux

        // Some prebuilt third-party archives were built without -fPIC, so their R_X86_64_32S
        // relocations cannot be linked into a PIE (the default). Link non-PIE instead.
        conf.AdditionalLinkerOptions.Add("-no-pie");

        // Export the executable's symbols so crash/assert backtraces can name engine functions.
        conf.AdditionalLinkerOptions.Add("-rdynamic");

        // Libraries that aren't carried in by the dependency graph on Linux. The engine
        // modules (Dementia/ImGui/MitchEngine/Moonlight) plus bgfx/bimg/bx/assimp/zlib
        // already reach LDLIBS via AddPublicDependency / module LibraryFiles, so we only
        // add the rest here. LibGroup (enabled in ConfigureLinux) wraps all of LDLIBS in a
        // linker group, so order is irrelevant. Bare names become -l:lib<name>.a; the
        // shared libs need their full .so filename to avoid the forced .a suffix.
        conf.LibraryFiles.Add("libwayland-egl.so");
        if (UsesFmod(target))
        {
            conf.LibraryFiles.Add(target.Optimization == Optimization.Retail ? "libfmod.so" : "libfmodL.so");
        }
        // .NET hosting (scripting): nethost finds hostfxr; the rpath finds nethost at runtime.
        if (UsesDotnet(target))
        {
            conf.LibraryPaths.Add(Globals.DOTNET_Linux_Dir);
            conf.LibraryFiles.Add("libnethost.so");
            conf.AdditionalLinkerOptions.Add($"-Wl,-rpath,{Globals.DOTNET_Linux_Dir}");
        }
    }

    #endregion

    #region Optimizations

    [ConfigurePriority(ConfigurePriorities.Optimization)]
    [Configure(Optimization.Debug)]
    public virtual void ConfigureDebug(Configuration conf, CommonTarget target)
    {
        conf.DefaultOption = Options.DefaultTarget.Debug;

        conf.Options.Add(Sharpmake.Options.Vc.Compiler.RuntimeLibrary.MultiThreadedDebugDLL);
        conf.Options.Add(Options.Vc.Compiler.Inline.Disable);
        conf.Defines.Add("DEFINE_ME_DEBUG");
    }

    [ConfigurePriority(ConfigurePriorities.Optimization)]
    [Configure(Optimization.Release)]
    public virtual void ConfigureRelease(Configuration conf, CommonTarget target)
    {
        conf.DefaultOption = Options.DefaultTarget.Release;
        conf.Options.Add(Sharpmake.Options.Vc.Compiler.RuntimeLibrary.MultiThreadedDLL);
        conf.Options.Add(Options.Vc.General.DebugInformation.ProgramDatabase);
        conf.Options.Add(Options.Vc.Compiler.Inline.OnlyInline);
        conf.Defines.Add("DEFINE_ME_RELEASE");
        conf.Options.Add(Options.Makefile.Compiler.GenerateDebugInformation.Enable);

        if (conf.Platform == Platform.win64 )
        {
            // Should be covered by Options.Vc.General.DebugInformation.ProgramDatabase
            //conf.AdditionalCompilerOptions.Add("/Zi");
        }
        else if (conf.Platform == Platform.mac)
        {
            conf.AdditionalCompilerOptions.Add("-g");
        }
    }


    [ConfigurePriority(ConfigurePriorities.Optimization)]
    [Configure(Optimization.Retail)]
    public virtual void ConfigureRetail(Configuration conf, CommonTarget target)
    {
        conf.DefaultOption = Options.DefaultTarget.Release;

        conf.Options.Add(Sharpmake.Options.Vc.Compiler.RuntimeLibrary.MultiThreadedDLL);

        // Full inlining
        conf.Options.Add(Options.Vc.Compiler.Inline.AnySuitable);
        conf.Options.Add(Options.Vc.Compiler.Optimization.MaximizeSpeed);

        conf.Options.Add(Options.Vc.Compiler.Exceptions.EnableWithSEH);
        conf.Options.Add(Options.Vc.Compiler.EnhancedInstructionSet.AdvancedVectorExtensions2);

        // Undo Hot-Reloading
        {
            if (!target.IsProfile)
            {
                conf.Options.Add(Options.Vc.General.DebugInformation.Disable);
            }
            conf.Options.Add(Options.Vc.Compiler.FunctionLevelLinking.Disable);
            conf.Options.Add(Options.Vc.Linker.Incremental.Disable);
        }

        conf.Defines.Add("DEFINE_ME_RETAIL");

        if (target.IsProfile)
        {
            // Symbols for the captures and native profilers; they don't change the generated code.
            conf.Options.Add(Options.Vc.General.DebugInformation.ProgramDatabase);
            conf.Options.Add(Options.Makefile.Compiler.GenerateDebugInformation.Enable);
            conf.Options.Add(Options.XCode.Compiler.GenerateDebuggingSymbols.Enable);
        }
        else
        {
            conf.Options.Add(Options.Makefile.Compiler.GenerateDebugInformation.Disable);
            conf.Options.Add(Options.XCode.Compiler.GenerateDebuggingSymbols.Disable);
        }
    }

    #endregion
}

using System;
using System.Collections.Generic;
using Sharpmake;

public class CommonTarget : Sharpmake.ITarget
{
    public Platform Platform;
    public DevEnv DevEnv;
    public Optimization Optimization;
    public DotNetFramework Framework;
    public DotNetOS DotNetOS;

    public static Optimization GetThirdPartyOptimization(Optimization opt)
    {
        switch (opt)
        {
            case Optimization.Debug:
                return Optimization.Debug;
            case Optimization.Release:
                return Optimization.Release;
            case Optimization.Retail:
                return Optimization.Release;
            default:
                return Optimization.Release;
        }
    }

    [Fragment, Flags]
    public enum SubPlatformType
    {
        Win64 = 1 << 0,
        macOS = 1 << 1,
        UWP   = 1 << 2,
        linux = 1 << 3,
    }
    public SubPlatformType SubPlatform = SubPlatformType.Win64;

    [Fragment, Flags]
    public enum Mode
    {
        Game = 1 << 0,
        Editor = 1 << 1,
        // A dedicated server (NET-5): the game headless (DEFINE_ME_HEADLESS: no window, bgfx Noop,
        // no ImGui), e.g. config=server_linux_debug -> .build/Server_linux_Debug/.
        Server = 1 << 2
    }
    public Mode SelectedMode = Mode.Game;

    // Profile: a Game build compiled like Retail (Optimization.Retail) with the profilers kept in
    // (DEFINE_ME_PROFILE: F3 frame profiler, F9 capture, symbols) and no tools code. Sharpmake's
    // Optimization has no fourth value, so it is a flavor of Retail: config=game_linux_profile.
    // Lean: a Game build compiled like Retail without scripting, audio, sockets, HTTP or child
    // processes: the native twin of the WebAssembly build (config=game_linux_lean, Linux only).
    [Fragment, Flags]
    public enum Flavor
    {
        Standard = 1 << 0,
        Profile = 1 << 1,
        Lean = 1 << 2,
    }
    public Flavor SelectedFlavor = Flavor.Standard;
    public bool IsProfile => SelectedFlavor == Flavor.Profile;
    public bool IsLean => SelectedFlavor == Flavor.Lean;

    // The configuration's name in target names and folders: "Profile" or "Lean" for those flavors.
    public string ConfigurationName(Optimization InOptimization)
    {
        if (IsProfile)
            return "Profile";
        if (IsLean)
            return "Lean";
        return InOptimization.ToString();
    }

    // A Game target per platform for the Profile flavor (Retail optimization).
    static CommonTarget ProfileTarget(Platform platform, DevEnv devEnv, DotNetFramework framework, SubPlatformType subPlatform)
    {
        var target = new CommonTarget(platform, devEnv, Optimization.Retail, framework, dotNetOS: 0);
        target.SubPlatform = subPlatform;
        target.SelectedFlavor = Flavor.Profile;
        return target;
    }

    // A Game target for the Lean flavor (Retail optimization).
    static CommonTarget LeanTarget(Platform platform, DevEnv devEnv, DotNetFramework framework, SubPlatformType subPlatform)
    {
        var target = new CommonTarget(platform, devEnv, Optimization.Retail, framework, dotNetOS: 0);
        target.SubPlatform = subPlatform;
        target.SelectedFlavor = Flavor.Lean;
        return target;
    }
    // Capabilities: what the target may use. The defines and link lines follow these, not a probe of
    // the disk; for the SDK-backed ones a missing SDK only turns the capability off
    // (BaseProject.UsesFmod / UsesDotnet), never on.
    // Lean targets have none of the optional ones.
    // Audio: FMOD when its SDK is there. Not headless servers.
    public bool HasAudio => SelectedMode != Mode.Server && !IsLean;
    // C# scripting: the .NET (CoreCLR) host when its SDK is there.
    public bool HasScripting => !IsLean;
    // Raw sockets (Net's UdpTransport; Ws2_32 on Windows).
    public bool HasSockets => !IsLean;
    // HTTP downloads (Web::DownloadFile): WinHTTP on Windows, libcurl on Linux and macOS.
    public bool HasHttp => !IsLean;
    // Starting child processes (the script compiler, the cook tools, editor play sessions).
    public bool HasProcesses => !IsLean;
    // Threads of the engine's own (job workers, the background lane, resource loaders, the render
    // thread, the file watcher). Without it the build is always in the no-threads mode
    // (Jobs::IsNoThreads). On for every target today, Lean included: see Docs/Build-System.md.
    public bool HasThreads => true;
    // Development tools (DEFINE_ME_TOOLS): the editor, and Debug and Release builds of the game.
    public bool HasTools => SelectedMode == Mode.Editor || Optimization != Optimization.Retail;
    // The ImGui library (the ImGui project as a dependency): tools, the profilers (Debug, Release,
    // Profile) and C# scripting, whose ImGui bindings it backs. Without it (Lean) the engine's
    // ImGui code is compiled out by ME_IMGUI and nothing links ImGui.
    public bool HasImGui => HasTools || IsProfile || HasScripting;
    // Importing source model formats (FBX, OBJ) and writing .assbin: the tools. Without it a build
    // only reads cooked .assbin models, and on Linux links the assbin-only Assimp
    // (ThirdParty/Lib/Assimp/linux/Runtime, Tools/BuildAssimp.sh --runtime). Windows and macOS have
    // no such library yet and link the full one either way.
    public bool HasModelImport => HasTools;

    public CommonTarget() { }

    public CommonTarget(
        Platform platform,
        DevEnv devEnv,
        Optimization optimization,
        DotNetFramework dotNetFramework,
        DotNetOS dotNetOS
    )
    {
        Platform = platform;
        DevEnv = devEnv;
        Optimization = optimization;
        Framework = dotNetFramework;
        DotNetOS = dotNetOS;
    }

    public static CommonTarget[] GetDefaultTargets()
    {
        switch (Util.GetExecutingPlatform())
        {
            case Platform.win64:
                {
                    var baseTarget = new CommonTarget(
                        Platform.win64,
                        DevEnv.vs2022,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.net8_0,
                        dotNetOS: 0);
                    baseTarget.SubPlatform = SubPlatformType.Win64;

                    CommonTarget uwpTarget = null;
                    if (Globals.IsUWPEnabled)
                    {
                        uwpTarget = new CommonTarget(
                            Platform.win64,
                            DevEnv.vs2022,
                            Optimization.Debug | Optimization.Release | Optimization.Retail,
                            DotNetFramework.net8_0,
                            dotNetOS: 0);
                        uwpTarget.SubPlatform = SubPlatformType.UWP;
                    }

                    var editorTarget = new CommonTarget(
                        Platform.win64,
                        DevEnv.vs2022,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.net8_0,
                        dotNetOS: 0);
                    editorTarget.SubPlatform = SubPlatformType.Win64;
                    editorTarget.SelectedMode = Mode.Editor;

                    var serverTarget = new CommonTarget(
                        Platform.win64,
                        DevEnv.vs2022,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.net8_0,
                        dotNetOS: 0);
                    serverTarget.SubPlatform = SubPlatformType.Win64;
                    serverTarget.SelectedMode = Mode.Server;

                    var profileTarget = ProfileTarget(Platform.win64, DevEnv.vs2022, DotNetFramework.net8_0, SubPlatformType.Win64);

                    if(Globals.IsUWPEnabled)
                    {
                        return new[] { baseTarget, uwpTarget, editorTarget, serverTarget, profileTarget };
                    }
                    return new[] { baseTarget, editorTarget, serverTarget, profileTarget };
                }
            case Platform.mac:
                {
                    var macOSTarget = new CommonTarget(
                        Platform.mac,
                        DevEnv.xcode,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.v4_8,
                        dotNetOS: 0);
                    macOSTarget.SubPlatform = SubPlatformType.macOS;
                    var macEditor = new CommonTarget(
                        Platform.mac,
                        DevEnv.xcode,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.v4_8,
                        dotNetOS: 0);
                    macEditor.SelectedMode = Mode.Editor;
                    macEditor.SubPlatform = SubPlatformType.macOS;
                    var macServer = new CommonTarget(
                        Platform.mac,
                        DevEnv.xcode,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.v4_8,
                        dotNetOS: 0);
                    macServer.SelectedMode = Mode.Server;
                    macServer.SubPlatform = SubPlatformType.macOS;

                    var macProfile = ProfileTarget(Platform.mac, DevEnv.xcode, DotNetFramework.v4_8, SubPlatformType.macOS);

                    return new[] { macOSTarget, macEditor, macServer, macProfile };
                }
            case Platform.linux:
                {
                    var linuxTarget = new CommonTarget(
                        Platform.linux,
                        DevEnv.make,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.v4_8,
                        dotNetOS: 0);
                    linuxTarget.SubPlatform = SubPlatformType.linux;
                    var linuxEditor = new CommonTarget(
                        Platform.linux,
                        DevEnv.make,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.v4_8,
                        dotNetOS: 0);
                    linuxEditor.SelectedMode = Mode.Editor;
                    linuxEditor.SubPlatform = SubPlatformType.linux;
                    var linuxServer = new CommonTarget(
                        Platform.linux,
                        DevEnv.make,
                        Optimization.Debug | Optimization.Release | Optimization.Retail,
                        DotNetFramework.v4_8,
                        dotNetOS: 0);
                    linuxServer.SelectedMode = Mode.Server;
                    linuxServer.SubPlatform = SubPlatformType.linux;

                    var linuxProfile = ProfileTarget(Platform.linux, DevEnv.make, DotNetFramework.v4_8, SubPlatformType.linux);
                    var linuxLean = LeanTarget(Platform.linux, DevEnv.make, DotNetFramework.v4_8, SubPlatformType.linux);

                    return new[] { linuxTarget, linuxEditor, linuxServer, linuxProfile, linuxLean };
                }
            default:
                {
                    throw new NotImplementedException("The platform (" + Util.GetExecutingPlatform() + ") is not currently supported!");
                }
        }
    }

    public override string Name
    {
        get
        {
            if (SelectedMode == Mode.Editor)
            {
                var nameParts = new List<string>
                {
                    SelectedMode.ToString(),
                    ConfigurationName(Optimization),
                };
                return string.Join("_", nameParts);
            }
            else
            {
                var nameParts = new List<string>
                {
                    SelectedMode.ToString(),
                    SubPlatform.ToString(),
                    ConfigurationName(Optimization),
                };
                return string.Join("_", nameParts);
            }
        }
    }

    public string DirectoryName
    {
        get
        {
            var dirNameParts = new List<string>()
            {
                SubPlatform.ToString(),
                ConfigurationName(Optimization),
                SelectedMode.ToString(),
            };

            return string.Join("_", dirNameParts);
        }
    }

    public ITarget ToDefaultDotNetOSTarget()
    {
        return ToSpecificDotNetOSTarget(DotNetOS.Default);
    }

    public ITarget ToSpecificDotNetOSTarget(DotNetOS dotNetOS)
    {
        if (DotNetOS == 0 || DotNetOS == dotNetOS)
        {
            return this;
        }

        return Clone(dotNetOS);
    }
}

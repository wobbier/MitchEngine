using System.IO;
using Sharpmake;

[Generate]
public class Havana : BaseProject
{
    public Havana()
        : base()
    {
        Name = "Havana";
        SourceRootPath = "Source";
        // The Project Hub runs on the Tool app framework (an ImGui window without the engine).
        SourceFiles.Add(@"[project.SharpmakeCsPath]/../Tool/Source/Tool.h");
        SourceFiles.Add(@"[project.SharpmakeCsPath]/../Tool/Source/Tool.cpp");

        // Outside the unity blobs (see CompileOutsideUnityBlobs): the widgets' s_instance, the
        // automation files' Trim/Split/s_mark/Ground helpers, the inspectors' SpecOf/As.
        CompileOutsideUnityBlobs(
            "Editor/EditorAutomation.cpp",
            "Editor/ImGuiAutomation.cpp",
            "Editor/Inspectors/CharacterInspector.cpp",
            "Editor/Inspectors/LightInspector.cpp",
            "Editor/Inspectors/PhysicsInspector.cpp",
            "Editor/Inspectors/PostProcessInspector.cpp",
            "Editor/NetPlayAutomation.cpp",
            "Editor/RenderTextureAutomation.cpp",
            "Editor/SplineGizmo.cpp",
            "Editor/SpriteRectGizmo.cpp",
            "Widgets/AssetBrowser.cpp",
            "Widgets/BuildGameWidget.cpp",
            "Widgets/LogWidget.cpp",
            "Widgets/NetDebuggerWidget.cpp",
            "Widgets/PropertiesWidget.cpp",
            "Widgets/SceneHierarchyWidget.cpp",
            "Widgets/SequenceWidget.cpp",
            "Widgets/SettingsWidgets.cpp",
            "Widgets/ShaderGraph/ShaderGraphAutomation.cpp",
            "Widgets/ShaderGraph/ShaderGraphWidget.cpp",
            "Widgets/Terrain/TerrainFoliageAutomation.cpp",
            "Widgets/Terrain/TerrainLodAutomation.cpp",
            "Widgets/Terrain/TerrainPagingAutomation.cpp",
            "Widgets/Terrain/TerrainPaintAutomation.cpp",
            "Widgets/Terrain/TerrainStreamingAutomation.cpp",
            "Widgets/Terrain/TerrainWidget.cpp",
            "Widgets/Tree/TreeWidget.cpp",
            "Widgets/WidgetGalleryWidget.cpp");
    }

    protected override bool UseUnityBuild => true;

    public override void ConfigureAll(Project.Configuration conf, CommonTarget target)
    {
        base.ConfigureAll(conf, target);
        conf.Output = Configuration.OutputType.Exe;
        conf.SolutionFolder = "Apps";

        conf.IncludePaths.Add("[project.SourceRootPath]");
        conf.IncludePaths.Add("[project.SharpmakeCsPath]/../Tool/Source");
        conf.TargetPath = Globals.RootDir + "/.build/[target.Name]/";
        conf.VcxprojUserFile.LocalDebuggerWorkingDirectory = Globals.RootDir;

        //conf.LibraryPaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/Lib/Optick/Win64/[target.Optimization]"));
        //conf.LibraryFiles.Add("OptickCore.lib");

        // A game checkout's editor links its game module (components and cores register as it
        // loads); the engine's own solution (EngineSolution) has none and edits C#-only projects.
        if (Globals.HasGameModule)
        {
            conf.AddPublicDependency(target, Globals.GameProjectType, DependencySetting.Default);
            conf.Defines.Add("DEFINE_ME_GAME_MODULE");
        }
        else
        {
            conf.AddPublicDependency<Engine>(target, DependencySetting.Default);
        }
    }

    public override void ConfigureWin64(Configuration conf, CommonTarget target)
    {
        base.ConfigureWin64(conf, target);

        // Copy custom game dlls until I figure this out
        {
            var copyDirBuildStep = new Configuration.BuildStepCopy(
                Path.Combine(Globals.RootDir, $@"ThirdParty/Bin/{CommonTarget.GetThirdPartyOptimization(target.Optimization)}/"),
                Globals.RootDir + "/.build/[target.Name]");

            copyDirBuildStep.IsFileCopy = false;
            copyDirBuildStep.CopyPattern = "*.dll";
            conf.EventPostBuildExe.Add(copyDirBuildStep);
        }
    }
}
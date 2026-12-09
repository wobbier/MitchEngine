using System.IO;
using Sharpmake;

[Generate]
public class Moonlight : BaseProject
{
    public Moonlight()
        : base()
    {
        Name = "Moonlight";
        SourceRootPath = Path.Combine("[project.SharpmakeCsPath]", "Source");

        // meshoptimizer (bgfx's copy): mesh LOD simplification (Graphics/MeshLod.cpp).
        string meshoptimizer = Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bgfx/3rdparty/meshoptimizer/src");
        foreach (string file in new[] { "allocator.cpp", "clusterizer.cpp", "indexanalyzer.cpp", "indexcodec.cpp", "indexgenerator.cpp",
            "overdrawoptimizer.cpp", "partition.cpp", "quantization.cpp", "rasterizer.cpp", "simplifier.cpp", "spatialorder.cpp",
            "stripifier.cpp", "vcacheoptimizer.cpp", "vertexcodec.cpp", "vertexfilter.cpp", "vfetchoptimizer.cpp" })
        {
            SourceFiles.Add(Path.Combine(meshoptimizer, file));
        }
        // Out of the unity blobs: third-party meshoptimizer, and (see CompileOutsideUnityBlobs)
        // the materials' Mix/FloatBits/ReadFloat hashing and the trees' kPi/ToGlm/SafeNormalize.
        SourceFilesBlobExcludeRegex.Add(@"meshoptimizer[\\/]src[\\/]");
        CompileOutsideUnityBlobs(
            "Graphics/DynamicSky.cpp",
            "Graphics/TerrainTexturePacking.cpp",
            "ImGui/ImGuiRenderer.cpp",
            "Lighting/EnvironmentLighting.cpp",
            "Materials/ShaderGraphMaterial.cpp",
            "Materials/StandardMaterial.cpp",
            "Procedural/Tree/TreeBark.cpp",
            "Procedural/Tree/TreeLeaves.cpp",
            "Procedural/Tree/TreeSkeleton.cpp",
            "Procedural/Tree/TreeTextures.cpp",
            "RenderPasses/PostProcess.cpp");
    }

    protected override bool UseUnityBuild => true;

    public override void ConfigureAll(Project.Configuration conf, CommonTarget target)
    {
        base.ConfigureAll(conf, target);
        conf.Output = Configuration.OutputType.Lib;

        conf.SolutionFolder = "Modules";


        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bgfx/include"));
        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bimg/include"));
        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bx/include"));
        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/Assimp/include"));
        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bgfx/3rdparty/meshoptimizer/src"));

        conf.IncludePaths.Add("[project.SourceRootPath]");

        conf.LibraryFiles.Add($"bgfx{CommonTarget.GetThirdPartyOptimization(target.Optimization)}");
        conf.LibraryFiles.Add($"bx{CommonTarget.GetThirdPartyOptimization(target.Optimization)}");
        conf.LibraryFiles.Add($"bimg{CommonTarget.GetThirdPartyOptimization(target.Optimization)}");
        conf.LibraryFiles.Add($"bimg_decode{CommonTarget.GetThirdPartyOptimization(target.Optimization)}");

        conf.LibraryPaths.Add(Path.Combine("[project.SharpmakeCsPath]", $"../../ThirdParty/Lib/BGFX/[target.SubPlatform]/{CommonTarget.GetThirdPartyOptimization(target.Optimization)}"));

        conf.AddPublicDependency<Dementia>(target);

        // Can probably remove this once you move the ModelResource metadata out of here.
        if (target.HasImGui)
        {
            conf.AddPublicDependency<ImGui>(target);
        }
        else
        {
            ImGui.AddHeaderPaths(conf);
        }
    }

    public override void ConfigureWin64(Configuration conf, CommonTarget target)
    {
        base.ConfigureWin64(conf, target);

        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bx/include/compat/msvc/"));
    }

    public override void ConfigureUWP(Configuration conf, CommonTarget target)
    {
        base.ConfigureUWP(conf, target);

        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bx/include/compat/msvc/"));
    }

    public override void ConfigureMac(Configuration conf, CommonTarget target)
    {
        base.ConfigureMac(conf, target);

        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bx/include/compat/osx/"));
    }

    public override void ConfigureLinux(Configuration conf, CommonTarget target)
    {
        base.ConfigureLinux(conf, target);

        //conf.LibraryFiles.Add($"bgfxDebug");
        //conf.LibraryFiles.Add($"bxDebug");
        //conf.LibraryFiles.Add($"bimgDebug");
        //conf.LibraryFiles.Add($"bimg_decodeDebug");
    //conf.AdditionalLinkerOptions.Add("-l:libassimp.a");
    //conf.AdditionalLinkerOptions.Add("-l:libbgfxDebug.a");       // Remove this
    //conf.AdditionalLinkerOptions.Add("-l:libbimgDebug.a");
    //conf.AdditionalLinkerOptions.Add("-l:libbimg_decodeDebug.a");
    //conf.AdditionalLinkerOptions.Add("-l:libbxDebug.a");
    //conf.AdditionalLinkerOptions.Add("-l:libzlibstatic.a");
        conf.IncludePaths.Add(Path.Combine("[project.SharpmakeCsPath]", "../../ThirdParty/bx/include/compat/linux/"));
    }
}
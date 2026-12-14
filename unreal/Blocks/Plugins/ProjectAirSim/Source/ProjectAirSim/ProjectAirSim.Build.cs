// Copyright (C) Microsoft Corporation.  
// Copyright (C) 2025 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

using System.Collections.Generic;
using System.IO;
using UnrealBuildTool;

public class ProjectAirSim : ModuleRules
{
    public ProjectAirSim(ReadOnlyTargetRules Target) : base(Target)
    {
		bEnableUndefinedIdentifierWarnings = false;
        bool bUseCpp20 = Target.Version.MajorVersion > 5 || (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion >= 7);
        CppStandard = bUseCpp20 ? CppStandardVersion.Cpp20 : CppStandardVersion.Cpp17;
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        // Allow Unreal's default setting for IWYU instead of setting explicitly
        // bEnforceIWYU = true;  // UE <= 5.1
        // IWYUSupport = IWYUSupport.None;  // UE 5.2+

        bEnableExceptions = true;

        // RTTI is disabled because Unreal Engine is compiled without RTTI.
        // JSBSim headers that use typeid (props.hxx) are not included in headers
        // exposed to Unreal code - they are only in .cpp files compiled into libcore_sim.a
        bUseRTTI = false;

        // Silence MSVC 14.25.28610 deprecation warning from Eigen
        PublicDefinitions.Add("_SILENCE_CXX17_RESULT_OF_DEPRECATION_WARNING");

        string buildType = (Target.Configuration == UnrealTargetConfiguration.Debug ||
                            Target.Configuration == UnrealTargetConfiguration.DebugGame)
                            ? "Debug"
                            : "Release";

        string onnxFeatureFile = Path.Combine(PluginDirectory, "SimLibs", "core_sim", buildType, "onnx-runtime-enabled.txt");
        ExternalDependencies.Add(onnxFeatureFile);
        if (!File.Exists(onnxFeatureFile))
            throw new BuildException("Missing SimLibs ONNX feature metadata. Rebuild matching SimLibs before building Unreal.");
        string onnxFeature = File.ReadAllText(onnxFeatureFile).Trim();
        if (onnxFeature != "TRUE" && onnxFeature != "FALSE")
            throw new BuildException("Invalid SimLibs ONNX feature metadata: " + onnxFeatureFile);
        bool enableOnnxRuntime = onnxFeature == "TRUE";
        if (enableOnnxRuntime)
        {
            PrivateIncludePaths.Add(Path.Combine(PluginDirectory, "SimLibs", "shared_libs", "onnxruntime", "include"));

        }

        // JSBSim loads its XML model data directly from disk, so it must remain
        // outside the pak and keep the same layout relative to the plugin root.
        // Stage both trees produced by copy_jsbsim_models: the top-level tree can
        // be selected with jsbsim-root-path, while core_sim is the default path.
        RuntimeDependencies.Add(PluginDirectory + "/SimLibs/jsbsim/...", StagedFileType.NonUFS);
        RuntimeDependencies.Add(PluginDirectory + "/SimLibs/core_sim/jsbsim/models/...", StagedFileType.NonUFS);
        RuntimeDependencies.Add(PluginDirectory + "/SimLibs/core_sim/jsbsim/JSBSim_LICENSE.txt", StagedFileType.NonUFS);

        PublicIncludePaths.AddRange(
            new string[] {
                ModuleDirectory + "/Public"
                // ... add public include paths required here ...
            }
        );

        PrivateIncludePaths.AddRange(
            new string[] {
                EngineDirectory + "/Source/Runtime/Renderer/Private"
            }
        );

        // TODO: Can we do something to add includes and libraries for features
        // in a less manual fashion?
        // JSBSim headers need to be treated as system includes (like the official JSBSim UE plugin does)
        PublicSystemIncludePaths.Add(PluginDirectory + "/SimLibs/core_sim/jsbsim/include");

        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            List<string> liststrIncludes = new List<string> {
                    PluginDirectory + "/SimLibs/core_sim/include",
                    PluginDirectory + "/SimLibs/simserver/include",
                    PluginDirectory + "/SimLibs/physics/include",
                    PluginDirectory + "/SimLibs/rendering_scene/include",
                    PluginDirectory + "/SimLibs/multirotor_api/include",
                    PluginDirectory + "/SimLibs/rover_api/include",
                    PluginDirectory + "/SimLibs/mavlinkcom/include",
                    PluginDirectory + "/SimLibs/eigen/include",
                    PluginDirectory + "/SimLibs/assimp/include",
                    PluginDirectory + "/SimLibs/json/include",
                    PluginDirectory + "/SimLibs/nng/include"
                    // ... add other private include paths required here ...
                };

            if (buildType == "Debug") {
                liststrIncludes.Add(PluginDirectory + "/SimLibs/lvmon/include");
            }

            if (bUseCpp20) {
                liststrIncludes.Add(Path.Combine(GetModuleDirectory("Renderer"), "Internal"));
            }

            PrivateIncludePaths.AddRange(liststrIncludes);
        }
        else
        {
            List<string> liststrIncludes = new List<string> {
                    ModuleDirectory + "/Private",
                    PluginDirectory + "/SimLibs/core_sim/include",
                    PluginDirectory + "/SimLibs/simserver/include",
                    PluginDirectory + "/SimLibs/physics/include",
                    PluginDirectory + "/SimLibs/multirotor_api/include",
                    PluginDirectory + "/SimLibs/rover_api/include",
                    PluginDirectory + "/SimLibs/rendering_scene/include",
                    PluginDirectory + "/SimLibs/mavlinkcom/include",
                    PluginDirectory + "/SimLibs/eigen/include",
                    PluginDirectory + "/SimLibs/assimp/include",
                    PluginDirectory + "/SimLibs/json/include",
                    PluginDirectory + "/SimLibs/nng/include"
                    // ... add other private include paths required here ...
                };

            if (buildType == "Debug")
                liststrIncludes.Add(PluginDirectory + "/SimLibs/lvmon/include");

            if (bUseCpp20) {
                // UE 5.7 moved FPostProcessingInputs out of Renderer/Private.
                string EngineDir = Path.GetFullPath(Target.RelativeEnginePath);
                liststrIncludes.Add(Path.Combine(EngineDir, "Source/Runtime/Renderer/Internal"));
            }

            PrivateIncludePaths.AddRange(liststrIncludes);
        }

        PublicDependencyModuleNames.AddRange(
            new string[] {
                "Core",  // for base C++ project
                "CoreUObject",  // for base C++ project
                "Engine",  // for base C++ project
                "InputCore",  // for base C++ project
                "Json",  // public scene connector configuration
                "ImageWrapper",
                "RenderCore",
                "Renderer",
                "RHI",
                "Landscape",
                "UMG",		// For weather features (Widgets),
                "PhysicsCore",  // For UPhysicalMaterial in UE 4.26
                "CinematicCamera",
                "HTTPServer",
                // ... add other public dependencies that you statically link with here ...
            }
        );

        PrivateDependencyModuleNames.AddRange(
            new string[] {
                "UMG",
                "Core",  // default
                "CoreUObject",
                "Engine",
                "Chaos",
                "ChaosVehicles",
                "MovieSceneCapture",
                "RenderCore",
                "Renderer",
                "RHI",
                "Slate",
                "SlateCore",
                "Projects",  // default
                "ProceduralMeshComponent",
                "PixelStreaming",
                "SunPosition"
                // ... add private dependencies that you statically link with here ...
            }
        );

        DynamicallyLoadedModuleNames.AddRange(
            new string[] {
                // ... add any modules that your module loads dynamically here ...
            }
        );

        if (Target.Platform == UnrealTargetPlatform.Win64)
        {
            List<string> liststrLibraries = new List<string> {
                    PluginDirectory + "/SimLibs/core_sim/" + buildType + "/core_sim.lib",
                    PluginDirectory + "/SimLibs/simserver/" + buildType + "/simserver.lib",
                    PluginDirectory + "/SimLibs/physics/" + buildType + "/physics.lib",
                    PluginDirectory + "/SimLibs/core_sim/jsbsim/lib/" + buildType + "/jsbsim.lib",
                    PluginDirectory + "/SimLibs/multirotor_api/" + buildType + "/multirotor_api.lib",
                    PluginDirectory + "/SimLibs/rover_api/" + buildType + "/rover_api.lib",
                    PluginDirectory + "/SimLibs/rendering_scene/" + buildType + "/rendering_scene.lib",
                    PluginDirectory + "/SimLibs/mavlinkcom/" + buildType + "/mavlinkcom.lib",
                    PluginDirectory + "/SimLibs/nng/" + buildType + "/nng.lib",
                    PluginDirectory + "/SimLibs/assimp/" + buildType + "/assimp-mt.lib",
                    PluginDirectory + "/SimLibs/assimp/" + buildType + "/zlibstatic.lib",
                };

            if (buildType == "Debug")
                liststrLibraries.Add(PluginDirectory + "/SimLibs/lvmon/" + buildType + "/lvmon.lib");

            PublicAdditionalLibraries.AddRange(liststrLibraries);
            PublicSystemLibraries.AddRange(
                new string[] {
                    "ws2_32.lib",  // req by nng for Win
                    "mswsock.lib",  // req by nng for Win
                    "advapi32.lib",  // req by nng for Win
                    "Bcrypt.lib",  // Client authorization for Win
                    "Crypt32.lib",  // Client authorization for Win
                    "Ncrypt.lib",  // Client authorization for Win
                }
            );

            if (enableOnnxRuntime)
            {
                var onnx_files = Directory.GetFiles(PluginDirectory + "/SimLibs/shared_libs/", "*.dll");
                foreach (var file in onnx_files)
                {
                    var fileName = Path.GetFileName(file);
                    RuntimeDependencies.Add("$(BinaryOutputDir)/" + fileName, PluginDirectory + "/SimLibs/shared_libs/" + fileName);
                }
            }

            // JSBSim dll
            RuntimeDependencies.Add("$(BinaryOutputDir)/" + "JSBSim.dll", PluginDirectory + "/SimLibs/core_sim/jsbsim/lib/" + buildType + "/" + "JSBSim.dll");
        }
        else
        {
            List<string> liststrLibraries = new List<string> {
                    PluginDirectory + "/SimLibs/core_sim/" + buildType + "/libcore_sim.a",
                    PluginDirectory + "/SimLibs/simserver/" + buildType + "/libsimserver.a",
                    PluginDirectory + "/SimLibs/physics/" + buildType + "/libphysics.a",
                    PluginDirectory + "/SimLibs/core_sim/jsbsim/lib/" + buildType + "/libJSBSim.so",
                    PluginDirectory + "/SimLibs/multirotor_api/" + buildType + "/libmultirotor_api.a",
                    PluginDirectory + "/SimLibs/rover_api/" + buildType + "/librover_api.a",
                    PluginDirectory + "/SimLibs/rendering_scene/" + buildType + "/librendering_scene.a",
                    PluginDirectory + "/SimLibs/mavlinkcom/" + buildType + "/libmavlinkcom.a",
                    PluginDirectory + "/SimLibs/nng/" + buildType + "/libnng.a",
                    PluginDirectory + "/SimLibs/assimp/" + buildType + "/libassimp.a",
                    PluginDirectory + "/SimLibs/assimp/" + buildType + "/libzlibstatic.a",
                };

            if (buildType == "Debug")
                liststrLibraries.Add(PluginDirectory + "/SimLibs/lvmon/" + buildType + "/liblvmon.a");

            // The non-lib-prefixed alias makes LinuxToolChain emit an exact -l: argument
            // instead of resolving UE 5.7's CPU-only NNERuntimeORT libonnxruntime.so first.
            // SimLibs only creates it when ONNX Runtime is enabled.
            if (enableOnnxRuntime)
                liststrLibraries.Add(PluginDirectory + "/SimLibs/shared_libs/ProjectAirSimOnnxRuntime.so");

            if (enableOnnxRuntime)
            {
                // Link aliases stay in SimLibs for consumer builds. Runtime staging
                // contains SONAMEs and dynamically loaded ONNX providers only.
                var onnx_files = Directory.GetFiles(PluginDirectory + "/SimLibs/shared_libs", "*.so*");
                foreach (var file in onnx_files)
                {
                    var fileName = Path.GetFileName(file);
                    // These files remain available for linking the source plugin.
                    if (fileName == "ProjectAirSimOnnxRuntime.so" || fileName == "libonnxruntime.so"
                        || fileName == "libz.so" || fileName.StartsWith("libtbb"))
                        continue;
                    if (!(fileName.StartsWith("libonnxruntime.so.")
                        || fileName == "libonnxruntime_providers_shared.so"
                        || fileName == "libonnxruntime_providers_cuda.so"
                        || fileName == "libonnxruntime_providers_tensorrt.so"
                        || fileName.StartsWith("libz.so.")))
                        throw new BuildException("Unreviewed Linux runtime dependency: " + fileName);
                    // UBA can alias a symlink and its target while parallel copy actions
                    // are running. Copy from the real file, keeping every runtime name
                    // (including the versioned SONAME) in the output directory.
                    var fileInfo = new FileInfo(file);
                    var sourceFile = fileInfo.ResolveLinkTarget(returnFinalTarget: true)?.FullName ?? file;
                    RuntimeDependencies.Add("$(BinaryOutputDir)/" + fileName, sourceFile);
                }
            }

            // JSBSim so
            RuntimeDependencies.Add("$(BinaryOutputDir)/" + "libJSBSim.so", PluginDirectory + "/SimLibs/core_sim/jsbsim/lib/" + buildType + "/" + "libJSBSim.so");

            PublicAdditionalLibraries.AddRange(liststrLibraries);
            PublicSystemLibraries.AddRange(
                new string[] {
                    "stdc++",
                    "supc++",
                    "pthread",
                    "anl"
                }
            );

        }
        if (enableOnnxRuntime)
        {
            string onnxLibrary = Target.Platform == UnrealTargetPlatform.Win64 ? "onnxruntime.lib" :
                Target.Platform == UnrealTargetPlatform.Mac ? "libonnxruntime.dylib" : "libonnxruntime.so";
            PublicAdditionalLibraries.Add(Path.Combine(PluginDirectory, "SimLibs", "shared_libs", onnxLibrary));
        }

    }
}

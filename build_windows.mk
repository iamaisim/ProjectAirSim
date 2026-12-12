# ---------------------------------------------------------------------------------------------------------------------
#
# Copyright (C) Microsoft Corporation.  
# Copyright (C) 2025 IAMAI CONSULTING CORP
#
# MIT License. All rights reserved.
#
# Module Name:
#
#   build_windows.mk
#
# Abstract:
#
#   Main makefile for Windows builds to drive CMake/MSBuild/UBT commands.
#
# ---------------------------------------------------------------------------------------------------------------------

REDIRECT_OUTPUT = > NUL 2>&1

default:
	@echo =======================================================================
	@echo No target specified. Please run 'build [target]' using the following targets:
	@echo.
	@echo. all = Build + Test + Package everything
	@echo. rebuild_all = Clean + Build + Test + Package everything
	@echo. all_no_test = Build + Package everything
	@echo. clean = Clean sim libs and Blocks build files
	@echo.
	@echo. --unity = Include experimental Unity native artifacts ^(default: off^)
	@echo. simlibs_debug = Build sim libs for Debug
	@echo. simlibs_release = Build sim libs for Release
	@echo. test_simlibs_debug = Test sim libs for Debug
	@echo. test_simlibs_release = Test sim libs for Release
	@echo.
	@echo. blocks_debuggame = Build Plugin + Blocks for DebugGame (uses Debug sim libs)
	@echo. blocks_development = Build Plugin + Blocks for Development (uses Release sim libs)
	@echo. blocks_shipping = Build Plugin + Blocks for Shipping (uses Release sim libs)
	@echo.
	@echo. package_simlibs = Package sim libs for Debug + Release
	@echo. package_plugin = Package UE Plugin for Debug + Release
	@echo. package_blocks_debuggame = Package stand-alone Blocks environment executable for DebugGame
	@echo. package_blocks_development = Package stand-alone Blocks environment executable for Development
	@echo. package_blocks_shipping = Package stand-alone Blocks environment executable for Shipping

.PHONY: all
all: simlibs_debug test_simlibs_debug simlibs_release test_simlibs_release package_simlibs package_plugin package_blocks_debuggame package_blocks_development package_blocks_shipping

.PHONY: rebuild_all
rebuild_all: clean simlibs_debug test_simlibs_debug simlibs_release test_simlibs_release package_simlibs package_plugin package_blocks_debuggame package_blocks_development package_blocks_shipping

.PHONY: all_no_test
all_no_test: simlibs_debug simlibs_release package_simlibs package_plugin package_blocks_debuggame package_blocks_development package_blocks_shipping

# ---------------------------------------------------------------------------------------------------------------------
#
# CMAKE integration.
#
# ---------------------------------------------------------------------------------------------------------------------

!ifdef PAS_TOOLCHAIN_ID
CMAKE_BUILD_DIR = build\win64\$(PAS_TOOLCHAIN_ID)
!else
CMAKE_BUILD_DIR = build\win64\system
!endif
# Make UnrealBuildTool use the same MSVC toolset build.cmd selected for CMake;
# otherwise UBT picks the newest installed toolset (e.g. 14.44 for UE 5.2).
!ifdef MSVC_TOOLS_VERSION
UBT_TOOLCHAIN_ARG = "-CompilerVersion=$(MSVC_TOOLS_VERSION)"
!else
UBT_TOOLCHAIN_ARG =
!endif
!ifndef CMAKE_EXTRA_ARGS
CMAKE_EXTRA_ARGS =
!endif
!ifndef PAS_BUILD_UNITY
PAS_BUILD_UNITY = OFF
!endif
!ifndef PROJECTAIRSIM_ENABLE_ONNX_RUNTIME
PROJECTAIRSIM_ENABLE_ONNX_RUNTIME = FALSE
!endif
ONNX_PACKAGE_EXCLUDES =
ONNX_PACKAGE_DIR_EXCLUDES =
ONNX_PACKAGE_DIR_FLAGS =
!if "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "TRUE" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "ON" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "YES" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "Y" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "1" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "true" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "on" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "yes" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "y" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "True" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "On" && "$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)" != "Yes"
ONNX_PACKAGE_EXCLUDES = /XF onnxruntime*
ONNX_PACKAGE_DIR_EXCLUDES = onnxruntime
ONNX_PACKAGE_DIR_FLAGS = /XD onnxruntime
!endif
CMAKE_CMD = cmake -DPROJECTAIRSIM_BUILD_UNITY=$(PAS_BUILD_UNITY) $(CMAKE_EXTRA_ARGS) -DPROJECTAIRSIM_ENABLE_ONNX_RUNTIME=$(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME) -G "Ninja" \
				  -DCMAKE_C_COMPILER=cl.exe \
				  -DCMAKE_CXX_COMPILER=cl.exe \
				  -S "%CD%"
CMAKE_DBG_BUILD_CMD = cmake --build $(CMAKE_BUILD_DIR)\Debug
CMAKE_REL_BUILD_CMD = cmake --build $(CMAKE_BUILD_DIR)\Release

.PHONY: prepare_suv_assets
prepare_suv_assets:
!ifndef UE_ROOT
	@echo UE_ROOT is empty; skipping SUV asset installation.
!else
	@echo UE_ROOT is set; ensuring SUV assets match the manifest URL...
	@powershell -NoProfile -ExecutionPolicy Bypass -File "%CD%\tools\assets\install_suv_assets.ps1" -Ensure
!endif

.PHONY: config_simlibs_debug
config_simlibs_debug:
	@echo =======================================================================
	@echo Configuring the ProjectAirSimLibs project for Win64-Debug...
	$(CMAKE_CMD) -B "%CD%\$(CMAKE_BUILD_DIR)\Debug" -DCMAKE_BUILD_TYPE=Debug

.PHONY: build_simlibs_debug
build_simlibs_debug: config_simlibs_debug
	@echo =======================================================================
	@echo Building the ProjectAirSimLibs project for Win64-Debug...
	$(CMAKE_DBG_BUILD_CMD)

.PHONY: simlibs_debug
simlibs_debug: prepare_suv_assets build_simlibs_debug

.PHONY: config_simlibs_release
config_simlibs_release:
	@echo =======================================================================
	@echo Configuring the ProjectAirSimLibs project for Win64-Release...
	$(CMAKE_CMD) -B "%CD%\$(CMAKE_BUILD_DIR)\Release" -DCMAKE_BUILD_TYPE=Release

.PHONY: build_simlibs_release
build_simlibs_release: config_simlibs_release
	@echo =======================================================================
	@echo Building the ProjectAirSimLibs project for Win64-Release...
	$(CMAKE_REL_BUILD_CMD)

.PHONY: simlibs_release
simlibs_release: prepare_suv_assets build_simlibs_release

.PHONY: package_simlibs
package_simlibs: simlibs_debug simlibs_release
	@echo =======================================================================
	@echo Packaging sim libs for use in custom projects...
	-robocopy "%CD%\unreal\Blocks\Plugins\ProjectAirSim\SimLibs" \
		"%CD%\packages\projectairsim_simlibs" \
		/E /NP $(ONNX_PACKAGE_EXCLUDES) $(ONNX_PACKAGE_DIR_FLAGS) $(REDIRECT_OUTPUT)
	@echo Packaging completed to: %CD%\packages\projectairsim_simlibs

.PHONY: clean
clean:
	@echo =======================================================================
	@echo Cleaning build files...
	-rmdir /S /Q $(CMAKE_BUILD_DIR) $(REDIRECT_OUTPUT)
	-rmdir /S /Q physics\matlab_sfunc\_deps $(REDIRECT_OUTPUT)
	-rmdir /S /Q physics\matlab_sfunc\message $(REDIRECT_OUTPUT)
	-rmdir /S /Q packages\projectairsim_simlibs $(REDIRECT_OUTPUT)
	-rmdir /S /Q packages\projectairsim_cpp_client $(REDIRECT_OUTPUT)
	-rmdir /S /Q unreal\Blocks\Plugins\ProjectAirSim\SimLibs $(REDIRECT_OUTPUT)
	@echo Cleaning Blocks build folders...
	-rmdir /S /Q unreal\Blocks\Binaries $(REDIRECT_OUTPUT)
	-rmdir /S /Q unreal\Blocks\Build $(REDIRECT_OUTPUT)
	-rmdir /S /Q unreal\Blocks\Intermediate $(REDIRECT_OUTPUT)
	-rmdir /S /Q unreal\Blocks\Saved $(REDIRECT_OUTPUT)
	-rmdir /S /Q unreal\Blocks\Plugins\ProjectAirSim\Binaries $(REDIRECT_OUTPUT)
	-rmdir /S /Q unreal\Blocks\Plugins\ProjectAirSim\Intermediate $(REDIRECT_OUTPUT)
	-rmdir /S /Q unity\BlocksUnity\Assets\Plugins $(REDIRECT_OUTPUT)
	-rmdir /S /Q packages\Blocks $(REDIRECT_OUTPUT)
	-rmdir /S /Q packages\projectairsim_ue_plugin $(REDIRECT_OUTPUT)

# ---------------------------------------------------------------------------------------------------------------------
#
# Test integration.
#
# ---------------------------------------------------------------------------------------------------------------------

CTEST_DBG_CMD = ctest -C Debug -V -T test --no-compress-output
CTEST_REL_CMD = ctest -C Release -V -T test --no-compress-output
CMAKE_DBG_TEST_BUILD_CMD = cmake --build $(CMAKE_BUILD_DIR)\Debug --target simlibs_unit_tests
CMAKE_REL_TEST_BUILD_CMD = cmake --build $(CMAKE_BUILD_DIR)\Release --target simlibs_unit_tests
CMAKE_DBG_TEST_CMD = cd $(CMAKE_BUILD_DIR)\Debug && $(CTEST_DBG_CMD)
CMAKE_REL_TEST_CMD = cd $(CMAKE_BUILD_DIR)\Release && $(CTEST_REL_CMD)

.PHONY: test_simlibs_debug
test_simlibs_debug: simlibs_debug
	@echo =======================================================================
	@echo Testing the ProjectAirSimLibs project for Win64-Debug...
	$(CMAKE_DBG_TEST_BUILD_CMD)
	$(CMAKE_DBG_TEST_CMD)

.PHONY: test_simlibs_release
test_simlibs_release: simlibs_release
	@echo =======================================================================
	@echo Testing the ProjectAirSimLibs project for Win64-Release...
	$(CMAKE_REL_TEST_BUILD_CMD)
	$(CMAKE_REL_TEST_CMD)

# ---------------------------------------------------------------------------------------------------------------------
#
# UE build/package integration.
#
# ---------------------------------------------------------------------------------------------------------------------

.PHONY: blocks_debuggame
blocks_debuggame: simlibs_debug
	@echo =======================================================================
	@echo Building UE plugin and game for DebugGame (with Debug sim libs) variant...
!ifndef UE_ROOT
	@echo.
	@echo ERROR: UE_ROOT environmant variable is not set. It must be set to the target \
	Unreal engine's root folder path, ex. C:\Program Files\Epic Games\UE_4.25
!else
	@echo UE_ROOT env variable set to: %%UE_ROOT%%
	"%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" Blocks Win64 DebugGame \
		-project="%CD%\unreal\Blocks\Blocks.uproject" $(UBT_TOOLCHAIN_ARG)
	"%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" BlocksEditor Win64 DebugGame \
		-project="%CD%\unreal\Blocks\Blocks.uproject" $(UBT_TOOLCHAIN_ARG)
!endif

.PHONY: blocks_development
blocks_development: simlibs_release
	@echo =======================================================================
	@echo Building UE plugin and game for Development (with Release sim libs) variant...
!ifndef UE_ROOT
	@echo.
	@echo ERROR: UE_ROOT environmant variable is not set. It must be set to the target \
	Unreal engine's root folder path, ex. C:\Program Files\Epic Games\UE_4.25
!else
	@echo UE_ROOT env variable set to: %%UE_ROOT%%
	"%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" Blocks Win64 Development \
		-project="%CD%\unreal\Blocks\Blocks.uproject" $(UBT_TOOLCHAIN_ARG)
!endif

.PHONY: blocks_shipping
blocks_shipping: simlibs_release
	@echo =======================================================================
	@echo Building UE plugin and game for Shipping (with Release sim libs) variant...
!ifndef UE_ROOT
	@echo.
	@echo ERROR: UE_ROOT environmant variable is not set. It must be set to the target \
	Unreal engine's root folder path, ex. C:\Program Files\Epic Games\UE_4.25
!else
	@echo UE_ROOT env variable set to: %%UE_ROOT%%
	"%UE_ROOT%\Engine\Build\BatchFiles\Build.bat" Blocks Win64 Shipping \
		-project="%CD%\unreal\Blocks\Blocks.uproject" $(UBT_TOOLCHAIN_ARG)
!endif

# Cooking content uses Development Editor so packaging DebugGame needs both Debug and Release sim libs builds
.PHONY: package_blocks_debuggame
package_blocks_debuggame: simlibs_debug simlibs_release
	@echo =======================================================================
	@echo Building/cooking/packaging UE stand-alone game for DebugGame (with Debug sim libs) variant...
!ifndef UE_ROOT
	@echo.
	@echo ERROR: UE_ROOT environmant variable is not set. It must be set to the target \
	Unreal engine's root folder path, ex. C:\Program Files\Epic Games\UE_4.25
!else
	@echo UE_ROOT env variable set to: %%UE_ROOT%%
	"%UE_ROOT%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun \
		-project="%CD%\unreal\Blocks\Blocks.uproject" \
		-nop4 -nocompile -build -cook -compressed -pak -allmaps -stage \
		-archive -archivedirectory="%CD%\packages\Blocks\DebugGame" \
		-clientconfig=DebugGame -clean -utf8output -prereqs
!endif

.PHONY: package_blocks_development
package_blocks_development: simlibs_release
	@echo =======================================================================
	@echo Building/cooking/packaging UE stand-alone game for Development (with Release sim libs) variant...
!ifndef UE_ROOT
	@echo.
	@echo ERROR: UE_ROOT environmant variable is not set. It must be set to the target \
	Unreal engine's root folder path, ex. C:\Program Files\Epic Games\UE_4.25
!else
	@echo UE_ROOT env variable set to: %%UE_ROOT%%
	"%UE_ROOT%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun \
		-project="%CD%\unreal\Blocks\Blocks.uproject" \
		-nop4 -nocompile -build -cook -compressed -pak -allmaps -stage \
		-archive -archivedirectory="%CD%\packages\Blocks\Development" \
		-clientconfig=Development -clean -utf8output -prereqs
!endif

.PHONY: package_blocks_shipping
package_blocks_shipping: simlibs_release
	@echo =======================================================================
	@echo Building/cooking/packaging UE stand-alone game for Shipping (with Release sim libs) variant...
!ifndef UE_ROOT
	@echo.
	@echo ERROR: UE_ROOT environmant variable is not set. It must be set to the target \
	Unreal engine's root folder path, ex. C:\Program Files\Epic Games\UE_4.25
!else
	@echo UE_ROOT env variable set to: %%UE_ROOT%%
	"%UE_ROOT%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun \
		-project="%CD%\unreal\Blocks\Blocks.uproject" \
		-nop4 -nocompile -build -cook -compressed -pak -allmaps -stage \
		-archive -archivedirectory="%CD%\packages\Blocks\Shipping" \
		-clientconfig=Shipping -clean -utf8output -prereqs -nodebuginfo
!endif

.PHONY: package_plugin
package_plugin: blocks_debuggame blocks_development blocks_shipping
	@echo =======================================================================
	@echo Packaging UE plugin for use in custom environments...
	-robocopy "%CD%\unreal\Blocks\Plugins" \
		"%CD%\packages\projectairsim_ue_plugin\Plugins" \
		/E /NP $(ONNX_PACKAGE_EXCLUDES) /XD Binaries Intermediate $(ONNX_PACKAGE_DIR_EXCLUDES) $(REDIRECT_OUTPUT)
	@echo Packaging completed to: %CD%\packages\projectairsim_ue_plugin

# ---------------------------------------------------------------------------------------------------------------------
#
# Copyright (C) Microsoft Corporation.
# Copyright (C) 2025 IAMAI CONSULTING CORP
#
# MIT License. All rights reserved.
#
# Module Name:
#
#   CMakeLists.txt
#
# Abstract:
#
#   CMake build file.
#
# ---------------------------------------------------------------------------------------------------------------------

cmake_minimum_required(VERSION 3.15.0)

# Before making projects, set CMake policy to use MSVC_RUNTIME_LIBRARY property
cmake_policy(SET CMP0091 NEW)
# CMake 3.24+ warns unless URL-based FetchContent downloads use extraction-time
# timestamps, which avoids stale rebuild decisions when downloaded contents change.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
# CMake 3.30+ deprecates the current FetchContent_Populate() pattern used below.
# Keep OLD behavior until this file is refactored to FetchContent_MakeAvailable().
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")  # Have to match UE (uses /MD non-debug CRT for all configs)

include(FetchContent)
include(ExternalProject)

if(APPLE)
    message("Building/linking against the macOS system toolchain")
elseif(UNIX)
    if(DEFINED ENV{UE_ROOT} AND NOT "$ENV{UE_ROOT}" STREQUAL "")
        # Build/link against UE's packaged Linux toolchain instead of system-installed toolchain
        # Note: This must be set BEFORE `project()` is called
        message("Building/linking against Unreal packaged toolchain from UE_ROOT=$ENV{UE_ROOT}")
        set(PROJECTAIRSIM_USE_UE_TOOLCHAIN ON)
        set(UE_ROOT_PATH "$ENV{UE_ROOT}" CACHE PATH
            "Unreal Engine root captured when this build tree was configured")
        set(CMAKE_TOOLCHAIN_FILE "${CMAKE_SOURCE_DIR}/unreal-linux-toolchain.cmake")
        set(UNREAL_LINUX_TOOLCHAIN "${CMAKE_SOURCE_DIR}/unreal-linux-toolchain.cmake")
    else()
        message("Building/linking against system-installed toolchain")
        set(CMAKE_C_COMPILER clang-13)
        set(CMAKE_CXX_COMPILER clang++-13)
    endif()
endif()

# Set up project
project("ProjectAirSimLibs")

set(PROJECTAIRSIM_ENABLE_LVMON ON)
if(APPLE)
    set(PROJECTAIRSIM_ENABLE_LVMON OFF)
endif()

if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
    set(UE_LEGACY_LIBCXX_ROOT "${UE_ROOT_PATH}/Engine/Source/ThirdParty/Unix/LibCxx")
    set(UE_LIBCXX_INCLUDE_DIR "${UE_LEGACY_LIBCXX_ROOT}/include")
    set(UE_LIBCXX_CXX_INCLUDE_DIR "${UE_LEGACY_LIBCXX_ROOT}/include/c++/v1")
    set(UE_LIBCXX_LIB_DIR "${UE_LEGACY_LIBCXX_ROOT}/lib/Unix/x86_64-unknown-linux-gnu")

    if(NOT EXISTS "${UE_LIBCXX_LIB_DIR}/libc++.a")
        set(UE_LIBCXX_INCLUDE_DIR "${CMAKE_SYSROOT}/include")
        set(UE_LIBCXX_CXX_INCLUDE_DIR "${CMAKE_SYSROOT}/include/c++/v1")
        set(UE_LIBCXX_LIB_DIR "${CMAKE_SYSROOT}/lib64")
    endif()

    if(NOT EXISTS "${UE_LIBCXX_CXX_INCLUDE_DIR}" OR
       NOT EXISTS "${UE_LIBCXX_LIB_DIR}/libc++.a" OR
       NOT EXISTS "${UE_LIBCXX_LIB_DIR}/libc++abi.a")
        message(FATAL_ERROR "Could not find Unreal libc++ headers/libraries. "
                            "Checked legacy LibCxx and SDK sysroot paths for UE_ROOT=${UE_ROOT_PATH}")
    endif()

    message("Using Unreal libc++ includes from ${UE_LIBCXX_CXX_INCLUDE_DIR}")
    message("Using Unreal libc++ libraries from ${UE_LIBCXX_LIB_DIR}")
    link_directories("${UE_LIBCXX_LIB_DIR}")
endif()

# Capture build commit hash once during configure. Fallback to "unknown"
# when git is unavailable (or source is not a git checkout).
set(PROJECTAIRSIM_BUILD_COMMIT_HASH "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE PROJECTAIRSIM_BUILD_COMMIT_HASH
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE PROJECTAIRSIM_GIT_RESULT
    )

    if(NOT PROJECTAIRSIM_GIT_RESULT EQUAL 0 OR PROJECTAIRSIM_BUILD_COMMIT_HASH STREQUAL "")
        set(PROJECTAIRSIM_BUILD_COMMIT_HASH "unknown")
    endif()
endif()
message("PROJECTAIRSIM_BUILD_COMMIT_HASH set to ${PROJECTAIRSIM_BUILD_COMMIT_HASH}")

file(WRITE ${CMAKE_BINARY_DIR}/commit_hash.txt "${PROJECTAIRSIM_BUILD_COMMIT_HASH}\n")

# Set up paths for packaging the sim libs build outputs as custom post-command steps
set(SIMLIBS_PACKAGE_DIR ${CMAKE_SOURCE_DIR}/packages/projectairsim_simlibs)
set(SIMLIBS_SHARED_LIB_DIR ${SIMLIBS_PACKAGE_DIR}/shared_libs)
set(SIMLIBS_TEST_DIR ${CMAKE_BINARY_DIR}/unit_tests)
set(UE_PLUGIN_SIMLIBS_DIR ${CMAKE_SOURCE_DIR}/unreal/Blocks/Plugins/ProjectAirSim/SimLibs)
option(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME "Build ONNX camera post-processing support" FALSE)
option(PROJECTAIRSIM_BUILD_UNITY "Build and stage Unity host artifacts" OFF)
set(UNITY_WRAPPER_DLL_DIR ${CMAKE_SOURCE_DIR}/unity/BlocksUnity/Assets/Plugins)
set(MATLAB_PHYSICS_DIR ${CMAKE_SOURCE_DIR}/physics/matlab_sfunc)
set(JSBSIM_CORESIM_DIR ${CMAKE_SOURCE_DIR}/core_sim/jsbsim)
set(MATLAB_CONTROL_DIR ${CMAKE_SOURCE_DIR}/vehicle_apis/multirotor_api/matlab_sfunc)
# set(UE_PLUGIN_CESIUM_NATIVE_DIR ${CMAKE_SOURCE_DIR}/unreal/Blocks/Plugins/ProjectAirSim/SimLibs)
# set(UE_CESIUM_PLUGIN_DIR ${CMAKE_SOURCE_DIR}/unreal/Blocks/Plugins/CesiumForUnreal/)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    # Note: /EHsc is for MSVC to enable unwinding stack during C++ exception handling
    add_compile_options(/EHsc)
    # set(CESIUM_CXX_FLAGS /EHsc)

    # Disable manifest generation for executables to avoid build failures due to Windows write
    # permission issues (possibly from file locks by antivirus or other OS file protection)
    add_link_options(/MANIFEST:NO)
elseif(APPLE)
    add_compile_definitions(__CLANG__)
    add_compile_options(-ferror-limit=10
        $<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>)
    add_link_options($<$<LINK_LANGUAGE:CXX>:-stdlib=libc++>)
elseif(UNIX)
    add_compile_definitions(__CLANG__)
    add_compile_options(-ferror-limit=10
        $<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>)
    # Note: Linking -lanl (for getaddrinfo) and -pthread are required because of nng
    add_link_options($<$<LINK_LANGUAGE:CXX>:-stdlib=libc++>)
    # C++ runtime archives must follow their users, independently of ONNX.
    # Link options occur before objects and cannot resolve later RTTI references.
    if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
        string(APPEND CMAKE_CXX_STANDARD_LIBRARIES
            " -Wl,--start-group ${UE_LIBCXX_LIB_DIR}/libc++.a ${UE_LIBCXX_LIB_DIR}/libc++abi.a -Wl,--end-group")
    else()
        string(APPEND CMAKE_CXX_STANDARD_LIBRARIES " -lc++abi")
    endif()
    add_link_options(-lanl -pthread)

    # set(CESIUM_CXX_FLAGS "-std=c++17 -stdlib=libc++")
    # set(CESIUM_LINKER_FLAGS "-stdlib=libc++ -lc++abi")
    # set(CESIUM_LINUX_TOOLCHAIN ${UE_CESIUM_PLUGIN_DIR}/extern/unreal-linux-toolchain.cmake)
endif()

# Set up dependency: jsbsim
message("Setting up [jsbsim] dependency as an external project...")
# CMake external projects don't adopt the parent's CMAKE_MSVC_RUNTIME_LIBRARY setting,
# so to force /MD non-debug CRT to match UE, build Debug config as Relwithdebinfo and
# build Release as Release.

# Fixed JSBSim version - do not change without explicit approval
set(JSBSIM_FIXED_TAG "v1.3.3")

# JSBSim is configured with the single-config Ninja generator, so generator
# expressions are not evaluated in CMAKE_ARGS. Select its build type while the
# parent is being configured instead.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(JSBSIM_BUILD_TYPE RelWithDebInfo)
else()
    set(JSBSIM_BUILD_TYPE Release)
endif()
# Put the version in the clone/build and install folders. ExternalProject does
# not re-clone when GIT_TAG changes (CMake 3.22 records tag='origin' in the
# stamp it compares), so an existing build tree would keep the old JSBSim.
# With versioned folders a tag change starts from fresh folders; the old ones
# are no longer used and can be deleted.
set(JSBSIM_DEPS_DIR ${CMAKE_BINARY_DIR}/_deps/jsbsim-${JSBSIM_FIXED_TAG})
set(JSBSIM_INSTALL_DIR ${CMAKE_BINARY_DIR}/_deps/jsbsim-install-${JSBSIM_FIXED_TAG})
set(JSBSIM_SRC_DIR ${JSBSIM_DEPS_DIR}/src/jsbsim-repo)
set(JSBSIM_LIB_DIR ${JSBSIM_INSTALL_DIR}/lib)
# Stage JSBSim headers in build directory (config-independent location)
set(JSBSIM_STAGE_ROOT ${CMAKE_BINARY_DIR}/thirdparty/jsbsim)
set(JSBSIM_INCLUDE_DIR ${JSBSIM_STAGE_ROOT}/include)
set(JSBSIM_MODEL_COPY_SCRIPT ${CMAKE_BINARY_DIR}/cmake/CopyJsbsimModels.cmake)
set(JSBSIM_PATCH_SCRIPT ${CMAKE_BINARY_DIR}/cmake/PatchJsbsim.cmake)

# Fixed Rascal model version - update deliberately so packaged builds remain
# reproducible even if the upstream default branch changes.
set(RASCAL_MODEL_FIXED_COMMIT "abca788e99ecaa5da855767fb0f70083bab8c5ca")
set(RASCAL_MODEL_PREFIX ${CMAKE_BINARY_DIR}/_deps/rascal-model-${RASCAL_MODEL_FIXED_COMMIT})
set(RASCAL_MODEL_SRC_DIR ${RASCAL_MODEL_PREFIX}/src/rascal-model)

file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/cmake)
file(WRITE ${JSBSIM_PATCH_SCRIPT} [=[
if(NOT DEFINED SOURCE_FILE)
    message(FATAL_ERROR "SOURCE_FILE must be provided")
endif()

file(READ "${SOURCE_FILE}" SOURCE_CONTENT)
string(REPLACE
    "add_subdirectory(utils)"
    "# add_subdirectory(utils) # disabled by ProjectAirSim"
    SOURCE_CONTENT
    "${SOURCE_CONTENT}"
)
file(WRITE "${SOURCE_FILE}" "${SOURCE_CONTENT}")
]=])
file(WRITE ${JSBSIM_MODEL_COPY_SCRIPT} [=[
if(NOT DEFINED UPSTREAM_SRC_DIR OR
   NOT DEFINED RASCAL_SRC_DIR OR
   NOT DEFINED LOCAL_MODELS_DIR OR
   NOT DEFINED DST_MODELS_DIR OR
   NOT DEFINED DST_ROOT_DIR)
    message(FATAL_ERROR "UPSTREAM_SRC_DIR, RASCAL_SRC_DIR, LOCAL_MODELS_DIR, DST_MODELS_DIR, and DST_ROOT_DIR must be provided")
endif()

file(GLOB_RECURSE LOCAL_MODEL_FILES
     RELATIVE "${LOCAL_MODELS_DIR}"
     "${LOCAL_MODELS_DIR}/*")
list(SORT LOCAL_MODEL_FILES)

file(REMOVE_RECURSE "${DST_MODELS_DIR}")
file(MAKE_DIRECTORY "${DST_MODELS_DIR}")

# Seed the package with the models shipped by the pinned JSBSim version.
# Project AirSim's local model tree is copied afterwards as an overlay so the
# repository only needs to carry new or intentionally modified model files.
foreach(UPSTREAM_MODEL_DIR IN ITEMS aircraft engine scripts systems)
    if(EXISTS "${UPSTREAM_SRC_DIR}/${UPSTREAM_MODEL_DIR}")
        file(COPY "${UPSTREAM_SRC_DIR}/${UPSTREAM_MODEL_DIR}"
             DESTINATION "${DST_MODELS_DIR}"
             PATTERN "F450" EXCLUDE
             PATTERN "Test_F450_Launch.xml" EXCLUDE)
    endif()
endforeach()

# Keep the FlightGear model's native layout so its aircraft, engine, and
# systems XML references continue to resolve relative to Rascal110-JSBSim.
set(RASCAL_MODEL_DIR "${DST_MODELS_DIR}/Rascal110-JSBSim")
if(NOT EXISTS "${RASCAL_SRC_DIR}/Rascal110-JSBSim.xml" OR
   NOT EXISTS "${RASCAL_SRC_DIR}/Engines" OR
   NOT EXISTS "${RASCAL_SRC_DIR}/Systems" OR
   NOT EXISTS "${RASCAL_SRC_DIR}/LICENSE")
    message(FATAL_ERROR "Incomplete Rascal model checkout under ${RASCAL_SRC_DIR}")
endif()
file(MAKE_DIRECTORY "${RASCAL_MODEL_DIR}")
file(COPY "${RASCAL_SRC_DIR}/"
     DESTINATION "${RASCAL_MODEL_DIR}"
     PATTERN ".git" EXCLUDE)

foreach(LOCAL_FILE IN LISTS LOCAL_MODEL_FILES)
    if(IS_DIRECTORY "${LOCAL_MODELS_DIR}/${LOCAL_FILE}")
        continue()
    endif()
    get_filename_component(LOCAL_SUBDIR "${LOCAL_FILE}" DIRECTORY)
    if(NOT LOCAL_SUBDIR STREQUAL "")
        file(MAKE_DIRECTORY "${DST_MODELS_DIR}/${LOCAL_SUBDIR}")
    endif()
    configure_file("${LOCAL_MODELS_DIR}/${LOCAL_FILE}" "${DST_MODELS_DIR}/${LOCAL_FILE}" COPYONLY)
endforeach()

set(UPSTREAM_LICENSE_FILE "")
foreach(LICENSE_CANDIDATE IN ITEMS COPYING LICENSE LICENSE.txt COPYING.txt)
    if(EXISTS "${UPSTREAM_SRC_DIR}/${LICENSE_CANDIDATE}")
        set(UPSTREAM_LICENSE_FILE "${UPSTREAM_SRC_DIR}/${LICENSE_CANDIDATE}")
        break()
    endif()
endforeach()

if(UPSTREAM_LICENSE_FILE STREQUAL "")
    message(FATAL_ERROR "Could not find upstream JSBSim license file under ${UPSTREAM_SRC_DIR}")
endif()

file(MAKE_DIRECTORY "${DST_ROOT_DIR}")
configure_file("${UPSTREAM_LICENSE_FILE}" "${DST_ROOT_DIR}/JSBSim_LICENSE.txt" COPYONLY)
]=])

# Platform-specific settings for JSBSim
if(WIN32)
    set(JSBSIM_LIBRARY_TYPE SHARED)
    set(JSBSIM_BUILD_SHARED_LIBS ON)
    set(JSBSIM_C_COMPILER ${CMAKE_C_COMPILER})
    set(JSBSIM_CXX_COMPILER ${CMAKE_CXX_COMPILER})
    set(JSBSIM_CXX_FLAGS "")
    set(JSBSIM_LINKER_FLAGS "")
    set(JSBSIM_BIN_DIR ${JSBSIM_INSTALL_DIR}/bin)
    set(JSBSIM_SHARED_LIB ${JSBSIM_BIN_DIR}/JSBSim.dll)
    set(JSBSIM_IMPORT_LIB ${JSBSIM_LIB_DIR}/JSBSim.lib)
    set(JSBSIM_BYPRODUCTS ${JSBSIM_SHARED_LIB} ${JSBSIM_IMPORT_LIB})
elseif(APPLE)
    set(JSBSIM_LIBRARY_TYPE STATIC)
    set(JSBSIM_BUILD_SHARED_LIBS OFF)
    set(JSBSIM_C_COMPILER ${CMAKE_C_COMPILER})
    set(JSBSIM_CXX_COMPILER ${CMAKE_CXX_COMPILER})
    set(JSBSIM_CXX_FLAGS "-stdlib=libc++")
    set(JSBSIM_LINKER_FLAGS "-stdlib=libc++")
    set(JSBSIM_STANDARD_LIBRARIES "")
    set(JSBSIM_SHARED_LIB ${JSBSIM_LIB_DIR}/libJSBSim.a)
    set(JSBSIM_IMPORT_LIB "")
    set(JSBSIM_BYPRODUCTS ${JSBSIM_SHARED_LIB})
else()
    set(JSBSIM_LIBRARY_TYPE SHARED)
    set(JSBSIM_BUILD_SHARED_LIBS ON)
    set(JSBSIM_C_COMPILER ${CMAKE_C_COMPILER})
    set(JSBSIM_CXX_COMPILER ${CMAKE_CXX_COMPILER})
    if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
        # CMAKE_CXX_FLAGS is also used by CMake's initial compiler link test,
        # before the project-specific linker and standard-library settings apply.
        set(JSBSIM_CXX_FLAGS "${CMAKE_CXX_FLAGS} -stdlib=libc++")
        set(JSBSIM_LINKER_FLAGS "-stdlib=libc++ -pthread")
        # v21 keeps libc++ in the engine tree, outside its SDK sysroot.
        # Preserve the parent toolchain's library search path for JSBSim.
        set(JSBSIM_STANDARD_LIBRARIES "${CMAKE_CXX_STANDARD_LIBRARIES}")
    else()
        set(JSBSIM_CXX_FLAGS "-stdlib=libc++")
        set(JSBSIM_LINKER_FLAGS "-stdlib=libc++ -lc++abi")
        set(JSBSIM_STANDARD_LIBRARIES "")
    endif()
    set(JSBSIM_SHARED_LIB ${JSBSIM_LIB_DIR}/libJSBSim.so)
    set(JSBSIM_IMPORT_LIB "")
    set(JSBSIM_BYPRODUCTS ${JSBSIM_SHARED_LIB})
endif()

set(JSBSIM_CMAKE_ARGS
    -DCMAKE_C_COMPILER=${JSBSIM_C_COMPILER}
    -DCMAKE_CXX_COMPILER=${JSBSIM_CXX_COMPILER}
    -DCMAKE_CXX_FLAGS:STRING=${JSBSIM_CXX_FLAGS}
    -DCMAKE_EXE_LINKER_FLAGS:STRING=${JSBSIM_LINKER_FLAGS}
    -DCMAKE_SHARED_LINKER_FLAGS:STRING=${JSBSIM_LINKER_FLAGS}
    -DCMAKE_CXX_STANDARD_LIBRARIES:STRING=${JSBSIM_STANDARD_LIBRARIES}
    -DCMAKE_POSITION_INDEPENDENT_CODE=True
    -DCMAKE_BUILD_TYPE:STRING=${JSBSIM_BUILD_TYPE}
    -DCMAKE_INSTALL_PREFIX:PATH=${JSBSIM_INSTALL_DIR}
    -DBUILD_SHARED_LIBS=${JSBSIM_BUILD_SHARED_LIBS}
    -DBUILD_PYTHON_MODULE=OFF
    -DBUILD_DOCS=OFF
    # Disable SONAME versioning so libJSBSim.so doesn't require libJSBSim.so.1 symlink at runtime
    -DCMAKE_PLATFORM_NO_VERSIONED_SONAME=TRUE
    # Fix RPATH issue with Ninja generator
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=TRUE
)
if(UNIX AND PROJECTAIRSIM_USE_UE_TOOLCHAIN)
    list(APPEND JSBSIM_CMAKE_ARGS
        -DCMAKE_TOOLCHAIN_FILE=${UNREAL_LINUX_TOOLCHAIN}
        -DUE_ROOT_PATH:PATH=${UE_ROOT_PATH}
        -DCMAKE_SYSROOT=${CMAKE_SYSROOT}
        -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=${CMAKE_FIND_ROOT_PATH_MODE_PROGRAM}
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=${CMAKE_FIND_ROOT_PATH_MODE_LIBRARY}
        -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=${CMAKE_FIND_ROOT_PATH_MODE_INCLUDE}
        -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=${CMAKE_FIND_ROOT_PATH_MODE_PACKAGE}
    )
endif()

if(UNIX)
    set(JSBSIM_PATCH_COMMAND
        ${CMAKE_COMMAND}
        -DSOURCE_FILE=<SOURCE_DIR>/CMakeLists.txt
        -P ${JSBSIM_PATCH_SCRIPT}
    )
else()
    set(JSBSIM_PATCH_COMMAND ${CMAKE_COMMAND} -E echo "No JSBSim patch needed on Windows")
endif()

ExternalProject_Add(jsbsim-repo
    GIT_REPOSITORY  https://github.com/JSBSim-Team/jsbsim
    GIT_TAG         ${JSBSIM_FIXED_TAG}
    GIT_CONFIG      "advice.detachedHead=false" "core.longpaths=true"
    PREFIX          ${JSBSIM_DEPS_DIR}
    PATCH_COMMAND   ${JSBSIM_PATCH_COMMAND}
    BUILD_COMMAND   ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${JSBSIM_BUILD_TYPE}
    # CMake may restart JSBSim's configure after compiler detection and lose
    # CMAKE_INSTALL_PREFIX from the cache. Supply it directly to the install
    # script so a non-admin build never falls back to Program Files.
    INSTALL_COMMAND ${CMAKE_COMMAND}
        -DCMAKE_INSTALL_PREFIX:PATH=${JSBSIM_INSTALL_DIR}
        -DCMAKE_INSTALL_CONFIG_NAME:STRING=${JSBSIM_BUILD_TYPE}
        -P <BINARY_DIR>/cmake_install.cmake
    UPDATE_COMMAND  ""  # disable update step
    CMAKE_ARGS      ${JSBSIM_CMAKE_ARGS}
    # Keep these values across CMake's automatic cache reset after MSVC
    # compiler-path normalization.
    CMAKE_CACHE_ARGS
        -DCMAKE_BUILD_TYPE:STRING=${JSBSIM_BUILD_TYPE}
        -DCMAKE_INSTALL_PREFIX:PATH=${JSBSIM_INSTALL_DIR}
        -DCMAKE_MSVC_RUNTIME_LIBRARY:STRING=MultiThreadedDLL
        -DBUILD_SHARED_LIBS:BOOL=${JSBSIM_BUILD_SHARED_LIBS}
        -DBUILD_PYTHON_MODULE:BOOL=OFF
        -DBUILD_DOCS:BOOL=OFF
    TEST_COMMAND    ""  # disable test step
    BUILD_BYPRODUCTS ${JSBSIM_BYPRODUCTS}
    BUILD_ALWAYS 1
)

message("Setting up [rascal-model] dependency as an external project...")
ExternalProject_Add(rascal-model
    GIT_REPOSITORY    https://github.com/iamaisim/FlightGear-Rascal.git
    GIT_TAG           ${RASCAL_MODEL_FIXED_COMMIT}
    GIT_CONFIG        "advice.detachedHead=false"
    PREFIX            ${RASCAL_MODEL_PREFIX}
    SOURCE_DIR        ${RASCAL_MODEL_SRC_DIR}
    CONFIGURE_COMMAND ""
    BUILD_COMMAND     ""
    INSTALL_COMMAND   ""
    UPDATE_COMMAND    ""
    TEST_COMMAND      ""
)

# Enforce fixed JSBSim version at configure time
if(NOT JSBSIM_FIXED_TAG STREQUAL "v1.3.3")
    message(FATAL_ERROR "JSBSIM_FIXED_TAG has been modified to '${JSBSIM_FIXED_TAG}'. "
                        "JSBSim version must remain at v1.3.3 for compatibility. "
                        "Do not change this tag without explicit approval.")
endif()

set(JSBSIM_POST_INSTALL_COMMANDS
    COMMAND ${CMAKE_COMMAND} -E echo "Staging [jsbsim] headers to ${JSBSIM_STAGE_ROOT}/include"
    # Replace, not merge: headers dropped by a newer JSBSim must not linger.
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${JSBSIM_STAGE_ROOT}/include"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${JSBSIM_STAGE_ROOT}/include"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${JSBSIM_INSTALL_DIR}/include/JSBSim" "${JSBSIM_STAGE_ROOT}/include"
    COMMAND ${CMAKE_COMMAND} -E echo "Copying [jsbsim] library to ${JSBSIM_CORESIM_DIR}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${JSBSIM_CORESIM_DIR}/lib/$<IF:$<CONFIG:Release>,Release,Debug>/"
    COMMAND ${CMAKE_COMMAND} -E copy "${JSBSIM_SHARED_LIB}" "${JSBSIM_CORESIM_DIR}/lib/$<IF:$<CONFIG:Release>,Release,Debug>/"
)
if(WIN32)
    list(APPEND JSBSIM_POST_INSTALL_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy "${JSBSIM_IMPORT_LIB}" "${JSBSIM_CORESIM_DIR}/lib/$<IF:$<CONFIG:Release>,Release,Debug>/")
endif()

ExternalProject_Add_Step(jsbsim-repo post-install
    ${JSBSIM_POST_INSTALL_COMMANDS}
    DEPENDEES install
)

# Always copy the merged JSBSim model tree into UE plugin SimLibs on every build.
add_custom_target(copy_jsbsim_models ALL
    COMMAND ${CMAKE_COMMAND}
        -DUPSTREAM_SRC_DIR="${JSBSIM_SRC_DIR}"
        -DRASCAL_SRC_DIR="${RASCAL_MODEL_SRC_DIR}"
        -DLOCAL_MODELS_DIR="${JSBSIM_CORESIM_DIR}/models"
        -DDST_MODELS_DIR="${UE_PLUGIN_SIMLIBS_DIR}/jsbsim/models"
        -DDST_ROOT_DIR="${UE_PLUGIN_SIMLIBS_DIR}/jsbsim"
        -P "${JSBSIM_MODEL_COPY_SCRIPT}"
    COMMAND ${CMAKE_COMMAND}
        -DUPSTREAM_SRC_DIR="${JSBSIM_SRC_DIR}"
        -DRASCAL_SRC_DIR="${RASCAL_MODEL_SRC_DIR}"
        -DLOCAL_MODELS_DIR="${JSBSIM_CORESIM_DIR}/models"
        -DDST_MODELS_DIR="${UE_PLUGIN_SIMLIBS_DIR}/core_sim/jsbsim/models"
        -DDST_ROOT_DIR="${UE_PLUGIN_SIMLIBS_DIR}/core_sim/jsbsim"
        -P "${JSBSIM_MODEL_COPY_SCRIPT}"
    COMMENT "Copying merged JSBSim models to UE plugin SimLibs"
)
add_dependencies(copy_jsbsim_models jsbsim-repo rascal-model)

# Add jsbsim as imported library
add_library(jsbsim ${JSBSIM_LIBRARY_TYPE} IMPORTED)
if(WIN32)
    set_target_properties(jsbsim PROPERTIES
        IMPORTED_LOCATION ${JSBSIM_SHARED_LIB}
        IMPORTED_IMPLIB ${JSBSIM_IMPORT_LIB}
    )
else()
    set_target_properties(jsbsim PROPERTIES
        IMPORTED_LOCATION ${JSBSIM_SHARED_LIB}
    )
endif()



# Set up dependency: nlohmann JSON
# Directly download single include file json.hpp
FetchContent_Declare(
    nlohmann-json
    URL                  https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
    URL_HASH             SHA256=9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6
    DOWNLOAD_NO_EXTRACT  True
    DOWNLOAD_NO_PROGRESS True
    DOWNLOAD_DIR         ${CMAKE_BINARY_DIR}/_deps/nlohmann-install
)
FetchContent_GetProperties(nlohmann-json)
if(NOT nlohmann-json_POPULATED)
    message("Checking if [nlohmann-json] dependency needs to be fetched...")
    FetchContent_Populate(nlohmann-json)
    set(JSON_INCLUDE_DIR ${CMAKE_BINARY_DIR}/_deps/nlohmann-install)
    message("JSON_INCLUDE_DIR set to ${JSON_INCLUDE_DIR}")

    message("Packaging [JSON (nlohmann)] header to ${UE_PLUGIN_SIMLIBS_DIR}/json/include")
    file(COPY ${JSON_INCLUDE_DIR}/ DESTINATION ${UE_PLUGIN_SIMLIBS_DIR}/json/include)
endif()

# Set up dependency: NNG
message("Setting up [NNG] dependency as an external project...")
# CMake external projects don't adopt the parent's CMAKE_MSVC_RUNTIME_LIBRARY setting,
# so to force /MD non-debug CRT to match UE, build Debug config as Relwithdebinfo and
# build Release as Release.
set(NNG_BUILD_TYPE $<IF:$<CONFIG:Debug>,Relwithdebinfo,Release>)
if(WIN32)
    set(NNG_CMAKE_LINKER_MANIFEST_FLAG "/MANIFEST:NO")
else()
    set(NNG_CMAKE_LINKER_MANIFEST_FLAG "")
endif()
ExternalProject_Add(nng-external
    GIT_REPOSITORY          https://github.com/nanomsg/nng.git
    GIT_TAG                 v1.11
    GIT_CONFIG              "advice.detachedHead=false"
    PREFIX                  ${CMAKE_BINARY_DIR}/_deps/nng
    # Use Update step override to delete unused /etc/ folder of NNG development support files that list a lot of Go reference packages
    UPDATE_COMMAND          ${CMAKE_COMMAND} -E remove_directory "${CMAKE_BINARY_DIR}/_deps/nng/src/nng-external/etc"
    BUILD_COMMAND           ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${NNG_BUILD_TYPE}
    INSTALL_COMMAND         ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${NNG_BUILD_TYPE} --target install
    TEST_COMMAND            ""  # disable test step
    CMAKE_ARGS
        -DCMAKE_TOOLCHAIN_FILE=${UNREAL_LINUX_TOOLCHAIN}
        -DUE_ROOT_PATH:PATH=${UE_ROOT_PATH}
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DCMAKE_EXE_LINKER_FLAGS=${NNG_CMAKE_LINKER_MANIFEST_FLAG}
        -DCMAKE_SHARED_LINKER_FLAGS=
        -DCMAKE_POSITION_INDEPENDENT_CODE=True
        -DCMAKE_INSTALL_PREFIX:PATH=${CMAKE_BINARY_DIR}/_deps/nng-install
        -DCMAKE_INSTALL_MESSAGE=LAZY  # don't print out all files copied
        -DCMAKE_BUILD_TYPE:STRING=${NNG_BUILD_TYPE}  # for single-config generators (Ninja)
        -DNNG_HAVE_GETRANDOM=False  # llvm-ar fails to find symbol `getrandom` (a syscall on Linux); Requires glibc >=2.25
        -DNNG_TESTS=False  # don't build NNG's unit tests
    EXCLUDE_FROM_ALL        True
)
set(NNG_LIB_DIR ${CMAKE_BINARY_DIR}/_deps/nng-install/lib)
set(NNG_INCLUDE_DIR ${CMAKE_BINARY_DIR}/_deps/nng-install/include)
message("NNG_LIB_DIR set to ${NNG_LIB_DIR}")
message("NNG_INCLUDE_DIR set to ${NNG_INCLUDE_DIR}")
ExternalProject_Add_Step(nng-external post-install
    COMMAND ${CMAKE_COMMAND} -E echo "Packaging [nng] installed outputs to ${UE_PLUGIN_SIMLIBS_DIR}/nng/$<IF:$<CONFIG:Release>,Release,Debug>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${NNG_LIB_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/nng/$<IF:$<CONFIG:Release>,Release,Debug>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${NNG_INCLUDE_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/nng/include"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${UE_PLUGIN_SIMLIBS_DIR}/nng/$<IF:$<CONFIG:Release>,Release,Debug>/cmake"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${UE_PLUGIN_SIMLIBS_DIR}/nng/$<IF:$<CONFIG:Release>,Release,Debug>/pkgconfig"

    # Also copy NNG install lib to Matlab physics and control S-functions folder for building in Matlab:
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${NNG_LIB_DIR}" "${MATLAB_PHYSICS_DIR}/_deps/nng-install/lib"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${NNG_INCLUDE_DIR}" "${MATLAB_PHYSICS_DIR}/_deps/nng-install/include"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${NNG_LIB_DIR}" "${MATLAB_CONTROL_DIR}/_deps/nng-install/lib"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${NNG_INCLUDE_DIR}" "${MATLAB_CONTROL_DIR}/_deps/nng-install/include"
    DEPENDEES install
)

# Assimp compiler-specific flags
set(ASSIMP_EXTRA_CXX_FLAGS "")

if (MSVC)
    # Assimp builds as an external project and does not inherit add_compile_options(/EHsc).
    # Pass /EHsc explicitly to avoid C4530 when assimp treats warnings as errors.
    set(ASSIMP_EXTRA_CXX_FLAGS "/EHsc")
elseif (CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set(ASSIMP_EXTRA_CXX_FLAGS "-Wno-error=nontrivial-memcall")
endif()

# Set up dependency: assimp
message("Setting up [assimp] dependency as an external project...")
# CMake external projects don't adopt the parent's CMAKE_MSVC_RUNTIME_LIBRARY setting,
# so to force /MD non-debug CRT to match UE, build Debug config as Relwithdebinfo and
# build Release as Release.
set(ASSIMP_BUILD_TYPE $<IF:$<CONFIG:Debug>,Relwithdebinfo,Release>)
if(WIN32)
    # Drop VC toolset version from library name so ProjectAirSim.Build.cs works regardless of the version of Visual Studio
    set(ASSIMP_LIBRARY_SUFFIX_OVERRIDE "-DLIBRARY_SUFFIX:STRING=-mt")
else()
    set(ASSIMP_LIBRARY_SUFFIX_OVERRIDE "")
endif()
if(APPLE)
    set(ASSIMP_LINKER_FLAGS "-stdlib=libc++")
    # Assimp 5.2.5 bundles an old zlib that does not compile cleanly with the
    # AppleClang version on current GitHub-hosted macOS runners. Use the modern
    # Homebrew zlib selected through ZLIB_HOME instead. Assimp 5.2.5 ships a
    # custom FindZLIB module that specifically uses that variable.
    set(ASSIMP_BUILD_ZLIB OFF)
    set(ASSIMP_ZLIB_ARGS -DZLIB_HOME:PATH=${ZLIB_HOME})
elseif(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
    # The toolchain supplies libc++ for C++ links. Adding libc++abi to common
    # linker flags also affects CMake's C compiler probe and breaks v21.
    set(ASSIMP_LINKER_FLAGS "")
    set(ASSIMP_BUILD_ZLIB ON)
    set(ASSIMP_ZLIB_ARGS "")
else()
    set(ASSIMP_LINKER_FLAGS "-stdlib=libc++ -lc++abi")
    set(ASSIMP_BUILD_ZLIB ON)
    set(ASSIMP_ZLIB_ARGS "")
endif()
ExternalProject_Add(assimp-external
    GIT_REPOSITORY          https://github.com/assimp/assimp.git
    GIT_TAG                 v5.2.5
    GIT_CONFIG              "advice.detachedHead=false"
    PREFIX                  ${CMAKE_BINARY_DIR}/_deps/assimp
    UPDATE_COMMAND          ""  # disable update step
    BUILD_COMMAND           ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${ASSIMP_BUILD_TYPE}
    INSTALL_COMMAND         ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${ASSIMP_BUILD_TYPE} --target install
    TEST_COMMAND            ""  # disable test step
    CMAKE_ARGS
        -DCMAKE_TOOLCHAIN_FILE=${UNREAL_LINUX_TOOLCHAIN}
        -DUE_ROOT_PATH:PATH=${UE_ROOT_PATH}
        -DCMAKE_SYSROOT=${CMAKE_SYSROOT}
        -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=${CMAKE_FIND_ROOT_PATH_MODE_PROGRAM}
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=${CMAKE_FIND_ROOT_PATH_MODE_LIBRARY}
        -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=${CMAKE_FIND_ROOT_PATH_MODE_INCLUDE}
        -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=${CMAKE_FIND_ROOT_PATH_MODE_PACKAGE}
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}\ ${ASSIMP_EXTRA_CXX_FLAGS}
        "-DCMAKE_EXE_LINKER_FLAGS=${ASSIMP_LINKER_FLAGS}"
        "-DCMAKE_SHARED_LINKER_FLAGS=${ASSIMP_LINKER_FLAGS}"
        -DASSIMP_WARNINGS_AS_ERRORS=OFF
        -DCMAKE_POSITION_INDEPENDENT_CODE=True
        -DBUILD_SHARED_LIBS=OFF
        -DASSIMP_BUILD_ZLIB=${ASSIMP_BUILD_ZLIB}
        ${ASSIMP_ZLIB_ARGS}
        -DASSIMP_BUILD_TESTS=OFF
        -DASSIMP_BUILD_ASSIMP_TOOLS=OFF
        ${ASSIMP_LIBRARY_SUFFIX_OVERRIDE}
        -DCMAKE_INSTALL_PREFIX:PATH=${CMAKE_BINARY_DIR}/_deps/assimp-install
        -DCMAKE_INSTALL_MESSAGE=LAZY  # don't print out all files copied
        -DCMAKE_BUILD_TYPE:STRING=${ASSIMP_BUILD_TYPE}  # for single-config generators (Ninja)
)
set(ASSIMP_LIB_DIR ${CMAKE_BINARY_DIR}/_deps/assimp-install/lib)
set(ASSIMP_INCLUDE_DIR ${CMAKE_BINARY_DIR}/_deps/assimp-install/include)
message("ASSIMP_LIB_DIR set to ${ASSIMP_LIB_DIR}")
message("ASSIMP_INCLUDE_DIR set to ${ASSIMP_INCLUDE_DIR}")
ExternalProject_Add_Step(assimp-external post-install
    COMMAND ${CMAKE_COMMAND} -E echo "Packaging [assimp] installed outputs to ${UE_PLUGIN_SIMLIBS_DIR}/assimp/$<IF:$<CONFIG:Release>,Release,Debug>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${ASSIMP_LIB_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/assimp/$<IF:$<CONFIG:Release>,Release,Debug>"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${ASSIMP_INCLUDE_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/assimp/include"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${UE_PLUGIN_SIMLIBS_DIR}/assimp/$<IF:$<CONFIG:Release>,Release,Debug>/cmake"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${UE_PLUGIN_SIMLIBS_DIR}/assimp/$<IF:$<CONFIG:Release>,Release,Debug>/pkgconfig"
    DEPENDEES install
)

# Set up dependency: msgpack
# "When you use msgpack on C++, you can just add msgpack-c/include to your include path"
FetchContent_Declare(
    msgpack
    GIT_REPOSITORY https://github.com/msgpack/msgpack-c.git
    GIT_TAG        cpp-6.1.0
)
FetchContent_GetProperties(msgpack)
add_definitions(-DMSGPACK_NO_BOOST)
if(NOT msgpack_POPULATED)
    message("Checking if [msgpack] dependency needs to be fetched...")
    FetchContent_Populate(msgpack)
    # Note: msgpack is only used internally by sim libs, so no need to package it with other sim libs

    # Copy msgpack headers to Matlab physics and control S-function folders for building in Matlab:
    message("Packaging [msgpack] headers to ${MATLAB_PHYSICS_DIR}/msgpack")
    file(COPY ${msgpack_SOURCE_DIR}/include/ DESTINATION ${MATLAB_PHYSICS_DIR}/_deps/msgpack/include)

    message("Packaging [msgpack] headers to ${MATLAB_CONTROL_DIR}/msgpack")
    file(COPY ${msgpack_SOURCE_DIR}/include/ DESTINATION ${MATLAB_CONTROL_DIR}/_deps/msgpack/include)
endif()
set(MSGPACK_INCLUDE_DIR ${msgpack_SOURCE_DIR}/include)
message("MSGPACK_INCLUDE_DIR set to ${MSGPACK_INCLUDE_DIR}")

# Set up dependency: Eigen3
# Using latest stable release as of from 08/18/21
find_package(Eigen3 3.4.0 QUIET NO_MODULE)
if(Eigen3_FOUND)
    get_target_property(EIGEN_INCLUDE_DIR Eigen3::Eigen INTERFACE_INCLUDE_DIRECTORIES)
    message("Using system [Eigen3] dependency")
else()
    if(EXISTS "/usr/include/eigen3/Eigen/Core")
        set(EIGEN_INCLUDE_DIR "/usr/include/eigen3")
    elseif(EXISTS "/usr/local/include/eigen3/Eigen/Core")
        set(EIGEN_INCLUDE_DIR "/usr/local/include/eigen3")
    endif()
    if(EIGEN_INCLUDE_DIR)
        message("Using local [Eigen3] headers")
    else()
        FetchContent_Declare(
            Eigen3
            GIT_REPOSITORY https://github.com/eigen-mirror/eigen.git
            GIT_TAG        3.4.0
        )
        FetchContent_GetProperties(Eigen3)
        string(TOLOWER "Eigen3" lc_eigen)
        if(NOT ${lc_eigen}_POPULATED)
            message("Checking if [Eigen3] dependency needs to be fetched...")
            FetchContent_Populate(Eigen3)
            set(EIGEN_INCLUDE_DIR ${${lc_eigen}_SOURCE_DIR})
        endif()
    endif()
endif()
message("EIGEN_INCLUDE_DIR set to ${EIGEN_INCLUDE_DIR}")

message("Packaging [Eigen3] headers to ${UE_PLUGIN_SIMLIBS_DIR}/eigen")
file(COPY ${EIGEN_INCLUDE_DIR}/
     DESTINATION ${UE_PLUGIN_SIMLIBS_DIR}/eigen/include
     PATTERN ".git" EXCLUDE)

# Set up dependency: Google Test
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        release-1.12.1
)
FetchContent_GetProperties(googletest)
if(NOT googletest_POPULATED)
    message("Checking if [GTest] dependency needs to be fetched...")
    FetchContent_Populate(googletest)
    add_subdirectory(${googletest_SOURCE_DIR} ${googletest_BINARY_DIR} EXCLUDE_FROM_ALL)
endif()

include(CTest) # this automatically also sets enable_testing()

# Set up dependency: tinygltf
# "When you use tinygltf on C++, you can just add to your include path since its header only library"
FetchContent_Declare(
    tinygltf
    GIT_REPOSITORY https://github.com/syoyo/tinygltf.git
    GIT_TAG        v2.6.3
)
FetchContent_GetProperties(tinygltf)
if(NOT tinygltf_POPULATED)
    message("Checking if [tinygltf] dependency needs to be fetched...")
    FetchContent_Populate(tinygltf)
    set(TINYGLTF_INCLUDE_DIR ${tinygltf_SOURCE_DIR})
    file(REMOVE_RECURSE ${TINYGLTF_INCLUDE_DIR}/examples)
    message("TINYGLTF_INCLUDE_DIR set to ${TINYGLTF_INCLUDE_DIR}")
    # Note: tinygltf is only used internally by sim libs, so no need to package it with other sim libs
endif()

if(APPLE)
    # macOS does not provide OpenSSL as part of the SDK. Use the Homebrew
    # package installed by setup_macos_dev_tools.sh.
    set(OPENSSL_USE_STATIC_LIBS TRUE)
    find_package(OpenSSL 3 REQUIRED)
    get_filename_component(OPENSSL_LIB_DIR "${OPENSSL_CRYPTO_LIBRARY}" DIRECTORY)
    message("Using macOS OpenSSL from ${OPENSSL_LIB_DIR}")
elseif(UNIX)
    # Set up dependency: openssl
    message("Setting up [openssl] dependency as an external project...")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(OPENSSL_BUILD_TYPE debug)
    else()
        set(OPENSSL_BUILD_TYPE release)
    endif()

    # Build OpenSSL with the same compiler/sysroot as the rest of the project so that all
    # glibc symbol version requirements are consistent.  Use no-shared so only the static
    # libraries (libcrypto.a / libssl.a) are produced, avoiding runtime dynamic-library
    # glibc ABI mismatches when linking against the UE toolchain (CentOS 7 / glibc 2.17).
    if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
        # UE cross-compiler targets a CentOS 7 sysroot (glibc 2.17).  Tell OpenSSL to use
        # the same clang and sysroot so the compiled objects only reference old glibc symbols.
        if(CMAKE_HOST_WIN32)
            # OpenSSL's Configure file is a Perl script and cannot be launched
            # directly by Windows. Run only this configure phase in WSL; the
            # compiler remains Unreal's Windows-hosted Linux cross compiler.
            # wslpath cannot translate subst drives. The orchestrator supplies
            # the backing path while CMake/Ninja retain the short drive path.
            if(DEFINED ENV{PROJECTAIRSIM_WINDOWS_REAL_BUILD_DIR} AND
               NOT "$ENV{PROJECTAIRSIM_WINDOWS_REAL_BUILD_DIR}" STREQUAL "")
                file(TO_CMAKE_PATH "$ENV{PROJECTAIRSIM_WINDOWS_REAL_BUILD_DIR}" OPENSSL_WSL_BUILD_DIR)
            else()
                set(OPENSSL_WSL_BUILD_DIR "${CMAKE_BINARY_DIR}")
            endif()
            set(OPENSSL_WSL_SOURCE_DIR "${OPENSSL_WSL_BUILD_DIR}/_deps/openssl/src/openssl-external")
            set(OPENSSL_WSL_INSTALL_DIR "${OPENSSL_WSL_BUILD_DIR}/_deps/openssl-install")
            execute_process(
                COMMAND wsl.exe --distribution Ubuntu-22.04 -- wslpath -a "${OPENSSL_WSL_SOURCE_DIR}"
                OUTPUT_VARIABLE OPENSSL_WSL_SOURCE_DIR
                OUTPUT_STRIP_TRAILING_WHITESPACE
                COMMAND_ERROR_IS_FATAL ANY
            )
            execute_process(
                COMMAND wsl.exe --distribution Ubuntu-22.04 -- wslpath -a "${OPENSSL_WSL_INSTALL_DIR}"
                OUTPUT_VARIABLE OPENSSL_WSL_INSTALL_DIR
                OUTPUT_STRIP_TRAILING_WHITESPACE
                COMMAND_ERROR_IS_FATAL ANY
            )
            execute_process(
                COMMAND wsl.exe --distribution Ubuntu-22.04 -- wslpath -a "${CMAKE_C_COMPILER}"
                OUTPUT_VARIABLE OPENSSL_WSL_C_COMPILER
                OUTPUT_STRIP_TRAILING_WHITESPACE
                COMMAND_ERROR_IS_FATAL ANY
            )
            execute_process(
                COMMAND wsl.exe --distribution Ubuntu-22.04 -- wslpath -a "${CMAKE_SYSROOT}"
                OUTPUT_VARIABLE OPENSSL_WSL_SYSROOT
                OUTPUT_STRIP_TRAILING_WHITESPACE
                COMMAND_ERROR_IS_FATAL ANY
            )
            string(REPLACE "Program Files/Epic Games" "PROGRA~1/EPICGA~1"
                OPENSSL_WINDOWS_SYSROOT "${CMAKE_SYSROOT}")
            if(NOT EXISTS "${OPENSSL_WINDOWS_SYSROOT}/usr/include/inttypes.h")
                message(FATAL_ERROR "OpenSSL cross-build requires a Windows-visible Unreal sysroot without spaces: ${OPENSSL_WINDOWS_SYSROOT}")
            endif()
            set(OPENSSL_CONFIGURE_COMMAND
                wsl.exe --distribution Ubuntu-22.04 -- bash -lc
                "cd '${OPENSSL_WSL_SOURCE_DIR}' && ln -sfn '${OPENSSL_WSL_C_COMPILER}' .projectairsim-clang && CC='./.projectairsim-clang' CFLAGS='--target=x86_64-unknown-linux-gnu --sysroot=${OPENSSL_WINDOWS_SYSROOT}' perl ./Configure linux-x86_64 --${OPENSSL_BUILD_TYPE} --prefix='${OPENSSL_WSL_INSTALL_DIR}' no-tests no-shared no-module no-asm"
            )
            set(OPENSSL_BUILD_COMMAND
                wsl.exe --distribution Ubuntu-22.04 -- bash -lc
                "cd '${OPENSSL_WSL_SOURCE_DIR}' && make build_libs"
            )
            set(OPENSSL_INSTALL_COMMAND
                wsl.exe --distribution Ubuntu-22.04 -- bash -lc
                "cd '${OPENSSL_WSL_SOURCE_DIR}' && make install_dev"
            )
        else()
            set(OPENSSL_CONFIGURE_COMMAND
                ${CMAKE_COMMAND} -E env
                    CC=${CMAKE_C_COMPILER}
                    "CFLAGS=--sysroot=${CMAKE_SYSROOT}"
                <SOURCE_DIR>/Configure linux-x86_64
                    --${OPENSSL_BUILD_TYPE}
                    --prefix=${CMAKE_BINARY_DIR}/_deps/openssl-install
                    --libdir=lib64
                    no-tests no-shared no-module
            )
            set(OPENSSL_BUILD_COMMAND make build_libs)
            set(OPENSSL_INSTALL_COMMAND make install_dev)
        endif()
    else()
        # System toolchain: still force static-only build for consistency.
        set(OPENSSL_CONFIGURE_COMMAND
            ${CMAKE_COMMAND} -E env
                CC=${CMAKE_C_COMPILER}
            <SOURCE_DIR>/Configure
                --${OPENSSL_BUILD_TYPE}
                --prefix=${CMAKE_BINARY_DIR}/_deps/openssl-install
                --libdir=lib64
                no-tests no-shared no-module
        )
        set(OPENSSL_BUILD_COMMAND make build_libs)
        set(OPENSSL_INSTALL_COMMAND make install_dev)
    endif()

    # --libdir=lib64 in the Configure commands above keeps this path right on every architecture; OpenSSL's own
    # default is lib64 on x86_64 but lib on aarch64.
    set(OPENSSL_LIB_DIR ${CMAKE_BINARY_DIR}/_deps/openssl-install/lib64)
    set(OPENSSL_CRYPTO_LIBRARY ${OPENSSL_LIB_DIR}/libcrypto.a)
    set(OPENSSL_SSL_LIBRARY ${OPENSSL_LIB_DIR}/libssl.a)
    set(OPENSSL_INCLUDE_DIR ${CMAKE_BINARY_DIR}/_deps/openssl-install/include)

    ExternalProject_Add(openssl-external
        GIT_REPOSITORY          https://github.com/openssl/openssl.git
        GIT_TAG                 openssl-3.1.1
        GIT_CONFIG              "advice.detachedHead=false"
        PREFIX                  ${CMAKE_BINARY_DIR}/_deps/openssl
        UPDATE_COMMAND          ""  # disable update step
        CONFIGURE_COMMAND       ${OPENSSL_CONFIGURE_COMMAND}
        # Build/install only static runtime + dev artifacts; avoid build_sw/install_sw
        # which attempt to link provider DSOs (e.g., providers/legacy.so).
        BUILD_COMMAND           ${OPENSSL_BUILD_COMMAND}
        BUILD_BYPRODUCTS        ${OPENSSL_CRYPTO_LIBRARY} ${OPENSSL_SSL_LIBRARY}
        INSTALL_COMMAND         ${OPENSSL_INSTALL_COMMAND}
        TEST_COMMAND            ""  # disable test step
    )
    message("OPENSSL_LIB_DIR set to ${OPENSSL_LIB_DIR}")
    message("OPENSSL_INCLUDE_DIR set to ${OPENSSL_INCLUDE_DIR}")
    ExternalProject_Add_Step(openssl-external post-install
        COMMAND ${CMAKE_COMMAND} -E echo "Packaging [openssl] installed outputs to $${UE_PLUGIN_SIMLIBS_DIR}/openssl/$<IF:$<CONFIG:Release>,Release,Debug>"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${OPENSSL_LIB_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/openssl/$<IF:$<CONFIG:Release>,Release,Debug>"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${OPENSSL_INCLUDE_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/openssl/include"
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${UE_PLUGIN_SIMLIBS_DIR}/openssl/$<IF:$<CONFIG:Release>,Release,Debug>/cmake"
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${UE_PLUGIN_SIMLIBS_DIR}/openssl/$<IF:$<CONFIG:Release>,Release,Debug>/pkgconfig"
        DEPENDEES install
    )
endif()

# BEGIN OPTIONAL ONNX RUNTIME
if(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)
if(APPLE)
    set(onnx_url https://github.com/microsoft/onnxruntime/releases/download/v1.12.1/onnxruntime-osx-universal2-1.12.1.tgz)
    set(onnx_hash SHA256=3dbea8861d40eb8bf0d0549c7d149cda26447e4cfee7e3f475918b15bbc446d4)
elseif(UNIX)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        # Microsoft publishes the GPU package for x86_64 only. aarch64 gets the CPU package, which has no CUDA or
        # TensorRT provider; camera.cpp falls back to the CPU provider when USE_CUDA is not defined.
        set(onnx_url https://github.com/microsoft/onnxruntime/releases/download/v1.12.1/onnxruntime-linux-aarch64-1.12.1.tgz)
        set(onnx_hash SHA256=638e2ec3122a8deac4808670be51e607c5aaacbb662d54ede77bffa0a239d300)
        set(ONNX_CPU_ONLY ON)
    else()
        set(onnx_url https://github.com/microsoft/onnxruntime/releases/download/v1.12.1/onnxruntime-linux-x64-gpu-1.12.1.tgz)
        set(onnx_hash MD5=27adfa51648d2713608f35c3c6957a4f)
    endif()

    message("Setting up [zlib] dependency as an external project for ONNX Runtime...")
    set(ZLIB_TOOLCHAIN_CMAKE_ARGS "")
    if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
        list(APPEND ZLIB_TOOLCHAIN_CMAKE_ARGS
            -DCMAKE_SYSROOT=${CMAKE_SYSROOT}
            -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=${CMAKE_FIND_ROOT_PATH_MODE_PROGRAM}
            -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=${CMAKE_FIND_ROOT_PATH_MODE_LIBRARY}
            -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=${CMAKE_FIND_ROOT_PATH_MODE_INCLUDE}
            -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=${CMAKE_FIND_ROOT_PATH_MODE_PACKAGE}
        )
    endif()
    set(ZLIB_BUILD_TYPE RelWithDebInfo)
    set(ZLIB_BINARY_DIR ${CMAKE_BINARY_DIR}/_deps/zlib/src/zlib-external-build)
    set(ZLIB_INSTALL_DIR ${CMAKE_BINARY_DIR}/_deps/zlib-install)
    set(ZLIB_LIB_DIR ${ZLIB_BINARY_DIR})
    set(ZLIB_INSTALL_LIB_DIR ${ZLIB_INSTALL_DIR}/lib)
    set(ZLIB_SHARED_LIBRARY ${ZLIB_BINARY_DIR}/libz.so.1)
    ExternalProject_Add(zlib-external
        GIT_REPOSITORY          https://github.com/madler/zlib.git
        GIT_TAG                 v1.3.1
        GIT_CONFIG              "advice.detachedHead=false"
        PREFIX                  ${CMAKE_BINARY_DIR}/_deps/zlib
        UPDATE_COMMAND          ""  # disable update step
        BUILD_COMMAND           ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${ZLIB_BUILD_TYPE}
        BUILD_BYPRODUCTS        ${ZLIB_SHARED_LIBRARY}
        INSTALL_COMMAND         ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${ZLIB_BUILD_TYPE} --target install
        TEST_COMMAND            ""  # disable test step
        CMAKE_ARGS
            ${ZLIB_TOOLCHAIN_CMAKE_ARGS}
            -DCMAKE_TOOLCHAIN_FILE=${UNREAL_LINUX_TOOLCHAIN}
            -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
            -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
            -DCMAKE_POSITION_INDEPENDENT_CODE=True
            -DBUILD_SHARED_LIBS=ON
            -DCMAKE_INSTALL_PREFIX:PATH=${ZLIB_INSTALL_DIR}
            -DCMAKE_INSTALL_MESSAGE=LAZY
            -DCMAKE_BUILD_TYPE:STRING=${ZLIB_BUILD_TYPE}
        EXCLUDE_FROM_ALL        True
    )
    message("ZLIB_LIB_DIR set to ${ZLIB_LIB_DIR}")
    ExternalProject_Add_Step(zlib-external post-install
        COMMAND ${CMAKE_COMMAND} -E echo "Packaging [zlib] installed outputs to ${UE_PLUGIN_SIMLIBS_DIR}/shared_libs"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${ZLIB_INSTALL_LIB_DIR}" "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs"
        DEPENDEES install
    )
    if(PROJECTAIRSIM_BUILD_UNITY)
        ExternalProject_Add_Step(zlib-external post-install-unity
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${ZLIB_INSTALL_LIB_DIR}" "${UNITY_WRAPPER_DLL_DIR}"
            DEPENDEES install
        )
    endif()

else()
    set(onnx_url https://github.com/microsoft/onnxruntime/releases/download/v1.12.1/onnxruntime-win-x64-gpu-1.12.1.zip)
    set(onnx_hash MD5=dd6d6ba7aaaa58dd9ef8528dfcb822d2)
endif()

FetchContent_Declare(
    onnxruntime
    URL                  ${onnx_url}
    URL_HASH             ${onnx_hash} # from PowerShell: CertUtil -hashfile json.hpp MD5
    DOWNLOAD_NO_PROGRESS True
    DOWNLOAD_DIR         ${CMAKE_BINARY_DIR}/_deps/onnxruntime-download
)
FetchContent_GetProperties(onnxruntime)

if(NOT onnxruntime_POPULATED)
    message("Checking if [onnxruntime] dependency needs to be fetched...")
    FetchContent_Populate(onnxruntime)
    set(ONNXRUNTIME_ROOTDIR ${onnxruntime_SOURCE_DIR})
    set(ONNX_INCLUDE_DIR ${onnxruntime_SOURCE_DIR}/include)
    set(ONNX_LIB_DIR  ${onnxruntime_SOURCE_DIR}/lib/)
    message("ONNX_INCLUDE_DIR set to ${ONNX_INCLUDE_DIR}")

    message("Packaging [onnxruntime] to ${UE_PLUGIN_SIMLIBS_DIR}/shared_libs")
    file(COPY "${ONNX_INCLUDE_DIR}" DESTINATION "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs/onnxruntime")
    file(COPY "${ONNX_LIB_DIR}" DESTINATION "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs" FILES_MATCHING PATTERN "*onn*.dll" PATTERN "*onn*.lib" PATTERN "*.so*" PATTERN "*.dylib*")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # ONNX Runtime's Linux archive can contain only the versioned soname.
        file(GLOB ONNX_VERSIONED_LIBS "${ONNX_LIB_DIR}/libonnxruntime.so.*")
        list(SORT ONNX_VERSIONED_LIBS COMPARE NATURAL ORDER DESCENDING)
        if(NOT ONNX_VERSIONED_LIBS)
            message(FATAL_ERROR "ONNX Runtime Linux shared library is missing under ${ONNX_LIB_DIR}")
        endif()
        list(GET ONNX_VERSIONED_LIBS 0 ONNX_VERSIONED_LIB)
        if(NOT EXISTS "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs/libonnxruntime.so")
            file(COPY_FILE "${ONNX_VERSIONED_LIB}" "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs/libonnxruntime.so" ONLY_IF_DIFFERENT)
        endif()

        # UE 5.7 also ships a CPU-only libonnxruntime.so for NNERuntimeORT.
        # LinuxToolChain converts full library paths beginning with "lib" to
        # the generic -l<name> form, which can select Unreal's copy first.
        # A non-lib-prefixed alias makes UBT emit an exact -l:<file> argument
        # while preserving ONNX Runtime's versioned SONAME for runtime loading.
        file(COPY_FILE
            "${ONNX_VERSIONED_LIB}"
            "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs/ProjectAirSimOnnxRuntime.so"
            ONLY_IF_DIFFERENT
        )
    endif()

    if(NOT APPLE AND NOT ONNX_CPU_ONLY)
        add_definitions(-DUSE_CUDA)
        add_definitions(-DUSE_TENSORRT)
    endif()
endif()

if(PROJECTAIRSIM_BUILD_UNITY)
    message("Packaging [onnxruntime] to ${UNITY_WRAPPER_DLL_DIR}")
    file(COPY "${ONNX_LIB_DIR}/" DESTINATION "${UNITY_WRAPPER_DLL_DIR}/" FILES_MATCHING PATTERN "*onn*.dll" PATTERN "*onn*.lib" PATTERN "*.so*" PATTERN "*.dylib*")
endif()

if(APPLE)
    file(GLOB _ONNXRUNTIME_DYLIBS "${ONNX_LIB_DIR}/libonnxruntime*.dylib")
    set(ONNXRUNTIME_LIBRARY "")
    set(ONNXRUNTIME_ALIAS_LIBRARY "")
    foreach(_ONNXRUNTIME_DYLIB IN LISTS _ONNXRUNTIME_DYLIBS)
        get_filename_component(_ONNXRUNTIME_DYLIB_NAME "${_ONNXRUNTIME_DYLIB}" NAME)
        if(_ONNXRUNTIME_DYLIB_NAME STREQUAL "libonnxruntime.dylib")
            set(ONNXRUNTIME_ALIAS_LIBRARY "${_ONNXRUNTIME_DYLIB}")
        elseif(NOT ONNXRUNTIME_LIBRARY)
            set(ONNXRUNTIME_LIBRARY "${_ONNXRUNTIME_DYLIB}")
        endif()
    endforeach()
    if(NOT ONNXRUNTIME_LIBRARY)
        set(ONNXRUNTIME_LIBRARY "${ONNX_LIB_DIR}/libonnxruntime.dylib")
    endif()
    if(NOT ONNXRUNTIME_ALIAS_LIBRARY)
        set(ONNXRUNTIME_ALIAS_LIBRARY "${ONNXRUNTIME_LIBRARY}")
    endif()
    add_library(onnxruntime SHARED IMPORTED GLOBAL)
    set_target_properties(onnxruntime PROPERTIES
        IMPORTED_LOCATION "${ONNXRUNTIME_LIBRARY}"
    )
elseif(UNIX)
    # Windows-hosted extraction of the Linux archive may not preserve the
    # unversioned .so symlink. Prefer it when present, otherwise use the
    # versioned SONAME shipped in the archive.
    set(ONNXRUNTIME_LIBRARY "${ONNX_LIB_DIR}/libonnxruntime.so")
    if(NOT EXISTS "${ONNXRUNTIME_LIBRARY}")
        file(GLOB _ONNXRUNTIME_SO_FILES "${ONNX_LIB_DIR}/libonnxruntime.so.*")
        list(SORT _ONNXRUNTIME_SO_FILES)
        list(GET _ONNXRUNTIME_SO_FILES 0 ONNXRUNTIME_LIBRARY)
    endif()
    if(NOT EXISTS "${ONNXRUNTIME_LIBRARY}")
        message(FATAL_ERROR "ONNX Runtime shared library not found under ${ONNX_LIB_DIR}")
    endif()

    # Fail at configure time, not at link time, when the package does not match the target CPU (for example a
    # _deps directory copied from another architecture). ELF e_machine is the 16-bit value at byte offset 18.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        set(ONNX_EXPECTED_ELF_MACHINE "b700")
    elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
        set(ONNX_EXPECTED_ELF_MACHINE "3e00")
    else()
        set(ONNX_EXPECTED_ELF_MACHINE "")
    endif()
    if(NOT ONNX_EXPECTED_ELF_MACHINE STREQUAL "")
        if(NOT EXISTS "${ONNXRUNTIME_LIBRARY}")
            message(FATAL_ERROR "ONNX Runtime library not found: ${ONNXRUNTIME_LIBRARY}")
        endif()
        file(READ "${ONNXRUNTIME_LIBRARY}" ONNX_ELF_HEADER HEX LIMIT 20)
        string(SUBSTRING "${ONNX_ELF_HEADER}" 36 4 ONNX_ELF_MACHINE)
        if(NOT ONNX_ELF_MACHINE STREQUAL ONNX_EXPECTED_ELF_MACHINE)
            message(FATAL_ERROR
                "ONNX Runtime library ${ONNXRUNTIME_LIBRARY} has ELF machine 0x${ONNX_ELF_MACHINE}, but this build "
                "targets ${CMAKE_SYSTEM_PROCESSOR} (expected 0x${ONNX_EXPECTED_ELF_MACHINE}). Remove "
                "${CMAKE_BINARY_DIR}/_deps/onnxruntime-* and configure again."
            )
        endif()
    endif()
    if(PROJECTAIRSIM_USE_UE_TOOLCHAIN)
        function(projectairsim_resolve_ue_runtime_library OUTPUT_VARIABLE LIBRARY_NAME)
            set(SEARCH_DIRECTORIES ${ARGN})
            foreach(SEARCH_DIRECTORY IN LISTS SEARCH_DIRECTORIES)
                set(LIBRARY_PATH "${SEARCH_DIRECTORY}/${LIBRARY_NAME}")
                if(EXISTS "${LIBRARY_PATH}")
                    message(STATUS "Using Unreal C++ runtime library: ${LIBRARY_PATH}")
                    set(${OUTPUT_VARIABLE} "${LIBRARY_PATH}" PARENT_SCOPE)
                    return()
                endif()
            endforeach()

            list(JOIN SEARCH_DIRECTORIES "\n  " SEARCHED_DIRECTORIES)
            message(FATAL_ERROR
                "ONNX Runtime C++ runtime dependency '${LIBRARY_NAME}' not found.\n"
                "Searched Unreal-owned directories:\n  ${SEARCHED_DIRECTORIES}"
            )
        endfunction()

        set(UE_SYSROOT_RUNTIME_DIR "${CMAKE_SYSROOT}/lib64")
        set(UE_LEGACY_LIBCXX_DIR
            "${UE_ROOT_PATH}/Engine/Source/ThirdParty/Unix/LibCxx/lib/Unix/x86_64-unknown-linux-gnu"
        )
        projectairsim_resolve_ue_runtime_library(
            UE_LIBCXX_LIBRARY
            "libc++.a"
            "${UE_SYSROOT_RUNTIME_DIR}"
            "${UE_LEGACY_LIBCXX_DIR}"
        )
        projectairsim_resolve_ue_runtime_library(
            UE_LIBCXXABI_LIBRARY
            "libc++abi.a"
            "${UE_SYSROOT_RUNTIME_DIR}"
            "${UE_LEGACY_LIBCXX_DIR}"
        )
        projectairsim_resolve_ue_runtime_library(
            UE_LIBSTDCXX_LIBRARY
            "libstdc++.so.6"
            "${UE_SYSROOT_RUNTIME_DIR}"
            "${CMAKE_SYSROOT}/lib"
        )

        set(ONNXRUNTIME_CXX_RUNTIME_LIBRARIES
            "-Wl,--start-group"
            "${UE_LIBCXX_LIBRARY}"
            "${UE_LIBCXXABI_LIBRARY}"
            "${UE_LIBSTDCXX_LIBRARY}"
            "-Wl,--end-group"
        )
    else()
        set(ONNXRUNTIME_CXX_RUNTIME_LIBRARIES stdc++)
    endif()

    add_library(onnxruntime SHARED IMPORTED GLOBAL)
    set_target_properties(onnxruntime PROPERTIES
        IMPORTED_LOCATION "${ONNXRUNTIME_LIBRARY}"
        INTERFACE_LINK_LIBRARIES "${ZLIB_SHARED_LIBRARY};${ONNXRUNTIME_CXX_RUNTIME_LIBRARIES};dl;rt;pthread"
        INTERFACE_LINK_OPTIONS "-Wl,-rpath-link,${ZLIB_LIB_DIR}"
    )
endif()

endif()
# END OPTIONAL ONNX RUNTIME

# if(WIN32)
#     # Set up dependency: cesium-native
#     message("Setting up [cesium-native] dependency as an external project...")
#     set (CESIUM_BUILD_TYPE $<IF:$<CONFIG:Debug>,RelWithDebInfo,Release>)
#     ExternalProject_Add(cesium-native
#         GIT_REPOSITORY          https://github.com/CesiumGS/cesium-native.git
#         GIT_TAG                 v0.3.0
#         GIT_CONFIG              "advice.detachedHead=false"
#         GIT_SUBMODULES_RECURSE  True
#         PREFIX                  ${CMAKE_BINARY_DIR}/_deps/cesium-native
#         UPDATE_COMMAND          ""  # disable update step
#         BUILD_COMMAND           ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${CESIUM_BUILD_TYPE}
#         INSTALL_COMMAND         ${CMAKE_COMMAND} --build <BINARY_DIR> --config ${CESIUM_BUILD_TYPE} --target install
#         TEST_COMMAND            ""  # disable test step
#         TEST_EXCLUDE_FROM_MAIN  True
#         CMAKE_ARGS
#             -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
#             -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
#             -DCMAKE_POSITION_INDEPENDENT_CODE=True
#             -DCMAKE_INSTALL_PREFIX:PATH=${CMAKE_BINARY_DIR}/_deps/cesium-native-install
#             -DCMAKE_INSTALL_MESSAGE=LAZY  # don't print out all files copied
#             -DCMAKE_BUILD_TYPE:STRING=${CESIUM_BUILD_TYPE}  # for single-config generators (Ninja)
#             -DCMAKE_CXX_FLAGS=${CESIUM_CXX_FLAGS}
#             -DCMAKE_EXE_LINKER_FLAGS=${CESIUM_LINKER_FLAGS}
#     )
#     set(CESIUM_LIB_DIR ${CMAKE_BINARY_DIR}/_deps/cesium-native-install/lib)
#     set(CESIUM_INCLUDE_DIR ${CMAKE_BINARY_DIR}/_deps/cesium-native-install/include)
#     set(CESIUM_PLUGIN_THIRDPARTY_DIR ${CMAKE_SOURCE_DIR}/unreal/Blocks/Plugins/CesiumForUnreal/Source/ThirdParty)
#     message("CESIUM_LIB_DIR set to ${CESIUM_LIB_DIR}")
#     message("CESIUM_INCLUDE_DIR set to ${CESIUM_INCLUDE_DIR}")

#     ExternalProject_Add_Step(cesium-native post-install
#         COMMAND ${CMAKE_COMMAND} -E echo "Packaging [cesium-native] installed outputs to ${SIMLIBS_PACKAGE_DIR}/cesium-native/$<IF:$<CONFIG:Release>,Release,Debug>"
#         COMMAND ${CMAKE_COMMAND} -E copy_directory "${CESIUM_LIB_DIR}" "${SIMLIBS_PACKAGE_DIR}/cesium-native/$<IF:$<CONFIG:Release>,Release,Debug>"
#         COMMAND ${CMAKE_COMMAND} -E copy_directory "${CESIUM_INCLUDE_DIR}" "${SIMLIBS_PACKAGE_DIR}/cesium-native/include"
#         COMMAND ${CMAKE_COMMAND} -E remove_directory "${SIMLIBS_PACKAGE_DIR}/cesium-native/$<IF:$<CONFIG:Release>,Release,Debug>/cmake"
#         COMMAND ${CMAKE_COMMAND} -E remove_directory "${SIMLIBS_PACKAGE_DIR}/cesium-native/$<IF:$<CONFIG:Release>,Release,Debug>/pkgconfig"
#         COMMAND ${CMAKE_COMMAND} -E echo "Packaging [cesium-native] installed outputs to ${CESIUM_PLUGIN_THIRDPARTY_DIR}"
#         COMMAND ${CMAKE_COMMAND} -E copy_directory "${SIMLIBS_PACKAGE_DIR}/cesium-native/$<IF:$<CONFIG:Release>,Release,Debug>" "${CESIUM_PLUGIN_THIRDPARTY_DIR}/lib/$<IF:$<CONFIG:Release>,Release,Debug>"
#         COMMAND ${CMAKE_COMMAND} -E copy_directory "${SIMLIBS_PACKAGE_DIR}/cesium-native/include" "${CESIUM_PLUGIN_THIRDPARTY_DIR}/include"
#         COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/_deps/cesium-native/src/cesium-native/extern/stb/stb_image_resize.h" "${CESIUM_PLUGIN_THIRDPARTY_DIR}/include"
#         DEPENDEES install
#     )
# endif()

# Add sub-projects
add_subdirectory(core_sim)
add_subdirectory(simserver)
add_subdirectory(samples)
add_subdirectory(physics)
add_subdirectory(mavlinkcom)
add_subdirectory(rendering)
if(NOT APPLE)
    # LVMon's TCP transport currently only implements Windows and Linux.
    add_subdirectory(tools)
endif()
if(PROJECTAIRSIM_BUILD_UNITY)
    add_subdirectory(unity)
endif()
add_subdirectory(vehicle_apis)

if(BUILD_TESTING)
    # Stage shared test runtime dependencies exactly once. Multiple PRE_LINK and
    # POST_BUILD copies to SIMLIBS_TEST_DIR can run concurrently under Ninja and
    # intermittently fail on Windows when they touch the same destination files.
    add_custom_target(simlibs_test_runtime_dependencies
        COMMAND ${CMAKE_COMMAND} -E make_directory "${SIMLIBS_TEST_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${JSBSIM_CORESIM_DIR}/lib/$<IF:$<CONFIG:Release>,Release,Debug>"
            "${SIMLIBS_TEST_DIR}"
        COMMENT "Staging SimLibs test runtime dependencies"
    )
    add_dependencies(simlibs_test_runtime_dependencies jsbsim-repo)
    if(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME)
        add_custom_command(TARGET simlibs_test_runtime_dependencies POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${UE_PLUGIN_SIMLIBS_DIR}/shared_libs" "${SIMLIBS_TEST_DIR}")
    endif()
    if(PROJECTAIRSIM_ENABLE_ONNX_RUNTIME AND UNIX AND NOT APPLE)
        add_dependencies(simlibs_test_runtime_dependencies zlib-external)
    endif()

    set(SIMLIBS_UNIT_TEST_TARGETS
        core_sim_gtests
        physics_gtests
        matlab_physics_wrapper_gtests
        rendering_scene_gtests
        multirotor_api_gtests
        matlab_control_wrapper_gtests
        rover_api_gtests
    )

    if(WIN32)
        list(APPEND SIMLIBS_UNIT_TEST_TARGETS MavLinkTest)
    endif()

    add_custom_target(simlibs_unit_tests)
    foreach(TEST_TARGET ${SIMLIBS_UNIT_TEST_TARGETS})
        if(TARGET ${TEST_TARGET})
            add_dependencies(${TEST_TARGET} simlibs_test_runtime_dependencies)
            add_dependencies(simlibs_unit_tests ${TEST_TARGET})
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------------------------------------------------
#
# Copyright (C) Microsoft Corporation.  
# Copyright (C) 2025 IAMAI CONSULTING CORP
#
# MIT License. All rights reserved.
#
# Module Name:
#
#   unreal-linux-toolchain.cmake
#
# Abstract:
#
#   Basic CMake Linux toolchain file following https://cmake.org/cmake/help/latest/manual/cmake-toolchains.7.html#cross-compiling-for-linux
#
# ---------------------------------------------------------------------------------------------------------------------

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER_TARGET "x86_64-unknown-linux-gnu")
set(CMAKE_CXX_COMPILER_TARGET "x86_64-unknown-linux-gnu")

# ExternalProject configure steps can run long after the parent configuration,
# when the caller's UE_ROOT may point at a different checkout. Prefer the root
# captured in this build tree and use the environment only for first configure.
if(NOT DEFINED UE_ROOT_PATH OR UE_ROOT_PATH STREQUAL "")
    set(UE_ROOT_PATH "$ENV{UE_ROOT}" CACHE PATH "Unreal Engine root")
endif()

if(DEFINED ENV{LINUX_MULTIARCH_ROOT} AND NOT "$ENV{LINUX_MULTIARCH_ROOT}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{LINUX_MULTIARCH_ROOT}" UE_SDK_SELECTED)
else()
    set(UE_SDK_BASE
        "${UE_ROOT_PATH}/Engine/Extras/ThirdPartyNotUE/SDKs/HostLinux/Linux_x64"
    )
    if(NOT EXISTS "${UE_SDK_BASE}")
        message(FATAL_ERROR "Unreal Linux SDK path not found: ${UE_SDK_BASE}")
    endif()
    # Native use without an explicit SDK retains the engine's default version.
    file(GLOB UE_SDK_DIRS LIST_DIRECTORIES true "${UE_SDK_BASE}/*")
    if(UE_SDK_DIRS STREQUAL "")
        message(FATAL_ERROR "No Unreal Linux SDKs found in ${UE_SDK_BASE}")
    endif()
    list(SORT UE_SDK_DIRS)
    list(GET UE_SDK_DIRS -1 UE_SDK_SELECTED)
endif()

if(NOT EXISTS "${UE_SDK_SELECTED}/x86_64-unknown-linux-gnu/bin/clang++.exe" AND
   NOT EXISTS "${UE_SDK_SELECTED}/x86_64-unknown-linux-gnu/bin/clang++")
    message(FATAL_ERROR "Unreal Linux cross-compiler is missing under ${UE_SDK_SELECTED}")
endif()

get_filename_component(UE_SDK_NAME "${UE_SDK_SELECTED}" NAME)

message(STATUS "Using Unreal Linux SDK: ${UE_SDK_NAME}")

# Final toolchain path
set(CMAKE_SYSROOT
    "${UE_SDK_SELECTED}/x86_64-unknown-linux-gnu"
)

if(EXISTS "${CMAKE_SYSROOT}/bin/clang.exe")
    # Unreal's Windows-hosted cross-toolchain installs Windows executables.
    set(CMAKE_C_COMPILER   "${CMAKE_SYSROOT}/bin/clang.exe")
    set(CMAKE_CXX_COMPILER "${CMAKE_SYSROOT}/bin/clang++.exe")
else()
    # Native Linux hosts use the Unix executable names.
    set(CMAKE_C_COMPILER   "${CMAKE_SYSROOT}/bin/clang")
    set(CMAKE_CXX_COMPILER "${CMAKE_SYSROOT}/bin/clang++")
endif()

set(UE_LEGACY_LIBCXX_ROOT "${UE_ROOT_PATH}/Engine/Source/ThirdParty/Unix/LibCxx")
if(EXISTS "${UE_LEGACY_LIBCXX_ROOT}/include/c++/v1")
    set(UE_LIBCXX_LIB_DIR "${UE_LEGACY_LIBCXX_ROOT}/lib/Unix/x86_64-unknown-linux-gnu")
    include_directories(SYSTEM
        "${UE_LEGACY_LIBCXX_ROOT}/include"
        "${UE_LEGACY_LIBCXX_ROOT}/include/c++/v1"
    )
    set(CMAKE_CXX_FLAGS "-stdlib=libc++")
elseif(EXISTS "${CMAKE_SYSROOT}/include/c++/v1")
    set(UE_LIBCXX_LIB_DIR "${CMAKE_SYSROOT}/lib64")
    include_directories(SYSTEM
        "${CMAKE_SYSROOT}/include"
        "${CMAKE_SYSROOT}/include/c++/v1"
    )
    set(CMAKE_CXX_FLAGS "-stdlib=libc++")
else()
    message(FATAL_ERROR "Unreal libc++ headers not found under legacy LibCxx or ${CMAKE_SYSROOT}")
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# The Unreal Linux SDK uses glibc's integrated pthread support. Seed the
# standard CMake thread probe so external projects such as NNG do not try to
# link a Windows-style test executable while configuring on a Windows host.
set(CMAKE_C_FLAGS_INIT "--target=x86_64-unknown-linux-gnu -pthread")
set(CMAKE_CXX_FLAGS_INIT "--target=x86_64-unknown-linux-gnu -pthread")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-pthread")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-pthread")
# The Windows-hosted Unreal SDK provides libc++ and libc++abi as separate
# static archives. clang++ adds libc++ automatically after explicit libraries,
# so list both here in archive order for C++ executable links.
file(TO_CMAKE_PATH "${UE_LIBCXX_LIB_DIR}" UE_LIBCXX_LIB_DIR)
# Toolchain-level link_directories() is not inherited by project targets.
# v21 keeps libc++ in the engine tree rather than the cross SDK sysroot.
set(CMAKE_CXX_STANDARD_LIBRARIES_INIT "-L\"${UE_LIBCXX_LIB_DIR}\" -lc++ -lc++abi")
set(CMAKE_THREAD_LIBS_INIT "-pthread" CACHE STRING "" FORCE)
set(CMAKE_HAVE_LIBC_PTHREAD 1 CACHE INTERNAL "" FORCE)

# Developer Initial Setup for Linux

On Linux, Project AirSim can be developed with VS Code which provides a light-weight, cross-platform common experience between Linux and Windows.

1. Clone the Project AirSim repo

    ```
    git clone https://github.com/iamaisim/ProjectAirSim.git
    ```

2. From the `projectairsim/` folder, install the prerequisites:

    ```
    ./setup_linux_dev_tools.sh
    ```

    This will install:

    - **make** – used by build scripts to drive CMake commands  
    - **cmake** – used to configure and build sim lib components  
    - **ninja** – used as the preferred CMake generator/build tool  
    - **Vulkan loader library** – required for Unreal Engine rendering on Linux (OpenGL has been deprecated)  
    - **Vulkan utilities** – tools like `vulkaninfo` to verify graphics support  

    **Note:**  
    Unreal Engine 5.2, 5.7, and 5.8 provide their own complete, version-specific Linux toolchains, including **Clang**, **libc++**, **lld**, and related LLVM tools.
    Project AirSim builds **must use the Unreal-provided toolchain**, and therefore **do not require installing Clang or libc++ from the system package manager**.

3. Install **[VS Code](https://code.visualstudio.com/)** and the following extensions:

    *Note: If not manually installed, these extensions will be recommended for automatic install on opening the Project AirSim project workspace*

    - **[CMake Tools](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cmake-tools)**
    - **[C/C++](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cpptools)** (includes clang-format functionality, use **Alt-Shift-F** to auto-format the current code file using the repo's .clang-format settings)
    - **[CodeLLDB](https://marketplace.visualstudio.com/items?itemName=vadimcn.vscode-lldb)**
    - **[C#](https://marketplace.visualstudio.com/items?itemName=ms-dotnettools.csharp)**
    - **[Mono Debug](https://marketplace.visualstudio.com/items?itemName=ms-vscode.mono-debug)**
    - **[C++ TestMate](https://marketplace.visualstudio.com/items?itemName=matepek.vscode-catch2-test-adapter)** (also automatically installs **[Test Explorer UI](https://marketplace.visualstudio.com/items?itemName=hbenl.vscode-test-explorer)**)
    - **[Python](https://marketplace.visualstudio.com/items?itemName=ms-python.python)**
    - **[Pylance](https://marketplace.visualstudio.com/items?itemName=ms-python.vscode-pylance)**

    The above can also be done by the following bash command:
    ```
    code --install-extension ms-vscode.cmake-tools
    code --install-extension ms-vscode.cpptools
    code --install-extension vadimcn.vscode-lldb
    code --install-extension ms-dotnettools.csharp
    code --install-extension ms-vscode.mono-debug
    code --install-extension matepek.vscode-catch2-test-adapter
    code --install-extension ms-python.python
    code --install-extension ms-python.vscode-pylance
    ```

4. *(Optional)* Customize VS Code User settings

    See **[Optional VS Code User Settings](vscode_user_settings.md)** for some example customized user settings that can help with Project AirSim development.

5. Install Unreal Engine

    - Get UE source from **[Unreal Engine's private GitHub repo](https://github.com/EpicGames/UnrealEngine)** (requires **[registering with Epic](https://docs.unrealengine.com/en-US/GettingStarted/DownloadingUnrealEngine/index.html)**)

    - Choose branch **5.2 (Project AirSim LTS)**, 5.7, or 5.8.

    - You can run the engine as built from source following **[Unreal's Linux native build process](https://github.com/EpicGames/UnrealEngine/blob/release/Engine/Build/BatchFiles/Linux/README.md)**, but to prevent the engine from recompiling itself during Project AirSim development, **it is recommended to make an [installed build](https://docs.unrealengine.com/en-US/Programming/Deployment/UsinganInstalledBuild/index.html) of the engine instead**. To make an installed build, run these steps:

        ```
        cd <UE source path>

        ./Setup.sh

        rm -rf Engine/Platforms/XXX

        ./Engine/Build/BatchFiles/RunUAT.sh BuildGraph \
            -target="Make Installed Build Linux" \
            -script=Engine/Build/InstalledEngineBuild.xml \
            -set:HostPlatformOnly=true \
            -set:WithLinuxAArch64=false \
            -set:WithFullDebugInfo=false \
            -set:WithDDC=true \
            -set:GameConfigurations="DebugGame;Development;Shipping"
        ```

        Include `Shipping` if you plan to run `blocks_shipping`,
        `package_blocks_shipping`, `package_plugin`, `all`, or `all_no_test`.
        Installed builds only support the game configurations they were built
        with; otherwise UnrealBuildTool will report that the target cannot be
        built in the Shipping configuration with that engine distribution.

    **Note:** Making an installed build will take a **lot of disk space (~200 GB)** and a **lot of time (~4+ hours)** because it will build the engine and precompile the engine's **[DDC](https://docs.unrealengine.com/en-US/Engine/Basics/DerivedDataCache/index.html)** content. However, using the installed build for Project AirSim development can save a lot of developer iteration time since the engine will never recompile and the bulk of the initial shader compilation will already be complete. This is similar to using a Windows binary engine downloaded from Epic's Launcher. Most of the original source package and build files can also be deleted to just keep the installed build version which is ~40 GB.

    - After the installed build completes, the binary version of the engine will be located in `<UE source path>/LocalBuilds/Engine/Linux/` and the contents of this folder can be moved to wherever you plan to use the engine from. The other contents of the `<UE source path>` can be deleted since the installed build engine will not need to rebuild again.

        ```
        mv ./LocalBuilds/Engine/Linux ~/UE_installed_build
        cd ~/UE_installed_build
        rm -rf <UE source path>
        ```

6. Set a `UE_ROOT` environment variable to wherever you put the built Unreal Engine (you can add this to `~/.bashrc` to persist)

    ```
    export UE_ROOT=/path/to/UE_installed_build
    ```

    **Note:** When using the installed build engine for VS Code debugging, it will look for the source files in the original `<UE source path>` location that it was built from, so you can either put the installed build engine in place of the original source package, or you can add a source mapping configuration to the VS Code project's `launch.json` after the project is generated, like this:

    ```
    "sourceFileMap": { "<UE source path>": "${env:UE_ROOT}" }
    ```

7. Do the **[Project AirSim Client Setup](../client_setup.md#setting-up-the-client-on-linux)**.

Now you're ready to start **[Developing Project AirSim Libs](use_source.md#developing-projectairsim-libs)**

---

Copyright (C) Microsoft Corporation.  
Copyright (C) 2025 IAMAI CONSULTING CORP

MIT License. All rights reserved.

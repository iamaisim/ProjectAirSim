# Project AirSim Runtime

`projectairsim-runtime` is a lightweight, engine-independent Project AirSim
host by IAMAI for fast development iterations. It runs `SimServer`,
controllers, and Project AirSim physics while providing a flat ground collision
host without requiring Unreal Engine.

Runtime uses the common Project AirSim server, APIs, physics, and controller
layers. Its supported capabilities and limitations are listed below.

## Supported Capabilities

### Host features

Project AirSim Runtime supports:

- Fast Physics, JSBSim, and Simulink physics models;
- Simple Flight, PX4, ArduPilot, and manual controller workflows;
- the Project AirSim service and topic APIs; and
- non-rendered sensors including GPS, IMU, barometer, magnetometer, and
  airspeed.

Runtime does not provide cameras, LiDAR, radar, Unreal world meshes, or general
mesh and robot-to-robot collisions. Its host-side collision support is limited
to the flat ground plane described below and applies to Fast Physics and
Simulink physics vehicles.

On Windows, Runtime raises the system timer resolution to 1 ms while it runs
(`timeBeginPeriod`). Without it, Windows rounds each short sleep up to its
default 15.6 ms tick. A `steppable` scene with a 3 ms period then ran at about
0.19x real time, and PX4 lock-step at about 0.27x, because the mavlinkcom read
loop sleeps 1 ms while it waits for each actuator reply.

Build the simulation libraries normally:

```powershell
build.cmd simlibs_debug
```

```bash
./build.sh simlibs_debug
```

Replace `simlibs_debug` with `simlibs_release` for a release build.

The build tree is keyed by the selected toolchain so different Unreal versions
cannot reuse an incompatible CMake compiler cache. On Windows it is generated
under `build/win64/<toolchain>/Debug`; on Linux it is generated under
`build/linux64/<resolved-UE_ROOT-directory>/Debug`, or
`build/linux64/system/Debug` when `UE_ROOT` is unset. For a release build, use
the corresponding `Release` directory.

Start the Runtime from the repository root:

```powershell
$runtime = Get-ChildItem .\build\win64\*\Debug\samples\projectairsim_runtime\projectairsim-runtime.exe |
  Select-Object -First 1
& $runtime.FullName
```

```bash
./build/linux64/system/Debug/samples/projectairsim_runtime/projectairsim-runtime
```

With the Project AirSim Python client environment activated, run the demo in a
second terminal:

```bash
python client/python/example_user_scripts/projectairsim_runtime/projectairsim_runtime_demo.py
```

The demo loads `scene_basic_drone.jsonc`, executes a short flight, displays the
vehicle position and altitude, and closes the viewer when the flight completes.

## Clock Types

`steppable` and `real-time` scenes are paced by core_sim's scene executor,
exactly as in Unreal, including the pause, continue, and step APIs.

`engine-driven` and `external-clock` scenes are advanced by the host. In the
Unreal plugin, the host is the Unreal frame tick. In Runtime, it is the
Runtime main loop, which does not wait for wall-clock time. Each pass calls
`EngineDrivenClock::AccumulateStep(step-ns)` and then `Scene::ExternalTick()`,
so the scene runs one `step-ns` step after another, as fast as the host CPU
allows:

```jsonc
"clock": {
  "type": "engine-driven",
  "step-ns": 3000000
}
```

Sim time therefore usually advances faster than real time. Compare durations
in sim time, not in wall-clock time. A Debug build on Linux flew a Fast
Physics + Simple Flight takeoff, climb, and landing at about 33x real time.
These scenes do not support `SimPause`, as in Unreal. While such a scene runs,
the main loop keeps one CPU core busy. Controllers that exchange real-time
messages with other processes, such as PX4 without lockstep, may fall behind.

Host ticks run only while the scene is started. On a reload, no new tick
starts after SimServer validates the new scene. The tick in progress may be
blocked in a controller, for example PX4 lock-step. Runtime waits for it only
after `StopScene()` has ended robot updates, which unblocks it. Ticks resume
from the scene's physics start callback, which runs inside `Scene::Start()`
after the robots begin updating. That is the same point at which core_sim
starts its own executor.

With PX4 in lock-step, the rate depends on how fast PX4 answers each step. A
Debug build on Linux with PX4 v1.12.3 flew takeoff, climb, and landing at about
3.4x real time with `engine-driven` and 3.0x with a `steppable` clock paced at
10x.

## Ground Collision

The collision lifecycle mirrors the Unreal plugin:

1. Project AirSim physics calculates the next robot kinematics.
2. Project AirSim Runtime evaluates the new pose against the ground plane.
3. It writes `CollisionInfo` back to the robot.
4. Fast Physics or the external Simulink plant applies its collision response.

For Simulink physics, the MATLAB physics bridge includes host contact data in
the physics-model input. The Simulink plant remains responsible for ground
contact forces and motion; Runtime supplies contact detection.

Project AirSim Runtime uses the root link's inertial body box and configured
wheel links as contact geometry. For fixed landing gear that is not represented
by wheel actuators, pass the distance from the robot origin to the gear contact
point:

```powershell
projectairsim-runtime.exe --ground-clearance 1.25
```

On Linux:

```bash
./projectairsim-runtime --ground-clearance 1.25
```

The ground defaults to `z = 0` in the local NED frame. Change it with
`--ground-height`. The existing positional topics and services port arguments
remain supported.

Runtime intentionally does not render or emulate Unreal-dependent sensors or
world geometry. Use the Unreal Engine host when a workflow requires those
capabilities.

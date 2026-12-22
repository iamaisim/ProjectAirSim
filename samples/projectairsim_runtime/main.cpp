// Copyright (C) Microsoft Corporation.
// Copyright (C) 2025-2026 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "core_sim/clock.hpp"
#include "core_sim/scene.hpp"
#include "ground_collision_host.hpp"
#include "physics_world.hpp"
#include "simserver.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <timeapi.h>
#endif

namespace projectairsim = microsoft::projectairsim;

namespace {

std::atomic<bool> keep_running(true);

// Windows rounds sleeps up to the system timer tick, 15.6 ms by default, and
// Runtime does not change it otherwise. Short sleeps
// in the steppable scene executor and in the mavlinkcom read loop then last
// about 15.6 ms. That limits steppable scenes with a period of 1 ms or more,
// and every PX4 lock-step round trip. Request 1 ms resolution for the life of
// the process.
class TimerResolutionGuard {
 public:
  TimerResolutionGuard() {
#ifdef _WIN32
    active_ = timeBeginPeriod(1) == TIMERR_NOERROR;
#endif
  }
  ~TimerResolutionGuard() {
#ifdef _WIN32
    if (active_) timeEndPeriod(1);
#endif
  }
  TimerResolutionGuard(const TimerResolutionGuard&) = delete;
  TimerResolutionGuard& operator=(const TimerResolutionGuard&) = delete;

 private:
  bool active_ = false;
};

struct Options {
  int topics_port = 8989;
  int services_port = 8990;
  float ground_height_m = 0.0f;
  float ground_clearance_m = 0.0f;
};

void LoggingCallback(const std::string& component, projectairsim::LogLevel,
                     const std::string& message) {
  std::cout << "[" << component << "] " << message << std::endl;
}

void HandleSignal(int) { keep_running.store(false); }

// engine-driven and external-clock scenes are advanced by the host. In Unreal
// that host is the frame tick; in Runtime it is the main loop, which runs one
// step-ns tick after another without waiting for wall-clock time.
bool IsHostDrivenClock(const projectairsim::ClockSettings& clock_settings) {
  return clock_settings.type == projectairsim::ClockType::kEngineDriven ||
         clock_settings.type == projectairsim::ClockType::kExternalClock;
}

void PrintUsage(const char* executable) {
  std::cout
      << "Project AirSim Runtime by IAMAI\n"
      << "Lightweight, engine-independent autonomy simulation runtime\n\n"
      << "Usage: " << executable
      << " [topics_port] [services_port] [options]\n\n"
      << "Options:\n"
      << "  --topics-port PORT       Topics port (default: 8989)\n"
      << "  --services-port PORT     Services port (default: 8990)\n"
      << "  --ground-height METERS   Flat ground Z in NED (default: 0)\n"
      << "  --ground-clearance M     Robot-origin to landing-gear contact "
         "distance\n"
      << "  -h, --help               Show this help\n";
}

std::string RequireValue(int argc, char* argv[], int& index,
                         const std::string& option) {
  if (index + 1 >= argc) {
    throw std::invalid_argument("Missing value for " + option);
  }
  return argv[++index];
}

Options ParseOptions(int argc, char* argv[]) {
  Options options;
  int positional_index = 0;

  for (int index = 1; index < argc; ++index) {
    const std::string argument(argv[index]);
    if (argument == "-h" || argument == "--help") {
      PrintUsage(argv[0]);
      std::exit(0);
    } else if (argument == "--topics-port") {
      options.topics_port =
          std::stoi(RequireValue(argc, argv, index, argument));
    } else if (argument == "--services-port") {
      options.services_port =
          std::stoi(RequireValue(argc, argv, index, argument));
    } else if (argument == "--ground-height") {
      options.ground_height_m =
          std::stof(RequireValue(argc, argv, index, argument));
    } else if (argument == "--ground-clearance") {
      options.ground_clearance_m =
          std::stof(RequireValue(argc, argv, index, argument));
    } else if (!argument.empty() && argument[0] == '-') {
      throw std::invalid_argument("Unknown option: " + argument);
    } else if (positional_index == 0) {
      options.topics_port = std::stoi(argument);
      ++positional_index;
    } else if (positional_index == 1) {
      options.services_port = std::stoi(argument);
      ++positional_index;
    } else {
      throw std::invalid_argument("Unexpected positional argument: " +
                                  argument);
    }
  }

  if (options.ground_clearance_m < 0.0f) {
    throw std::invalid_argument("--ground-clearance cannot be negative");
  }
  return options;
}

}  // namespace

int main(int argc, char* argv[]) {
  const TimerResolutionGuard timer_resolution;
  try {
    const Options options = ParseOptions(argc, argv);
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    projectairsim::SimServer simserver(LoggingCallback,
                                       projectairsim::LogLevel::kVerbose);
    projectairsim::GroundCollisionHost collision_host(
        {options.ground_height_m, options.ground_clearance_m});

    // Host-driven clock state. The main loop ticks the scene while
    // host_ticking is set; tick_mutex is held during each tick so a scene
    // reload can wait for the tick in progress before replacing the scene.
    std::atomic<bool> host_ticking(false);
    std::mutex tick_mutex;
    TimeNano host_step_nanos = projectairsim::ClockBase::kDefaultStepNanos;

    // Stops new host ticks without waiting for the tick in progress. That tick
    // may be blocked in a controller, for example PX4 lock-step waiting for
    // actuator controls, until SimServer::StopScene() ends robot updates.
    auto stop_new_host_ticks = [&]() { host_ticking.store(false); };
    // Waits for the tick in progress. As core_sim's executor joins its tick
    // thread only after Scene::Stop() ends robot updates, call this after
    // StopScene() (SimServer's stop callback) and before the scene unloads.
    auto pause_host_ticks = [&]() {
      host_ticking.store(false);
      std::lock_guard<std::mutex> lock(tick_mutex);
    };
    auto start_host_ticks_if_needed = [&]() {
      const auto& clock_settings = simserver.GetScene().GetClockSettings();
      if (!IsHostDrivenClock(clock_settings)) return;
      {
        std::lock_guard<std::mutex> lock(tick_mutex);
        host_step_nanos = clock_settings.step > 0
                              ? clock_settings.step
                              : projectairsim::ClockBase::kDefaultStepNanos;
      }
      std::cout << "[Project AirSim Runtime] Host-driven clock: running "
                << host_step_nanos << " ns steps back to back." << std::endl;
      host_ticking.store(true);
    };

    // Host ticks may run only once the scene has started. Scene::Start() calls
    // the physics start callback after robots begin updating, at the point
    // where core_sim starts its own executor for steppable scenes. SimServer
    // has no callback after StartScene(), so Runtime wraps that physics
    // callback: it starts the PhysicsWorld, as PhysicsWorld's own callback
    // does, and then enables host ticks.
    auto load_host_scene = [&]() {
      projectairsim::Scene& scene = simserver.GetScene();
      collision_host.LoadScene(scene);
      std::shared_ptr<projectairsim::PhysicsWorld> physics_world =
          simserver.GetPhysicsWorld();
      scene.SetCallbackPhysicsStart([&, physics_world]() {
        if (physics_world != nullptr) physics_world->Start();
        start_host_ticks_if_needed();
      });
    };

    // SimServer invokes these callbacks when a client reloads the scene. This
    // is the same external-host lifecycle used by the Unreal integration.
    // Validation is the first step of a reload, before the current scene is
    // stopped, so no new host tick starts after it. The stop callback runs
    // after StopScene() and waits for the tick in progress before the scene
    // unloads; it also covers the recovery path.
    simserver.SetCallbackValidateExternalScene(
        [&](const std::string&) { stop_new_host_ticks(); });
    simserver.SetCallbackStopExternalScene([&]() { pause_host_ticks(); });
    simserver.SetCallbackLoadExternalScene([&]() { load_host_scene(); });
    simserver.SetCallbackUnloadExternalScene(
        [&]() { collision_host.UnloadScene(); });

    std::cout << "Starting Project AirSim Runtime by IAMAI with topics_port="
              << options.topics_port
              << ", services_port=" << options.services_port
              << ", ground_height=" << options.ground_height_m
              << " m, ground_clearance=" << options.ground_clearance_m << " m"
              << std::endl;
    simserver.LoadSimulator(options.topics_port, options.services_port);
    simserver.LoadScene();
    load_host_scene();
    simserver.StartSimulator();
    simserver.StartScene();

    std::cout << "Project AirSim Runtime is running. Press Ctrl-C to end."
              << std::endl;
    while (keep_running.load()) {
      if (!host_ticking.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }

      std::lock_guard<std::mutex> lock(tick_mutex);
      if (!host_ticking.load()) continue;

      // Same sequence as AUnrealScene::Tick, with DeltaTime equal to step-ns
      // so each pass accumulates and runs exactly one fixed step.
      auto* engine_driven_clock =
          static_cast<projectairsim::EngineDrivenClock*>(
              projectairsim::SimClock::Get());
      engine_driven_clock->AccumulateStep(host_step_nanos);
      while (engine_driven_clock->HasPendingStep()) {
        if (!simserver.GetScene().ExternalTick()) {
          std::cerr << "[Project AirSim Runtime] Host-driven scene tick failed."
                    << std::endl;
          break;
        }
      }
    }

    stop_new_host_ticks();  // the main loop itself was the only ticker
    simserver.StopScene();
    collision_host.UnloadScene();
    simserver.UnloadScene();
    simserver.StopSimulator();
    simserver.UnloadSimulator();
  } catch (const std::exception& exception) {
    std::cerr << "Project AirSim Runtime error: " << exception.what()
              << std::endl;
    return 1;
  }

  return 0;
}

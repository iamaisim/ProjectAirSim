// Copyright (C) 2025 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.
// Tests for JSBSim physics.

#include "jsbsim_physics.hpp"
#include "fast_physics.hpp"
#include "vehicle_collision.hpp"

#include <cmath>
#include <limits>
#include <string>

#include "core_sim/actor/robot.hpp"
#include "core_sim/config_json.hpp"
#include "core_sim/logger.hpp"
#include "core_sim/physics_common_utils.hpp"
#include "core_sim/service_manager.hpp"
#include "core_sim/transforms/transform_utils.hpp"
// Windows headers define ERROR, which collides with JSBSim's LogLevel::ERROR.
#ifdef _WIN32
#pragma push_macro("ERROR")
#undef ERROR
#endif
#include "FGFDMExec.h"
#include "models/FGAccelerations.h"
#include "models/FGPropagate.h"
#ifdef _WIN32
#pragma pop_macro("ERROR")
#endif
#include "gtest/gtest.h"
#include "json.hpp"
#include "state_manager.hpp"
#include "topic_manager.hpp"

using json = nlohmann::json;

#ifndef PROJECTAIRSIM_SOURCE_DIR
#define PROJECTAIRSIM_SOURCE_DIR ""
#endif

namespace microsoft {
namespace projectairsim {

class Scene {
 public:
  static Robot MakeRobot(const std::string& id,
                         const std::string& working_simulation_path) {
    Transform origin = {{0, 0, 0}, {1, 0, 0, 0}};
    auto callback = [](const std::string& component, LogLevel level,
                       const std::string& message) {};
    Logger logger(callback);
    return Robot(id, origin, logger, TopicManager(logger), "",
                 ServiceManager(logger), StateManager(logger),
                 working_simulation_path);
  }

  static void LoadRobot(Robot& robot, ConfigJson config_json) {
    robot.Load(config_json);
  }
};

}  // namespace projectairsim
}  // namespace microsoft

namespace projectairsim = microsoft::projectairsim;

namespace {

std::string GetProjectAirSimPluginPath() {
  return std::string(PROJECTAIRSIM_SOURCE_DIR) +
         "/unreal/Blocks/Plugins/ProjectAirSim";
}

json MakeJSBSimRobotConfig(
    const std::string& jsbsim_model = "c310",
    const std::string& ground_mode = "constant") {
  auto config = R"({
      "physics-type": "jsbsim-physics",
      "jsbsim-model": "c310",
      "jsbsim-ground-mode": "constant",
      "jsbsim-dt": 0.01,
      "links": [
        {
          "name": "Frame",
          "inertial": {
            "mass": 1.0,
            "inertia": {
              "type": "geometry",
              "geometry": {
                "box": {
                  "size": "0.180 0.110 0.040"
                }
              }
            }
          },
          "collision": {
            "restitution": 0.1,
            "friction": 0.5
          }
        }
      ]
    })"_json;
  config["jsbsim-model"] = jsbsim_model;
  config["jsbsim-ground-mode"] = ground_mode;
  return config;
}

projectairsim::Robot MakeJSBSimRobot(
    const std::string& id,
    const std::string& jsbsim_model = "c310") {
  auto robot =
      projectairsim::Scene::MakeRobot(id, GetProjectAirSimPluginPath());
  auto config = MakeJSBSimRobotConfig(jsbsim_model);
  projectairsim::Scene::LoadRobot(robot, config);
  return robot;
}

projectairsim::Kinematics MakeKinematics(
    const projectairsim::Vector3& position,
    const projectairsim::Quaternion& orientation,
    const projectairsim::Vector3& linear_velocity) {
  projectairsim::Kinematics kinematics;
  kinematics.pose.position = position;
  kinematics.pose.orientation = orientation;
  kinematics.twist.linear = linear_velocity;
  kinematics.twist.angular = projectairsim::Vector3::Zero();
  kinematics.accels.linear = projectairsim::Vector3::Zero();
  kinematics.accels.angular = projectairsim::Vector3::Zero();
  return kinematics;
}

constexpr TimeNano kTinyStepNanos = 1;
constexpr TimeNano kThreeMsNanos = 3000000;
constexpr TimeNano kTwentyMsNanos = 20000000;

}  // namespace

TEST(JSBSimPhysicsBody, StoresConfiguredDt) {
  json json = R"({
      "physics-type": "jsbsim-physics",
      "jsbsim-model": "c310",
      "jsbsim-dt": 0.01,
      "links": [ { "name": "Frame" } ]
    })"_json;
  auto robot = projectairsim::Scene::MakeRobot("a",
                                               GetProjectAirSimPluginPath());
  projectairsim::Scene::LoadRobot(robot, json);

  projectairsim::JSBSimPhysicsBody body(robot);

  EXPECT_DOUBLE_EQ(body.GetJSBSimDtSec(), 0.01);
}

TEST(JSBSimPhysicsModel, AdvancesOnTickShorterThanConfiguredJSBSimDt) {
  auto robot = MakeJSBSimRobot("short_pas_tick");
  robot.SetStartLanded(false);
  robot.UpdateKinematics(
      MakeKinematics({0.0f, 0.0f, -10.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     {10.0f, 0.0f, 0.0f}));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);
  const double first_time = robot.GetJSBSimModel()->GetSimTime();
  const auto first_position = robot.GetKinematics().pose.position;
  model.StepPhysicsBody(kThreeMsNanos, body);
  const double second_time = robot.GetJSBSimModel()->GetSimTime();
  const auto second_position = robot.GetKinematics().pose.position;

  EXPECT_NEAR(first_time, 0.003, 1e-9);
  EXPECT_NEAR(second_time, 0.006, 1e-9);
  EXPECT_GT((second_position - first_position).norm(), 1e-5f);
}

TEST(JSBSimPhysicsModel, UsesConfiguredJSBSimDtAsMaximumSubstep) {
  auto robot = MakeJSBSimRobot("long_pas_tick");
  robot.SetStartLanded(false);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kTwentyMsNanos, body);

  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 0.02, 1e-9);
  EXPECT_DOUBLE_EQ(robot.GetJSBSimModel()->GetDeltaT(), 0.01);
}

TEST(JSBSimPhysicsModel, TickEqualToJSBSimDtRunsOneFrame) {
  // TimeSec is a float: a 3 ms tick converted through it is 0.0030000000261 s.
  // Splitting that against a 0.003 s JSBSim dt used to add a ~3e-11 s frame.
  auto config = MakeJSBSimRobotConfig();
  config["jsbsim-dt"] = 0.003;
  auto robot =
      projectairsim::Scene::MakeRobot("one_frame", GetProjectAirSimPluginPath());
  projectairsim::Scene::LoadRobot(robot, config);
  robot.SetStartLanded(false);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);
  const auto first_frame = robot.GetJSBSimModel()->GetFrame();
  const double first_time = robot.GetJSBSimModel()->GetSimTime();
  model.StepPhysicsBody(kThreeMsNanos, body);

  EXPECT_EQ(robot.GetJSBSimModel()->GetFrame(), first_frame + 1);
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime() - first_time, 0.003,
              1e-15);
  EXPECT_DOUBLE_EQ(robot.GetJSBSimModel()->GetDeltaT(), 0.003);
}

TEST(JSBSimPhysicsModel, QuadrotorRestingOnContactsStaysLevel) {
  // quadrotor_x stands on four STRUCTURE contacts with high static friction.
  // A spurious sub-nanosecond frame per tick made the friction solver chatter
  // at its static limit and rock the vehicle by several degrees.
  auto config = MakeJSBSimRobotConfig("quadrotor_x");
  config["jsbsim-dt"] = 0.003;
  auto robot =
      projectairsim::Scene::MakeRobot("resting_quad", GetProjectAirSimPluginPath());
  projectairsim::Scene::LoadRobot(robot, config);
  const double ground_asl_m = static_cast<double>(
      robot.GetEnvironment().home_geo_point.geo_point.altitude);
  robot.SetCallbackTerrainElevationUpdated(
      [=](double, double) { return ground_asl_m; });
  // The contacts sit 0.3193 m below the reference point; start them just
  // touching the ground.
  robot.UpdateKinematics(MakeKinematics(
      {0.0f, 0.0f, -0.32f},
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
      projectairsim::Vector3::Zero()));
  robot.UpdateEnvironment();
  robot.SetStartLanded(true);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  for (int tick = 0; tick < 2000; ++tick) {  // 6 s of sim time
    model.StepPhysicsBody(kThreeMsNanos, body);
  }

  auto* fdm = robot.GetJSBSimModel().get();
  EXPECT_LT(std::abs(fdm->GetPropertyValue("attitude/phi-deg")), 0.05);
  EXPECT_LT(std::abs(fdm->GetPropertyValue("attitude/theta-deg")), 0.05);
  EXPECT_LT(std::abs(fdm->GetPropertyValue("forces/fby-gear-lbs")), 0.5);
  EXPECT_LT(std::abs(fdm->GetPropertyValue("forces/fbx-gear-lbs")), 0.5);
  EXPECT_LT(std::abs(fdm->GetPropertyValue("position/h-agl-ft")), 2.0);
}

namespace {

// Steps a c310 once, then corrupts its JSBSim altitude and steps again.
void ExpectDivergedStateIsFrozen(double corrupted_altitude_asl_ft) {
  auto robot = MakeJSBSimRobot("diverged");
  robot.SetStartLanded(false);
  robot.UpdateKinematics(
      MakeKinematics({1.0f, 2.0f, -50.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     {20.0f, 0.0f, 0.0f}));
  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);
  ASSERT_FALSE(body->HasDivergedState());
  const auto last_valid = robot.GetKinematics();

  robot.GetJSBSimModel()->GetPropagate()->SetAltitudeASL(
      corrupted_altitude_asl_ft);
  EXPECT_NO_THROW(model.StepPhysicsBody(kThreeMsNanos, body));
  EXPECT_TRUE(body->HasDivergedState());

  const double frozen_jsbsim_time = robot.GetJSBSimModel()->GetSimTime();
  for (int tick = 0; tick < 10; ++tick) {
    EXPECT_NO_THROW(model.StepPhysicsBody(kThreeMsNanos, body));
  }
  // JSBSim is no longer stepped and the robot stays at its last valid pose.
  EXPECT_DOUBLE_EQ(robot.GetJSBSimModel()->GetSimTime(), frozen_jsbsim_time);
  const auto kin = robot.GetKinematics();
  EXPECT_TRUE(kin.pose.position.isApprox(last_valid.pose.position));
  EXPECT_TRUE(kin.pose.orientation.isApprox(last_valid.pose.orientation));
  EXPECT_TRUE(kin.twist.linear.isZero());
  EXPECT_TRUE(kin.twist.angular.isZero());
  EXPECT_TRUE(kin.accels.linear.isZero());
}

}  // namespace

TEST(JSBSimPhysicsModel, StateBelowGroundFreezesRobotInsteadOfThrowing) {
  ExpectDivergedStateIsFrozen(-1.0e6);  // a flipped airframe sinking
}

TEST(JSBSimPhysicsModel, NonFiniteStateFreezesRobotInsteadOfThrowing) {
  ExpectDivergedStateIsFrozen(std::numeric_limits<double>::quiet_NaN());
}

TEST(JSBSimPhysicsModel, NormalFlightIsNotFlaggedAsDiverged) {
  auto robot = MakeJSBSimRobot("normal_flight");
  robot.SetStartLanded(false);
  robot.UpdateKinematics(
      MakeKinematics({0.0f, 0.0f, -300.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     {60.0f, 0.0f, 0.0f}));
  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  for (int tick = 0; tick < 1000; ++tick) {  // 3 s of free flight
    model.StepPhysicsBody(kThreeMsNanos, body);
  }

  EXPECT_FALSE(body->HasDivergedState());
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 3.0, 1e-9);
}

TEST(JSBSimPhysicsModel, TickEqualToJSBSimDtIsASingleJSBSimStep) {
  // 0.004 s is not exact as a 32-bit float: the tick arrives 1.9e-10 s longer
  // than the configured JSBSim step and must not cause a second, tiny step.
  auto robot = projectairsim::Scene::MakeRobot("equal_pas_tick",
                                               GetProjectAirSimPluginPath());
  auto config = MakeJSBSimRobotConfig();
  config["jsbsim-dt"] = 0.004;
  projectairsim::Scene::LoadRobot(robot, config);
  robot.SetStartLanded(false);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;
  constexpr TimeNano kFourMsNanos = 4000000;

  model.StepPhysicsBody(kFourMsNanos, body);
  const auto frame_after_first_tick = robot.GetJSBSimModel()->GetFrame();
  model.StepPhysicsBody(kFourMsNanos, body);

  EXPECT_EQ(robot.GetJSBSimModel()->GetFrame() - frame_after_first_tick, 1u);
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 0.008, 1e-8);
  EXPECT_DOUBLE_EQ(robot.GetJSBSimModel()->GetDeltaT(), 0.004);
}

TEST(JSBSimPhysicsModel, LongTickIsSplitIntoEqualSubsteps) {
  auto robot = MakeJSBSimRobot("uneven_pas_tick");   // jsbsim-dt 0.01
  robot.SetStartLanded(false);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;
  constexpr TimeNano kTwentyFiveMsNanos = 25000000;

  model.StepPhysicsBody(kTwentyFiveMsNanos, body);
  const auto frame_after_first_tick = robot.GetJSBSimModel()->GetFrame();
  model.StepPhysicsBody(kTwentyFiveMsNanos, body);

  EXPECT_EQ(robot.GetJSBSimModel()->GetFrame() - frame_after_first_tick, 3u);
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 0.05, 1e-8);
}

TEST(JSBSimPhysicsModel, CalcNextKinematicsGrounded) {
  projectairsim::JSBSimPhysicsModel model;
  const projectairsim::Vector3 position = {1.0f, 2.0f, -3.0f};
  constexpr float kRoll = 0.3f;
  constexpr float kPitch = -0.2f;
  constexpr float kYaw = 1.1f;
  const auto orientation =
      projectairsim::TransformUtils::ToQuaternion(kRoll, kPitch, kYaw);

  const auto kin = model.CalcNextKinematicsGrounded(position, orientation);
  const auto rpy = projectairsim::TransformUtils::ToRPY(kin.pose.orientation);

  EXPECT_EQ(kin.accels.linear, projectairsim::Vector3::Zero());
  EXPECT_EQ(kin.accels.angular, projectairsim::Vector3::Zero());
  EXPECT_EQ(kin.twist.linear, projectairsim::Vector3::Zero());
  EXPECT_EQ(kin.twist.angular, projectairsim::Vector3::Zero());
  EXPECT_EQ(kin.pose.position, position);
  EXPECT_NEAR(rpy.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(rpy.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(rpy.z(), kYaw, 1e-5f);
}

TEST(JSBSimPhysicsModel, RobotConfigUsesConstantGroundMode) {
  auto robot = MakeJSBSimRobot("constant_ground_config");

  EXPECT_EQ(robot.GetJSBSimGroundSettings().mode,
            projectairsim::JSBSimGroundMode::kConstant);
}

TEST(JSBSimPhysicsModel, ConstantGroundModeUsesInitialTerrainSample) {
  auto robot = MakeJSBSimRobot("constant_ground_initial_sample");
  constexpr double kTerrainElevationASLM = 12.5;
  robot.SetCallbackTerrainElevationUpdated(
      [=](double, double) { return kTerrainElevationASLM; });
  robot.UpdateKinematics(
      MakeKinematics({10.0f, 20.0f, -6.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     projectairsim::Vector3::Zero()));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kTinyStepNanos, body);

  const double terrain_elevation_asl_m =
      robot.GetJSBSimModel()->GetPropagate()->GetTerrainElevation() *
      projectairsim::MathUtils::feets_to_meters;
  EXPECT_NEAR(terrain_elevation_asl_m, kTerrainElevationASLM, 1e-4);
}

TEST(JSBSimPhysicsModel, StepPhysicsBodyStartLandedStillAdvancesJSBSim) {
  auto robot = MakeJSBSimRobot("start_landed");
  robot.SetStartLanded(true);

  const auto initial_kin = MakeKinematics(
      {2.0f, 3.0f, -4.0f},
      projectairsim::TransformUtils::ToQuaternion(0.2f, -0.1f, 0.6f),
      projectairsim::Vector3::Zero());
  robot.UpdateKinematics(initial_kin);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);

  const auto kin = robot.GetKinematics();
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 0.003, 1e-9);
  EXPECT_TRUE(kin.pose.position.allFinite());
  EXPECT_TRUE(kin.twist.linear.allFinite());
  EXPECT_TRUE(kin.accels.linear.allFinite());
}

TEST(JSBSimPhysicsModel, LinearAccelerationUsesBodyForcePlusGravity) {
  auto robot = MakeJSBSimRobot("body_force_acceleration", "c310");
  robot.UpdateKinematics(MakeKinematics(
      {0.0f, 0.0f, -4.0f},
      projectairsim::TransformUtils::ToQuaternion(0.2f, -0.15f, 0.7f),
      {12.0f, -3.0f, 0.5f}));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;
  model.StepPhysicsBody(kThreeMsNanos, body);

  const auto kin = robot.GetKinematics();
  const auto accelerations = robot.GetJSBSimModel()->GetAccelerations();
  const projectairsim::Vector3 specific_force_body(
      accelerations->GetBodyAccel(1) *
          projectairsim::MathUtils::feets_to_meters,
      accelerations->GetBodyAccel(2) *
          projectairsim::MathUtils::feets_to_meters,
      accelerations->GetBodyAccel(3) *
          projectairsim::MathUtils::feets_to_meters);
  const auto expected_world =
      projectairsim::PhysicsUtils::TransformVectorToWorldFrame(
          specific_force_body, kin.pose.orientation) +
      robot.GetEnvironment().env_info.gravity;

  EXPECT_TRUE(kin.accels.linear.isApprox(expected_world, 1e-5f));
}

TEST(JSBSimPhysicsModel, StepPhysicsBodyTakeoffCommandReleasesGroundedState) {
  auto robot = MakeJSBSimRobot("takeoff_releases_grounded", "c310");
  robot.SetStartLanded(true);

  const auto initial_kin =
      MakeKinematics({0.0f, 0.0f, -4.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     projectairsim::Vector3::Zero());
  robot.UpdateKinematics(initial_kin);
  robot.GetJSBSimModel()->SetPropertyValue("projectairsim/takeoff", 1.0);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kTwentyMsNanos, body);

  const auto kin = robot.GetKinematics();
  EXPECT_FALSE(kin.twist.linear.isZero());
  EXPECT_FALSE(kin.accels.linear.isZero());
}

TEST(JSBSimPhysicsModel, StepPhysicsBodyGroundCollisionAdvancesJSBSimOnce) {
  auto robot = MakeJSBSimRobot("landing_collision");
  robot.SetStartLanded(false);

  const auto initial_kin = MakeKinematics(
      {0.0f, 0.0f, -4.0f},
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, -0.4f),
      {0.0f, 0.0f, 1.0f});
  robot.UpdateKinematics(initial_kin);

  projectairsim::CollisionInfo collision(
      true, {0.0f, 0.0f, -1.0f}, {3.0f, 4.0f, -9.8f},
      {3.0f, 4.0f, -10.0f}, 0.25f, 0, "ground", 0);
  robot.UpdateCollisionInfo(collision);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);

  const auto kin = robot.GetKinematics();
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 0.003, 1e-9);
  EXPECT_TRUE(kin.pose.position.allFinite());
  EXPECT_TRUE(kin.twist.linear.allFinite());
  EXPECT_TRUE(kin.accels.linear.allFinite());
}

TEST(JSBSimPhysicsModel,
     StepPhysicsBodyPitchedGroundCollisionKeepsJSBSimAttitude) {
  auto robot = MakeJSBSimRobot("pitched_landing_collision");
  robot.SetStartLanded(false);

  const auto initial_kin = MakeKinematics(
      {0.0f, 0.0f, -4.0f},
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.25f, -0.4f),
      {0.0f, 0.0f, 1.0f});
  robot.UpdateKinematics(initial_kin);

  projectairsim::CollisionInfo collision(
      true, {0.0f, 0.0f, -1.0f}, {3.0f, 4.0f, -9.8f},
      {3.0f, 4.0f, -10.0f}, 0.25f, 0, "ground", 0);
  robot.UpdateCollisionInfo(collision);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);

  const auto kin = robot.GetKinematics();
  const auto rpy = projectairsim::TransformUtils::ToRPY(kin.pose.orientation);
  EXPECT_NEAR(robot.GetJSBSimModel()->GetSimTime(), 0.003, 1e-9);
  EXPECT_NEAR(rpy.y(), 0.25f, 1e-4f);
}

TEST(JSBSimPhysicsModel, StepPhysicsBodyNonGroundCollisionUsesCollisionResponse) {
  auto robot = MakeJSBSimRobot("wall_collision");
  robot.SetStartLanded(false);

  const auto initial_kin =
      MakeKinematics({0.0f, 0.0f, -4.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     {1.0f, 0.0f, 0.0f});
  robot.UpdateKinematics(initial_kin);

  projectairsim::CollisionInfo collision(
      true, {-1.0f, 0.0f, 0.0f}, {10.0f, 0.0f, -4.0f},
      {10.0f, 0.0f, -4.0f}, 0.5f, 0, "wall", 0);
  robot.UpdateCollisionInfo(collision);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kTinyStepNanos, body);

  const auto kin = robot.GetKinematics();
  EXPECT_EQ(kin.accels.linear, projectairsim::Vector3::Zero());
  EXPECT_EQ(kin.accels.angular, projectairsim::Vector3::Zero());
  EXPECT_LT(kin.twist.linear.x(), 0.0f);
  EXPECT_NEAR(kin.twist.linear.y(), 0.0f, 1e-6f);
  EXPECT_NEAR(kin.twist.linear.z(), 0.0f, 1e-6f);
  EXPECT_NEAR(kin.pose.position.x(), 9.5f, 1e-5f);
  EXPECT_NEAR(kin.pose.position.y(), 0.0f, 1e-6f);
  EXPECT_NEAR(kin.pose.position.z(), -4.0f, 1e-6f);
}

TEST(JSBSimPhysicsModel, CollisionOverrideSyncsNextNoCollisionStep) {
  auto robot = MakeJSBSimRobot("collision_sync");
  robot.SetStartLanded(false);

  const auto initial_kin =
      MakeKinematics({0.0f, 0.0f, -4.0f},
                     projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f,
                                                                 0.0f),
                     {1.0f, 0.0f, 0.0f});
  robot.UpdateKinematics(initial_kin);

  projectairsim::CollisionInfo collision(
      true, {-1.0f, 0.0f, 0.0f}, {10.0f, 0.0f, -4.0f},
      {10.0f, 0.0f, -4.0f}, 0.5f, 0, "wall", 0);
  robot.UpdateCollisionInfo(collision);

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kTinyStepNanos, body);
  const auto collision_kin = robot.GetKinematics();

  robot.UpdateCollisionInfo(projectairsim::CollisionInfo());
  model.StepPhysicsBody(kTinyStepNanos, body);

  const auto no_collision_kin = robot.GetKinematics();
  EXPECT_GT(no_collision_kin.pose.position.x(),
            collision_kin.pose.position.x() - 0.05f);
  EXPECT_NEAR(no_collision_kin.pose.position.y(), collision_kin.pose.position.y(),
              0.05f);
  EXPECT_NEAR(no_collision_kin.pose.position.z(), collision_kin.pose.position.z(),
              0.05f);
}

namespace {

// Wall facing -X, hit at the given offset from the vehicle's position.
projectairsim::CollisionInfo MakeWallCollision(
    const projectairsim::Vector3& position,
    const projectairsim::Vector3& contact_offset) {
  return projectairsim::CollisionInfo(true, {-1.0f, 0.0f, 0.0f},
                                      position + contact_offset, position,
                                      0.0f, 0, "wall", 0);
}

const projectairsim::Vector3 kAirbornePosition(0.0f, 0.0f, -100.0f);

}  // namespace

TEST(JSBSimPhysicsModel, PostCollisionVelocityIsKeptByNextJSBSimStep) {
  auto robot = MakeJSBSimRobot("post_collision_velocity");
  robot.SetStartLanded(false);
  // Yawed and rolled so a frame mix-up in the state sync is visible.
  const auto orientation =
      projectairsim::TransformUtils::ToQuaternion(0.2f, 0.1f, 0.7f);
  robot.UpdateKinematics(
      MakeKinematics(kAirbornePosition, orientation, {10.0f, 0.0f, 0.0f}));
  robot.UpdateEnvironment();  // JSBSim starts from this geo point
  robot.UpdateCollisionInfo(
      MakeWallCollision(kAirbornePosition, {1.0f, 0.0f, 0.0f}));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  model.StepPhysicsBody(kThreeMsNanos, body);
  const auto bounced = robot.GetKinematics();
  ASSERT_LT(bounced.twist.linear.x(), 0.0f);

  robot.UpdateCollisionInfo(projectairsim::CollisionInfo());
  model.StepPhysicsBody(kThreeMsNanos, body);
  const auto next = robot.GetKinematics();

  // One 3 ms step of gravity and aerodynamics changes velocity by well under
  // 0.5 m/s; reverting to the pre-collision state would change it by > 10 m/s.
  EXPECT_LT((next.twist.linear - bounced.twist.linear).norm(), 0.5f);
  EXPECT_LT((next.twist.angular - bounced.twist.angular).norm(), 0.1f);
  EXPECT_LT(next.pose.position.x(), bounced.pose.position.x());
}

TEST(JSBSimPhysicsModel, WallCollisionRespondsAfterStartingLanded) {
  auto robot = MakeJSBSimRobot("wall_after_start_landed");
  robot.SetStartLanded(true);
  robot.UpdateKinematics(MakeKinematics(
      kAirbornePosition,
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
      {10.0f, 0.0f, 0.0f}));
  robot.UpdateEnvironment();  // JSBSim starts from this geo point
  robot.UpdateCollisionInfo(
      MakeWallCollision(kAirbornePosition, {1.0f, 0.0f, 0.0f}));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;
  model.StepPhysicsBody(kThreeMsNanos, body);

  EXPECT_LT(robot.GetKinematics().twist.linear.x(), 0.0f);
}

TEST(JSBSimPhysicsModel, OffCenterCollisionUsesJSBSimMassProperties) {
  auto robot = MakeJSBSimRobot("off_center_collision");
  robot.SetStartLanded(false);
  // Facing +Y and sliding towards +X: the wall hits the nose from the side, so
  // the contact arm differs between world and body frames.
  constexpr float kHalfPi = 1.5707963f;
  robot.UpdateKinematics(MakeKinematics(
      kAirbornePosition,
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, kHalfPi),
      {10.0f, 0.0f, 0.0f}));
  robot.UpdateEnvironment();  // JSBSim starts from this geo point
  robot.UpdateCollisionInfo(
      MakeWallCollision(kAirbornePosition, {0.0f, 5.0f, 0.0f}));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;
  model.StepPhysicsBody(kThreeMsNanos, body);
  const auto kin = robot.GetKinematics();

  // Normal impulse on the nose towards -X: the nose swings from +Y to -X,
  // a positive yaw rate in NED. The contact point must bounce at
  // restitution * approach speed (0.1 * 10 m/s).
  EXPECT_GT(kin.twist.angular.z(), 0.1f);
  EXPECT_LT(kin.twist.angular.norm(), 5.0f);
  const auto contact_velocity =
      kin.twist.linear +
      projectairsim::PhysicsUtils::TransformVectorToWorldFrame(
          kin.twist.angular.cross(projectairsim::Vector3(5.0f, 0.0f, 0.0f)),
          kin.pose.orientation);
  EXPECT_NEAR(contact_velocity.x(), -1.0f, 0.05f);

  robot.UpdateCollisionInfo(projectairsim::CollisionInfo());
  for (int tick = 0; tick < 100; ++tick) {
    model.StepPhysicsBody(kThreeMsNanos, body);
  }
  EXPECT_FALSE(body->HasDivergedState());
}

TEST(JSBSimPhysicsModel, FrictionDoesNotScaleWithVehicleMass) {
  auto robot = MakeJSBSimRobot("collision_friction");
  robot.SetStartLanded(false);
  robot.UpdateKinematics(MakeKinematics(
      kAirbornePosition,
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
      {10.0f, 4.0f, 0.0f}));
  robot.UpdateEnvironment();  // JSBSim starts from this geo point
  // Contact at the CG: friction acts on linear velocity only.
  robot.UpdateCollisionInfo(
      MakeWallCollision(kAirbornePosition, {0.0f, 0.0f, 0.0f}));

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;
  model.StepPhysicsBody(kThreeMsNanos, body);

  const auto kin = robot.GetKinematics();
  EXPECT_NEAR(kin.twist.linear.x(), -1.0f, 1e-3f);  // restitution 0.1
  EXPECT_NEAR(kin.twist.linear.y(), 2.0f, 1e-3f);   // friction 0.5
}

TEST(JSBSimPhysicsModel, OnlySteepSurfacesNeedAResponseWhileOnTheGround) {
  // Standing on the ground, so JSBSim's contacts carry the vehicle.
  auto make_grounded_body = [](projectairsim::Robot& robot,
                               projectairsim::JSBSimPhysicsModel& model) {
    const double ground_asl_m = static_cast<double>(
        robot.GetEnvironment().home_geo_point.geo_point.altitude);
    robot.SetCallbackTerrainElevationUpdated(
        [=](double, double) { return ground_asl_m; });
    robot.UpdateKinematics(MakeKinematics(
        {0.0f, 0.0f, -0.32f},
        projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
        projectairsim::Vector3::Zero()));
    robot.UpdateEnvironment();
    robot.SetStartLanded(true);
    auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
    for (int tick = 0; tick < 500; ++tick) {
      model.StepPhysicsBody(kThreeMsNanos, body);
    }
    return body;
  };
  auto robot = MakeJSBSimRobot("grounded_slope", "quadrotor_x");
  projectairsim::JSBSimPhysicsModel model;
  auto body = make_grounded_body(robot, model);

  auto is_landing = [&](const projectairsim::Vector3& normal) {
    const auto position = robot.GetKinematics().pose.position;
    robot.UpdateCollisionInfo(projectairsim::CollisionInfo(
        true, normal, position, position, 0.0f, 0, "surface", 0));
    body->ReadRobotData();
    return body->IsLandingCollision();
  };
  EXPECT_TRUE(is_landing({0.0f, 0.0f, -1.0f}));
  EXPECT_TRUE(is_landing({-0.342f, 0.0f, -0.940f}));   // 20 deg slope
  EXPECT_FALSE(is_landing({-0.940f, 0.0f, -0.342f}));  // 70 deg slope
  EXPECT_FALSE(is_landing({-1.0f, 0.0f, 0.0f}));       // wall
}

TEST(JSBSimPhysicsModel, OffCenterCollisionDoesNotHoldVehicleInPlace) {
  auto robot = MakeJSBSimRobot("off_center_persistent_contact");
  robot.SetStartLanded(false);
  robot.UpdateKinematics(MakeKinematics(
      kAirbornePosition,
      projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
      {5.0f, 0.0f, 0.0f}));
  robot.UpdateEnvironment();

  auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
  projectairsim::JSBSimPhysicsModel model;

  // The wall hits a wing tip, and Unreal keeps reporting the contact. The mesh
  // is reported 0.2 m higher than the vehicle, as when clamped to the ground.
  const projectairsim::Vector3 mesh_position =
      kAirbornePosition + projectairsim::Vector3(0.0f, 0.0f, -0.2f);
  robot.UpdateCollisionInfo(
      MakeWallCollision(mesh_position, {0.5f, 4.0f, 0.0f}));
  model.StepPhysicsBody(kThreeMsNanos, body);
  const auto hit = robot.GetKinematics();
  EXPECT_NEAR(hit.pose.position.z(), kAirbornePosition.z(), 0.01f);
  ASSERT_GT(std::abs(hit.twist.angular.z()), 0.1f);
  // The CG still moves towards the wall: only the contact point bounced.
  ASSERT_GT(hit.twist.linear.x(), 0.0f);

  for (int tick = 0; tick < 100; ++tick) {
    model.StepPhysicsBody(kThreeMsNanos, body);
  }
  const auto later = robot.GetKinematics();
  const auto yaw_change =
      projectairsim::TransformUtils::ToRPY(later.pose.orientation).z() -
      projectairsim::TransformUtils::ToRPY(hit.pose.orientation).z();
  EXPECT_GT(yaw_change * hit.twist.angular.z(), 0.0f);
  EXPECT_GT(std::abs(yaw_change), 0.05f);
  // Free to fall
  EXPECT_GT(later.twist.linear.z(), 1.0f);
}

TEST(JSBSimPhysicsModel, FlatSurfaceIsLeftToJSBSimOnlyIfItIsItsGround) {
  // Hits a flat surface at the given height while sinking at 5 m/s. Returns
  // the resulting down velocity.
  auto hit_flat_surface = [](const std::string& jsbsim_model, float height) {
    auto robot = MakeJSBSimRobot("flat_surface_" + jsbsim_model, jsbsim_model);
    robot.SetStartLanded(false);
    const projectairsim::Vector3 position(0.0f, 0.0f, -height - 0.1f);
    robot.UpdateKinematics(MakeKinematics(
        position, projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
        {0.0f, 0.0f, 5.0f}));
    robot.UpdateEnvironment();
    robot.UpdateCollisionInfo(projectairsim::CollisionInfo(
        true, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -height}, position, 0.0f, 0,
        "surface", 0));
    auto body = std::make_shared<projectairsim::JSBSimPhysicsBody>(robot);
    projectairsim::JSBSimPhysicsModel model;
    model.StepPhysicsBody(kThreeMsNanos, body);
    return robot.GetKinematics().twist.linear.z();
  };
  // x8 has no contacts, quadrotor_x stands on them
  EXPECT_LT(hit_flat_surface("x8", 0.0f), 0.0f);
  EXPECT_LT(hit_flat_surface("quadrotor_x", 20.0f), 0.0f);  // a roof
  EXPECT_GT(hit_flat_surface("quadrotor_x", 0.0f), 0.0f);
}

namespace {

// Two vehicles in mid-air, stepped by their own physics
struct VehiclePair {
  VehiclePair(bool second_is_jsbsim, const projectairsim::Vector3& velocity_1,
              const projectairsim::Vector3& velocity_2)
      : first(MakeRobot("first", true, position_1, velocity_1)),
        second(MakeRobot("second", second_is_jsbsim, position_2, velocity_2)),
        jsbsim_1(std::make_shared<projectairsim::JSBSimPhysicsBody>(first)) {
    if (second_is_jsbsim) {
      jsbsim_2 = std::make_shared<projectairsim::JSBSimPhysicsBody>(second);
    } else {
      fast_2 = std::make_shared<projectairsim::FastPhysicsBody>(second);
    }
    Step();
  }

  static projectairsim::Robot MakeRobot(
      const std::string& id, bool is_jsbsim,
      const projectairsim::Vector3& position,
      const projectairsim::Vector3& velocity) {
    auto robot =
        projectairsim::Scene::MakeRobot(id, GetProjectAirSimPluginPath());
    auto config = MakeJSBSimRobotConfig("x8");
    if (!is_jsbsim) config["physics-type"] = "fast-physics";
    projectairsim::Scene::LoadRobot(robot, config);
    robot.SetStartLanded(false);
    robot.UpdateKinematics(MakeKinematics(
        position, projectairsim::TransformUtils::ToQuaternion(0.0f, 0.0f, 0.0f),
        velocity));
    robot.UpdateEnvironment();
    return robot;
  }

  void Step() {
    jsbsim_model.StepPhysicsBody(kThreeMsNanos, jsbsim_1);
    if (jsbsim_2) jsbsim_model.StepPhysicsBody(kThreeMsNanos, jsbsim_2);
    if (fast_2) fast_model.StepPhysicsBody(kThreeMsNanos, fast_2);
  }

  // The first vehicle runs into the back or front of the second one, off center
  void Hit() {
    projectairsim::ExchangeCollisionImpulse(
        first, second, {-1.0f, 0.0f, 0.0f}, {0.5f, 0.03f, -100.0f}, position_1,
        position_2);
  }

  projectairsim::Vector3 GetVelocity(const projectairsim::Robot& robot) const {
    return robot.GetKinematics().twist.linear;
  }

  projectairsim::Vector3 GetMomentum() const {
    projectairsim::Vector3 momentum = projectairsim::Vector3::Zero();
    for (const auto* robot : {&first, &second}) {
      const auto state = robot->GetCollisionBodyState();
      momentum += state.kinematics.twist.linear / state.properties.mass_inv;
    }
    return momentum;
  }

  const projectairsim::Vector3 position_1{0.0f, 0.0f, -100.0f};
  const projectairsim::Vector3 position_2{1.0f, 0.0f, -100.0f};
  projectairsim::Robot first;
  projectairsim::Robot second;
  std::shared_ptr<projectairsim::JSBSimPhysicsBody> jsbsim_1;
  std::shared_ptr<projectairsim::JSBSimPhysicsBody> jsbsim_2;
  std::shared_ptr<projectairsim::FastPhysicsBody> fast_2;
  projectairsim::JSBSimPhysicsModel jsbsim_model;
  projectairsim::FastPhysicsModel fast_model;
};

}  // namespace

TEST(VehicleCollision, HitPushesTheOtherVehicleAndKeepsMomentum) {
  for (const bool second_is_jsbsim : {true, false}) {
    SCOPED_TRACE(second_is_jsbsim ? "JSBSim" : "FastPhysics");
    // Rear-end: 20 m/s into 10 m/s
    VehiclePair pair(second_is_jsbsim, {20.0f, 0.0f, 0.0f},
                     {10.0f, 0.0f, 0.0f});
    ASSERT_TRUE(
        projectairsim::CanExchangeCollisionImpulse(pair.first, pair.second));
    const float momentum = pair.GetMomentum().x();
    pair.Hit();
    pair.Step();
    EXPECT_LT(pair.GetVelocity(pair.first).x(), 19.0f);
    EXPECT_GT(pair.GetVelocity(pair.second).x(), 11.0f);
    EXPECT_NEAR(pair.GetMomentum().x(), momentum, 0.01f * momentum);

    // JSBSim continues from the new velocity
    const float velocity = pair.GetVelocity(pair.first).x();
    pair.Step();
    EXPECT_NEAR(pair.GetVelocity(pair.first).x(), velocity, 0.3f);
  }
}

TEST(VehicleCollision, StationaryVehicleIsPushedAway) {
  VehiclePair pair(false, {15.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
  pair.Hit();
  pair.Step();
  EXPECT_GT(pair.GetVelocity(pair.second).x(), 5.0f);
}

TEST(VehicleCollision, RepeatedReportsApplyOneImpulse) {
  VehiclePair pair(true, {15.0f, 0.0f, 0.0f}, {-15.0f, 0.0f, 0.0f});
  pair.Hit();
  const auto impulse = pair.first.GetCollisionImpulse();
  ASSERT_TRUE(impulse.has_value());
  pair.Hit();  // still pending
  EXPECT_EQ(pair.first.GetCollisionImpulse()->impulse, impulse->impulse);
  pair.Step();
  EXPECT_FALSE(pair.first.GetCollisionImpulse().has_value());
  EXPECT_FALSE(pair.second.GetCollisionImpulse().has_value());

  pair.Hit();  // already separating
  EXPECT_FALSE(pair.first.GetCollisionImpulse().has_value());
}

TEST(VehicleCollision, VehicleHitIsNotAlsoAHitWithAFixedObject) {
  VehiclePair pair(true, {15.0f, 0.0f, 0.0f}, {15.0f, 0.0f, 0.0f});
  auto info = MakeWallCollision(pair.position_1, {0.5f, 0.0f, 0.0f});
  info.exchanges_momentum = true;
  pair.first.UpdateCollisionInfo(info);
  pair.Step();
  EXPECT_GT(pair.GetVelocity(pair.first).x(), 14.0f);
}

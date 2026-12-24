// Copyright (C) IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#include "jsbsim_physics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "jsbsim_ground_callback.hpp"
#include "vehicle_collision.hpp"
#include "core_sim/actuators/actuator.hpp"
#include "core_sim/actuators/lift_drag_control_surface.hpp"
#include "core_sim/actuators/rotor.hpp"
#include "core_sim/earth_utils.hpp"
#include "core_sim/math_utils.hpp"
#include "core_sim/physics_common_types.hpp"
#include "core_sim/physics_common_utils.hpp"
#include "core_sim/transforms/transform_utils.hpp"
#include "core_sim/geodetic_converter.hpp"
// Windows headers define ERROR, which collides with JSBSim's LogLevel::ERROR.
#ifdef _WIN32
#pragma push_macro("ERROR")
#undef ERROR
#endif
#include "initialization/FGInitialCondition.h"
#include "initialization/FGTrim.h"
#include "FGFDMExec.h" // JSBSim
#include "models/FGGroundReactions.h"
#include "models/FGInertial.h"
#include "models/FGMassBalance.h"
#include "models/FGAuxiliary.h"
#include "models/FGPropagate.h"
#include "models/FGAccelerations.h"
#ifdef _WIN32
#pragma pop_macro("ERROR")
#endif



namespace microsoft {
namespace projectairsim {

namespace {

constexpr double kCommandActiveThreshold = 0.5;

// Limits beyond which a JSBSim state is treated as diverged. They are far past
// anything a flight model legitimately reaches (the deepest ocean trench is
// about -36,000 ft; orbital speed is about 26,000 ft/s), so they only catch
// states such as an airframe sinking through the ground or a blown-up solver.
constexpr double kMinPlausibleAltitudeAslFt = -40000.0;
constexpr double kMaxPlausibleSpeedFps = 100000.0;
constexpr double kMaxPlausibleBodyRateRadps = 1000.0;

constexpr double kSlugsToKg = 14.593902937;
constexpr double kSlugFt2ToKgM2 = 1.3558179483;

bool AllFinite(const Kinematics& kinematics) {
  return kinematics.pose.position.allFinite() &&
         kinematics.pose.orientation.coeffs().allFinite() &&
         kinematics.twist.linear.allFinite() &&
         kinematics.twist.angular.allFinite() &&
         kinematics.accels.linear.allFinite() &&
         kinematics.accels.angular.allFinite();
}

Robot::TerrainElevationCallback BuildTerrainCallback(
    Robot sim_robot) {
  const double fallback_terrain_elevation_asl_m = static_cast<double>(
      sim_robot.GetEnvironment().home_geo_point.geo_point.altitude);
  constexpr double kMaxReasonableNedDistanceMeters = 100000.0;

  return [sim_robot, fallback_terrain_elevation_asl_m,
          kMaxReasonableNedDistanceMeters](double x_m,
                                           double y_m) mutable {
    double query_x_m = x_m;
    double query_y_m = y_m;

    const bool invalid_or_extreme_query =
        !std::isfinite(query_x_m) || !std::isfinite(query_y_m) ||
        std::abs(query_x_m) > kMaxReasonableNedDistanceMeters ||
        std::abs(query_y_m) > kMaxReasonableNedDistanceMeters;

    if (invalid_or_extreme_query) {
      const auto& current_position = sim_robot.GetKinematics().pose.position;
      query_x_m = static_cast<double>(current_position.x());
      query_y_m = static_cast<double>(current_position.y());
    }

    const auto cached_terrain_elevation_asl_m =
        sim_robot.GetCachedTerrainElevationASL();
    if (std::isfinite(cached_terrain_elevation_asl_m)) {
      return cached_terrain_elevation_asl_m;
    }

    auto terrain_elevation_cb = sim_robot.GetTerrainElevationCallback();
    if (terrain_elevation_cb != nullptr) {
      const auto terrain_cb_val = terrain_elevation_cb(query_x_m, query_y_m);
      if (std::isfinite(terrain_cb_val)) {
        return terrain_cb_val;
      }
    }

    return fallback_terrain_elevation_asl_m;
  };
}

}  // namespace

// -----------------------------------------------------------------------------
// class JSBSimPhysicsBody

JSBSimPhysicsBody::JSBSimPhysicsBody(const Robot& robot)
    : sim_robot_(robot) {
  SetName(robot.GetID());
  SetPhysicsType(PhysicsType::kJSBSimPhysics);
  InitializeJSBSimPhysicsBody(robot);
}

void JSBSimPhysicsBody::InitializeJSBSimPhysicsBody(
    const Robot& robot) {
      const auto& links = sim_robot_.GetLinks();
      const auto& root_link = links.at(0);  // TODO allow config to choose root link

  //external_wrench_points_.clear();
  // Replaced by JSBSim's own mass properties on every step, see
  // UpdateMassPropertiesFromModel().
  SetMass(root_link.GetInertial().GetMass());
  friction_ = root_link.GetCollision().GetFriction();
  restitution_ = root_link.GetCollision().GetRestitution();

  model_ = sim_robot_.GetJSBSimModel();
  jsbsim_dt_sec_ = sim_robot_.GetJSBSimDtSec();
  model_->Setdt(jsbsim_dt_sec_);

  // get difference betweeen JSBSim's initial geopoint position and home geopoint position
  const auto& world_geopoint = sim_robot_.GetEnvironment().home_geo_point.geo_point;
  const auto& model_geopoint = sim_robot_.GetEnvironment().env_info.geo_point;
  home_geopoint_ =
      Vector3(model_geopoint.latitude, model_geopoint.longitude,
              model_geopoint.altitude);
  //Get distance between home geopoint and JSBSim's initial geopoint
  GeodeticConverter converter(world_geopoint.latitude, world_geopoint.longitude,
                              world_geopoint.altitude); 
  converter.geodetic2Ned(home_geopoint_[0], home_geopoint_[1], home_geopoint_[2], &home_geopoint_ned_[0], &home_geopoint_ned_[1], &home_geopoint_ned_[2]);
}

void JSBSimPhysicsBody::EnsureJSBSimInitialized() {
  if (!jsbsim_initialized_) {
    InitializeJSBSim();
  }
}

void JSBSimPhysicsBody::InitializeJSBSim(){
  //updates jsbsim initial conditions with current state
  auto& init = *model_->GetIC();
  //SGPath init_file("reset00.xml");
  //init.Load(init_file);
  init.SetGeodLatitudeDegIC(sim_robot_.GetEnvironment().env_info.geo_point.latitude);
  init.SetLongitudeDegIC(sim_robot_.GetEnvironment().env_info.geo_point.longitude);
  auto alt_ft =
      sim_robot_.GetEnvironment().env_info.geo_point.altitude * MathUtils::meters_to_feets; // TODO: method to convert from m/s to fps
  init.SetAltitudeASLFtIC(alt_ft);

  const auto& home_geo_point =
      sim_robot_.GetEnvironment().home_geo_point.geo_point;
  const auto ground_mode = sim_robot_.GetJSBSimGroundSettings().mode;
  double terrain_elevation_asl_m = home_geo_point.altitude;

  auto terrain_elevation_cb = BuildTerrainCallback(sim_robot_);
  const auto& position = sim_robot_.GetKinematics().pose.position;
  const auto terrain_cb_val = terrain_elevation_cb(position.x(), position.y());
  if (std::isfinite(terrain_cb_val)) {
    terrain_elevation_asl_m = terrain_cb_val;
  }

  // Set terrain elevation at initial position
  init.SetTerrainElevationFtIC(terrain_elevation_asl_m *
                               MathUtils::meters_to_feets);

  auto orientation = TransformUtils::ToRPY(sim_robot_.GetKinematics().pose.orientation);
  init.SetPsiDegIC(MathUtils::rad2Deg(orientation.z()));
  init.SetThetaDegIC(MathUtils::rad2Deg(orientation.y()));
  init.SetPhiDegIC(MathUtils::rad2Deg(orientation.x()));
  auto velocity = sim_robot_.GetKinematics().twist.linear;
  init.SetVNorthFpsIC(velocity.x() * MathUtils::meters_to_feets); // TODO: method to convert from m/s to fps
  init.SetVEastFpsIC(velocity.y() * MathUtils::meters_to_feets);
  init.SetVDownFpsIC(velocity.z() * MathUtils::meters_to_feets);
  auto angular_velocity = sim_robot_.GetKinematics().twist.angular;
  init.SetPRadpsIC(angular_velocity.x());
  init.SetQRadpsIC(angular_velocity.y());
  init.SetRRadpsIC(angular_velocity.z());
  auto wind_velocity = sim_robot_.GetEnvironment().wind_velocity;
  init.SetWindNEDFpsIC(wind_velocity.x() * MathUtils::meters_to_feets, wind_velocity.y() * MathUtils::meters_to_feets,
                       wind_velocity.z() * MathUtils::meters_to_feets);
                       
  // run initial conditions
  if(model_->RunIC() == false){
    throw std::runtime_error("JSBSim failed to initialize");
  }

  // Now FGInertial has set the ellipse - safe to install custom ground callback
  if (model_->GetInertial() != nullptr) {
    if (ground_mode == JSBSimGroundMode::kTerrain) {
      model_->GetInertial()->SetGroundCallback(new JSBSimTerrainGroundCallback(
          terrain_elevation_cb, home_geo_point));
    } else {
      model_->GetInertial()->SetGroundCallback(new JSBSimConstantGroundCallback(
          terrain_elevation_asl_m));
    }
  }

  jsbsim_initialized_ = true;
}

void JSBSimPhysicsBody::SetJSBSimAltitudeGrounded(float delta_altitude){
  auto propagate = model_->GetPropagate();
  auto terrain_elevation_val = propagate->GetTerrainElevation() + delta_altitude * MathUtils::meters_to_feets;
  propagate->SetTerrainElevation(terrain_elevation_val);
  auto altitude = propagate->GetAltitudeASLmeters();
  auto new_altitude = altitude + delta_altitude;
  propagate->SetAltitudeASLmeters(new_altitude);
}

void JSBSimPhysicsBody::SyncJSBSimStateToKinematics(
    const Kinematics& kinematics) {
  if (!jsbsim_initialized_ || model_ == nullptr ||
      model_->GetPropagate() == nullptr) {
    return;
  }

  auto propagate = model_->GetPropagate();

  const double model_north_m =
      static_cast<double>(kinematics.pose.position.x()) -
      home_geopoint_ned_[0];
  const double model_east_m =
      static_cast<double>(kinematics.pose.position.y()) -
      home_geopoint_ned_[1];
  const double model_down_m =
      static_cast<double>(kinematics.pose.position.z()) -
      home_geopoint_ned_[2];

  GeodeticConverter converter(home_geopoint_[0], home_geopoint_[1],
                              home_geopoint_[2]);
  double latitude_deg = 0.0;
  double longitude_deg = 0.0;
  float altitude_m = 0.0f;
  converter.ned2Geodetic(model_north_m, model_east_m,
                         static_cast<float>(model_down_m), &latitude_deg,
                         &longitude_deg, &altitude_m);

  if (!std::isfinite(latitude_deg) || !std::isfinite(longitude_deg) ||
      !std::isfinite(altitude_m)) {
    return;
  }

  auto location = propagate->GetLocation();
  location.SetPositionGeodetic(
      MathUtils::deg2Rad(longitude_deg), MathUtils::deg2Rad(latitude_deg),
      static_cast<double>(altitude_m) * MathUtils::meters_to_feets);

  // Refresh JSBSim's local-frame matrices at the new location before building
  // the matching inertial attitude for SetVState().
  propagate->SetLocation(location);

  auto vehicle_state = propagate->GetVState();
  vehicle_state.vLocation = location;

  const auto rpy = TransformUtils::ToRPY(kinematics.pose.orientation);
  const JSBSim::FGQuaternion local_orientation(rpy.x(), rpy.y(), rpy.z());
  vehicle_state.qAttitudeECI =
      propagate->GetTi2l().GetQuaternion() * local_orientation;

  const Vector3 linear_velocity_body =
      PhysicsUtils::TransformVectorToBodyFrame(
          kinematics.twist.linear, kinematics.pose.orientation);
  vehicle_state.vUVW =
      JSBSim::FGColumnVector3(linear_velocity_body.x() *
                                  MathUtils::meters_to_feets,
                              linear_velocity_body.y() *
                                  MathUtils::meters_to_feets,
                              linear_velocity_body.z() *
                                  MathUtils::meters_to_feets);
  vehicle_state.vPQR =
      JSBSim::FGColumnVector3(kinematics.twist.angular.x(),
                              kinematics.twist.angular.y(),
                              kinematics.twist.angular.z());

  propagate->SetVState(vehicle_state);
  // SetVState() does not update JSBSim's inertial velocity, which is the state
  // it integrates and derives vUVW from on the next Run(). SetUVW() does;
  // without it the next step reverts to the pre-collision velocity.
  for (int axis = 1; axis <= 3; ++axis) {
    propagate->SetUVW(axis, vehicle_state.vUVW(axis));
  }
  propagate->InitializeDerivatives();
}

void JSBSimPhysicsBody::UpdateMassPropertiesFromModel() {
  const auto mass_balance = model_->GetMassBalance();
  SetMass(static_cast<float>(mass_balance->GetMass() * kSlugsToKg));

  const auto& model_inertia = mass_balance->GetJ();
  Matrix3x3 inertia;
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col) {
      inertia(row, col) = static_cast<float>(
          model_inertia(row + 1, col + 1) * kSlugFt2ToKgM2);
    }
  }
  SetInertia(inertia);
}

bool JSBSimPhysicsBody::IsModelTouchingGround() const {
  // FGGroundReactions::GetWOW() only considers wheels, but some models (e.g.
  // quadrotor_x) stand on STRUCTURE contacts.
  const auto ground_reactions = model_->GetGroundReactions();
  for (int i = 0; i < ground_reactions->GetNumGearUnits(); ++i) {
    if (ground_reactions->GetGearUnit(i)->GetWOW()) return true;
  }
  return false;
}

bool JSBSimPhysicsBody::IsHitOnModelGround() const {
  if (!jsbsim_initialized_ ||
      model_->GetGroundReactions()->GetNumGearUnits() == 0) {
    return false;
  }
  // Relative to the vehicle, so that Earth's curvature does not matter
  const float ground_z =
      kinematics_.pose.position.z() +
      static_cast<float>(model_->GetPropagate()->GetDistanceAGL() *
                         MathUtils::feets_to_meters);
  return std::abs(collision_info_.impact_point.z() - ground_z) <
         kGroundHeightTolerance;
}

std::string JSBSimPhysicsBody::CheckModelState() const {
  auto propagate = model_->GetPropagate();
  const auto& location = propagate->GetLocation();
  const double latitude_deg = location.GetGeodLatitudeDeg();
  const double longitude_deg = location.GetLongitudeDeg();
  const double altitude_asl_ft = propagate->GetAltitudeASL();
  const double speed_fps = propagate->GetVel().Magnitude();
  const double body_rate_radps = propagate->GetPQR().Magnitude();

  char reason[256] = {0};
  if (!std::isfinite(latitude_deg) || !std::isfinite(longitude_deg) ||
      std::abs(latitude_deg) > 90.0 || std::abs(longitude_deg) > 180.0) {
    std::snprintf(reason, sizeof(reason), "invalid position lat=%g lon=%g",
                  latitude_deg, longitude_deg);
  } else if (!std::isfinite(altitude_asl_ft) ||
             altitude_asl_ft < kMinPlausibleAltitudeAslFt) {
    std::snprintf(reason, sizeof(reason),
                  "altitude %g ft ASL (below the ground; check the model's "
                  "<ground_reactions> contacts)",
                  altitude_asl_ft);
  } else if (!std::isfinite(speed_fps) || speed_fps > kMaxPlausibleSpeedFps) {
    std::snprintf(reason, sizeof(reason), "speed %g ft/s", speed_fps);
  } else if (!std::isfinite(body_rate_radps) ||
             body_rate_radps > kMaxPlausibleBodyRateRadps) {
    std::snprintf(reason, sizeof(reason), "body rate %g rad/s",
                  body_rate_radps);
  }
  return reason;
}

void JSBSimPhysicsBody::MarkStateDiverged(const std::string& reason) {
  if (state_diverged_) return;
  state_diverged_ = true;
  sim_robot_.GetLogger().LogError(
      sim_robot_.GetID(),
      "JSBSim model '%s' diverged at JSBSim time %.3f s: %s. The robot is "
      "frozen at its last valid pose; reload the scene to reset it.",
      model_->GetModelName().c_str(), model_->GetSimTime(), reason.c_str());
}

Kinematics JSBSimPhysicsBody::GetFrozenKinematics() const {
  // kinematics_ holds the last state published for the robot, which passed
  // the checks above.
  Kinematics frozen = kinematics_;
  frozen.twist.linear = Vector3::Zero();
  frozen.twist.angular = Vector3::Zero();
  frozen.accels.linear = Vector3::Zero();
  frozen.accels.angular = Vector3::Zero();
  return frozen;
}

void JSBSimPhysicsBody::CalculateExternalWrench() {
  // No need to do anything here, all wrenches are calculated in the step by JSBSim
}

void JSBSimPhysicsBody::ReadRobotData() {
  kinematics_ = sim_robot_.GetKinematics();
  collision_info_ = sim_robot_.GetCollisionInfoSnapshot();
  const auto& cur_env = sim_robot_.GetEnvironment();
  const auto& cur_env_info = cur_env.env_info;
  env_gravity_ = cur_env_info.gravity;
  env_air_density_ = cur_env_info.air_density;
  env_wind_velocity_ = cur_env.wind_velocity;
}

void JSBSimPhysicsBody::WriteRobotData(const Kinematics& kinematics,
                                     TimeNano external_time_stamp) {
  sim_robot_.UpdateKinematics(kinematics, external_time_stamp);
}

bool JSBSimPhysicsBody::IsLandingCollision() {
  if (collision_info_.has_collided == false) {
    return false;
  }

  // Check if collision normal is primarily vertically upward (assumes NED)
  const float normal_norm = collision_info_.normal.norm();
  if (!std::isfinite(normal_norm) ||
      MathUtils::IsApproximatelyZero(normal_norm)) {
    return false;
  }

  const Vector3 normal_world = collision_info_.normal / normal_norm;
  const bool is_ground_normal = MathUtils::IsApproximatelyEqual(
      normal_world.z(), -1.0f, kGroundCollisionAxisTol);

  if (is_ground_normal) return IsHitOnModelGround();

  // Sloped terrain is also left to JSBSim while its contacts are carrying the
  // vehicle. Steeper surfaces (walls, obstacles) always need a response, even
  // when they are hit while taxiing.
  return normal_world.z() <= kMaxGroundSlopeNormalZ && IsModelTouchingGround();
}

bool JSBSimPhysicsBody::NeedsCollisionResponse(const Kinematics& next_kin) {
  if (!collision_info_.has_collided || collision_info_.exchanges_momentum) {
    return false;
  }

  // Use the velocity of the contact point, not of the CG. After an off-center
  // hit the vehicle can spin away from the surface while its CG still moves
  // towards it; responding again on every tick would hold it in place.
  const Vector3 r_contact_body = PhysicsUtils::TransformVectorToBodyFrame(
      collision_info_.impact_point - collision_info_.position,
      next_kin.pose.orientation);
  const Vector3 contact_velocity =
      next_kin.twist.linear +
      PhysicsUtils::TransformVectorToWorldFrame(
          next_kin.twist.angular.cross(r_contact_body),
          next_kin.pose.orientation);

  return collision_info_.normal.dot(contact_velocity) < 0.0f;
}

// -----------------------------------------------------------------------------
// class JSBSimPhysicsModel

void JSBSimPhysicsModel::SetWrenchesOnPhysicsBody(
    std::shared_ptr<BasePhysicsBody> body) {
}

void JSBSimPhysicsModel::StepPhysicsBody(TimeNano dt_nanos,
                                         std::shared_ptr<BasePhysicsBody> body) {
  // Dynamic cast to a JSBSimPhysicsBody
  std::shared_ptr<JSBSimPhysicsBody> fp_body =
      std::dynamic_pointer_cast<JSBSimPhysicsBody>(body);

  if (fp_body != nullptr) {
    auto dt_sec = SimClock::Get()->NanosToSec(dt_nanos);
    Kinematics next_kin;
    bool sync_jsbsim_state = false;

    // Step 1 - Update physics body's data from robot's latest data
    fp_body->ReadRobotData();
    if (fp_body->state_diverged_) {
      // A frozen robot cannot be pushed: others bounce off it
      fp_body->sim_robot_.SetCollisionBodyProperties({});
      fp_body->sim_robot_.ClearCollisionImpulse();
      fp_body->WriteRobotData(fp_body->GetFrozenKinematics());
      return;
    }
    fp_body->EnsureJSBSimInitialized();
    fp_body->UpdateMassPropertiesFromModel();
    fp_body->sim_robot_.SetCollisionBodyProperties(
        fp_body->GetCollisionBodyProperties());
    const auto impulse = fp_body->sim_robot_.GetCollisionImpulse();

    // Step 2 - Calculate kinematics
    next_kin = CalcNextKinematicsNoCollision(dt_nanos, fp_body);
    if (fp_body->state_diverged_) {
      // Publishing the diverged state would throw later in the scene tick
      // (invalid geodetic position) and stop the whole scene.
      fp_body->WriteRobotData(fp_body->GetFrozenKinematics());
      return;
    }
    

    // Step 3 - Calculate kinematics with collision response if needed
    if (fp_body->NeedsCollisionResponse(next_kin)) {
      // JSBSim already resolves ground contact through its ground callback and
      // landing-gear model. Do not advance it a second time for the same
      // Project AirSim tick when the external host also reports ground contact.
      if (!fp_body->IsLandingCollision()) {
        next_kin = CalcNextKinematicsWithCollision(dt_sec, fp_body);
        sync_jsbsim_state = true;
      }
    }

    // Step 4 - Add the impulse from a collision with another vehicle
    if (impulse) {
      ApplyCollisionImpulse(*impulse, fp_body->GetCollisionBodyProperties(),
                            next_kin);
      sync_jsbsim_state = true;
    }

    if (sync_jsbsim_state) {
      fp_body->SyncJSBSimStateToKinematics(next_kin);
    }

    // Step 5 - Save new kinematics to body's referenced sim robot
    fp_body->WriteRobotData(next_kin);
    if (impulse) fp_body->sim_robot_.ClearCollisionImpulse();
  }
}

Kinematics JSBSimPhysicsModel::CalcNextKinematicsGrounded(
    const Vector3& position, const Quaternion& orientation) {
  Kinematics kin_grounded;
  // Zero out accels/velocities
  kin_grounded.accels.linear = Vector3::Zero();
  kin_grounded.accels.angular = Vector3::Zero();
  kin_grounded.twist.linear = Vector3::Zero();
  kin_grounded.twist.angular = Vector3::Zero();

  // Pass-through position
  kin_grounded.pose.position = position;

  // Zero out roll/pitch, pass-through yaw
  auto rpy = TransformUtils::ToRPY(orientation);
  kin_grounded.pose.orientation = TransformUtils::ToQuaternion(0., 0., rpy[2]);

  return kin_grounded;
}

Vector3 JSBSimPhysicsBody::GetModelCoordinates(){ //TODO: use GeoPoint instead of Vector3
//Get JSBSim geopoint
  auto propagate = model_->GetPropagate();
  auto lat_deg = propagate->GetLocation().GetLatitudeDeg();
  auto lon_deg = propagate->GetLocation().GetLongitudeDeg();
  auto alt_mt = propagate->GetAltitudeASLmeters();
  return Vector3(lat_deg, lon_deg, alt_mt);
}

Vector3 JSBSimPhysicsBody::GetModelPosition() {
  auto propagate = model_->GetPropagate();

  GeodeticConverter converter(home_geopoint_[0], home_geopoint_[1],
                              home_geopoint_[2]);

  double n = 0.0;
  double e = 0.0;
  double d = 0.0;
  converter.geodetic2Ned(propagate->GetLocation().GetGeodLatitudeDeg(),
                         propagate->GetLocation().GetLongitudeDeg(),
                         static_cast<float>(propagate->GetAltitudeASLmeters()),
                         &n, &e, &d);

  return Vector3(n, e, d);
}

Quaternion JSBSimPhysicsBody::GetModelOrientation() {
  auto propagate = model_->GetPropagate();
  double roll = propagate->GetEuler(1);
  double pitch = propagate->GetEuler(2);
  double yaw = propagate->GetEuler(3);
  return TransformUtils::ToQuaternion(roll, pitch, yaw);
}

Vector3 JSBSimPhysicsBody::GetModelLinearVelocity() {
  auto propagate = model_->GetPropagate();
  double n = propagate->GetVel(1) * MathUtils::feets_to_meters; //TODO: replace for a FeetsToMeters method
  double e = propagate->GetVel(2) * MathUtils::feets_to_meters;
  double d = propagate->GetVel(3) * MathUtils::feets_to_meters;
  return Vector3(n, e, d);
}

//Body Frame
Vector3 JSBSimPhysicsBody::GetModelAngularVelocity() {
  auto propagate = model_->GetPropagate();
  double p = propagate->GetPQR(1);
  double q = propagate->GetPQR(2);
  double r = propagate->GetPQR(3);
  return Vector3(p, q, r);
}

// Returns inertial linear acceleration in world frame (NED).
// GetBodyAccel() is applied force divided by mass, expressed in body axes, and
// excludes gravity. Rotate it to NED and add gravity to preserve the Kinematics
// contract; the IMU later subtracts gravity and rotates back to body axes.
// GetUVWdot() cannot be used here because it also contains rotating-frame
// terms, which would inject omega-cross-velocity errors into the IMU.
Vector3 JSBSimPhysicsBody::GetModelLinearAcceleration() {
  auto accel = model_->GetAccelerations();

  const Vector3 specific_force_body(
      accel->GetBodyAccel(1) * MathUtils::feets_to_meters,
      accel->GetBodyAccel(2) * MathUtils::feets_to_meters,
      accel->GetBodyAccel(3) * MathUtils::feets_to_meters);

  const Quaternion orientation = GetModelOrientation();
  return PhysicsUtils::TransformVectorToWorldFrame(specific_force_body,
                                                    orientation) +
         env_gravity_;
}

//Body Frame
Vector3 JSBSimPhysicsBody::GetModelAngularAcceleration() {
  auto accel = model_->GetAccelerations();
  double pdot = accel->GetPQRdot(1);
  double qdot = accel->GetPQRdot(2);
  double rdot = accel->GetPQRdot(3);
  return Vector3(pdot, qdot, rdot);
}

Kinematics JSBSimPhysicsBody::GetKinematicsFromModel() {
  Kinematics kinematics;
  kinematics.pose.position = GetModelPosition();
  //add initial x,y position to the model's relative position
  kinematics.pose.position[0] += home_geopoint_ned_[0];
  kinematics.pose.position[1] += home_geopoint_ned_[1];
  kinematics.pose.position[2] += home_geopoint_ned_[2];
  kinematics.pose.orientation = GetModelOrientation();
  kinematics.twist.linear = GetModelLinearVelocity();
  kinematics.twist.angular = GetModelAngularVelocity();
  kinematics.accels.linear = GetModelLinearAcceleration();
  kinematics.accels.angular = GetModelAngularAcceleration();
  return kinematics;
}

Kinematics JSBSimPhysicsModel::CalcNextKinematicsNoCollision(
    TimeNano dt_nanos, std::shared_ptr<JSBSimPhysicsBody>& fp_body) {
  // Advance JSBSim by exactly one Project AirSim physics interval, split into
  // equal substeps no longer than the configured JSBSim dt. The previous
  // residual-time accumulator published an unchanged state whenever the PAS
  // tick was shorter than jsbsim_dt_sec_, followed by a full-step jump.
  //
  // Work from the integer tick, not TimeSec: TimeSec is a float, so a 3 ms
  // tick becomes 0.0030000000261 s, and splitting that against a 0.003 s
  // JSBSim dt added a ~3e-11 s step after every full one. JSBSim's ground
  // friction solver scales with 1/dt, so that step demanded friction at the
  // static limit, flipping sign every tick: vehicles resting on contacts
  // rocked, flipped or diverged. Equal substeps also keep JSBSim's multistep
  // integrators at a constant dt.
  if (dt_nanos <= 0) {
    return fp_body->GetKinematicsFromModel();
  }

  const double total_sec = static_cast<double>(dt_nanos) * 1e-9;
  const double max_step_sec = fp_body->jsbsim_dt_sec_;
  // Ticks that are a multiple of the JSBSim dt must not gain an extra substep
  // from rounding in the division.
  constexpr double kSubstepRoundingTolerance = 1e-6;
  int substeps = 1;
  if (max_step_sec > 0.0) {
    substeps = std::max(
        1, static_cast<int>(std::ceil(total_sec / max_step_sec -
                                      kSubstepRoundingTolerance)));
  }

  fp_body->model_->Setdt(total_sec / substeps);
  for (int substep = 0; substep < substeps; ++substep) {
    fp_body->model_->Run();
  }
  fp_body->model_->Setdt(max_step_sec);

  const std::string invalid_reason = fp_body->CheckModelState();
  if (!invalid_reason.empty()) {
    fp_body->MarkStateDiverged(invalid_reason);
    return fp_body->GetFrozenKinematics();
  }

  Kinematics next_kin = fp_body->GetKinematicsFromModel();
  if (!AllFinite(next_kin)) {
    fp_body->MarkStateDiverged("non-finite kinematics");
    return fp_body->GetFrozenKinematics();
  }
  return next_kin;
}

// Based on FastPhysicsModel::CalcNextKinematicsWithCollision(), but with the
// contact arm in the body frame and the impulses scaled by mass and inertia:
// JSBSim aircraft are far from the ~1 kg that the FastPhysics version tolerates.
// TODO: Extract as a common collision reaction.
Kinematics JSBSimPhysicsModel::CalcNextKinematicsWithCollision(
    TimeSec dt_sec, std::shared_ptr<JSBSimPhysicsBody>& fp_body) {
  const auto& collision_info = fp_body->collision_info_;
  const auto& cur_kin = fp_body->kinematics_;
  const auto& restitution = fp_body->restitution_;
  const auto& friction = fp_body->friction_;
  const auto& mass_inv = fp_body->mass_inv_;
  const auto& inertia_inv = fp_body->inertia_inv_;
  constexpr float kMinImpulseDenom = 1e-5f;
  constexpr float kMinTangentNorm = 1e-4f;
  constexpr float kMaxPenetrationDepth = 1.0f;
  constexpr float kMaxDeltaVCollision = 20.0f;

  Kinematics kin_with_collision;  // main output of this function

  // Move back to the surface along its normal only. The reported position is
  // that of the rendered mesh, which Unreal may have lifted off the ground.
  const Vector3 surface_position =
      cur_kin.pose.position +
      collision_info.normal *
          (collision_info.normal.dot(collision_info.position -
                                     cur_kin.pose.position) +
           std::clamp(collision_info.penetration_depth, 0.0f,
                      kMaxPenetrationDepth));

  // Next pose from the post-collision velocities
  const auto integrate_pose = [&]() {
    kin_with_collision.pose.position =
        surface_position + kin_with_collision.twist.linear * dt_sec;
    kin_with_collision.pose.orientation = cur_kin.pose.orientation;
    const float angle = kin_with_collision.twist.angular.norm() * dt_sec;
    if (std::isfinite(angle) && angle > 0.0f) {
      kin_with_collision.pose.orientation =
          (cur_kin.pose.orientation *
           Quaternion(AngleAxis(
               angle, kin_with_collision.twist.angular.normalized())))
              .normalized();
    }
  };

  const Vector3 normal_body = PhysicsUtils::TransformVectorToBodyFrame(
      collision_info.normal, cur_kin.pose.orientation);

  const Vector3 ave_vel_lin =
      cur_kin.twist.linear + cur_kin.accels.linear * dt_sec;

  const Vector3 ave_vel_ang =
      cur_kin.twist.angular + cur_kin.accels.angular * dt_sec;

  // Step 1 - Calculate restitution impulse (normal to impact)

  // Velocity at contact point
  const Vector3 ave_vel_lin_body = PhysicsUtils::TransformVectorToBodyFrame(
      ave_vel_lin, cur_kin.pose.orientation);

  // Contact point vector (body frame)
  const Vector3 r_contact = PhysicsUtils::TransformVectorToBodyFrame(
      collision_info.impact_point - collision_info.position,
      cur_kin.pose.orientation);

  const Vector3 contact_vel_body =
      ave_vel_lin_body + ave_vel_ang.cross(r_contact);

  // GafferOnGames - Collision response with columb friction
  // http://gafferongames.com/virtual-go/collision-response-and-coulomb-friction/
  // Assuming collision is with static fixed body,
  // impulse magnitude = j = -(1 + R)V.N / (1/m + (I'(r X N) X r).N)
  // Physics Part 3, Collision Response, Chris Hecker, eq 4(a)
  // http://chrishecker.com/images/e/e7/Gdmphys3.pdf
  // V(t+1) = V(t) + j*N / m
  // TODO(edufford) This formula doesn't produce realistic bounces, improve it
  const float restitution_impulse_denom =
      mass_inv + (inertia_inv * r_contact.cross(normal_body))
                     .cross(r_contact)
                     .dot(normal_body);

  if (!std::isfinite(restitution_impulse_denom) ||
      std::abs(restitution_impulse_denom) < kMinImpulseDenom) {
    kin_with_collision = cur_kin;
    kin_with_collision.accels.linear = Vector3::Zero();
    kin_with_collision.accels.angular = Vector3::Zero();
    kin_with_collision.twist.linear = Vector3::Zero();
    kin_with_collision.twist.angular = Vector3::Zero();
    kin_with_collision.pose.position = surface_position;
    return kin_with_collision;
  }

  float restitution_impulse = -contact_vel_body.dot(normal_body) *
                              (1.0f + restitution) /
                              restitution_impulse_denom;

  const float mass = mass_inv > kMinImpulseDenom ? (1.0f / mass_inv) : 0.0f;
  const float max_impulse = mass * kMaxDeltaVCollision;
  if (std::isfinite(max_impulse) && max_impulse > 0.0f) {
    // A contact can only push: no impulse if the contact point is separating.
    restitution_impulse = std::clamp(restitution_impulse, 0.0f, max_impulse);
  }

  // Step 2 - Add restitution impulse to next twist velocities

  kin_with_collision.twist.linear =
      ave_vel_lin + collision_info.normal * restitution_impulse * mass_inv;

  kin_with_collision.twist.angular =
      ave_vel_ang +
      inertia_inv * r_contact.cross(normal_body) * restitution_impulse;

  // Step 3 - Calculate friction impulse (tangent to contact)

  const Vector3 contact_tang_body =
      contact_vel_body - normal_body * normal_body.dot(contact_vel_body);

  if (!std::isfinite(contact_tang_body.norm()) ||
      contact_tang_body.norm() < kMinTangentNorm) {
    kin_with_collision.accels.linear = Vector3::Zero();
    kin_with_collision.accels.angular = Vector3::Zero();
    integrate_pose();
    return kin_with_collision;
  }

  const Vector3 contact_tang_unit_body = contact_tang_body.normalized();

  const float friction_mag_denom =
      mass_inv + (inertia_inv * r_contact.cross(contact_tang_unit_body))
                     .cross(r_contact)
                     .dot(contact_tang_unit_body);

  float friction_mag =
      -contact_tang_body.norm() * friction / friction_mag_denom;
  if (std::isfinite(max_impulse) && max_impulse > 0.0f) {
    friction_mag = std::clamp(friction_mag, -max_impulse, max_impulse);
  }

  // Step 4 - Add friction impulse to next twist velocities

  const Vector3 contact_tang_unit = PhysicsUtils::TransformVectorToWorldFrame(
      contact_tang_unit_body, cur_kin.pose.orientation);

  kin_with_collision.twist.linear +=
      contact_tang_unit * friction_mag * mass_inv;

  kin_with_collision.twist.angular +=
      inertia_inv * r_contact.cross(contact_tang_unit_body) * friction_mag;

  // Step 5 - Zero out next accels during collision response to prevent
  //          cancelling out impulse response

  kin_with_collision.accels.linear = Vector3::Zero();
  kin_with_collision.accels.angular = Vector3::Zero();

  // Step 6 - Calculate next position/orientation from collision position

  integrate_pose();

  return kin_with_collision;
}

}  // namespace projectairsim
}  // namespace microsoft

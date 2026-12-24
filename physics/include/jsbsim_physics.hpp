// Copyright (C) IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#ifndef PHYSICS_INCLUDE_JSBSIM_PHYSICS_HPP_
#define PHYSICS_INCLUDE_JSBSIM_PHYSICS_HPP_

#include <vector>

#include "base_physics.hpp"
#include "core_sim/actor/robot.hpp"
#include "core_sim/environment.hpp"
#include "core_sim/math_utils.hpp"
#include "core_sim/physics_common_types.hpp"



namespace microsoft {
namespace projectairsim {

// -----------------------------------------------------------------------------
// class JSBSimPhysicsBody

class JSBSimPhysicsBody : public BasePhysicsBody {
 public:
  JSBSimPhysicsBody() {}
  explicit JSBSimPhysicsBody(const Robot& robot);
  ~JSBSimPhysicsBody() override {}

  void InitializeJSBSimPhysicsBody(const Robot& robot);
  double GetJSBSimDtSec() const { return jsbsim_dt_sec_; }

  // Aggregate all externally applied wrenches on body CG into wrench_
  void CalculateExternalWrench() override;

  void ReadRobotData();
  void WriteRobotData(const Kinematics& kinematics,
                      TimeNano external_time_stamp = -1);

  bool IsLandingCollision();
  bool NeedsCollisionResponse(const Kinematics& next_kin);

  // True once JSBSim produced a non-physical state. The body is then frozen
  // at its last valid pose and JSBSim is no longer stepped.
  bool HasDivergedState() const { return state_diverged_; }

 protected:
  friend class JSBSimPhysicsModel;

  Robot sim_robot_;

  Vector3 env_gravity_;
  float env_air_density_;
  Vector3 env_wind_velocity_;
  std::vector<DragFace> drag_faces_;
  std::vector<std::reference_wrapper<const Link>> lift_drag_links_;
  std::unordered_map<std::string, const float*> lift_drag_control_angles_;
  std::vector<const WrenchPoint*> external_wrench_points_;

  CollisionInfo collision_info_;  

  static constexpr float kGroundCollisionAxisTol = 0.01f;
  // NED normal of the steepest slope treated as ground (45 deg)
  static constexpr float kMaxGroundSlopeNormalZ = -0.7071f;
  // How far a surface may be from JSBSim's ground and still be that ground
  static constexpr float kGroundHeightTolerance = 0.5f;

 private:
  void EnsureJSBSimInitialized();
  void InitializeJSBSim();
  bool IsTakeoffCommandActive() const;
  void SyncJSBSimStateToKinematics(const Kinematics& kinematics);
  // Takes mass and inertia from JSBSim, which owns them (they change with fuel)
  void UpdateMassPropertiesFromModel();
  bool IsModelTouchingGround() const;
  // Whether JSBSim's ground reactions hold the vehicle on the surface that was
  // hit. False for models without contacts and for roofs and other objects that
  // JSBSim's ground does not include.
  bool IsHitOnModelGround() const;
  Kinematics GetKinematicsFromModel();
  Vector3 GetModelAngularAcceleration();
  Vector3 GetModelLinearAcceleration();
  Vector3 GetModelAngularVelocity();
  Vector3 GetModelLinearVelocity();
  Quaternion GetModelOrientation();
  Vector3 GetModelPosition();
  Vector3 GetModelCoordinates();
  void SetJSBSimAltitudeGrounded(float delta_altitude);
  // Empty when JSBSim's state is usable, otherwise why it is not.
  std::string CheckModelState() const;
  void MarkStateDiverged(const std::string& reason);
  Kinematics GetFrozenKinematics() const;

  Vector3d home_geopoint_ned_;
  Vector3 home_geopoint_;
  std::shared_ptr<JSBSim::FGFDMExec> model_;
  double jsbsim_dt_sec_ = kDefaultJSBSimDtSec;
  bool jsbsim_initialized_ = false;
  bool state_diverged_ = false;
};

// -----------------------------------------------------------------------------
// class JSBSimPhysicsModel

class JSBSimPhysicsModel {
 public:
  JSBSimPhysicsModel() {}
  ~JSBSimPhysicsModel() {}

  void SetWrenchesOnPhysicsBody(std::shared_ptr<BasePhysicsBody> body);

  void StepPhysicsBody(TimeNano dt_nanos,
                       std::shared_ptr<BasePhysicsBody> body);

  Kinematics CalcNextKinematicsGrounded(const Vector3& position,
                                        const Quaternion& orientation);

  Kinematics CalcNextKinematicsNoCollision(
      TimeNano dt_nanos, std::shared_ptr<JSBSimPhysicsBody>& fp_body);

  Kinematics CalcNextKinematicsWithCollision(
      TimeSec dt_sec, std::shared_ptr<JSBSimPhysicsBody>& fp_body);

 protected:
  static constexpr float kDragMinVelocity = 0.1f;
};

}  // namespace projectairsim
}  // namespace microsoft

#endif  // PHYSICS_INCLUDE_JSBSIM_PHYSICS_HPP_

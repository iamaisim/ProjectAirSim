// Copyright (C) 2026 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#include "vehicle_collision.hpp"

#include <algorithm>
#include <cmath>

#include "core_sim/physics_common_utils.hpp"

namespace microsoft {
namespace projectairsim {

namespace {

// One vehicle at the moment of contact, in the world frame
struct ContactBody {
  ContactBody(const CollisionBodyState& state, const Vector3& position,
              const Vector3& impact_point)
      : mass_inv(state.properties.mass_inv), arm(impact_point - position) {
    const auto& kinematics = state.kinematics;
    const Matrix3x3 rotation = kinematics.pose.orientation.toRotationMatrix();
    inertia_inv =
        rotation * state.properties.inertia_inv * rotation.transpose();
    const Vector3 angular_velocity = rotation * kinematics.twist.angular;
    contact_velocity =
        kinematics.twist.linear + angular_velocity.cross(arm);
  }

  // Maps an impulse at the contact to the change of the contact's velocity
  Matrix3x3 GetResponse() const {
    Matrix3x3 arm_cross;
    arm_cross << 0.0f, -arm.z(), arm.y(),  //
        arm.z(), 0.0f, -arm.x(),           //
        -arm.y(), arm.x(), 0.0f;
    return mass_inv * Matrix3x3::Identity() -
           arm_cross * inertia_inv * arm_cross;
  }

  float mass_inv;
  Vector3 arm;
  Matrix3x3 inertia_inv;
  Vector3 contact_velocity;
};

}  // namespace

bool CanExchangeCollisionImpulse(const Robot& robot_a, const Robot& robot_b) {
  return robot_a.GetCollisionBodyState().properties.mass_inv > 0.0f &&
         robot_b.GetCollisionBodyState().properties.mass_inv > 0.0f;
}

void ExchangeCollisionImpulse(Robot& robot_a, Robot& robot_b,
                              const Vector3& normal_a,
                              const Vector3& impact_point,
                              const Vector3& position_a,
                              const Vector3& position_b) {
  const CollisionBodyState state_a = robot_a.GetCollisionBodyState();
  const CollisionBodyState state_b = robot_b.GetCollisionBodyState();
  // The velocities do not show the result of a pending impulse yet
  if (state_a.has_pending_impulse || state_b.has_pending_impulse) return;

  const float normal_norm = normal_a.norm();
  if (!std::isfinite(normal_norm) || normal_norm <= 0.0f) return;
  const Vector3 normal = normal_a / normal_norm;

  const ContactBody body_a(state_a, position_a, impact_point);
  const ContactBody body_b(state_b, position_b, impact_point);
  const Vector3 relative_velocity =
      body_a.contact_velocity - body_b.contact_velocity;
  const float normal_speed = relative_velocity.dot(normal);
  if (!(normal_speed < 0.0f)) return;  // separating, or not finite

  const float restitution = 0.5f * (state_a.properties.restitution +
                                    state_b.properties.restitution);
  const float friction =
      0.5f * (state_a.properties.friction + state_b.properties.friction);

  // Solve bounce and friction together: with an off-center contact each of them
  // also changes the velocity in the other's direction. As with fixed objects,
  // friction is the part of the sliding speed that is removed.
  const Matrix3x3 response = body_a.GetResponse() + body_b.GetResponse();
  const Vector3 bounce = normal * (-normal_speed * (1.0f + restitution));
  const Vector3 sliding_velocity = relative_velocity - normal * normal_speed;
  Vector3 impulse =
      response.inverse() *
      (bounce - sliding_velocity * std::clamp(friction, 0.0f, 1.0f));
  if (impulse.dot(normal) < 0.0f) {
    // A contact cannot pull: leave out friction
    impulse = normal * (bounce.dot(normal) / normal.dot(response * normal));
  }
  if (!impulse.allFinite()) return;

  robot_a.SetCollisionImpulse({impulse, body_a.arm, normal, position_a});
  robot_b.SetCollisionImpulse({-impulse, body_b.arm, -normal, position_b});
}

void ApplyCollisionImpulse(const CollisionImpulse& impulse,
                           const CollisionBodyProperties& properties,
                           Kinematics& kinematics) {
  kinematics.twist.linear += impulse.impulse * properties.mass_inv;
  kinematics.twist.angular +=
      properties.inertia_inv *
      PhysicsUtils::TransformVectorToBodyFrame(
          impulse.contact_arm.cross(impulse.impulse),
          kinematics.pose.orientation);

  // The hit was detected late: undo how far the vehicle went into the other one
  const float overlap =
      impulse.normal.dot(impulse.position - kinematics.pose.position);
  if (std::isfinite(overlap) && overlap > 0.0f) {
    kinematics.pose.position += impulse.normal * overlap;
  }
}

}  // namespace projectairsim
}  // namespace microsoft

// Copyright (C) 2026 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.
// Momentum exchange for collisions between two simulated vehicles.

#ifndef PHYSICS_INCLUDE_VEHICLE_COLLISION_HPP_
#define PHYSICS_INCLUDE_VEHICLE_COLLISION_HPP_

#include "core_sim/actor/robot.hpp"
#include "core_sim/physics_common_types.hpp"

namespace microsoft {
namespace projectairsim {

// Whether both vehicles' physics support ExchangeCollisionImpulse(). If not, a
// hit is handled as one with a fixed object.
bool CanExchangeCollisionImpulse(const Robot& robot_a, const Robot& robot_b);

// Queues equal and opposite impulses on two vehicles that touch, for their
// physics to apply on the next step. Call it once per hit, from the thread that
// detects collisions. Does nothing if the vehicles are already separating or an
// earlier impulse has not been applied yet. World frame, NED:
//   normal_a: surface normal of the contact, pointing towards robot_a
//   position_a, position_b: where the vehicles are when they touch
void ExchangeCollisionImpulse(Robot& robot_a, Robot& robot_b,
                              const Vector3& normal_a,
                              const Vector3& impact_point,
                              const Vector3& position_a,
                              const Vector3& position_b);

// Applies a queued impulse to the kinematics of a vehicle
void ApplyCollisionImpulse(const CollisionImpulse& impulse,
                           const CollisionBodyProperties& properties,
                           Kinematics& kinematics);

}  // namespace projectairsim
}  // namespace microsoft

#endif  // PHYSICS_INCLUDE_VEHICLE_COLLISION_HPP_

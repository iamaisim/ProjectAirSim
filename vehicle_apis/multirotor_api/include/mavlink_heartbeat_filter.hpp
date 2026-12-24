// Copyright (C) 2026 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

#ifndef MULTIROTOR_API_INCLUDE_MAVLINK_HEARTBEAT_FILTER_HPP_
#define MULTIROTOR_API_INCLUDE_MAVLINK_HEARTBEAT_FILTER_HPP_

#include <cstdint>

#include "MavLinkMessages.hpp"

namespace microsoft {
namespace projectairsim {

// Whether a HEARTBEAT describes the simulated vehicle's autopilot.
//
// PX4 forwards heartbeats from other components on its MAVLink links, for
// example from a ground station connected to PX4 (MAV_TYPE_GCS with
// MAV_AUTOPILOT_INVALID). Those heartbeats carry no arming state for the
// vehicle: taking their base_mode as the vehicle's would disarm it and zero
// the actuator outputs until PX4's next HIL_ACTUATOR_CONTROLS.
inline bool IsAutopilotHeartbeat(uint8_t type, uint8_t autopilot) {
  return autopilot !=
             static_cast<uint8_t>(mavlinkcom::MAV_AUTOPILOT::MAV_AUTOPILOT_INVALID) &&
         type != static_cast<uint8_t>(mavlinkcom::MAV_TYPE::MAV_TYPE_GCS);
}

}  // namespace projectairsim
}  // namespace microsoft

#endif  // MULTIROTOR_API_INCLUDE_MAVLINK_HEARTBEAT_FILTER_HPP_

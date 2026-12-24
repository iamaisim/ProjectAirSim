// Copyright (C) 2026 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

#include "gtest/gtest.h"
#include "mavlink_heartbeat_filter.hpp"

using microsoft::projectairsim::IsAutopilotHeartbeat;
using mavlinkcom::MAV_AUTOPILOT;
using mavlinkcom::MAV_TYPE;

namespace {
uint8_t Type(MAV_TYPE type) { return static_cast<uint8_t>(type); }
uint8_t Autopilot(MAV_AUTOPILOT autopilot) {
  return static_cast<uint8_t>(autopilot);
}
}  // namespace

TEST(MavLinkHeartbeatFilter, AcceptsPx4VehicleHeartbeats) {
  const auto px4 = Autopilot(MAV_AUTOPILOT::MAV_AUTOPILOT_PX4);
  // PX4 SITL reports GENERIC on the simulator link and the vehicle type on
  // the other links.
  EXPECT_TRUE(IsAutopilotHeartbeat(Type(MAV_TYPE::MAV_TYPE_GENERIC), px4));
  EXPECT_TRUE(IsAutopilotHeartbeat(Type(MAV_TYPE::MAV_TYPE_QUADROTOR), px4));
  EXPECT_TRUE(IsAutopilotHeartbeat(Type(MAV_TYPE::MAV_TYPE_GROUND_ROVER), px4));
}

TEST(MavLinkHeartbeatFilter, IgnoresForwardedGroundStationHeartbeats) {
  // QGroundControl and pymavlink ground stations send this heartbeat with a
  // base_mode of 0; PX4 forwards it to the simulator's offboard link.
  EXPECT_FALSE(IsAutopilotHeartbeat(Type(MAV_TYPE::MAV_TYPE_GCS),
                                    Autopilot(MAV_AUTOPILOT::MAV_AUTOPILOT_INVALID)));
  EXPECT_FALSE(IsAutopilotHeartbeat(Type(MAV_TYPE::MAV_TYPE_GCS),
                                    Autopilot(MAV_AUTOPILOT::MAV_AUTOPILOT_GENERIC)));
}

TEST(MavLinkHeartbeatFilter, IgnoresOtherNonAutopilotComponents) {
  // For example an onboard computer or camera on the vehicle's MAVLink bus.
  EXPECT_FALSE(IsAutopilotHeartbeat(Type(MAV_TYPE::MAV_TYPE_ONBOARD_CONTROLLER),
                                    Autopilot(MAV_AUTOPILOT::MAV_AUTOPILOT_INVALID)));
}

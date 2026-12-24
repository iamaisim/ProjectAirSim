// Copyright (C) 2026 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

#include <stdexcept>

#include "gtest/gtest.h"
#include "mavlink_actuator_output_map.hpp"

using microsoft::projectairsim::MavLinkActuatorOutputMap;
using json = nlohmann::json;

TEST(MavLinkActuatorOutputMap, LegacyEntriesUseListPosition) {
  MavLinkActuatorOutputMap map;
  map.Load(json::parse(R"([
    {"id": "Prop_FR"}, {"id": "Prop_RL", "scale": 2.0}, {"id": "Prop_FL"}
  ])"));

  EXPECT_EQ(map.GetOutputIndex("Prop_FR"), 0);
  EXPECT_EQ(map.GetOutputIndex("Prop_RL"), 1);
  EXPECT_EQ(map.GetOutputIndex("Prop_FL"), 2);
  EXPECT_EQ(map.GetOutputIndex("Prop_FL", 1), -1);
  EXPECT_EQ(map.GetOutputIndex("Unknown"), -1);
  EXPECT_FALSE(map.Contains("Unknown"));
  EXPECT_FLOAT_EQ(map.GetScales()[1], 2.0f);
  EXPECT_FLOAT_EQ(map.GetScales()[0], 1.0f);
}

TEST(MavLinkActuatorOutputMap, DuplicateIdKeepsFirstPosition) {
  MavLinkActuatorOutputMap map;
  map.Load(json::parse(R"([{"id": "A"}, {"id": "B"}, {"id": "A"}])"));
  EXPECT_EQ(map.GetOutputIndex("A"), 0);
  EXPECT_EQ(map.GetOutputIndex("B"), 1);
}

TEST(MavLinkActuatorOutputMap, WheelChannelsMapToExplicitOutputs) {
  MavLinkActuatorOutputMap map;
  map.Load(json::parse(R"([
    {"id": "Wheel_FL", "channels": {"engine": 0, "steering": {"output": 1, "scale": -1.0}}},
    {"id": "Wheel_RL", "channels": {"throttle": 0, "brake": 2}}
  ])"));

  EXPECT_EQ(map.GetOutputIndex("Wheel_FL", 0), 0);
  EXPECT_EQ(map.GetOutputIndex("Wheel_FL", 1), 1);
  EXPECT_EQ(map.GetOutputIndex("Wheel_FL", 2), -1);
  EXPECT_EQ(map.GetOutputIndex("Wheel_RL", 0), 0);
  EXPECT_EQ(map.GetOutputIndex("Wheel_RL", 1), -1);
  EXPECT_EQ(map.GetOutputIndex("Wheel_RL", 2), 2);
  EXPECT_EQ(map.GetOutputIndex("Wheel_RL", 3), -1);
  EXPECT_FLOAT_EQ(map.GetScales()[1], -1.0f);
}

TEST(MavLinkActuatorOutputMap, MixedEntriesKeepLegacyPositions) {
  MavLinkActuatorOutputMap map;
  map.Load(json::parse(R"([
    {"id": "Wheel", "channels": {"engine": 5}}, {"id": "Gimbal_Tilt"}
  ])"));
  EXPECT_EQ(map.GetOutputIndex("Wheel"), 5);
  EXPECT_EQ(map.GetOutputIndex("Gimbal_Tilt"), 1);
}

TEST(MavLinkActuatorOutputMap, RejectsInvalidChannels) {
  MavLinkActuatorOutputMap map;
  EXPECT_THROW(
      map.Load(json::parse(R"([{"id": "W", "channels": {"horn": 0}}])")),
      std::invalid_argument);
  EXPECT_THROW(
      map.Load(json::parse(R"([{"id": "W", "channels": {"engine": 16}}])")),
      std::invalid_argument);
  EXPECT_THROW(map.Load(json::parse(R"([
    {"id": "A", "channels": {"engine": {"output": 0, "scale": 1.0}}},
    {"id": "B", "channels": {"engine": {"output": 0, "scale": -1.0}}}
  ])")),
               std::invalid_argument);
}

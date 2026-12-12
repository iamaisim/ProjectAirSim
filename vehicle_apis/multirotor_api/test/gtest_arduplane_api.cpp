// Copyright (C) 2026 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "arduplane_api.hpp"
#include "gtest/gtest.h"
#include "json.hpp"

using json = nlohmann::json;

namespace microsoft {
namespace projectairsim {

namespace {

// Builds a servo packet the way ArduPilot's SIM_JSON does (little endian).
std::vector<uint8_t> MakeServoPacket(uint16_t magic, int channels,
                                     uint16_t frame_rate, uint32_t frame_count,
                                     uint16_t first_pwm) {
  std::vector<uint8_t> data(8 + 2 * channels);
  auto put16 = [&data](size_t at, uint16_t v) {
    data[at] = static_cast<uint8_t>(v & 0xff);
    data[at + 1] = static_cast<uint8_t>(v >> 8);
  };
  put16(0, magic);
  put16(2, frame_rate);
  put16(4, static_cast<uint16_t>(frame_count & 0xffff));
  put16(6, static_cast<uint16_t>(frame_count >> 16));
  for (int i = 0; i < channels; ++i) {
    put16(8 + 2 * i, static_cast<uint16_t>(first_pwm + i));
  }
  return data;
}

}  // namespace

TEST(ArduPlaneApi, ParsesSixteenAndThirtyTwoChannelServoPackets) {
  ArduPlaneApi::ServoPacket packet;

  const auto p16 = MakeServoPacket(18458, 16, 400, 70000, 1100);
  ASSERT_TRUE(ArduPlaneApi::ParseServoPacket(p16.data(), p16.size(), packet));
  EXPECT_EQ(packet.channel_count, 16);
  EXPECT_EQ(packet.frame_rate, 400);
  EXPECT_EQ(packet.frame_count, 70000u);
  EXPECT_EQ(packet.pwm[0], 1100);
  EXPECT_EQ(packet.pwm[15], 1115);

  const auto p32 = MakeServoPacket(29569, 32, 1000, 5, 1200);
  ASSERT_TRUE(ArduPlaneApi::ParseServoPacket(p32.data(), p32.size(), packet));
  EXPECT_EQ(packet.channel_count, 32);
  EXPECT_EQ(packet.pwm[31], 1231);
}

TEST(ArduPlaneApi, RejectsPacketsWithWrongMagicOrSize) {
  ArduPlaneApi::ServoPacket packet;

  const auto bad_magic = MakeServoPacket(12345, 16, 400, 1, 1500);
  EXPECT_FALSE(ArduPlaneApi::ParseServoPacket(bad_magic.data(),
                                              bad_magic.size(), packet));

  // A 16-channel magic on a 32-channel sized packet is not a valid packet.
  const auto mismatch = MakeServoPacket(18458, 32, 400, 1, 1500);
  EXPECT_FALSE(
      ArduPlaneApi::ParseServoPacket(mismatch.data(), mismatch.size(), packet));

  auto truncated = MakeServoPacket(18458, 16, 400, 1, 1500);
  truncated.pop_back();
  EXPECT_FALSE(ArduPlaneApi::ParseServoPacket(truncated.data(),
                                              truncated.size(), packet));
  EXPECT_FALSE(ArduPlaneApi::ParseServoPacket(nullptr, 40, packet));
}

TEST(ArduPlaneApi, NormalizesSurfaceAndThrottleOutputs) {
  ArduPlaneApi::OutputMapping surface;
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(1500, surface), 0.0f);
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(2000, surface), 1.0f);
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(1250, surface), -0.5f);
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(2400, surface), 1.0f);  // clamped

  surface.scale = -1.0f;
  surface.trim_pwm = 1600.0f;
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(1850, surface), -0.5f);

  ArduPlaneApi::OutputMapping throttle;
  throttle.kind = ArduPlaneApi::OutputKind::kThrottle;
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(1000, throttle), 0.0f);
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(1750, throttle), 0.75f);
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(900, throttle), 0.0f);  // clamped

  // ArduPilot sends 0 for outputs that are not active yet; that must not turn
  // into full negative deflection.
  ArduPlaneApi::OutputMapping plain;
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(0, plain), 0.0f);
  EXPECT_FLOAT_EQ(ArduPlaneApi::NormalizePwm(0, throttle), 0.0f);
}

TEST(ArduPlaneApi, StateMessageIsOneJsonLineWithTheFieldsArduPilotRequires) {
  ArduPlaneApi::VehicleState state;
  state.timestamp_sec = 12.5;
  state.gyro = Vector3(0.1f, -0.2f, 0.3f);
  state.accel_body = Vector3(0.0f, 0.0f, -9.80665f);
  state.position = Vector3(10.0f, -20.0f, -100.0f);
  state.velocity = Vector3(25.0f, 0.5f, -1.0f);
  state.orientation = Quaternion(0.5f, 0.5f, -0.5f, 0.5f);
  state.airspeed = 25.0f;

  const std::string message = ArduPlaneApi::BuildStateJson(state);

  // SIM_JSON looks for a message that starts and ends with a newline.
  ASSERT_GE(message.size(), 4u);
  EXPECT_EQ(message.front(), '\n');
  EXPECT_EQ(message.back(), '\n');
  EXPECT_EQ(message.find('\n', 1), message.size() - 1);

  const json parsed = json::parse(message);
  EXPECT_DOUBLE_EQ(parsed["timestamp"].get<double>(), 12.5);
  EXPECT_NEAR(parsed["imu"]["gyro"][1].get<double>(), -0.2, 1e-6);
  EXPECT_NEAR(parsed["imu"]["accel_body"][2].get<double>(), -9.80665, 1e-5);
  EXPECT_NEAR(parsed["position"][2].get<double>(), -100.0, 1e-3);
  EXPECT_NEAR(parsed["velocity"][0].get<double>(), 25.0, 1e-3);
  EXPECT_NEAR(parsed["airspeed"].get<double>(), 25.0, 1e-3);
  // ArduPilot expects the quaternion as w, x, y, z.
  ASSERT_EQ(parsed["quaternion"].size(), 4u);
  EXPECT_NEAR(parsed["quaternion"][0].get<double>(), 0.5, 1e-6);
  EXPECT_NEAR(parsed["quaternion"][2].get<double>(), -0.5, 1e-6);
}

TEST(ArduPlaneApi, ActuatorOrderMapsServoNumbersTypesAndDefaults) {
  const json controller = {
      {"type", "arduplane-api"},
      {"arduplane-settings",
       {{"actuator-order",
         json::array(
             {json{{"id", "Elevon_L"}},
              json{{"id", "Elevon_R"}, {"scale", -1.0}},
              json{{"id", "Throttle"}, {"channel", 3}, {"type", "throttle"}},
              json{{"id", "Flap"}, {"channel", 9}, {"trim-pwm", 1400}}})}}}};

  const auto outputs = ArduPlaneApi::ParseActuatorOrder(controller.dump());

  ASSERT_EQ(outputs.size(), 4u);
  EXPECT_EQ(outputs[0].actuator_id, "Elevon_L");
  EXPECT_EQ(outputs[0].channel, 0);  // defaults to its position: SERVO1
  EXPECT_EQ(outputs[0].kind, ArduPlaneApi::OutputKind::kSurface);
  EXPECT_FLOAT_EQ(outputs[1].scale, -1.0f);
  EXPECT_EQ(outputs[1].channel, 1);
  EXPECT_EQ(outputs[2].channel, 2);  // SERVO3
  EXPECT_EQ(outputs[2].kind, ArduPlaneApi::OutputKind::kThrottle);
  EXPECT_EQ(outputs[3].channel, 8);
  EXPECT_FLOAT_EQ(outputs[3].trim_pwm, 1400.0f);
}

TEST(ArduPlaneApi, ActuatorOrderRejectsUnknownTypeAndBadChannel) {
  const json bad_type = {
      {"arduplane-settings",
       {{"actuator-order",
         json::array({json{{"id", "A"}, {"type", "rotor"}}})}}}};
  EXPECT_THROW(ArduPlaneApi::ParseActuatorOrder(bad_type.dump()),
               std::invalid_argument);

  const json bad_channel = {
      {"arduplane-settings",
       {{"actuator-order",
         json::array({json{{"id", "A"}, {"channel", 33}}})}}}};
  EXPECT_THROW(ArduPlaneApi::ParseActuatorOrder(bad_channel.dump()),
               std::invalid_argument);
}

}  // namespace projectairsim
}  // namespace microsoft

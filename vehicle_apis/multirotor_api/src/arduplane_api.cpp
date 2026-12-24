// Copyright (C) 2026 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#include "arduplane_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#include "FGFDMExec.h"  // JSBSim
#include "core_sim/clock.hpp"
#include "core_sim/environment.hpp"
#include "core_sim/error.hpp"
#include "json.hpp"

namespace microsoft {
namespace projectairsim {

namespace {

// libraries/SITL/SIM_JSON.h
constexpr uint16_t kServoMagic16 = 18458;
constexpr uint16_t kServoMagic32 = 29569;
constexpr size_t kServoHeaderSize = 8;  // magic, frame_rate, frame_count
constexpr size_t kServoPacketSize16 = kServoHeaderSize + 16 * sizeof(uint16_t);
constexpr size_t kServoPacketSize32 = kServoHeaderSize + 32 * sizeof(uint16_t);
constexpr float kStandardGravity = 9.80665f;
constexpr double kFeetToMeters = 0.3048;

uint16_t ReadU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t ReadU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

// -----------------------------------------------------------------------------
// class ArduPlaneApi

ArduPlaneApi::ArduPlaneApi(const Robot& robot, TransformTree* ptransformtree)
    : sim_robot_(robot) {
  static_cast<void>(ptransformtree);
  LoadSettings(robot);
}

ArduPlaneApi::~ArduPlaneApi() { CloseSocket(); }

std::vector<ArduPlaneApi::OutputMapping> ArduPlaneApi::ParseActuatorOrder(
    const std::string& controller_settings) {
  const json settings = json::parse(controller_settings);
  const json& api_settings = settings.value("arduplane-settings", "{ }"_json);
  const json& order = api_settings.value("actuator-order", "[ ]"_json);

  std::vector<OutputMapping> outputs;
  int position = 0;
  for (const auto& entry : order) {
    OutputMapping mapping;
    mapping.actuator_id = entry.value("id", "");
    // "channel" is the ArduPilot SERVOn number; it defaults to the position in
    // the list so a plain ordered list behaves like the other controllers.
    mapping.channel = entry.value("channel", position + 1) - 1;
    const std::string kind = entry.value("type", "surface");
    if (kind == "throttle") {
      mapping.kind = OutputKind::kThrottle;
    } else if (kind == "surface") {
      mapping.kind = OutputKind::kSurface;
    } else {
      throw std::invalid_argument(
          "arduplane-settings: unknown actuator type '" + kind +
          "' (expected surface or throttle)");
    }
    mapping.scale = entry.value("scale", 1.0f);
    mapping.trim_pwm = entry.value("trim-pwm", 1500.0f);
    if (mapping.channel < 0 || mapping.channel >= 32) {
      throw std::invalid_argument(
          "arduplane-settings: actuator channel must be between 1 and 32");
    }
    outputs.push_back(mapping);
    position++;
  }
  return outputs;
}

void ArduPlaneApi::LoadSettings(const Robot& robot) {
  const std::string controller_settings = robot.GetControllerSettings();
  outputs_ = ParseActuatorOrder(controller_settings);
  control_outputs_.assign(outputs_.size(), 0.0f);
  for (size_t i = 0; i < outputs_.size(); ++i) {
    actuator_id_to_output_idx_map_.insert(
        {outputs_[i].actuator_id, static_cast<int>(i)});
  }

  const json settings = json::parse(controller_settings);
  const json& api_settings = settings.value("arduplane-settings", "{ }"_json);
  local_host_ip_ = api_settings.value("local-host-ip", local_host_ip_);
  local_host_udp_port_ =
      api_settings.value("local-host-udp-port", local_host_udp_port_);
  lock_step_ = api_settings.value("lock-step", lock_step_);
  lock_step_timeout_ms_ =
      api_settings.value("lock-step-timeout-ms", lock_step_timeout_ms_);
}

void ArduPlaneApi::FindSensors() {
  imu_sensor_ = nullptr;
  for (const auto& sensor_ref : sim_robot_.GetSensors()) {
    Sensor& sensor = sensor_ref.get();
    if (sensor.IsEnabled() && sensor.GetType() == SensorType::kImu) {
      imu_sensor_ = static_cast<Imu*>(&sensor);
      break;
    }
  }
  if (imu_sensor_ == nullptr) {
    throw Error(
        "ArduPlaneApi: IMU sensor is required but not specified in sensor "
        "configuration");
  }
}

//---------------------------------------------------------------------------
// IController overrides

void ArduPlaneApi::BeginUpdate() {
  Reset();
  FindSensors();
  OpenSocket();
}

void ArduPlaneApi::EndUpdate() { CloseSocket(); }

void ArduPlaneApi::Reset() {
  std::lock_guard<std::mutex> lock(control_outputs_mutex_);
  std::fill(control_outputs_.begin(), control_outputs_.end(), 0.0f);
  connected_ = false;
  in_step_ = false;
  waiting_for_servos_ = false;
  last_frame_count_ = 0;
}

void ArduPlaneApi::SetKinematics(const Kinematics* kinematics) {
  kinematics_ = kinematics;
}

void ArduPlaneApi::Update() {
  if (udp_socket_ == nullptr || imu_sensor_ == nullptr ||
      kinematics_ == nullptr) {
    return;
  }

  // ArduPilot answers every state message with the servo outputs for the next
  // step. In lock-step the simulation waits for that answer, so the autopilot
  // and the physics advance together even when one of them runs slowly.
  const bool wait = lock_step_ && in_step_ && waiting_for_servos_;
  bool received = ReceiveServos(wait ? lock_step_timeout_ms_ : 0);
  while (ReceiveServos(0)) {
    received = true;  // drain the queue, keep the newest packet
  }
  if (received) {
    waiting_for_servos_ = false;
    in_step_ = true;
  }

  const auto now = std::chrono::steady_clock::now();
  if (in_step_ && now - last_packet_time_ >
                      std::chrono::milliseconds(connection_timeout_ms_)) {
    // The autopilot went quiet (stopped, restarting, or a lost packet). Stop
    // waiting for it so the simulation keeps running, release the controls,
    // but keep sending the state: ArduPilot only sends servo outputs in reply
    // to a state message, so going silent here would stall both sides.
    GetLogger().LogWarning(kName,
                           "No servo data from ArduPilot for %u ms; "
                           "continuing without lock-step until it "
                           "answers again.",
                           connection_timeout_ms_);
    in_step_ = false;
    waiting_for_servos_ = false;
    std::lock_guard<std::mutex> lock(control_outputs_mutex_);
    std::fill(control_outputs_.begin(), control_outputs_.end(), 0.0f);
  }

  if (connected_) {
    SendState();
    waiting_for_servos_ = true;
  }
}

int ArduPlaneApi::GetControlSignalIndex(const std::string& actuator_id) {
  const auto it = actuator_id_to_output_idx_map_.find(actuator_id);
  return it == actuator_id_to_output_idx_map_.end() ? -1 : it->second;
}

void ArduPlaneApi::GetControlSignalSnapshot(
    std::vector<float>& control_signals) {
  std::lock_guard<std::mutex> lock(control_outputs_mutex_);
  control_signals.assign(control_outputs_.begin(), control_outputs_.end());
}

std::vector<float> ArduPlaneApi::GetControlSignals(int signal_index) {
  std::lock_guard<std::mutex> lock(control_outputs_mutex_);
  if (signal_index < 0 ||
      signal_index >= static_cast<int>(control_outputs_.size())) {
    return {0.0f};
  }
  return {control_outputs_[signal_index]};
}

std::vector<float> ArduPlaneApi::GetControlSignals(
    const std::string& actuator_id) {
  return GetControlSignals(GetControlSignalIndex(actuator_id));
}

const IController::GimbalState& ArduPlaneApi::GetGimbalSignal(
    const std::string& /*gimbal_id*/) {
  return gimbal_state_;
}

//---------------------------------------------------------------------------
// Protocol helpers

bool ArduPlaneApi::ParseServoPacket(const uint8_t* data, size_t size,
                                    ServoPacket& packet) {
  if (data == nullptr || size < kServoPacketSize16) {
    return false;
  }
  const uint16_t magic = ReadU16(data);
  int channels = 0;
  if (magic == kServoMagic16 && size == kServoPacketSize16) {
    channels = 16;
  } else if (magic == kServoMagic32 && size == kServoPacketSize32) {
    channels = 32;
  } else {
    return false;
  }
  packet.frame_rate = ReadU16(data + 2);
  packet.frame_count = ReadU32(data + 4);
  packet.channel_count = channels;
  for (int i = 0; i < channels; ++i) {
    packet.pwm[i] = ReadU16(data + kServoHeaderSize + 2 * i);
  }
  return true;
}

float ArduPlaneApi::NormalizePwm(uint16_t pwm, const OutputMapping& mapping) {
  // ArduPilot reports 0 for an output that is disabled or not yet initialised.
  if (pwm == 0) {
    return 0.0f;
  }
  float value;
  if (mapping.kind == OutputKind::kThrottle) {
    value =
        std::clamp((static_cast<float>(pwm) - 1000.0f) / 1000.0f, 0.0f, 1.0f);
  } else {
    value = std::clamp((static_cast<float>(pwm) - mapping.trim_pwm) / 500.0f,
                       -1.0f, 1.0f);
  }
  return value * mapping.scale;
}

std::string ArduPlaneApi::BuildStateJson(const VehicleState& state) {
  std::ostringstream buf;
  buf << std::fixed;
  buf << "\n{\"timestamp\":" << std::setprecision(6) << state.timestamp_sec
      << ",\"imu\":{\"gyro\":[" << std::setprecision(7) << state.gyro.x() << ","
      << state.gyro.y() << "," << state.gyro.z() << "],\"accel_body\":["
      << state.accel_body.x() << "," << state.accel_body.y() << ","
      << state.accel_body.z() << "]}"
      << ",\"position\":[" << std::setprecision(4) << state.position.x() << ","
      << state.position.y() << "," << state.position.z() << "]"
      << ",\"quaternion\":[" << std::setprecision(7) << state.orientation.w()
      << "," << state.orientation.x() << "," << state.orientation.y() << ","
      << state.orientation.z() << "]"
      << ",\"velocity\":[" << std::setprecision(4) << state.velocity.x() << ","
      << state.velocity.y() << "," << state.velocity.z() << "]"
      << ",\"airspeed\":" << state.airspeed << "}\n";
  return buf.str();
}

//---------------------------------------------------------------------------
// Connection

void ArduPlaneApi::OpenSocket() {
  CloseSocket();
  udp_socket_ = std::make_unique<mavlinkcom::UdpSocket>();
  // bind() throws when the port is taken, e.g. by a second robot with the same
  // settings; the error names the address.
  udp_socket_->bind(local_host_ip_, local_host_udp_port_);

  GetLogger().LogTrace(kName,
                       "Waiting for ArduPilot SITL (JSON model) on UDP %s:%d",
                       local_host_ip_.c_str(), local_host_udp_port_);
}

void ArduPlaneApi::CloseSocket() {
  if (udp_socket_ != nullptr) {
    udp_socket_->close();
    udp_socket_.reset();
  }
  connected_ = false;
  in_step_ = false;
}

bool ArduPlaneApi::ReceiveServos(uint32_t timeout_ms) {
  uint8_t buffer[kServoPacketSize32 + 8];
  const int size = udp_socket_->recv(buffer, sizeof(buffer), timeout_ms);
  // The socket reports a failure (such as the peer's port being closed) as an
  // error code, which is always larger than a datagram this buffer can hold.
  if (size <= 0 || size > static_cast<int>(sizeof(buffer))) {
    return false;
  }
  ServoPacket packet;
  if (!ParseServoPacket(buffer, static_cast<size_t>(size), packet)) {
    GetLogger().LogWarning(kName,
                           "Ignored a %d byte packet that is not an "
                           "ArduPilot JSON servo packet.",
                           size);
    return false;
  }

  udp_socket_->last_recv_address(peer_ip_, peer_port_);
  if (!connected_) {
    GetLogger().LogTrace(kName, "ArduPilot SITL connected from %s:%d",
                         peer_ip_.c_str(), static_cast<int>(peer_port_));
  }
  connected_ = true;
  last_packet_time_ = std::chrono::steady_clock::now();
  last_frame_count_ = packet.frame_count;
  ApplyServos(packet);
  return true;
}

void ArduPlaneApi::ApplyServos(const ServoPacket& packet) {
  std::lock_guard<std::mutex> lock(control_outputs_mutex_);
  for (size_t i = 0; i < outputs_.size(); ++i) {
    const auto& mapping = outputs_[i];
    control_outputs_[i] =
        mapping.channel < packet.channel_count
            ? NormalizePwm(packet.pwm[mapping.channel], mapping)
            : 0.0f;
  }
}

void ArduPlaneApi::SendState() {
  VehicleState state;
  state.timestamp_sec =
      static_cast<double>(SimClock::Get()->NowSimMicros()) * 1e-6;

  const ImuMessage& imu = imu_sensor_->getOutput();
  state.gyro = imu.GetAngularVelocity();
  state.accel_body = imu.GetLinearAcceleration();
  // Before the first IMU sample the output is all zeros, which the autopilot
  // would read as free fall; report a level vehicle at rest instead.
  if (state.accel_body.squaredNorm() < 1e-6f) {
    state.accel_body = Vector3(0.0f, 0.0f, -kStandardGravity);
  }

  state.position = kinematics_->pose.position;
  state.velocity = kinematics_->twist.linear;
  state.orientation = kinematics_->pose.orientation;
  // JSBSim knows the airspeed including gusts; other physics only have the
  // steady scene wind.
  const auto jsbsim_model = sim_robot_.GetJSBSimModel();
  state.airspeed = jsbsim_model != nullptr
                       ? static_cast<float>(jsbsim_model->GetPropertyValue(
                                                "velocities/vtrue-fps") *
                                            kFeetToMeters)
                       : (state.velocity - Environment::wind_velocity).norm();

  const std::string message = BuildStateJson(state);
  udp_socket_->sendto(message.c_str(), message.length(), peer_ip_, peer_port_);
}

}  // namespace projectairsim
}  // namespace microsoft

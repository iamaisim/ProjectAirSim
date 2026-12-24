// Copyright (C) 2026 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#ifndef MULTIROTOR_API_INCLUDE_ARDUPLANE_API_HPP_
#define MULTIROTOR_API_INCLUDE_ARDUPLANE_API_HPP_

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "UdpSocket.hpp"
#include "core_sim/actor/robot.hpp"
#include "core_sim/runtime_components.hpp"
#include "core_sim/sensors/imu.hpp"
#include "core_sim/transforms/transform_tree.hpp"

namespace microsoft {
namespace projectairsim {

// ArduPlaneApi connects a robot to ArduPilot SITL through ArduPilot's JSON
// simulator interface (libraries/SITL/SIM_JSON): ArduPilot sends a binary
// servo packet with 16 or 32 PWM outputs, the simulator answers with the
// vehicle state as one line of JSON. The interface carries no vehicle-specific
// data, so it serves ArduPlane (and any other ArduPilot vehicle whose outputs
// are mapped to actuators in the robot config).
class ArduPlaneApi : public IController {
 public:
  // How a PWM output is turned into the normalised actuator command.
  enum class OutputKind {
    kSurface,   // 1000..2000 us -> -1..+1 about the trim value
    kThrottle,  // 1000..2000 us ->  0..+1
  };

  struct OutputMapping {
    std::string actuator_id;
    int channel = 0;  // zero-based index into the ArduPilot servo outputs
    OutputKind kind = OutputKind::kSurface;
    float scale = 1.0f;
    float trim_pwm = 1500.0f;
  };

  struct ServoPacket {
    uint16_t frame_rate = 0;
    uint32_t frame_count = 0;
    int channel_count = 0;
    uint16_t pwm[32] = {};
  };

  struct VehicleState {
    double timestamp_sec = 0.0;
    Vector3 gyro = Vector3::Zero();        // body frame, rad/s
    Vector3 accel_body = Vector3::Zero();  // specific force, m/s^2
    Vector3 position = Vector3::Zero();    // NED from the scene origin, m
    Vector3 velocity = Vector3::Zero();    // NED, m/s
    Quaternion orientation = Quaternion::Identity();
    float airspeed = 0.0f;  // true airspeed, m/s
  };

  ArduPlaneApi() {}
  ArduPlaneApi(const Robot& robot, TransformTree* ptransformtree);
  ~ArduPlaneApi() override;

  //---------------------------------------------------------------------------
  // IController overrides

  void BeginUpdate() override;
  void EndUpdate() override;
  void Reset() override;
  void SetKinematics(const Kinematics* kinematics) override;
  void Update() override;
  int GetControlSignalIndex(const std::string& actuator_id) override;
  void GetControlSignalSnapshot(std::vector<float>& control_signals) override;
  std::vector<float> GetControlSignals(int signal_index) override;
  std::vector<float> GetControlSignals(const std::string& actuator_id) override;
  const GimbalState& GetGimbalSignal(const std::string& gimbal_id) override;

  //---------------------------------------------------------------------------
  // Protocol helpers, free of sockets so they can be unit tested

  // Decodes a 16- or 32-channel servo packet. Returns false for anything else.
  static bool ParseServoPacket(const uint8_t* data, size_t size,
                               ServoPacket& packet);

  static float NormalizePwm(uint16_t pwm, const OutputMapping& mapping);

  static std::string BuildStateJson(const VehicleState& state);

  static std::vector<OutputMapping> ParseActuatorOrder(
      const std::string& controller_settings);

 private:
  void LoadSettings(const Robot& robot);
  void FindSensors();
  void OpenSocket();
  void CloseSocket();
  bool ReceiveServos(uint32_t timeout_ms);
  void ApplyServos(const ServoPacket& packet);
  void SendState();
  Logger GetLogger() const { return sim_robot_.GetLogger(); }

 private:
  static constexpr const char* kName = "ArduPlaneApi";

  Robot sim_robot_;
  const Kinematics* kinematics_ = nullptr;
  Imu* imu_sensor_ = nullptr;

  std::vector<OutputMapping> outputs_;
  std::unordered_map<std::string, int> actuator_id_to_output_idx_map_;
  std::vector<float> control_outputs_;
  std::mutex control_outputs_mutex_;
  GimbalState gimbal_state_{};

  std::string local_host_ip_ = "0.0.0.0";
  int local_host_udp_port_ = 9002;
  bool lock_step_ = true;
  uint32_t lock_step_timeout_ms_ = 100;
  uint32_t connection_timeout_ms_ = 2000;

  std::unique_ptr<mavlinkcom::UdpSocket> udp_socket_;
  std::string peer_ip_;
  uint16_t peer_port_ = 0;
  bool connected_ = false;  // a peer address is known
  bool in_step_ = false;    // servo packets are arriving in answer to the state
  bool waiting_for_servos_ = false;
  uint32_t last_frame_count_ = 0;
  std::chrono::steady_clock::time_point last_packet_time_{};
};

}  // namespace projectairsim
}  // namespace microsoft

#endif  // MULTIROTOR_API_INCLUDE_ARDUPLANE_API_HPP_

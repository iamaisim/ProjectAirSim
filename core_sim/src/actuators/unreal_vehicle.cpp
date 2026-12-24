// Copyright (C) 2026 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#include "core_sim/actuators/unreal_vehicle.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include "actuator_impl.hpp"
#include "constant.hpp"
#include "core_sim/error.hpp"
#include "core_sim/json_utils.hpp"
#include "core_sim/logger.hpp"
#include "json.hpp"

namespace microsoft {
namespace projectairsim {

using json = nlohmann::json;

class UnrealVehicleActuator::Loader {
 public:
  explicit Loader(UnrealVehicleActuator::Impl& impl) : impl_(impl) {}

  void Load(const json& json);

 private:
  UnrealVehicleActuator::Impl& impl_;
};

class UnrealVehicleActuator::Impl : public ActuatorImpl {
 public:
  Impl(const std::string& id, bool is_enabled, const std::string& parent_link,
       const std::string& child_link, const Logger& logger,
       const TopicManager& topic_manager, const std::string& parent_topic_path,
       const ServiceManager& service_manager, const StateManager& state_manager)
      : ActuatorImpl(ActuatorType::kUnrealVehicle, id, is_enabled, parent_link,
                     child_link, Constant::Component::unreal_vehicle_actuator,
                     logger, topic_manager, parent_topic_path, service_manager,
                     state_manager),
        loader_(*this) {
    SetTopicPath();
  }

  void Load(ConfigJson config_json) { loader_.Load(config_json); }

  void OnBeginUpdate() override {}
  void OnEndUpdate() override {}

  int GetParameterIndex() const { return parameter_index_; }
  int GetControlSignalIndex() const { return control_signal_index_; }
  float GetControlSignal() const { return control_signal_.load(); }
  float GetMaxSpeed() const { return max_speed_; }

  float UpdateSpeedThrottle(float forward_speed, float dt_sec) {
    constexpr float kStopSpeed = 0.05f;  // Slower targets mean "stop", m/s
    constexpr float kHoldSpeed = 0.5f;   // The vehicle holds itself below it
    constexpr float kP = 0.15f;          // Throttle per m/s of error
    constexpr float kI = 0.05f;          // Throttle per m of error
    constexpr float kMaxIntegral = 0.5f;
    constexpr float kMinStopBrake = 0.15f;

    const float target =
        std::clamp(control_signal_.load(), -1.0f, 1.0f) * max_speed_;
    const float direction = target < 0.0f ? -1.0f : 1.0f;
    if (std::abs(target) < kStopSpeed) {
      speed_integral_ = 0.0f;
      if (std::abs(forward_speed) < kHoldSpeed) return 0.0f;
      const float brake =
          std::clamp(kP * std::abs(forward_speed), kMinStopBrake, 1.0f);
      return forward_speed > 0.0f ? -brake : brake;
    }

    // Start each direction afresh, and do not wind up at full throttle.
    if (speed_integral_ * direction < 0.0f) speed_integral_ = 0.0f;
    const float error = target - forward_speed;
    const float unlimited = kP * error + speed_integral_;
    if (std::abs(unlimited) < 1.0f) {
      const float integral = speed_integral_ + kI * error * dt_sec;
      speed_integral_ = direction * std::clamp(direction * integral, 0.0f,
                                               kMaxIntegral);
    }
    return std::clamp(unlimited, -1.0f, 1.0f);
  }

  void SetControlSignal(float control_signal) {
    if (enabled_) control_signal_.store(control_signal);
  }

  void UpdateLegacyControlSignals(const float* control_signals,
                                  size_t signal_count) {
    if (!enabled_) return;

    if (control_signal_index_ >= static_cast<int>(signal_count)) {
      logger_.LogError(
          name_,
          "[%s] Controller returned %d signals, but Unreal vehicle actuator "
          "requires control signal index %d.",
          id_.c_str(), static_cast<int>(signal_count),
          control_signal_index_);
      throw Error(
          "Unreal vehicle actuator control signal index is out of range.");
    }

    SetControlSignal(control_signals[control_signal_index_]);
  }

 private:
  friend class UnrealVehicleActuator::Loader;

  UnrealVehicleActuator::Loader loader_;
  int parameter_index_ = -1;
  int control_signal_index_ = 0;
  std::atomic<float> control_signal_{0.0f};
  float max_speed_ = 0.0f;
  float speed_integral_ = 0.0f;  // Used only by the thread that ticks Unreal
};

UnrealVehicleActuator::UnrealVehicleActuator()
    : Actuator(std::shared_ptr<ActuatorImpl>(nullptr)) {}

UnrealVehicleActuator::UnrealVehicleActuator(
    const std::string& id, bool is_enabled, const std::string& parent_link,
    const std::string& child_link, const Logger& logger,
    const TopicManager& topic_manager, const std::string& parent_topic_path,
    const ServiceManager& service_manager, const StateManager& state_manager)
    : Actuator(std::shared_ptr<ActuatorImpl>(new UnrealVehicleActuator::Impl(
          id, is_enabled, parent_link, child_link, logger, topic_manager,
          parent_topic_path, service_manager, state_manager))) {}

void UnrealVehicleActuator::Load(ConfigJson config_json) {
  static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())->Load(config_json);
}

int UnrealVehicleActuator::GetParameterIndex() const {
  return static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->GetParameterIndex();
}

int UnrealVehicleActuator::GetControlSignalIndex() const {
  return static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->GetControlSignalIndex();
}

float UnrealVehicleActuator::GetControlSignal() const {
  return static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->GetControlSignal();
}

float UnrealVehicleActuator::GetMaxSpeed() const {
  return static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())->GetMaxSpeed();
}

float UnrealVehicleActuator::UpdateSpeedThrottle(float forward_speed,
                                                 float dt_sec) {
  return static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->UpdateSpeedThrottle(forward_speed, dt_sec);
}

void UnrealVehicleActuator::UpdateActuatorOutput(
    const ControlSignals& control_signals, const TimeNano /*sim_dt_nanos*/) {
  static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->SetControlSignal(control_signals[0]);
}

void UnrealVehicleActuator::UpdateActuatorOutput(
    std::vector<float>&& control_signals, const TimeNano /*sim_dt_nanos*/) {
  static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->UpdateLegacyControlSignals(control_signals.data(), control_signals.size());
}

void UnrealVehicleActuator::UpdateActuatorOutput(
    std::initializer_list<float> control_signals,
    const TimeNano /*sim_dt_nanos*/) {
  static_cast<UnrealVehicleActuator::Impl*>(pimpl_.get())
      ->UpdateLegacyControlSignals(control_signals.begin(), control_signals.size());
}

void UnrealVehicleActuator::Loader::Load(const json& json) {
  impl_.logger_.LogVerbose(impl_.name_,
                           "[%s] Loading 'unreal-vehicle' actuator.",
                           impl_.id_.c_str());

  const auto settings_json =
      JsonUtils::GetJsonObject(json, Constant::Config::unreal_vehicle_settings);
  impl_.parameter_index_ = JsonUtils::GetInteger(
      settings_json, Constant::Config::parameter_index, -1);
  impl_.control_signal_index_ = JsonUtils::GetInteger(
      settings_json, Constant::Config::control_signal_index, 0);
  impl_.max_speed_ = JsonUtils::GetNumber<float>(
      settings_json, Constant::Config::max_speed, 0.0f);

  if (impl_.parameter_index_ < 0) {
    throw Error(
        "Unreal vehicle actuator parameter index must be non-negative.");
  }
  if (impl_.control_signal_index_ < 0) {
    throw Error(
        "Unreal vehicle actuator control signal index must be non-negative.");
  }
  if (impl_.max_speed_ < 0.0f) {
    throw Error("Unreal vehicle actuator max speed must be non-negative.");
  }

  impl_.is_loaded_ = true;
  impl_.logger_.LogVerbose(
      impl_.name_, "[%s] 'unreal-vehicle' actuator loaded.", impl_.id_.c_str());
}

}  // namespace projectairsim
}  // namespace microsoft

// Copyright (C) 2026 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

#ifndef MULTIROTOR_API_INCLUDE_MAVLINK_ACTUATOR_OUTPUT_MAP_HPP_
#define MULTIROTOR_API_INCLUDE_MAVLINK_ACTUATOR_OUTPUT_MAP_HPP_

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include <json.hpp>

namespace microsoft {
namespace projectairsim {

// Maps Project AirSim actuator channels to PX4 actuator output indices.
//
// Each "actuator-order" entry occupies the PX4 output at its list position and
// drives channel 0 of the actuator, which is the legacy behavior for rotors,
// control surfaces, and tilts. An entry with "channels" instead maps named
// channels of a multi-channel actuator to explicit outputs, for example a wheel
// whose engine, steering, and brake channels come from different PX4 outputs:
//
//   { "id": "Wheel_FL", "channels": { "engine": 0, "steering": { "output": 1,
//     "scale": -1.0 } } }
//
// A channel without an output is not driven by PX4 and reads 0. The optional
// scale multiplies the PX4 output; a negative scale reverses its sign.
class MavLinkActuatorOutputMap {
 public:
  static constexpr size_t kMaxChannels = 3;
  static constexpr int kOutputCount = 16;

  void Load(const nlohmann::json& actuator_order_json) {
    outputs_.clear();
    scales_.fill(1.0f);
    std::array<bool, kOutputCount> scale_set{};

    auto set_scale = [&](int output, float scale, const std::string& id) {
      if (scale_set[output] && scales_[output] != scale) {
        throw std::invalid_argument(
            "PX4 output " + std::to_string(output) +
            " has conflicting scales; actuator '" + id + "' differs.");
      }
      scales_[output] = scale;
      scale_set[output] = true;
    };

    int position = 0;
    for (const auto& actuator_json : actuator_order_json) {
      const std::string id = actuator_json.value("id", "");
      Outputs outputs;
      outputs.fill(-1);

      if (actuator_json.contains("channels")) {
        for (const auto& [name, spec] : actuator_json["channels"].items()) {
          const int channel = ChannelOffset(name);
          if (channel < 0) {
            throw std::invalid_argument("Unknown channel '" + name +
                                        "' for actuator '" + id +
                                        "'. Use engine, steering, or brake.");
          }
          const int output =
              spec.is_object() ? spec.value("output", -1) : spec.get<int>();
          const float scale =
              spec.is_object() ? spec.value("scale", 1.0f) : 1.0f;
          if (output < 0 || output >= kOutputCount) {
            throw std::invalid_argument(
                "Channel '" + name + "' of actuator '" + id +
                "' needs an output between 0 and " +
                std::to_string(kOutputCount - 1) + ".");
          }
          outputs[channel] = output;
          set_scale(output, scale, id);
        }
      } else if (position < kOutputCount) {
        outputs[0] = position;
        set_scale(position, actuator_json.value("scale", 1.0f), id);
      }

      // The first entry for an id wins, as before.
      outputs_.insert({id, outputs});
      ++position;
    }
  }

  // Returns the PX4 output index for the actuator channel, or -1 if PX4 does
  // not drive it.
  int GetOutputIndex(const std::string& actuator_id,
                     size_t channel = 0) const {
    const auto itr = outputs_.find(actuator_id);
    if (itr == outputs_.end() || channel >= kMaxChannels) return -1;
    return itr->second[channel];
  }

  bool Contains(const std::string& actuator_id) const {
    return outputs_.find(actuator_id) != outputs_.end();
  }

  const std::array<float, kOutputCount>& GetScales() const { return scales_; }

  // Channel names follow the wheel actuator's control signal order.
  static int ChannelOffset(const std::string& name) {
    if (name == "engine" || name == "throttle") return 0;
    if (name == "steering") return 1;
    if (name == "brake") return 2;
    return -1;
  }

 private:
  using Outputs = std::array<int, kMaxChannels>;
  std::unordered_map<std::string, Outputs> outputs_;
  std::array<float, kOutputCount> scales_{};
};

}  // namespace projectairsim
}  // namespace microsoft

#endif  // MULTIROTOR_API_INCLUDE_MAVLINK_ACTUATOR_OUTPUT_MAP_HPP_

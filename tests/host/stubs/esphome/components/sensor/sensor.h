#pragma once
#include <cmath>
#include <functional>
#include <vector>
namespace esphome {
namespace sensor {
class Sensor {
 public:
  float state{NAN};
  bool has_state() const { return has_state_; }
  void publish_state(float v) {
    state = v;
    has_state_ = true;
    for (auto &cb : callbacks_)
      cb(v);
  }
  void add_on_state_callback(std::function<void(float)> cb) { callbacks_.push_back(std::move(cb)); }
 private:
  bool has_state_{false};
  std::vector<std::function<void(float)>> callbacks_;
};
}  // namespace sensor
}  // namespace esphome

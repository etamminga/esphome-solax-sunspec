#pragma once
// Minimal host stand-in for ESPHome's Component (tests only).
namespace esphome {
namespace setup_priority {
static const float AFTER_WIFI = 200.0f;
static const float BUS = 1000.0f;
}
class Component {
 public:
  virtual ~Component() = default;
  virtual void setup() {}
  virtual void loop() {}
  virtual void dump_config() {}
  virtual float get_setup_priority() const { return 0.0f; }
};
}  // namespace esphome

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome {
namespace sunspec_server {

// SunSpec register image, served at Modbus PDU address 40000 (the first base
// address Victron's dbus-fronius probes for the "SunS" marker).
//
//   40000  "SunS"
//   40002  Model 1   Common          (L=66)
//   40070  Model 101 Inverter, 1-ph  (L=50)
//   40122  Model 120 Nameplate       (L=26)
//   40150  Model 160 MPPT, 2 modules (L=48)
//   40200  End marker 0xFFFF, L=0
static constexpr uint16_t SUNSPEC_BASE = 40000;
static constexpr uint16_t M1_OFFSET = 2;
static constexpr uint16_t M101_OFFSET = 70;
static constexpr uint16_t M120_OFFSET = 122;
static constexpr uint16_t M160_OFFSET = 150;
static constexpr uint16_t END_OFFSET = 200;
static constexpr uint16_t REGISTER_COUNT = 202;

// SunSpec operating states (model 101, St)
enum SunSpecState : uint16_t {
  ST_OFF = 1,
  ST_SLEEPING = 2,
  ST_STARTING = 3,
  ST_MPPT = 4,
  ST_THROTTLED = 5,
  ST_SHUTTING_DOWN = 6,
  ST_FAULT = 7,
  ST_STANDBY = 8,
};

class SunSpecServer : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_port(uint16_t port) { this->port_ = port; }
  void set_unit_id(uint8_t unit_id) { this->unit_id_ = unit_id; }
  void set_manufacturer(const std::string &v) { this->manufacturer_ = v; }
  void set_model(const std::string &v) { this->model_ = v; }
  void set_options(const std::string &v) { this->options_ = v; }
  void set_version(const std::string &v) { this->version_ = v; }
  void set_serial_number(const std::string &v) { this->serial_number_ = v; }
  void set_max_power(uint16_t w) { this->max_power_ = w; }
  void set_stale_timeout(uint32_t ms) { this->stale_timeout_ = ms; }
  void set_max_clients(uint8_t n) { this->max_clients_ = n; }
  void set_persist_energy(bool persist) { this->persist_energy_ = persist; }
  void set_publish_offline_values(bool publish) { this->publish_offline_values_ = publish; }

  void set_ac_power_sensor(sensor::Sensor *s) { this->ac_power_ = s; }
  void set_ac_voltage_sensor(sensor::Sensor *s) { this->ac_voltage_ = s; }
  void set_ac_current_sensor(sensor::Sensor *s) { this->ac_current_ = s; }
  void set_ac_frequency_sensor(sensor::Sensor *s) { this->ac_frequency_ = s; }
  void set_energy_total_sensor(sensor::Sensor *s) { this->energy_total_ = s; }
  void set_temperature_sensor(sensor::Sensor *s) { this->temperature_ = s; }
  void set_run_mode_sensor(sensor::Sensor *s) { this->run_mode_ = s; }
  void set_pv1_voltage_sensor(sensor::Sensor *s) { this->pv1_voltage_ = s; }
  void set_pv1_current_sensor(sensor::Sensor *s) { this->pv1_current_ = s; }
  void set_pv1_power_sensor(sensor::Sensor *s) { this->pv1_power_ = s; }
  void set_pv2_voltage_sensor(sensor::Sensor *s) { this->pv2_voltage_ = s; }
  void set_pv2_current_sensor(sensor::Sensor *s) { this->pv2_current_ = s; }
  void set_pv2_power_sensor(sensor::Sensor *s) { this->pv2_power_ = s; }

  /// True while the inverter answered on RS485 within stale_timeout.
  bool is_inverter_online() const;
  /// Number of connected Modbus TCP clients.
  size_t client_count() const { return this->clients_.size(); }

 protected:
  struct Client {
    int fd;
    std::vector<uint8_t> rx;
    uint32_t last_activity;
  };

  void init_static_registers_();
  void update_dynamic_registers_();
  void set_string_(uint16_t offset, uint16_t registers, const std::string &value);
  void set_u32_(uint16_t offset, uint32_t value);
  void send_night_values_();

  bool open_listener_();
  void accept_clients_();
  bool service_client_(Client &client);
  bool handle_frame_(Client &client, const uint8_t *frame, size_t len);
  bool send_exception_(Client &client, const uint8_t *header, uint8_t function, uint8_t code);
  bool send_all_(Client &client, const uint8_t *data, size_t len);

  float value_(sensor::Sensor *s) const;

  std::array<uint16_t, REGISTER_COUNT> regs_{};

  uint16_t port_{502};
  uint8_t unit_id_{126};
  std::string manufacturer_;
  std::string model_;
  std::string options_;
  std::string version_;
  std::string serial_number_;
  uint16_t max_power_{0};
  uint32_t stale_timeout_{60000};
  uint8_t max_clients_{4};
  bool persist_energy_{true};

  int listen_fd_{-1};
  uint32_t last_listen_attempt_{0};
  std::vector<Client> clients_;

  uint32_t last_inverter_update_{0};
  bool ever_updated_{false};
  bool reported_online_{false};
  bool publish_offline_values_{true};
  bool offline_values_published_{false};
  bool suppress_callbacks_{false};  // true while we publish night values ourselves

  uint32_t energy_wh_{0};  // last known lifetime energy
  uint32_t saved_energy_wh_{0};
  ESPPreferenceObject energy_pref_;

  sensor::Sensor *ac_power_{nullptr};
  sensor::Sensor *ac_voltage_{nullptr};
  sensor::Sensor *ac_current_{nullptr};
  sensor::Sensor *ac_frequency_{nullptr};
  sensor::Sensor *energy_total_{nullptr};
  sensor::Sensor *temperature_{nullptr};
  sensor::Sensor *run_mode_{nullptr};
  sensor::Sensor *pv1_voltage_{nullptr};
  sensor::Sensor *pv1_current_{nullptr};
  sensor::Sensor *pv1_power_{nullptr};
  sensor::Sensor *pv2_voltage_{nullptr};
  sensor::Sensor *pv2_current_{nullptr};
  sensor::Sensor *pv2_power_{nullptr};
};

}  // namespace sunspec_server
}  // namespace esphome

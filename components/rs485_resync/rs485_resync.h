#pragma once

#include <cstdint>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/components/uart/uart_component.h"

namespace esphome {
namespace rs485_resync {

/// A UART that forwards to another UART, but after each write (a Modbus request)
/// drops received bytes until the expected reply header [address, function] or
/// [address, function | 0x80] shows up.
class RS485Resync : public uart::UARTComponent, public Component {
 public:
  void set_inner(uart::UARTComponent *inner) { this->inner_ = inner; }

  void setup() override;
  void dump_config() override;
  // After the real UART (BUS), before modbus (BUS - 1), which reads our settings in its setup.
  float get_setup_priority() const override { return setup_priority::BUS - 0.5f; }

  void write_array(const uint8_t *data, size_t len) override;
  bool peek_byte(uint8_t *data) override;
  bool read_array(uint8_t *data, size_t len) override;
  size_t available() override;
  size_t available_for_write() override { return this->inner_->available_for_write(); }
  uart::UARTFlushResult flush() override { return this->inner_->flush(); }
  bool is_connected() override { return this->inner_->is_connected(); }
  void set_flush_timeout(uint32_t ms) override { this->inner_->set_flush_timeout(ms); }
  void set_rx_full_threshold(size_t n) override {
    this->inner_->set_rx_full_threshold(n);
    this->rx_full_threshold_ = this->inner_->get_rx_full_threshold();
  }
  void set_rx_timeout(size_t n) override {
    this->inner_->set_rx_timeout(n);
    this->rx_timeout_ = this->inner_->get_rx_timeout();
  }
#ifdef USE_UART_TX_BREAK
  bool set_tx_break(bool enable) override { return this->inner_->set_tx_break(enable); }
#endif
#ifdef USE_UART_LOAD_SETTINGS
  void load_settings(bool dump_config) override { this->inner_->load_settings(dump_config); }
#endif

  uint32_t get_dropped_total() const { return this->dropped_total_; }

 protected:
  void check_logger_conflict() override {}
  void copy_settings_();
  void sync_();

  uart::UARTComponent *inner_{nullptr};
  bool armed_{false};         // a request was sent, reply header not seen yet
  bool holding_addr_{false};  // last byte read was the address; waiting for the function code
  uint8_t addr_{0};
  uint8_t function_{0};
  uint32_t dropped_{0};        // noise bytes before the current reply
  uint32_t dropped_total_{0};
  std::vector<uint8_t> pending_;  // reply header bytes already taken from the inner UART
};

}  // namespace rs485_resync
}  // namespace esphome

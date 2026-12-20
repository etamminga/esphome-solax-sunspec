#pragma once
// Minimal host stand-in for ESPHome's UARTComponent (tests only).
#include <cstddef>
#include <cstdint>
namespace esphome {
namespace uart {
enum UARTParityOptions { UART_CONFIG_PARITY_NONE, UART_CONFIG_PARITY_EVEN, UART_CONFIG_PARITY_ODD };
enum class UARTFlushResult { UART_FLUSH_RESULT_SUCCESS };
class UARTComponent {
 public:
  virtual ~UARTComponent() = default;
  virtual void write_array(const uint8_t *data, size_t len) = 0;
  virtual bool peek_byte(uint8_t *data) = 0;
  virtual bool read_array(uint8_t *data, size_t len) = 0;
  virtual size_t available() = 0;
  virtual size_t available_for_write() { return SIZE_MAX; }
  virtual UARTFlushResult flush() = 0;
  virtual bool is_connected() { return true; }
  virtual void set_flush_timeout(uint32_t) {}
  virtual void set_rx_full_threshold(size_t) {}
  virtual void set_rx_timeout(size_t) {}
  size_t get_rx_full_threshold() { return rx_full_threshold_; }
  size_t get_rx_timeout() { return rx_timeout_; }
  size_t get_rx_buffer_size() { return rx_buffer_size_; }
  void set_baud_rate(uint32_t b) { baud_rate_ = b; }
  uint32_t get_baud_rate() const { return baud_rate_; }
  void set_data_bits(uint8_t b) { data_bits_ = b; }
  uint8_t get_data_bits() const { return data_bits_; }
  void set_stop_bits(uint8_t b) { stop_bits_ = b; }
  uint8_t get_stop_bits() const { return stop_bits_; }
  void set_parity(UARTParityOptions p) { parity_ = p; }
  UARTParityOptions get_parity() const { return parity_; }
 protected:
  virtual void check_logger_conflict() = 0;
  size_t rx_buffer_size_{};
  size_t rx_full_threshold_{0};
  size_t rx_timeout_{0};
  uint32_t baud_rate_{0};
  uint8_t data_bits_{8};
  uint8_t stop_bits_{1};
  UARTParityOptions parity_{UART_CONFIG_PARITY_NONE};
};
}  // namespace uart
}  // namespace esphome

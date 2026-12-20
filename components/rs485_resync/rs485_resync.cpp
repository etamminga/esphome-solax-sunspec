#include "rs485_resync.h"

#include <algorithm>

#include "esphome/core/log.h"

namespace esphome {
namespace rs485_resync {

static const char *const TAG = "rs485_resync";

void RS485Resync::copy_settings_() {
  // modbus reads these from its UART to compute frame timing.
  this->set_baud_rate(this->inner_->get_baud_rate());
  this->set_data_bits(this->inner_->get_data_bits());
  this->set_stop_bits(this->inner_->get_stop_bits());
  this->set_parity(this->inner_->get_parity());
  this->rx_full_threshold_ = this->inner_->get_rx_full_threshold();
  this->rx_timeout_ = this->inner_->get_rx_timeout();
  this->rx_buffer_size_ = this->inner_->get_rx_buffer_size();
}

void RS485Resync::setup() { this->copy_settings_(); }

void RS485Resync::dump_config() {
  ESP_LOGCONFIG(TAG, "RS485 resync (drops noise before Modbus replies):");
  ESP_LOGCONFIG(TAG, "  Baud rate: %u", (unsigned) this->get_baud_rate());
  ESP_LOGCONFIG(TAG, "  Noise bytes dropped so far: %u", (unsigned) this->dropped_total_);
}

void RS485Resync::write_array(const uint8_t *data, size_t len) {
  // Anything still unread belongs to an earlier exchange; a new request starts fresh.
  this->pending_.clear();
  if (len >= 2) {
    this->armed_ = true;
    this->holding_addr_ = false;
    this->addr_ = data[0];
    this->function_ = data[1];
    this->dropped_ = 0;
  }
  this->inner_->write_array(data, len);
}

void RS485Resync::sync_() {
  if (!this->armed_)
    return;
  uint8_t b;
  while (this->inner_->available() > 0 && this->inner_->read_array(&b, 1)) {
    if (this->holding_addr_) {
      if (b == this->function_ || b == (this->function_ | 0x80)) {
        this->pending_.push_back(this->addr_);
        this->pending_.push_back(b);
        this->armed_ = false;
        this->holding_addr_ = false;
        if (this->dropped_ > 0) {
          this->dropped_total_ += this->dropped_;
          ESP_LOGD(TAG, "Dropped %u noise byte(s) before the reply", (unsigned) this->dropped_);
        }
        return;
      }
      this->dropped_++;  // the held address byte was noise
      if (b != this->addr_) {
        this->holding_addr_ = false;
        this->dropped_++;
      }
    } else if (b == this->addr_) {
      this->holding_addr_ = true;
    } else {
      this->dropped_++;
    }
  }
}

size_t RS485Resync::available() {
  this->sync_();
  if (this->armed_)
    return 0;
  return this->pending_.size() + this->inner_->available();
}

bool RS485Resync::peek_byte(uint8_t *data) {
  this->sync_();
  if (this->armed_)
    return false;
  if (!this->pending_.empty()) {
    *data = this->pending_.front();
    return true;
  }
  return this->inner_->peek_byte(data);
}

bool RS485Resync::read_array(uint8_t *data, size_t len) {
  this->sync_();
  if (this->armed_)
    return false;
  size_t from_pending = std::min(len, this->pending_.size());
  std::copy(this->pending_.begin(), this->pending_.begin() + from_pending, data);
  this->pending_.erase(this->pending_.begin(), this->pending_.begin() + from_pending);
  if (from_pending == len)
    return true;
  return this->inner_->read_array(data + from_pending, len - from_pending);
}

}  // namespace rs485_resync
}  // namespace esphome

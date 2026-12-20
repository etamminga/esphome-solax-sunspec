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
  ESP_LOGCONFIG(TAG, "RS485 resync (cleans up Modbus replies):");
  ESP_LOGCONFIG(TAG, "  Baud rate: %u", (unsigned) this->get_baud_rate());
  ESP_LOGCONFIG(TAG, "  Noise bytes dropped before replies: %u", (unsigned) this->dropped_total_);
  ESP_LOGCONFIG(TAG, "  Bytes dropped after replies: %u", (unsigned) this->trailing_total_);
}

size_t RS485Resync::expected_length_(uint8_t function) const {
  if (function & 0x80)
    return 5;  // exception: addr, func, code, crc
  switch (function) {
    case 0x01:
    case 0x02:
    case 0x03:
    case 0x04:
      return UNKNOWN;  // 3 + byte count + 2, known once the byte count arrives
    case 0x05:
    case 0x06:
    case 0x0F:
    case 0x10:
      return 8;
    default:
      return UNLIMITED;  // unknown function: pass everything until the next request
  }
}

void RS485Resync::write_array(const uint8_t *data, size_t len) {
  // A new request: whatever is still buffered belongs to an earlier exchange.
  this->pump_();
  this->pending_.clear();
  this->frame_.clear();
  if (len >= 2) {
    this->state_ = State::WAIT_ADDR;
    this->addr_ = data[0];
    this->function_ = data[1];
    this->received_ = 0;
    this->dropped_ = 0;
  } else {
    this->state_ = State::IDLE;
  }
  this->inner_->write_array(data, len);
}

void RS485Resync::pump_() {
  uint8_t b;
  while (this->inner_->available() > 0 && this->inner_->read_array(&b, 1)) {
    switch (this->state_) {
      case State::IDLE:
        this->trailing_total_++;
        ESP_LOGV(TAG, "Dropped byte 0x%02X after the reply", b);
        break;

      case State::WAIT_ADDR:
        if (b == this->addr_) {
          this->state_ = State::WAIT_FUNC;
        } else {
          this->dropped_++;
        }
        break;

      case State::WAIT_FUNC:
        if (b == this->function_ || b == (this->function_ | 0x80)) {
          this->frame_.push_back(this->addr_);
          this->frame_.push_back(b);
          this->received_ = 2;
          this->expected_ = this->expected_length_(b);
          if (this->expected_ == UNLIMITED)
            this->release_frame_();  // unknown layout: pass bytes on as they come
          this->state_ = State::BODY;
          if (this->dropped_ > 0) {
            this->dropped_total_ += this->dropped_;
            ESP_LOGD(TAG, "Dropped %u noise byte(s) before the reply", (unsigned) this->dropped_);
          }
          break;
        }
        this->dropped_++;  // the held address byte was noise
        if (b != this->addr_) {
          this->dropped_++;
          this->state_ = State::WAIT_ADDR;
        }
        break;

      case State::BODY:
        this->received_++;
        if (this->expected_ == UNLIMITED) {
          this->pending_.push_back(b);
          break;
        }
        this->frame_.push_back(b);
        if (this->expected_ == UNKNOWN && this->received_ == 3)
          this->expected_ = 3 + static_cast<size_t>(b) + 2;
        if (this->expected_ != UNKNOWN && this->received_ >= this->expected_) {
          this->release_frame_();
          this->state_ = State::IDLE;  // reply complete; drop what follows
        }
        break;
    }
  }
}

void RS485Resync::release_frame_() {
  this->pending_.insert(this->pending_.end(), this->frame_.begin(), this->frame_.end());
  this->frame_.clear();
}

size_t RS485Resync::available() {
  this->pump_();
  return this->pending_.size();
}

bool RS485Resync::peek_byte(uint8_t *data) {
  this->pump_();
  if (this->pending_.empty())
    return false;
  *data = this->pending_.front();
  return true;
}

bool RS485Resync::read_array(uint8_t *data, size_t len) {
  this->pump_();
  if (this->pending_.size() < len)
    return false;
  std::copy(this->pending_.begin(), this->pending_.begin() + len, data);
  this->pending_.erase(this->pending_.begin(), this->pending_.begin() + len);
  return true;
}

}  // namespace rs485_resync
}  // namespace esphome

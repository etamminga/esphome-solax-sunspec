#include "sunspec_server.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>

#include <fcntl.h>
#include <lwip/sockets.h>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace sunspec_server {

static const char *const TAG = "sunspec_server";

// SunSpec "not implemented" values
static constexpr uint16_t NI_UINT16 = 0xFFFF;
static constexpr uint16_t NI_INT16 = 0x8000;
static constexpr uint16_t NI_SF = 0x8000;
static constexpr uint32_t NI_ACC32 = 0x00000000;

// Scale factors used in this register image (value = raw * 10^SF)
static constexpr int16_t SF_AC_CURRENT = -2;  // 0.01 A
static constexpr int16_t SF_AC_VOLTAGE = -1;  // 0.1 V
static constexpr int16_t SF_POWER = 0;        // 1 W
static constexpr int16_t SF_FREQUENCY = -2;   // 0.01 Hz
static constexpr int16_t SF_ENERGY = 0;       // 1 Wh
static constexpr int16_t SF_DC_CURRENT = -2;  // 0.01 A
static constexpr int16_t SF_DC_VOLTAGE = -1;  // 0.1 V
static constexpr int16_t SF_TEMPERATURE = 0;  // 1 degC

static constexpr uint32_t CLIENT_IDLE_TIMEOUT_MS = 300000;
static constexpr uint32_t LISTEN_RETRY_MS = 5000;
static constexpr size_t MAX_FRAME = 260;

static uint16_t to_u16(float value, int16_t sf) {
  if (std::isnan(value))
    return NI_UINT16;
  float raw = roundf(value / powf(10.0f, sf));
  if (raw < 0.0f)
    raw = 0.0f;
  if (raw > 65534.0f)
    raw = 65534.0f;
  return static_cast<uint16_t>(raw);
}

static uint16_t to_i16(float value, int16_t sf) {
  if (std::isnan(value))
    return NI_INT16;
  float raw = roundf(value / powf(10.0f, sf));
  if (raw < -32767.0f)
    raw = -32767.0f;
  if (raw > 32767.0f)
    raw = 32767.0f;
  return static_cast<uint16_t>(static_cast<int16_t>(raw));
}

static uint16_t sf(int16_t value) { return static_cast<uint16_t>(value); }

static float nan_sum(float a, float b) {
  if (std::isnan(a))
    return b;
  if (std::isnan(b))
    return a;
  return a + b;
}

// ---------------------------------------------------------------------------
// Setup / loop
// ---------------------------------------------------------------------------

void SunSpecServer::setup() {
  if (this->persist_energy_) {
    this->energy_pref_ = global_preferences->make_preference<uint32_t>(fnv1_hash("sunspec_server_energy_wh"));
    uint32_t stored;
    if (this->energy_pref_.load(&stored)) {
      this->energy_wh_ = stored;
      this->saved_energy_wh_ = stored;
      ESP_LOGD(TAG, "Restored lifetime energy: %u Wh", (unsigned) stored);
    }
  }

  // Any successful RS485 read publishes the power sensor: use it as liveness signal.
  this->ac_power_->add_on_state_callback([this](float) {
    if (this->suppress_callbacks_)
      return;
    this->last_inverter_update_ = millis();
    this->ever_updated_ = true;
  });

  if (this->energy_total_ != nullptr) {
    this->energy_total_->add_on_state_callback([this](float kwh) {
      if (std::isnan(kwh) || kwh <= 0.0f)
        return;
      this->energy_wh_ = static_cast<uint32_t>(lroundf(kwh * 1000.0f));
      // The inverter reports 0.1 kWh steps; ESPHome batches flash writes (flash_write_interval).
      if (this->persist_energy_ && this->energy_wh_ != this->saved_energy_wh_) {
        this->saved_energy_wh_ = this->energy_wh_;
        this->energy_pref_.save(&this->energy_wh_);
      }
    });
  }

  this->init_static_registers_();
  this->update_dynamic_registers_();
  this->open_listener_();
}

void SunSpecServer::loop() {
  const bool online = this->is_inverter_online();
  if (online != this->reported_online_) {
    this->reported_online_ = online;
    if (online) {
      ESP_LOGI(TAG, "Inverter data is live: serving measured values");
    } else {
      ESP_LOGW(TAG, "No inverter data for %us: serving 0 W, state SLEEPING", (unsigned) (this->stale_timeout_ / 1000));
    }
  }
  if (online) {
    this->offline_values_published_ = false;
  } else if (this->publish_offline_values_ && !this->offline_values_published_ && millis() > this->stale_timeout_) {
    // Also covers a reboot at night: the inverter never answered since boot.
    this->send_night_values_();
  }

  if (this->listen_fd_ < 0) {
    uint32_t now = millis();
    if (now - this->last_listen_attempt_ >= LISTEN_RETRY_MS)
      this->open_listener_();
    return;
  }

  this->accept_clients_();

  for (auto it = this->clients_.begin(); it != this->clients_.end();) {
    if (!this->service_client_(*it)) {
      ESP_LOGD(TAG, "Client fd=%d disconnected", it->fd);
      ::close(it->fd);
      it = this->clients_.erase(it);
    } else {
      ++it;
    }
  }
}

void SunSpecServer::dump_config() {
  ESP_LOGCONFIG(TAG, "SunSpec Modbus TCP server:");
  ESP_LOGCONFIG(TAG, "  Port: %u", this->port_);
  if (this->unit_id_ == 0) {
    ESP_LOGCONFIG(TAG, "  Unit ID: any");
  } else {
    ESP_LOGCONFIG(TAG, "  Unit ID: %u", this->unit_id_);
  }
  ESP_LOGCONFIG(TAG, "  Base register: %u", SUNSPEC_BASE);
  ESP_LOGCONFIG(TAG, "  Manufacturer: %s", this->manufacturer_.c_str());
  ESP_LOGCONFIG(TAG, "  Model: %s", this->model_.c_str());
  ESP_LOGCONFIG(TAG, "  Serial number: %s", this->serial_number_.c_str());
  ESP_LOGCONFIG(TAG, "  Max power: %u W", this->max_power_);
  ESP_LOGCONFIG(TAG, "  Stale timeout: %u ms", (unsigned) this->stale_timeout_);
  ESP_LOGCONFIG(TAG, "  Models: 1, 101, 120, 160");
  if (this->listen_fd_ < 0)
    ESP_LOGCONFIG(TAG, "  Listener: NOT RUNNING");
}

void SunSpecServer::send_night_values_() {
  // The RS485 sensors keep their last reading while the inverter does not answer. Send
  // night values to Home Assistant instead. internal_send_state_to_frontend() skips the
  // sensors' filters (which expect raw register values).
  this->suppress_callbacks_ = true;
  auto send = [](sensor::Sensor *s, float value) {
    if (s != nullptr)
      s->internal_send_state_to_frontend(value);
  };
  send(this->ac_power_, 0.0f);
  send(this->ac_current_, 0.0f);
  send(this->pv1_current_, 0.0f);
  send(this->pv1_power_, 0.0f);
  send(this->pv1_voltage_, 0.0f);
  send(this->pv2_current_, 0.0f);
  send(this->pv2_power_, 0.0f);
  send(this->pv2_voltage_, 0.0f);
  send(this->ac_voltage_, NAN);
  send(this->ac_frequency_, NAN);
  send(this->temperature_, NAN);
  // After a reboot at night the energy sensor is empty: show the value kept in flash.
  if (this->energy_total_ != nullptr && !this->energy_total_->has_state() && this->energy_wh_ > 0)
    send(this->energy_total_, this->energy_wh_ / 1000.0f);
  this->suppress_callbacks_ = false;
  this->offline_values_published_ = true;
  ESP_LOGI(TAG, "Inverter asleep: published 0 W / 0 A to the sensors");
}

bool SunSpecServer::is_inverter_online() const {
  if (!this->ever_updated_)
    return false;
  return (millis() - this->last_inverter_update_) < this->stale_timeout_;
}

float SunSpecServer::value_(sensor::Sensor *s) const {
  if (s == nullptr || !s->has_state())
    return NAN;
  return s->state;
}

// ---------------------------------------------------------------------------
// Register image
// ---------------------------------------------------------------------------

void SunSpecServer::set_string_(uint16_t offset, uint16_t registers, const std::string &value) {
  for (uint16_t i = 0; i < registers; i++) {
    size_t c = i * 2;
    uint8_t hi = c < value.size() ? static_cast<uint8_t>(value[c]) : 0;
    uint8_t lo = c + 1 < value.size() ? static_cast<uint8_t>(value[c + 1]) : 0;
    this->regs_[offset + i] = (static_cast<uint16_t>(hi) << 8) | lo;
  }
}

void SunSpecServer::set_u32_(uint16_t offset, uint32_t value) {
  this->regs_[offset] = static_cast<uint16_t>(value >> 16);
  this->regs_[offset + 1] = static_cast<uint16_t>(value & 0xFFFF);
}

void SunSpecServer::init_static_registers_() {
  auto &r = this->regs_;
  r.fill(0);

  // "SunS"
  r[0] = 0x5375;
  r[1] = 0x6E53;

  // ---- Model 1: Common ----
  const uint16_t m1 = M1_OFFSET;
  r[m1 + 0] = 1;
  r[m1 + 1] = 66;
  this->set_string_(m1 + 2, 16, this->manufacturer_);
  this->set_string_(m1 + 18, 16, this->model_);
  this->set_string_(m1 + 34, 8, this->options_);
  this->set_string_(m1 + 42, 8, this->version_);
  this->set_string_(m1 + 50, 16, this->serial_number_);
  r[m1 + 66] = this->unit_id_ == 0 ? 126 : this->unit_id_;  // DA
  r[m1 + 67] = 0x8000;                                       // Pad

  // ---- Model 101: single phase inverter (integer + scale factors) ----
  const uint16_t m = M101_OFFSET;
  r[m + 0] = 101;
  r[m + 1] = 50;
  r[m + 4] = NI_UINT16;  // AphB
  r[m + 5] = NI_UINT16;  // AphC
  r[m + 6] = sf(SF_AC_CURRENT);
  r[m + 7] = NI_UINT16;  // PPVphAB
  r[m + 8] = NI_UINT16;  // PPVphBC
  r[m + 9] = NI_UINT16;  // PPVphCA
  r[m + 11] = NI_UINT16;  // PhVphB
  r[m + 12] = NI_UINT16;  // PhVphC
  r[m + 13] = sf(SF_AC_VOLTAGE);
  r[m + 15] = sf(SF_POWER);
  r[m + 17] = sf(SF_FREQUENCY);
  r[m + 18] = NI_INT16;  // VA
  r[m + 19] = NI_SF;
  r[m + 20] = NI_INT16;  // VAr
  r[m + 21] = NI_SF;
  r[m + 22] = NI_INT16;  // PF
  r[m + 23] = NI_SF;
  r[m + 26] = sf(SF_ENERGY);
  r[m + 28] = sf(SF_DC_CURRENT);
  r[m + 30] = sf(SF_DC_VOLTAGE);
  r[m + 32] = sf(SF_POWER);
  r[m + 34] = NI_INT16;  // TmpSnk
  r[m + 35] = NI_INT16;  // TmpTrns
  r[m + 36] = NI_INT16;  // TmpOt
  r[m + 37] = sf(SF_TEMPERATURE);
  // 39 StVnd, 40..51 events: dynamic / zero

  // ---- Model 120: Nameplate ----
  const uint16_t n = M120_OFFSET;
  r[n + 0] = 120;
  r[n + 1] = 26;
  r[n + 2] = 4;                 // DERTyp = PV
  r[n + 3] = this->max_power_;  // WRtg
  r[n + 4] = sf(0);             // WRtg_SF
  r[n + 5] = this->max_power_;  // VARtg
  r[n + 6] = sf(0);             // VARtg_SF
  for (uint16_t i = 7; i <= 10; i++)
    r[n + i] = NI_INT16;  // VArRtgQ1..Q4
  r[n + 11] = NI_SF;
  r[n + 12] = to_u16(this->max_power_ / 230.0f, -1);  // ARtg
  r[n + 13] = sf(-1);
  for (uint16_t i = 14; i <= 17; i++)
    r[n + i] = NI_INT16;  // PFRtgQ1..Q4
  r[n + 18] = NI_SF;
  r[n + 19] = NI_UINT16;  // WHRtg
  r[n + 20] = NI_SF;
  r[n + 21] = NI_UINT16;  // AhrRtg (no storage)
  r[n + 22] = NI_SF;
  r[n + 23] = NI_UINT16;  // MaxChaRte
  r[n + 24] = NI_SF;
  r[n + 25] = NI_UINT16;  // MaxDisChaRte
  r[n + 26] = NI_SF;
  r[n + 27] = 0x8000;  // Pad

  // ---- Model 160: Multiple MPPT, 2 modules ----
  const uint16_t t = M160_OFFSET;
  r[t + 0] = 160;
  r[t + 1] = 48;
  r[t + 2] = sf(SF_DC_CURRENT);  // DCA_SF
  r[t + 3] = sf(SF_DC_VOLTAGE);  // DCV_SF
  r[t + 4] = sf(SF_POWER);       // DCW_SF
  r[t + 5] = sf(SF_ENERGY);      // DCWH_SF
  this->set_u32_(t + 6, 0);      // Evt
  r[t + 8] = 2;                  // N
  r[t + 9] = NI_UINT16;          // TmsPer
  for (uint16_t i = 0; i < 2; i++) {
    const uint16_t b = t + 10 + i * 20;
    r[b + 0] = i + 1;  // ID
    this->set_string_(b + 1, 8, i == 0 ? "PV1" : "PV2");
    this->set_u32_(b + 12, NI_ACC32);  // DCWH
    this->set_u32_(b + 14, 0);         // Tms
    r[b + 16] = NI_INT16;              // Tmp
    this->set_u32_(b + 18, 0);         // DCEvt
  }

  // ---- End marker ----
  r[END_OFFSET + 0] = 0xFFFF;
  r[END_OFFSET + 1] = 0;
}

void SunSpecServer::update_dynamic_registers_() {
  auto &r = this->regs_;
  const bool online = this->is_inverter_online();

  float ac_power = NAN, ac_current = NAN, ac_voltage = NAN, frequency = NAN, temperature = NAN;
  float pv1_v = NAN, pv1_i = NAN, pv1_p = NAN, pv2_v = NAN, pv2_i = NAN, pv2_p = NAN;
  uint16_t state = ST_SLEEPING;

  if (online) {
    ac_power = this->value_(this->ac_power_);
    ac_current = this->value_(this->ac_current_);
    ac_voltage = this->value_(this->ac_voltage_);
    frequency = this->value_(this->ac_frequency_);
    temperature = this->value_(this->temperature_);
    pv1_v = this->value_(this->pv1_voltage_);
    pv1_i = this->value_(this->pv1_current_);
    pv1_p = this->value_(this->pv1_power_);
    pv2_v = this->value_(this->pv2_voltage_);
    pv2_i = this->value_(this->pv2_current_);
    pv2_p = this->value_(this->pv2_power_);

    float mode = this->value_(this->run_mode_);
    if (std::isnan(mode)) {
      state = ST_MPPT;
    } else {
      switch (static_cast<int>(mode)) {
        case 0:  // Waiting
          state = ST_STANDBY;
          break;
        case 1:  // Checking
          state = ST_STARTING;
          break;
        case 2:  // Normal
          state = ST_MPPT;
          break;
        case 3:  // Fault
        case 4:  // Permanent fault
          state = ST_FAULT;
          break;
        default:
          state = ST_STANDBY;
          break;
      }
    }
    if (state != ST_MPPT && state != ST_FAULT && !std::isnan(ac_power) && ac_power > 0.0f) {
      // Producing power regardless of what run mode says.
      state = ST_MPPT;
    }
  } else {
    // Inverter asleep (night) or RS485 down: report zero production.
    ac_power = 0.0f;
    ac_current = 0.0f;
    pv1_i = pv2_i = 0.0f;
    pv1_p = pv2_p = 0.0f;
  }

  // ---- Model 101 ----
  const uint16_t m = M101_OFFSET;
  r[m + 2] = to_u16(ac_current, SF_AC_CURRENT);   // A
  r[m + 3] = to_u16(ac_current, SF_AC_CURRENT);   // AphA
  r[m + 10] = to_u16(ac_voltage, SF_AC_VOLTAGE);  // PhVphA
  r[m + 14] = to_i16(ac_power, SF_POWER);         // W
  r[m + 16] = to_u16(frequency, SF_FREQUENCY);    // Hz
  this->set_u32_(m + 24, this->energy_wh_ > 0 ? this->energy_wh_ : NI_ACC32);  // WH

  float dc_current = nan_sum(pv1_i, pv2_i);
  float dc_power = nan_sum(pv1_p, pv2_p);
  float dc_voltage = std::isnan(pv1_v) ? pv2_v : (std::isnan(pv2_v) ? pv1_v : std::max(pv1_v, pv2_v));
  r[m + 27] = to_u16(dc_current, SF_DC_CURRENT);  // DCA
  r[m + 29] = to_u16(dc_voltage, SF_DC_VOLTAGE);  // DCV
  r[m + 31] = to_i16(dc_power, SF_POWER);         // DCW
  r[m + 33] = to_i16(temperature, SF_TEMPERATURE);  // TmpCab
  r[m + 38] = state;                                // St
  float mode = this->value_(this->run_mode_);
  r[m + 39] = online && !std::isnan(mode) ? static_cast<uint16_t>(mode) : NI_UINT16;  // StVnd
  // Evt1: bit 0 GROUND_FAULT ... keep 0; flag nothing.

  // ---- Model 160 ----
  const float volts[2] = {pv1_v, pv2_v};
  const float amps[2] = {pv1_i, pv2_i};
  const float watts[2] = {pv1_p, pv2_p};
  for (uint16_t i = 0; i < 2; i++) {
    const uint16_t b = M160_OFFSET + 10 + i * 20;
    r[b + 9] = to_u16(amps[i], SF_DC_CURRENT);    // DCA
    r[b + 10] = to_u16(volts[i], SF_DC_VOLTAGE);  // DCV
    r[b + 11] = to_u16(watts[i], SF_POWER);       // DCW
    r[b + 17] = online ? (std::isnan(watts[i]) || watts[i] <= 0.0f ? ST_STANDBY : ST_MPPT) : ST_SLEEPING;  // DCSt
  }
}

// ---------------------------------------------------------------------------
// Modbus TCP
// ---------------------------------------------------------------------------

bool SunSpecServer::open_listener_() {
  this->last_listen_attempt_ = millis();

  int fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) {
    ESP_LOGW(TAG, "socket() failed: errno %d", errno);
    return false;
  }

  int enable = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(this->port_);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);

  if (::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
    ESP_LOGW(TAG, "bind() to port %u failed: errno %d", this->port_, errno);
    ::close(fd);
    return false;
  }
  if (::listen(fd, this->max_clients_) != 0) {
    ESP_LOGW(TAG, "listen() failed: errno %d", errno);
    ::close(fd);
    return false;
  }
  int flags = ::fcntl(fd, F_GETFL, 0);
  ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

  this->listen_fd_ = fd;
  ESP_LOGI(TAG, "Listening for Modbus TCP on port %u", this->port_);
  return true;
}

void SunSpecServer::accept_clients_() {
  while (true) {
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    int fd = ::accept(this->listen_fd_, reinterpret_cast<struct sockaddr *>(&addr), &len);
    if (fd < 0)
      return;  // EAGAIN: nothing pending

    if (this->clients_.size() >= this->max_clients_) {
      // Drop the oldest idle connection to make room (stale GX connections after a reboot).
      auto oldest = this->clients_.begin();
      for (auto it = this->clients_.begin(); it != this->clients_.end(); ++it) {
        if (it->last_activity < oldest->last_activity)
          oldest = it;
      }
      ESP_LOGW(TAG, "Too many clients, closing fd=%d", oldest->fd);
      ::close(oldest->fd);
      this->clients_.erase(oldest);
    }

    int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int enable = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable));

    char ip[16];
    inet_ntoa_r(addr.sin_addr, ip, sizeof(ip));
    ESP_LOGI(TAG, "Modbus TCP client connected from %s (fd=%d)", ip, fd);
    this->clients_.push_back(Client{fd, {}, millis()});
  }
}

bool SunSpecServer::service_client_(Client &client) {
  uint8_t buf[MAX_FRAME];
  while (true) {
    ssize_t n = ::recv(client.fd, buf, sizeof(buf), 0);
    if (n > 0) {
      client.rx.insert(client.rx.end(), buf, buf + n);
      client.last_activity = millis();
      continue;
    }
    if (n == 0)
      return false;  // peer closed
    if (errno == EAGAIN || errno == EWOULDBLOCK)
      break;
    return false;
  }

  // Process all complete frames: MBAP header is 7 bytes, length counts unit id + PDU.
  while (client.rx.size() >= 7) {
    uint16_t protocol = (client.rx[2] << 8) | client.rx[3];
    uint16_t length = (client.rx[4] << 8) | client.rx[5];
    if (protocol != 0 || length < 2 || length > 254) {
      ESP_LOGW(TAG, "Invalid MBAP header, closing client");
      return false;
    }
    size_t frame_len = 6 + length;
    if (client.rx.size() < frame_len)
      break;
    if (!this->handle_frame_(client, client.rx.data(), frame_len))
      return false;
    client.rx.erase(client.rx.begin(), client.rx.begin() + frame_len);
  }

  if (client.rx.size() > 2 * MAX_FRAME)
    return false;

  return millis() - client.last_activity < CLIENT_IDLE_TIMEOUT_MS;
}

bool SunSpecServer::handle_frame_(Client &client, const uint8_t *frame, size_t len) {
  const uint8_t unit = frame[6];
  const uint8_t function = frame[7];

  if (this->unit_id_ != 0 && unit != this->unit_id_) {
    ESP_LOGD(TAG, "Request for unit id %u refused (serving %u)", unit, this->unit_id_);
    // Gateway path unavailable: lets scanners move on fast instead of timing out.
    return this->send_exception_(client, frame, function, 0x0A);
  }

  if (function != 0x03 && function != 0x04) {
    ESP_LOGD(TAG, "Unsupported function 0x%02X", function);
    return this->send_exception_(client, frame, function, 0x01);
  }
  if (len < 12)
    return this->send_exception_(client, frame, function, 0x03);

  const uint16_t start = (frame[8] << 8) | frame[9];
  const uint16_t count = (frame[10] << 8) | frame[11];
  if (count < 1 || count > 125)
    return this->send_exception_(client, frame, function, 0x03);
  if (start < SUNSPEC_BASE || static_cast<uint32_t>(start) + count > SUNSPEC_BASE + REGISTER_COUNT) {
    ESP_LOGD(TAG, "Read outside SunSpec map refused: %u+%u", start, count);
    return this->send_exception_(client, frame, function, 0x02);
  }

  this->update_dynamic_registers_();

  uint8_t out[9 + 250];
  const uint16_t byte_count = count * 2;
  const uint16_t mbap_len = 3 + byte_count;  // unit + fc + byte count + data
  out[0] = frame[0];
  out[1] = frame[1];
  out[2] = 0;
  out[3] = 0;
  out[4] = mbap_len >> 8;
  out[5] = mbap_len & 0xFF;
  out[6] = unit;
  out[7] = function;
  out[8] = static_cast<uint8_t>(byte_count);
  const uint16_t offset = start - SUNSPEC_BASE;
  for (uint16_t i = 0; i < count; i++) {
    uint16_t v = this->regs_[offset + i];
    out[9 + i * 2] = v >> 8;
    out[10 + i * 2] = v & 0xFF;
  }
  ESP_LOGV(TAG, "Read unit %u fc %u: %u+%u", unit, function, start, count);
  return this->send_all_(client, out, 9 + byte_count);
}

bool SunSpecServer::send_exception_(Client &client, const uint8_t *header, uint8_t function, uint8_t code) {
  uint8_t out[9] = {header[0], header[1], 0, 0, 0, 3, header[6], static_cast<uint8_t>(function | 0x80), code};
  return this->send_all_(client, out, sizeof(out));
}

bool SunSpecServer::send_all_(Client &client, const uint8_t *data, size_t len) {
  size_t sent = 0;
  uint32_t start = millis();
  while (sent < len) {
    ssize_t n = ::send(client.fd, data + sent, len - sent, 0);
    if (n > 0) {
      sent += n;
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && millis() - start < 100) {
      delay(1);
      continue;
    }
    ESP_LOGW(TAG, "send() failed: errno %d", errno);
    return false;
  }
  return true;
}

}  // namespace sunspec_server
}  // namespace esphome

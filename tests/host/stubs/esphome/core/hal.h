#pragma once
#include <chrono>
#include <cstdint>
#include <thread>
namespace esphome {
inline uint32_t host_millis_offset = 0;  // tests can jump time forward
inline uint32_t millis() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now() - start).count()) + host_millis_offset;
}
inline void delay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
}  // namespace esphome

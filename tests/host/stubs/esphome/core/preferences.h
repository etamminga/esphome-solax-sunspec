#pragma once
// Host stand-in for ESPHome preferences: one file per key in $HOST_PREFS_DIR
// (default /tmp), so values survive restarting the test process ("reboot").
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
namespace esphome {
class ESPPreferenceObject {
 public:
  ESPPreferenceObject() = default;
  explicit ESPPreferenceObject(uint32_t key) : key_(key) {}
  template<typename T> bool save(const T *src) {
    FILE *f = std::fopen(path_().c_str(), "wb");
    if (f == nullptr)
      return false;
    std::fwrite(src, sizeof(T), 1, f);
    std::fclose(f);
    std::printf("[pref] saved key 0x%08X\n", key_);
    return true;
  }
  template<typename T> bool load(T *dst) {
    FILE *f = std::fopen(path_().c_str(), "rb");
    if (f == nullptr)
      return false;
    bool ok = std::fread(dst, sizeof(T), 1, f) == 1;
    std::fclose(f);
    return ok;
  }
 private:
  std::string path_() const {
    const char *dir = std::getenv("HOST_PREFS_DIR");
    char name[32];
    std::snprintf(name, sizeof(name), "/pref_%08X.bin", key_);
    return std::string(dir ? dir : "/tmp") + name;
  }
  uint32_t key_{0};
};
class HostPreferences {
 public:
  template<typename T> ESPPreferenceObject make_preference(uint32_t key, bool = false) { return ESPPreferenceObject(key); }
};
inline HostPreferences *global_preferences = new HostPreferences();
}  // namespace esphome

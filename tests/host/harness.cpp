// Host test harness: runs the real sunspec_server.cpp on a desktop OS.
//
// usage: harness <port> <stale_timeout_ms> [asleep]   (asleep: start without publishing)
// "Reboot" = restart the process; preferences are files in $HOST_PREFS_DIR.
// Reads commands on stdin, one per line:
//   set <sensor> <value>   set a simulated inverter value (published every second)
//   stop | start           stop / resume publishing (inverter asleep / awake)
//   dump                   print every sensor state as `sensor <name> <value|nan|none>`
//   quit
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>

#include "esphome/core/hal.h"
#include "sunspec_server.h"

using namespace esphome;
using sensor::Sensor;

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  const uint16_t port = argc > 1 ? static_cast<uint16_t>(atoi(argv[1])) : 1502;
  const uint32_t stale = argc > 2 ? static_cast<uint32_t>(atoi(argv[2])) : 3000;

  std::map<std::string, Sensor *> sensors;
  std::map<std::string, float> values = {
      {"ac_power", 1760},  {"ac_voltage", 231.1}, {"ac_current", 7.7},  {"ac_frequency", 49.98},
      {"energy_total", 4321.5}, {"temperature", 41}, {"run_mode", 2},    {"pv1_voltage", 351.2},
      {"pv1_current", 5.2}, {"pv1_power", 1826},    {"pv2_voltage", 0},  {"pv2_current", 0},
      {"pv2_power", 0},
  };
  std::unique_ptr<sunspec_server::SunSpecServer> server;

  auto make_server = [&]() {
    sensors.clear();
    for (auto &kv : values)
      sensors[kv.first] = new Sensor();
    auto *s = new sunspec_server::SunSpecServer();
    s->set_port(port);
    s->set_unit_id(126);
    s->set_manufacturer("SolaX");
    s->set_model("X1-Boost G2");
    s->set_options("ESPHome");
    s->set_version("1.0.0");
    s->set_serial_number("XBE3000TEST01");
    s->set_max_power(3000);
    s->set_stale_timeout(stale);
    s->set_max_clients(4);
    s->set_persist_energy(true);
    s->set_ac_power_sensor(sensors["ac_power"]);
    s->set_ac_voltage_sensor(sensors["ac_voltage"]);
    s->set_ac_current_sensor(sensors["ac_current"]);
    s->set_ac_frequency_sensor(sensors["ac_frequency"]);
    s->set_energy_total_sensor(sensors["energy_total"]);
    s->set_temperature_sensor(sensors["temperature"]);
    s->set_run_mode_sensor(sensors["run_mode"]);
    s->set_pv1_voltage_sensor(sensors["pv1_voltage"]);
    s->set_pv1_current_sensor(sensors["pv1_current"]);
    s->set_pv1_power_sensor(sensors["pv1_power"]);
    s->set_pv2_voltage_sensor(sensors["pv2_voltage"]);
    s->set_pv2_current_sensor(sensors["pv2_current"]);
    s->set_pv2_power_sensor(sensors["pv2_power"]);
    s->setup();
    s->dump_config();
    server.reset(s);
  };

  bool publishing = !(argc > 3 && std::string(argv[3]) == "asleep");
  make_server();
  fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
  std::string pending;
  uint32_t last_publish = 0;
  bool first = true;

  while (true) {
    char buf[256];
    ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
    if (n > 0)
      pending.append(buf, n);
    size_t nl;
    while ((nl = pending.find('\n')) != std::string::npos) {
      std::istringstream line(pending.substr(0, nl));
      pending.erase(0, nl + 1);
      std::string cmd;
      line >> cmd;
      if (cmd == "set") {
        std::string key;
        float v;
        line >> key >> v;
        values[key] = v;
        first = true;  // publish immediately
      } else if (cmd == "stop") {
        publishing = false;
      } else if (cmd == "start") {
        publishing = true;
        first = true;
      } else if (cmd == "dump") {
        for (auto &kv : sensors) {
          if (!kv.second->has_state())
            std::printf("sensor %s none\n", kv.first.c_str());
          else
            std::printf("sensor %s %g\n", kv.first.c_str(), kv.second->state);
        }
      } else if (cmd == "quit") {
        return 0;
      }
      std::printf("[harness] %s done\n", cmd.c_str());
    }

    if (publishing && (first || millis() - last_publish >= 1000)) {
      for (auto &kv : values)
        sensors[kv.first]->publish_state(kv.second);
      last_publish = millis();
      first = false;
    }
    server->loop();
    delay(2);
  }
}

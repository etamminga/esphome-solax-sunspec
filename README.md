# esphome-solax-sunspec

ESPHome building blocks to expose a **Solax X1-Mini / X1-Boost** (G2/G3) string inverter (Modbus RTU over
RS485) as a **SunSpec Modbus TCP** PV inverter, so a **Victron GX** (Cerbo, Venus OS)
detects and reads it like a Fronius/SMA inverter.

This repository holds only reusable parts. Your device config (board, pins, Wi-Fi)
lives elsewhere and pulls these in.

```
components/sunspec_server/   External component: SunSpec Modbus TCP server
components/rs485_resync/     External component: drops RS485 noise before Modbus replies
packages/solax_x1_g2.yaml    Package: Solax X1 G2 registers -> sensors -> sunspec_server
examples/solax-rs485-sunspec-bridge.yaml
                             Complete device config: "Solax RS485 Sunspec Bridge"
```

The quickest start is the example: copy
[`examples/solax-rs485-sunspec-bridge.yaml`](examples/solax-rs485-sunspec-bridge.yaml)
into your ESPHome folder (or the Home Assistant ESPHome add-on), add the secrets listed at
its top, set the serial number and max power, and flash it.

## Using it from git

```yaml
external_components:
  - source: github://etamminga/esphome-solax-sunspec@main
    components: [sunspec_server, rs485_resync]
    refresh: 1d

packages:
  solax:
    url: https://github.com/etamminga/esphome-solax-sunspec
    ref: main
    files: [packages/solax_x1_g2.yaml]
    refresh: 1d
```

The including config must define a `modbus:` bus with `id: solax_modbus`, and should
override these substitutions:

| Substitution | Default | Meaning |
|---|---|---|
| `solax_modbus_address` | `1` | Inverter Modbus RTU address |
| `solax_update_interval` | `5s` | RS485 poll interval |
| `inverter_model` | `X1-Mini` | Model string shown on the GX |
| `inverter_serial` | `CHANGE-ME` | **Set it.** The GX uses the serial as the device's unique id |
| `inverter_max_power` | `3000` | AC nameplate rating (W), SunSpec model 120 |
| `sunspec_port` | `502` | Modbus TCP port |
| `sunspec_unit_id` | `126` | Unit id answered; `0` = any |
| `inverter_stale_timeout` | `60s` | No RS485 answer for this long -> 0 W, state "sleeping" |

## Hardware (reference build)

What the example config was built and tested with:

| Part | Details |
|---|---|
| Microcontroller | ESP32-C3 SuperMini (configured as `esp32-c3-devkitm-1`), powered and flashed over its USB-C port |
| RS485 transceiver | Standard MAX485 module (pins DI, DE, RE, RO / VCC, B, A, GND), powered from 5 V. It has a 120 Ω terminator (R7) and only 20 kΩ bias resistors, so the bus is not defined while idle; `rs485_resync` handles that in software, no changes to the module needed |
| Level shifter | Resistor divider on RO: 1 kΩ from RO to GPIO20, 2.2 kΩ from GPIO20 to GND (5 V -> ~3.4 V; the ESP32-C3 is not 5 V tolerant) |
| Cable | About 8 m of UTP (Cat5) with an RJ45 plug into the inverter's COM port; the blue pair carries A/B |
| Inverter | Solax X1-Mini (DSP 2.35, ARM 1.52), Modbus RTU 9600 baud 8N1, address 1 |
| Build | Everything on a small perfboard |

Wiring:

```
 ESP32-C3 SuperMini            MAX485 module                 Solax inverter
 ------------------            -------------                 --------------
 GPIO21 (TX) ----------------> DI
 GPIO3 ----------------------> DE ─┐
                               RE ─┘ (bridged)
 GPIO20 (RX) <──┬── 1 kΩ ───── RO
                └── 2.2 kΩ ── GND
 5V -------------------------> VCC
 GND ------------------------- GND
                               A  ── blue ──────────────>  COM pin 4 (A)
                               B  ── blue/white ────────>  COM pin 5 (B)
```

| ESP32-C3 pin | Goes to | Substitution |
|---|---|---|
| GPIO21 | MAX485 DI | `rs485_tx_pin` |
| GPIO20 | MAX485 RO, through the divider | `rs485_rx_pin` |
| GPIO3 | MAX485 DE + RE (bridged): high = send, low = receive | `rs485_de_re_pin` |
| 5V | MAX485 VCC | |
| GND | MAX485 GND (and the divider's 2.2 kΩ) | |

Notes:

- The Solax RS485 is on pins 4 and 5 of the COM port (RJ45): pin 4 = A (blue in a T568A/B
  cable), pin 5 = B (blue/white). Other models may differ; check the manual. If the
  inverter does not answer, swap A and B first.
- Avoid GPIO2/8/9 (strapping pins) and GPIO18/19 (USB) for the RS485 lines.
- With the module powered and idle, GPIO20 should read about 3.3 V.
- The inverter only answers on RS485 while it has PV power. At night the bridge reports
  0 W and SunSpec state "sleeping", so the GX keeps the inverter listed.
- Logs go over the USB port (`hardware_uart: USB_SERIAL_JTAG`), so the hardware UART stays
  free for RS485.

## Solax side (Modbus RTU, function 0x04)

Solax "MIC" Gen2 single-phase input registers, read in one 39-register request:

| Reg | Value | Scale |
|---|---|---|
| 0x400 / 0x401 | PV1 / PV2 voltage | 0.1 V |
| 0x402 / 0x403 | PV1 / PV2 current | 0.1 A |
| 0x404 | Grid voltage | 0.1 V |
| 0x407 | Grid frequency | 0.01 Hz |
| 0x40A | Output current | 0.1 A |
| 0x40D | Temperature | 1 °C |
| 0x40E | Output power | 1 W |
| 0x40F | Run mode (0 waiting, 1 checking, 2 normal, 3 fault, 4 permanent fault) | |
| 0x414 / 0x415 | PV1 / PV2 power | 1 W |
| 0x423 | Total yield (U32, low word first) | 0.1 kWh |
| 0x425 | Today's yield (U32, low word first) | 0.1 kWh |

Serial number: holding registers 0x300–0x306 (14 ASCII chars). Firmware: holding 0x352 (DSP)
and 0x353 (ARM), value / 100.

Verified on a real X1-Mini (serial XM3…, firmware DSP 2.35 / ARM 1.52) over RS485 at 9600 baud,
address 1.

## SunSpec side (Modbus TCP, function 0x03 or 0x04)

Register image at PDU address 40000 (the first base address Victron probes):

| Address | Content |
|---|---|
| 40000 | `SunS` |
| 40002 | Model 1, Common (manufacturer, model, options, version, serial, device address) |
| 40070 | Model 101, single-phase inverter (A, V, W, Hz, WH, DC A/V/W, temperature, state) |
| 40122 | Model 120, Nameplate (WRtg = `max_power`) |
| 40150 | Model 160, MPPT with 2 modules (PV1, PV2) |
| 40200 | End marker (0xFFFF, 0) |

Operating state (101 `St`) mapping: run mode 0 -> STANDBY, 1 -> STARTING, 2 -> MPPT,
3/4 -> FAULT; inverter not answering on RS485 -> SLEEPING with 0 W. The raw Solax
run mode is also in `StVnd`.

Lifetime energy is kept in flash, so the GX still sees the right total after a reboot
at night, while the inverter is off.

Writes (function 0x06/0x10) are refused: there is no model 123, so the GX treats the
inverter as **not power-limitable** (no zero feed-in control).

## `rs485_resync`

Some RS485 transceiver modules (the common MAX485 board with a 120 Ω terminator and only
20 kΩ bias resistors) leave the bus undefined while nobody transmits. Each time the
transceiver switches from sending to receiving, a few garbage bytes arrive in front of
the reply, and ESPHome's `modbus` discards the whole reply because it does not start
with the device address. `rs485_resync` sits between the UART and `modbus` and, after
each request, drops bytes until the reply header (address + function code) appears:

```yaml
uart:
  id: rs485_uart
  # tx_pin, rx_pin, baud_rate, ...
  rx_full_threshold: 1   # needed on such a bus, see below

rs485_resync:
  id: rs485_clean
  uart_id: rs485_uart

modbus:
  uart_id: rs485_clean
```

Set `rx_full_threshold: 1` on the UART as well. On an unbiased bus the line drops low
right after the reply, so the ESP32 UART's idle timeout never fires. With the default
threshold (8 bytes at 9600 baud) the last bytes of every reply then stay in the UART until
the next exchange, and `modbus` times out with `timeout after partial response`.

The log line `Dropped N noise byte(s) before the reply` (tag `rs485_resync`) shows it at work.
The hardware alternative is removing the 120 Ω terminator (not needed below ~100 m at
9600 baud) or adding stronger bias resistors.

## `sunspec_server` options

```yaml
sunspec_server:
  id: sunspec
  port: 502
  unit_id: 126
  manufacturer: SolaX       # max 32 chars
  model: X1-Mini            # max 32 chars
  options: ESPHome          # max 16 chars
  version: 1.0.0            # max 16 chars
  serial_number: XBE...     # required, max 32 chars
  max_power: 3000           # required, W
  stale_timeout: 60s
  max_clients: 4
  persist_energy: true
  ac_power: sensor_id       # required, W; its updates also signal "inverter online"
  # optional sensor ids:
  ac_voltage, ac_current, ac_frequency, energy_total (kWh), temperature, run_mode,
  pv1_voltage, pv1_current, pv1_power, pv2_voltage, pv2_current, pv2_power
```

`id(sunspec).is_inverter_online()` and `id(sunspec).client_count()` are available in lambdas.

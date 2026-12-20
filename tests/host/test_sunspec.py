#!/usr/bin/env python3
"""Host tests for sunspec_server: reads it the way Victron's dbus-fronius does.

usage: python3 test_sunspec.py <path-to-harness-binary>
(run_tests.sh builds the harness and runs this.)
"""

import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

PORT = 15020
STALE_MS = 1500
UNIT = 126
BASE = 40000

failures = 0
seen_log = []  # harness output consumed by dump()


def check(name, cond, detail=""):
    global failures
    print(f"  {'PASS' if cond else 'FAIL'}  {name}{'  ' + str(detail) if detail and not cond else ''}")
    if not cond:
        failures += 1


class Client:
    def __init__(self):
        for _ in range(50):
            try:
                self.s = socket.create_connection(("127.0.0.1", PORT), timeout=2)
                break
            except OSError:
                time.sleep(0.05)
        self.tid = 0

    def raw(self, unit, fc, payload):
        self.tid += 1
        pdu = bytes([unit, fc]) + payload
        self.s.sendall(struct.pack(">HHH", self.tid, 0, len(pdu)) + pdu)
        return self.recv_frame()

    def recv_frame(self):
        head = self._recv(7)
        tid, proto, length, unit = struct.unpack(">HHHB", head)
        return tid, unit, self._recv(length - 1)

    def _recv(self, n):
        data = b""
        while len(data) < n:
            chunk = self.s.recv(n - len(data))
            if not chunk:
                raise ConnectionError("closed")
            data += chunk
        return data

    def read(self, start, count, unit=UNIT, fc=3):
        _, _, pdu = self.raw(unit, fc, struct.pack(">HH", start, count))
        if pdu[0] & 0x80:
            return ("exception", pdu[1])
        return list(struct.unpack(f">{pdu[1] // 2}H", pdu[2:]))

    def close(self):
        self.s.close()


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def scale(raw, sf, signed=False):
    if sf == 0x8000:
        return None
    if (signed and raw == 0x8000) or (not signed and raw == 0xFFFF):
        return None
    return (s16(raw) if signed else raw) * 10 ** s16(sf)


def text(regs):
    return b"".join(struct.pack(">H", r) for r in regs).rstrip(b"\0").decode().strip()


def start_harness(binary, prefs, *extra):
    env = dict(os.environ, HOST_PREFS_DIR=prefs)
    p = subprocess.Popen([binary, str(PORT), str(STALE_MS), *extra], stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
    time.sleep(0.3)
    return p


def cmd(p, line):
    p.stdin.write(line + "\n")
    p.stdin.flush()
    time.sleep(0.1)


def dump(p):
    """Sensor states as Home Assistant would get them."""
    cmd(p, "dump")
    states = {}
    while len(states) < 13:
        line = p.stdout.readline()
        seen_log.append(line)
        if line.startswith("sensor "):
            _, name, value = line.split()
            states[name] = value
    return states


def detect(c):
    """Mimics dbus-fronius SunspecDetector: returns dict of model -> start address."""
    models = {}
    marker = c.read(BASE, 2)
    check("SunS marker at 40000", marker == [0x5375, 0x6E53], marker)
    addr = BASE + 2
    while True:
        mid, length = c.read(addr, 2)
        if mid == 0xFFFF:
            break
        models[mid] = (addr, length)
        addr += length + 2
        if len(models) > 10:
            break
    return models


def main():
    binary = sys.argv[1]
    prefs = tempfile.mkdtemp(prefix="sunspec_prefs_")

    print("== Detection (as dbus-fronius) ==")
    p = start_harness(binary, prefs)
    time.sleep(0.2)
    c = Client()
    models = detect(c)
    check("model chain is 1, 101, 120, 160", list(models) == [1, 101, 120, 160], list(models))

    a1, l1 = models[1]
    m1 = c.read(a1, l1 + 2)
    check("model 1 reply >= 66 registers", len(m1) >= 66, len(m1))
    check("manufacturer", text(m1[2:18]) == "SolaX", text(m1[2:18]))
    check("model", text(m1[18:34]) == "X1-Boost G2", text(m1[18:34]))
    check("version", text(m1[42:50]) == "1.0.0", text(m1[42:50]))
    check("serial (unique id) non-empty", text(m1[50:66]) == "XBE3000TEST01", text(m1[50:66]))
    check("phase count = 101 % 10 = 1", 101 % 10 == 1)

    a120, _ = models[120]
    n = c.read(a120, 28)
    check("max power WRtg = 3000 W", scale(n[3], n[4]) == 3000, n[3:5])
    check("no storage capacity", scale(n[21], n[22]) is None)

    a160, l160 = models[160]
    check("2 MPPT trackers", (l160 - 8) // 20 == 2, l160)

    print("== Poll (as SunspecUpdater, int model: 52 registers) ==")
    a101, _ = models[101]
    v = c.read(a101, 52)
    check("52 registers returned", len(v) == 52, len(v))
    check("AC current 7.7 A", abs(scale(v[2], v[6]) - 7.7) < 0.011, scale(v[2], v[6]))
    check("phase A current", abs(scale(v[3], v[6]) - 7.7) < 0.011)
    check("phase B/C current not implemented", scale(v[4], v[6]) is None and scale(v[5], v[6]) is None)
    check("AC voltage 231.1 V", abs(scale(v[10], v[13]) - 231.1) < 0.01, scale(v[10], v[13]))
    check("AC power 1760 W", scale(v[14], v[15], True) == 1760, scale(v[14], v[15], True))
    check("frequency 49.98 Hz", abs(scale(v[16], v[17]) - 49.98) < 0.001, scale(v[16], v[17]))
    wh = ((v[24] << 16) | v[25]) * 10 ** s16(v[26])
    check("total energy 4321.5 kWh", wh == 4321500, wh)
    check("DC power 1826 W", scale(v[31], v[32], True) == 1826, scale(v[31], v[32], True))
    check("temperature 41 C", scale(v[33], v[37], True) == 41)
    check("state MPPT (4)", v[38] == 4, v[38])
    check("vendor state = Solax run mode 2", v[39] == 2, v[39])
    check("FC 04 gives the same data", c.read(a101, 52, fc=4)[:40] == c.read(a101, 52)[:40])

    t = c.read(a160 + 3, 20 * 2 - 1)
    dcv_sf, dcw_sf = t[0], t[1]
    check("tracker 1: 351.2 V", abs(scale(t[17], dcv_sf) - 351.2) < 0.01, scale(t[17], dcv_sf))
    check("tracker 1: 1826 W", scale(t[18], dcw_sf) == 1826, scale(t[18], dcw_sf))
    check("tracker 2: 0 V", scale(t[37], dcv_sf) == 0, scale(t[37], dcv_sf))

    print("== Protocol edge cases ==")
    check("other unit id -> exception 0x0A", c.read(BASE, 2, unit=1) == ("exception", 0x0A))
    check("start 0 -> exception 2", c.read(0, 2) == ("exception", 2))
    check("start 50000 -> exception 2", c.read(50000, 2) == ("exception", 2))
    check("read past end marker -> exception 2", c.read(BASE + 200, 3) == ("exception", 2))
    check("last two registers readable", c.read(BASE + 200, 2) == [0xFFFF, 0])
    check("count 126 -> exception 3", c.read(BASE, 126) == ("exception", 3))
    _, _, pdu = c.raw(UNIT, 6, struct.pack(">HH", BASE + 100, 1))
    check("write (FC 06) refused -> exception 1", pdu[0] == 0x86 and pdu[1] == 1, pdu.hex())
    _, _, pdu = c.raw(UNIT, 16, struct.pack(">HHB", BASE + 100, 1, 2) + b"\0\1")
    check("write (FC 16) refused -> exception 1", pdu[0] == 0x90 and pdu[1] == 1, pdu.hex())

    # Request split over two TCP segments
    frame = struct.pack(">HHHBBHH", 0x1234, 0, 6, UNIT, 3, BASE, 2)
    c.s.sendall(frame[:5])
    time.sleep(0.05)
    c.s.sendall(frame[5:])
    tid, _, pdu = c.recv_frame()
    check("split frame answered, transaction id kept", tid == 0x1234 and pdu[2:] == b"SunS", (tid, pdu))

    # Two requests in one TCP segment
    f1 = struct.pack(">HHHBBHH", 1, 0, 6, UNIT, 3, BASE, 2)
    f2 = struct.pack(">HHHBBHH", 2, 0, 6, UNIT, 3, a101 + 14, 2)
    c.s.sendall(f1 + f2)
    r1, r2 = c.recv_frame(), c.recv_frame()
    check("pipelined frames answered in order", r1[0] == 1 and r2[0] == 2, (r1[0], r2[0]))

    print("== Several clients ==")
    extra = [Client() for _ in range(4)]  # 5 total, max_clients 4 -> oldest dropped
    time.sleep(0.2)
    ok = all(e.read(BASE, 2) == [0x5375, 0x6E53] for e in extra[1:])
    check("newest clients served when limit reached", ok)
    for e in extra:
        e.close()

    print("== Run modes ==")
    c2 = Client()
    cmd(p, "set run_mode 0")
    cmd(p, "set ac_power 0")
    check("run mode 0 (waiting), 0 W -> STANDBY (8)", c2.read(a101 + 38, 1) == [8])
    cmd(p, "set run_mode 1")
    check("run mode 1 (checking) -> STARTING (3)", c2.read(a101 + 38, 1) == [3])
    cmd(p, "set run_mode 3")
    check("run mode 3 (fault) -> FAULT (7)", c2.read(a101 + 38, 1) == [7])
    cmd(p, "set run_mode 2")
    cmd(p, "set ac_power 1500")
    check("back to normal -> MPPT (4), 1500 W", c2.read(a101 + 14, 1) == [1500] and c2.read(a101 + 38, 1) == [4])

    print("== Inverter goes to sleep ==")
    cmd(p, "stop")
    time.sleep(STALE_MS / 1000 + 1.2)
    v = c2.read(a101, 52)
    check("state SLEEPING (2)", v[38] == 2, v[38])
    check("power 0 W", scale(v[14], v[15], True) == 0, scale(v[14], v[15], True))
    check("current 0 A", scale(v[2], v[6]) == 0)
    check("voltage not implemented", scale(v[10], v[13]) is None)
    wh = ((v[24] << 16) | v[25])
    check("energy kept while asleep", wh == 4321500, wh)
    ha = dump(p)
    check("HA: AC power 0", ha["ac_power"] == "0", ha["ac_power"])
    check("HA: AC current 0", ha["ac_current"] == "0", ha["ac_current"])
    check("HA: PV power 0", ha["pv1_power"] == "0" and ha["pv2_power"] == "0", ha)
    check("HA: AC voltage unknown", ha["ac_voltage"] == "nan", ha["ac_voltage"])
    check("HA: frequency unknown", ha["ac_frequency"] == "nan", ha["ac_frequency"])
    check("HA: temperature unknown", ha["temperature"] == "nan", ha["temperature"])
    check("HA: total energy kept", ha["energy_total"] == "4321.5", ha["energy_total"])
    time.sleep(0.5)
    check("own night values do not count as inverter answers", c2.read(a101 + 38, 1) == [2])
    cmd(p, "start")
    time.sleep(0.3)
    check("wakes up again -> MPPT", c2.read(a101 + 38, 1) == [4])
    ha = dump(p)
    check("HA: live power again after wake-up", ha["ac_power"] == "1500", ha["ac_power"])
    c.close()
    c2.close()
    cmd(p, "quit")
    log = "".join(seen_log) + p.stdout.read()
    p.wait(timeout=5)
    check("log reports going offline", "No inverter data" in log)
    check("log reports coming back", "Inverter data is live" in log)

    print("== Reboot at night: energy restored from flash ==")
    p = start_harness(binary, prefs, "asleep")
    c = Client()
    v = c.read(a101, 52)
    wh = ((v[24] << 16) | v[25])
    check("energy restored after reboot", wh == 4321500, wh)
    check("state SLEEPING before first inverter answer", v[38] == 2, v[38])
    c.close()
    time.sleep(STALE_MS / 1000 + 0.5)
    ha = dump(p)
    check("HA: total energy shown from flash after night reboot", ha["energy_total"] == "4321.5", ha["energy_total"])
    check("HA: AC power 0 after night reboot", ha["ac_power"] == "0", ha["ac_power"])
    cmd(p, "quit")
    p.wait(timeout=5)

    print("== Reboot with empty flash ==")
    empty = tempfile.mkdtemp(prefix="sunspec_prefs_")
    p = start_harness(binary, empty, "asleep")
    c = Client()
    v = c.read(a101, 52)
    check("energy 0 (not implemented) when nothing known", ((v[24] << 16) | v[25]) == 0)
    c.close()
    cmd(p, "quit")
    p.wait(timeout=5)

    print(f"\n{'ALL PASSED' if failures == 0 else f'{failures} FAILED'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

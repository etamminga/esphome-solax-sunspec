// Host test for rs485_resync, using byte streams captured from a real Solax X1-Mini
// behind a MAX485 module with an unbiased bus.
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#include "rs485_resync.h"

using namespace esphome;

class FakeUart : public uart::UARTComponent {
 public:
  std::deque<uint8_t> rx;
  std::vector<uint8_t> tx;
  void write_array(const uint8_t *d, size_t n) override { tx.assign(d, d + n); }
  bool peek_byte(uint8_t *d) override {
    if (rx.empty()) return false;
    *d = rx.front();
    return true;
  }
  bool read_array(uint8_t *d, size_t n) override {
    if (rx.size() < n) return false;
    for (size_t i = 0; i < n; i++) { d[i] = rx.front(); rx.pop_front(); }
    return true;
  }
  size_t available() override { return rx.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void feed(const std::vector<uint8_t> &b) { rx.insert(rx.end(), b.begin(), b.end()); }
 protected:
  void check_logger_conflict() override {}
};

static int failures = 0;
static void check(const char *name, bool ok) {
  std::printf("  %s  %s\n", ok ? "PASS" : "FAIL", name);
  if (!ok) failures++;
}

static std::vector<uint8_t> read_all(rs485_resync::RS485Resync &f) {
  std::vector<uint8_t> out;
  size_t n;
  while ((n = f.available()) > 0) {
    std::vector<uint8_t> chunk(n);
    if (!f.read_array(chunk.data(), n)) break;
    out.insert(out.end(), chunk.begin(), chunk.end());
  }
  return out;
}

int main() {
  const std::vector<uint8_t> request = {0x01, 0x04, 0x04, 0x00, 0x00, 0x27, 0xB1, 0x20};
  // Real 83-byte reply logged by the ESP (after the noise), split where the log split it.
  std::vector<uint8_t> reply = {0x01, 0x04, 0x4E, 0x06, 0x5E, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x08, 0xEC};
  std::vector<uint8_t> rest = {0x00, 0x00, 0x00, 0x00, 0x13, 0x85, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00,
                               0x00, 0x00, 0x00, 0x1C, 0x00, 0x09, 0x00, 0x02};
  rest.resize(83 - reply.size(), 0x00);  // full reply is 3 + 0x4E + 2 = 83 bytes
  // (tail is not byte-exact; the filter only uses the header and the byte count)

  FakeUart inner;
  inner.set_baud_rate(9600);
  rs485_resync::RS485Resync f;
  f.set_inner(&inner);
  f.setup();
  check("baud rate copied from the real UART", f.get_baud_rate() == 9600);

  f.write_array(request.data(), request.size());
  check("request forwarded unchanged", inner.tx == request);

  // Noise exactly as logged, then the reply in two bursts
  inner.feed({0x00, 0xEB, 0xCA, 0x00, 0x00});
  check("nothing available while only noise arrived", f.available() == 0);
  inner.feed(reply);
  check("incomplete reply held back", f.available() == 0);
  inner.feed(rest);
  auto got = read_all(f);
  std::vector<uint8_t> full = reply;
  full.insert(full.end(), rest.begin(), rest.end());
  check("reply starts with 01 04 after noise", got.size() >= 2 && got[0] == 0x01 && got[1] == 0x04);
  check("complete reply delivered in one piece, untouched", got == full);
  check("5 noise bytes counted", f.get_dropped_total() == 5);

  // Noise containing the address byte (01) not followed by 04
  f.write_array(request.data(), request.size());
  inner.feed({0x00, 0x01, 0x00, 0x01, 0x01});
  inner.feed(std::vector<uint8_t>(full.begin() + 1, full.end()));
  got = read_all(f);
  check("stray 01 bytes in noise skipped", got == full);

  // Exception reply (function | 0x80)
  f.write_array(request.data(), request.size());
  inner.feed({0x00, 0xD4, 0x85, 0x01, 0x84, 0x02, 0xC2, 0xC1});
  got = read_all(f);
  check("exception reply 01 84 recognised", got == std::vector<uint8_t>({0x01, 0x84, 0x02, 0xC2, 0xC1}));

  // Address byte at the end of a burst, function code in the next one
  f.write_array(request.data(), request.size());
  inner.feed({0x00, 0x00, 0x01});
  check("held address byte not delivered yet", f.available() == 0);
  inner.feed(std::vector<uint8_t>(full.begin() + 1, full.end()));
  got = read_all(f);
  check("header split over two bursts", got == full);

  // Clean bus: no noise at all
  f.write_array(request.data(), request.size());
  inner.feed(full);
  got = read_all(f);
  check("clean reply passes unchanged", got == full);

  // Leftover bytes from an old exchange are dropped by the next request
  inner.feed({0xDE, 0xAD});
  f.write_array(request.data(), request.size());
  inner.feed(full);
  got = read_all(f);
  check("old leftovers do not end up in the next reply", got == full);

  // Trailing 00 after a complete reply, as logged at dusk
  f.write_array(request.data(), request.size());
  inner.feed({0x00});
  inner.feed(reply);
  inner.feed(rest);
  inner.feed({0x00});
  got = read_all(f);
  check("complete 83-byte reply delivered", got.size() == 83 && got[0] == 0x01 && got[1] == 0x04);
  check("trailing 00 after the reply dropped", got.size() == 83);
  check("trailing byte counted", f.get_trailing_total() >= 1);
  inner.feed({0x00, 0x00});
  check("bytes with no request outstanding are dropped", f.available() == 0);

  // Exception reply followed by trailing noise
  f.write_array(request.data(), request.size());
  inner.feed({0x00, 0x01, 0x84, 0x02, 0xC2, 0xC1, 0x00, 0xFF});
  got = read_all(f);
  check("exception reply cut at 5 bytes", got == std::vector<uint8_t>({0x01, 0x84, 0x02, 0xC2, 0xC1}));

  // Serial number reply (FC 03, 14 data bytes) with trailing 00
  const std::vector<uint8_t> sn_req = {0x01, 0x03, 0x03, 0x00, 0x00, 0x07, 0x04, 0x4C};
  const std::vector<uint8_t> sn_reply = {0x01, 0x03, 0x0E, 0x58, 0x4D, 0x33, 0x32, 0x35, 0x32, 0x48,
                                         0x42, 0x30, 0x33, 0x32, 0x31, 0x36, 0x39, 0x58, 0xD1};
  f.write_array(sn_req.data(), sn_req.size());
  inner.feed({0x00});
  inner.feed(sn_reply);
  inner.feed({0x00});
  got = read_all(f);
  check("serial number reply delivered exactly", got == sn_reply);

  // Reply arriving one byte at a time
  f.write_array(sn_req.data(), sn_req.size());
  size_t total = 0;
  bool early = false;
  for (uint8_t b : sn_reply) {
    inner.feed({b});
    size_t n = read_all(f).size();
    if (n > 0 && total + n < sn_reply.size()) early = true;
    total += n;
  }
  check("nothing delivered before the reply is complete", !early);
  inner.feed({0x00});
  total += read_all(f).size();
  check("byte-by-byte reply delivered exactly", total == sn_reply.size());

  // peek_byte
  f.write_array(request.data(), request.size());
  inner.feed({0x00});
  inner.feed(full);
  uint8_t p = 0;
  check("peek returns the address byte", f.peek_byte(&p) && p == 0x01);

  std::printf("\n%s\n", failures ? "FAILED" : "ALL PASSED");
  return failures ? 1 : 0;
}

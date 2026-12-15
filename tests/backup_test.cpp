#include "backup_format.h"
#include <cassert>
#include <iostream>
#include <vector>
using namespace pbx_backup;
int main() {
  std::vector<uint8_t> data(file_size, 0xff);
  Header h;
  strcpy(h.firmware, "3.7.0");
  Settings s;
  s.present = 15;
  s.wifi.version = 2;
  strcpy(s.wifi.ssid, "Testnetz"); strcpy(s.wifi.password, "Testpasswort");
  s.options.display_ms = 700;
  s.mqtt.enabled = 1; strcpy(s.mqtt.host, "broker.test"); strcpy(s.mqtt.password, "Brokerpasswort");
  s.history.interval_s = 42;
  memcpy(data.data(), &h, sizeof(h));
  memcpy(data.data() + sizeof(h), &s, sizeof(s));
  seal(data.data());
  assert(envelope_valid(data.data(), data.size()));
  assert(!envelope_valid(data.data(), data.size() - 1));
  assert(!envelope_valid(data.data(), data.size() + 1));
  for (size_t at : {size_t(0), size_t(8), size_t(12), size_t(16), size_t(20), size_t(56), size_t(60),
                    sizeof(Header), sizeof(Header) + sizeof(Settings), file_size - 1}) {
    data[at] ^= 1; assert(!envelope_valid(data.data(), data.size())); data[at] ^= 1;
  }
  auto reject = [&](Settings bad) {
    memcpy(data.data() + sizeof(h), &bad, sizeof(bad)); seal(data.data());
    assert(!envelope_valid(data.data(), data.size()));
  };
  auto bad = s; bad.present = 16; reject(bad);
  bad = s; bad.wifi.version = 3; reject(bad);
  bad = s; bad.wifi.mode = wifi_policy::FIXED; reject(bad);
  bad = s; bad.options.display_ms = 1; reject(bad);
  bad = s; bad.mqtt.port = 0; reject(bad);
  bad = s; bad.history.interval_s = 0; reject(bad);
  bad = s; memset(bad.mqtt.password, 'x', sizeof(bad.mqtt.password)); reject(bad);
  memcpy(data.data() + sizeof(h), &s, sizeof(s)); seal(data.data());
  struct Target {
    int fail = 0, calls = 0; bool pending = true;
    bool schema(const uint8_t *, size_t n) { assert(n == schema_store::region_size); return ++calls != fail; }
    bool settings(const uint8_t *, size_t n) { assert(n == sizeof(Settings)); return ++calls != fail; }
    bool finish() { if (++calls == fail) return false; pending = false; return true; }
  };
  for (int step = 1; step <= 3; ++step) {
    Target t; t.fail = step;
    assert(!apply(t, data.data())); assert(t.pending && t.calls == step);
    t.fail = t.calls = 0;
    assert(apply(t, data.data())); assert(!t.pending && t.calls == 3);
  }
  s.present = 0; s.wifi = {}; memcpy(data.data() + sizeof(h), &s, sizeof(s)); seal(data.data());
  assert(envelope_valid(data.data(), data.size()));
  std::cout << "Bestanden: Sicherungsformat, CRC, Grenzen, Einstellversionen, WLAN, MQTT und wiederholbare Übernahme nach Fehler.\n";
}

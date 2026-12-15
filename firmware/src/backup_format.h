#pragma once
#include "runtime_options.h"
#include "wifi_policy.h"
#include "mqtt_policy.h"
#include "history_store.h"
#include "schema_store.h"
#include <cstddef>
#include <cstring>

namespace pbx_backup {
// Nur Anwendungsdaten übertragen. MAC-Adresse, Funkkalibrierung und Firmware bleiben getrennt.
struct Settings {
  uint32_t present = 0;
  wifi_policy::StoredWifi wifi{};
  pbx::RuntimeOptions options;
  pbx_mqtt::Settings mqtt;
  pbx_history::Settings history;
  bool valid() const {
    return !(present & ~15U) && (!(present & 1) || wifi_policy::valid(wifi)) &&
           (!(present & 2) || options.valid()) && (!(present & 4) || mqtt.valid()) &&
           (!(present & 8) || history.valid());
  }
};
struct Header {
  char magic[8] = {'P', 'B', 'X', 'B', 'A', 'K', '1', 0};
  uint32_t version = 1, settings_size = sizeof(Settings), schema_size = schema_store::region_size;
  uint32_t payload_crc = 0;
  char firmware[32]{};
  uint32_t header_crc = 0, reserved = 0;
};
static_assert(sizeof(Header) == 64);
static_assert(sizeof(Settings) == 544);
constexpr size_t file_size = sizeof(Header) + sizeof(Settings) + schema_store::region_size;
constexpr size_t staging_address = 0x840000, staging_size = 0x220000;
static_assert(file_size + schema_store::sector < staging_size);
inline bool header_valid(const Header &h) {
  const Header expected;
  return !memcmp(h.magic, expected.magic, sizeof(h.magic)) && h.version == 1 &&
         h.settings_size == sizeof(Settings) && h.schema_size == schema_store::region_size &&
         !h.reserved && memchr(h.firmware, 0, sizeof(h.firmware)) &&
         h.header_crc == schema_store::crc(&h, offsetof(Header, header_crc));
}
inline void seal(uint8_t *data) {
  Header h;
  memcpy(&h, data, sizeof(h));
  h.payload_crc = schema_store::crc(data + sizeof(h), file_size - sizeof(h));
  h.header_crc = schema_store::crc(&h, offsetof(Header, header_crc));
  memcpy(data, &h, sizeof(h));
}
inline bool envelope_valid(const uint8_t *data, size_t size) {
  if (size != file_size) return false;
  Header h;
  memcpy(&h, data, sizeof(h));
  Settings s;
  memcpy(&s, data + sizeof(h), sizeof(s));
  return header_valid(h) && s.valid() &&
         h.payload_crc == schema_store::crc(data + sizeof(h), size - sizeof(h));
}
// Ein Auftrag bleibt nach Stromausfall vollständig vorgemerkt. Jeder Schritt ist wiederholbar.
template <class Target> bool apply(Target &target, const uint8_t *data) {
  return target.schema(data + sizeof(Header) + sizeof(Settings), schema_store::region_size) &&
         target.settings(data + sizeof(Header), sizeof(Settings)) && target.finish();
}
} // Namensraum pbx_backup

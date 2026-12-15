#include "backup.h"
#include "backup_format.h"
#include "schema_validation.h"
#include "capture_api.h"
#include "history.h"
#include "http_connections.h"
#include "ota.h"
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <algorithm>
#include <memory>
#include <string>

namespace {
using namespace pbx_backup;
httpd_handle_t server;
const char *csrf;
QueueHandle_t jobs;
esp_timer_handle_t restart_timer;
uint64_t send_deadline;
struct Job { httpd_req_t *request; bool restore; };
struct MemoryFlash {
  const uint8_t *data;
  bool read(size_t at, void *out, size_t n) {
    if (at > schema_store::region_size || n > schema_store::region_size - at) return false;
    memcpy(out, data + at, n); return true;
  }
};
struct PartitionFlash {
  const esp_partition_t *partition;
  bool read(size_t at, void *out, size_t n) {
    return esp_partition_read(partition, at, out, n) == ESP_OK;
  }
};
const esp_partition_t *region(const char *label, size_t address, size_t size) {
  const auto *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
  if (p) return p->address == address && p->size == size ? p : nullptr;
  uint32_t capacity;
  if (esp_flash_get_size(nullptr, &capacity) != ESP_OK || address + size > capacity) return nullptr;
  if (esp_partition_register_external(nullptr, address, size, label, ESP_PARTITION_TYPE_DATA,
                                     ESP_PARTITION_SUBTYPE_DATA_UNDEFINED, &p) != ESP_OK) return nullptr;
  return p;
}
const esp_partition_t *schema_region() {
  return region("pbx_schema", schema_store::region_address, schema_store::region_size);
}
const esp_partition_t *staging_region() {
  return region("pbx_restore", staging_address, staging_size);
}
// Interne Schreibpuffer verwenden. PSRAM kann während eines Flashzugriffs nicht gelesen werden.
bool write(const esp_partition_t *p, size_t at, const uint8_t *data, size_t size) {
  uint8_t block[1024];
  while (size) {
    const size_t n = std::min(sizeof(block), size);
    memcpy(block, data, n);
    if (esp_partition_write(p, at, block, n) != ESP_OK) return false;
    data += n; at += n; size -= n;
    vTaskDelay(1);
  }
  return true;
}
bool erase(const esp_partition_t *p, size_t size) {
  for (size_t at = 0; at < size; at += schema_store::sector) {
    if (esp_partition_erase_range(p, at, schema_store::sector) != ESP_OK) return false;
    vTaskDelay(1);
  }
  return true;
}
struct Slot { const char *space, *key; size_t offset, size; };
const Slot slots[] = {
  {"pbx_wifi", "credentials", offsetof(Settings, wifi), sizeof(Settings::wifi)},
  {"pbx_options", "options", offsetof(Settings, options), sizeof(Settings::options)},
  {"pbx_mqtt", "settings", offsetof(Settings, mqtt), sizeof(Settings::mqtt)},
  {"pbx_history", "settings", offsetof(Settings, history), sizeof(Settings::history)},
};
bool load_settings(Settings &settings) {
  for (unsigned i = 0; i < 4; ++i) {
    const auto &slot = slots[i];
    nvs_handle_t h;
    auto e = nvs_open(slot.space, NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND) continue;
    if (e != ESP_OK) return false;
    uint8_t value[sizeof(Settings)]{};
    size_t n = sizeof(value);
    e = nvs_get_blob(h, slot.key, value, &n);
    nvs_close(h);
    if (e == ESP_ERR_NVS_NOT_FOUND) continue;
    if (e != ESP_OK) return false;
    if (i == 0) {
      if (!wifi_policy::decode(value, n, settings.wifi)) return false;
    } else {
      if (n != slot.size) return false;
      memcpy(reinterpret_cast<uint8_t *>(&settings) + slot.offset, value, n);
    }
    settings.present |= 1U << i;
  }
  return settings.valid();
}
bool store_settings(const Settings &settings) {
  for (unsigned i = 0; i < 4; ++i) {
    const auto &slot = slots[i];
    nvs_handle_t h;
    if (nvs_open(slot.space, NVS_READWRITE, &h) != ESP_OK) return false;
    auto e = settings.present & (1U << i)
      ? nvs_set_blob(h, slot.key, reinterpret_cast<const uint8_t *>(&settings) + slot.offset, slot.size)
      : nvs_erase_key(h, slot.key);
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
    if (e == ESP_OK) e = nvs_commit(h);
    if (e == ESP_OK) {
      uint8_t check[sizeof(Settings)]{};
      size_t n = sizeof(check);
      const auto read = nvs_get_blob(h, slot.key, check, &n);
      if (settings.present & (1U << i)) {
        if (read != ESP_OK || n != slot.size ||
            memcmp(check, reinterpret_cast<const uint8_t *>(&settings) + slot.offset, n)) e = ESP_FAIL;
      } else if (read != ESP_ERR_NVS_NOT_FOUND) e = ESP_FAIL;
    }
    nvs_close(h);
    if (e != ESP_OK) return false;
  }
  return true;
}
bool schema_valid(const uint8_t *data) {
  MemoryFlash flash{data};
  for (bool image : {true, false}) {
    const size_t offset = image ? 0 : 2 * schema_store::image_bank;
    const size_t capacity = image ? schema_store::image_bank : schema_store::layout_bank;
    const auto record = schema_store::load(flash, offset, capacity);
    if (record.bank < 0) {
      // Eine leere Sicherung ist zulässig. Beschädigte Bankköpfe sind es nicht.
      for (size_t i = offset; i < offset + 2 * capacity; ++i)
        if (data[i] != 0xff) return false;
      continue;
    }
    const size_t at = offset + record.bank * capacity + schema_store::sector;
    if (image) {
      uint32_t format; uint16_t width, height;
      if (!schema_validation::image_info(data + at, record.header.size, format, width, height) ||
          format != record.header.format || width != record.header.width || height != record.header.height) return false;
    } else {
      if (record.header.size > schema_store::layout_limit) return false;
      std::string body(reinterpret_cast<const char *>(data + at), record.header.size);
      auto *json = cJSON_ParseWithLength(body.c_str(), body.size() + 1);
      if (!json) return false;
      cJSON_DeleteItemFromObjectCaseSensitive(json, "revision");
      cJSON_AddNumberToObject(json, "revision", 0);
      char *printed = cJSON_PrintUnformatted(json);
      cJSON_Delete(json);
      if (!printed) return false;
      uint32_t revision; std::string normalized;
      const bool valid = schema_validation::normalize_layout(printed, strlen(printed), revision, normalized);
      cJSON_free(printed);
      if (!valid) return false;
    }
  }
  return true;
}
bool valid(const uint8_t *data) {
  return envelope_valid(data, file_size) && schema_valid(data + sizeof(Header) + sizeof(Settings));
}
bool snapshot(uint8_t *data) {
  Header header;
  snprintf(header.firmware, sizeof(header.firmware), "%s", esp_app_get_description()->version);
  memcpy(data, &header, sizeof(header));
  Settings settings;
  if (!load_settings(settings)) return false;
  memcpy(data + sizeof(Header), &settings, sizeof(settings));
  auto *out = data + sizeof(Header) + sizeof(Settings);
  memset(out, 0xff, schema_store::region_size);
  const auto *p = schema_region();
  if (!p) return false;
  PartitionFlash flash{p};
  // Nur die jüngsten gültigen Daten sichern. Alte Bilder und verworfene Änderungen auslassen.
  for (bool image : {true, false}) {
    const size_t offset = image ? 0 : 2 * schema_store::image_bank;
    const size_t capacity = image ? schema_store::image_bank : schema_store::layout_bank;
    const auto record = schema_store::load(flash, offset, capacity);
    if (record.bank < 0) continue;
    memcpy(out + offset, &record.header, sizeof(record.header));
    if (!flash.read(offset + record.bank * capacity + schema_store::sector,
                    out + offset + schema_store::sector, record.header.size)) return false;
  }
  seal(data);
  return valid(data);
}
esp_err_t response(httpd_req_t *req, const char *message, const char *status = "400 Bad Request") {
  auto *json = cJSON_CreateObject();
  cJSON_AddStringToObject(json, "error", message);
  char *body = cJSON_PrintUnformatted(json); cJSON_Delete(json);
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  const auto e = body ? httpd_resp_sendstr(req, body) : ESP_FAIL;
  cJSON_free(body); return e;
}
void wake(void *) {}
void restart(void *) { esp_restart(); }
int normal_send(httpd_handle_t, int fd, const char *data, size_t size, int flags) {
  const int n = send(fd, data, size, flags);
  return n > 0 || !size ? n : HTTPD_SOCK_ERR_FAIL;
}
int limited_send(httpd_handle_t s, int fd, const char *data, size_t size, int flags) {
  if (uint64_t(esp_timer_get_time()) >= send_deadline) return HTTPD_SOCK_ERR_TIMEOUT;
  return normal_send(s, fd, data, size, flags);
}
void worker(void *) {
  Job job;
  for (;;) {
    xQueueReceive(jobs, &job, portMAX_DELAY);
    auto *req = job.request;
    const int fd = httpd_req_to_sockfd(req);
    bool reboot = false, close = false;
    auto *data = static_cast<uint8_t *>(history_capture_allocate(file_size));
    if (!data) response(req, "Zu wenig Speicher für die Sicherung.", "503 Service Unavailable");
    else if (!bus_pause()) response(req, "Bus konnte nicht angehalten werden.", "503 Service Unavailable");
    else {
      timeval timeout{1, 0};
      send_deadline = esp_timer_get_time() + 120000000;
      const bool socket_ok = setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0 &&
          httpd_sess_set_send_override(server, fd, limited_send) == ESP_OK;
      if (!socket_ok) close = true;
      else if (!job.restore) {
        if (!snapshot(data)) response(req, "Gespeicherte Daten konnten nicht gesichert werden.", "500 Internal Server Error");
        else {
          httpd_resp_set_type(req, "application/octet-stream");
          httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=probusx.pbxbackup");
          httpd_resp_set_hdr(req, "Cache-Control", "no-store");
          httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
          for (size_t at = 0; at < file_size && !close; at += 1024) {
            close = httpd_resp_send_chunk(req, reinterpret_cast<char *>(data + at),
                                         std::min<size_t>(1024, file_size - at)) != ESP_OK;
            vTaskDelay(1);
          }
          if (!close) close = httpd_resp_send_chunk(req, nullptr, 0) != ESP_OK;
        }
      } else {
        size_t at = 0;
        while (at < file_size && uint64_t(esp_timer_get_time()) < send_deadline) {
          char block[1024];
          const int n = httpd_req_recv(req, block, std::min(sizeof(block), file_size - at));
          if (n <= 0) break;
          memcpy(data + at, block, n); at += n;
        }
        if (at != file_size) {
          response(req, "Upload unvollständig. Einstellungen bleiben erhalten."); close = true;
        } else if (!valid(data)) response(req, "Sicherung beschädigt oder Format nicht unterstützt.");
        else {
          const auto *p = staging_region();
          const size_t rounded = (file_size + 4095) / 4096 * 4096;
          // Erst den alten Marker löschen. Den neuen Kopf zuletzt als Freigabe schreiben.
          bool staged = p && erase(p, rounded) &&
              write(p, sizeof(Header), data + sizeof(Header), file_size - sizeof(Header)) &&
              write(p, 0, data, sizeof(Header));
          if (staged) staged = esp_partition_read(p, 0, data, file_size) == ESP_OK && valid(data);
          if (!staged) {
            if (p) esp_partition_erase_range(p, 0, 4096);
            response(req, "Sicherung konnte nicht vorgemerkt werden. Bitte erneut versuchen.", "500 Internal Server Error");
          } else {
            // Auch nach verlorener HTTP-Antwort übernehmen. Reservierung und Bus bleiben gesperrt.
            reboot = true;
            send_deadline = esp_timer_get_time() + 5000000;
            ESP_ERROR_CHECK(esp_timer_start_once(restart_timer, 2000000));
            httpd_resp_set_status(req, "202 Accepted");
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            httpd_resp_sendstr(req, "{\"accepted\":true,\"restart\":true}");
          }
        }
      }
    }
    if (data) {
      // Zugangsdaten nicht im freigegebenen PSRAM hinterlassen.
      memset(data, 0, file_size);
      history_capture_release(data);
    }
    if (!reboot) bus_resume();
    httpd_sess_set_send_override(server, fd, normal_send);
    if (close) shutdown(fd, SHUT_RDWR);
    http_connections::protect_async(req, false);
    httpd_req_async_handler_complete(req);
    httpd_queue_work(server, wake, nullptr);
    if (!reboot) operation_give();
  }
}
esp_err_t handler(httpd_req_t *req) {
  http_connections::touch(req);
  char token[40]{}, type[80]{};
  if (httpd_req_get_hdr_value_str(req, "X-CSRF-Token", token, sizeof(token)) != ESP_OK || strcmp(token, csrf)) {
    response(req, "Seite bitte neu laden.", "403 Forbidden"); return ESP_FAIL;
  }
  const bool restore = !strcmp(req->uri, "/api/backup/restore");
  if ((!restore && req->content_len) || (restore && req->content_len != file_size)) {
    response(req, "Falsche Dateigröße.", "413 Payload Too Large"); return ESP_FAIL;
  }
  if (restore && (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
                  strcmp(type, "application/octet-stream"))) {
    response(req, "Binäre Sicherungsdatei erwartet.", "415 Unsupported Media Type"); return ESP_FAIL;
  }
  if (!ota_restart_allowed() || !operation_take()) {
    response(req, "Aufnahme, Update oder anderer Vorgang läuft.", "409 Conflict"); return ESP_FAIL;
  }
  httpd_req_t *async = nullptr;
  if (httpd_req_async_handler_begin(req, &async) != ESP_OK) {
    operation_give(); response(req, "Sicherung konnte nicht gestartet werden.", "503 Service Unavailable"); return ESP_FAIL;
  }
  http_connections::protect_async(async, true);
  Job job{async, restore};
  if (xQueueSend(jobs, &job, 0) != pdTRUE) {
    response(async, "Sicherung bereits belegt.", "503 Service Unavailable");
    shutdown(httpd_req_to_sockfd(async), SHUT_RDWR);
    http_connections::protect_async(async, false);
    httpd_req_async_handler_complete(async);
    operation_give();
  }
  return ESP_OK;
}
} // Namensraum

void backup_apply_pending() {
  const auto *stage = staging_region();
  Header header;
  if (!stage || esp_partition_read(stage, 0, &header, sizeof(header)) != ESP_OK || !header_valid(header)) return;
  auto *data = static_cast<uint8_t *>(heap_caps_malloc(file_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  ESP_ERROR_CHECK(data ? ESP_OK : ESP_ERR_NO_MEM);
  std::unique_ptr<uint8_t, decltype(&heap_caps_free)> memory(data, heap_caps_free);
  if (esp_partition_read(stage, 0, data, file_size) != ESP_OK || !valid(data)) {
    ESP_LOGE("backup", "Vorgemerkte Sicherung ungültig. Keine Einstellungen übernommen.");
    memset(data, 0, file_size); return;
  }
  const auto *schema = schema_region();
  ESP_ERROR_CHECK(schema ? ESP_OK : ESP_FAIL);
  ESP_ERROR_CHECK(nvs_flash_init());
  struct Target {
    const esp_partition_t *schema_partition, *stage;
    bool schema(const uint8_t *data, size_t n) {
      if (!erase(schema_partition, n) || !write(schema_partition, 0, data, n)) return false;
      uint8_t check[1024];
      for (size_t at = 0; at < n; at += sizeof(check)) {
        const size_t size = std::min(sizeof(check), n - at);
        if (esp_partition_read(schema_partition, at, check, size) != ESP_OK ||
            memcmp(check, data + at, size)) return false;
        vTaskDelay(1);
      }
      return true;
    }
    bool settings(const uint8_t *data, size_t) {
      Settings s; memcpy(&s, data, sizeof(s)); return store_settings(s);
    }
    bool finish() { return esp_partition_erase_range(stage, 0, 4096) == ESP_OK; }
  } target{schema, stage};
  // Bei Fehler bleibt der Auftrag erhalten. Der nächste Start wiederholt die Übernahme.
  ESP_ERROR_CHECK(pbx_backup::apply(target, data) ? ESP_OK : ESP_FAIL);
  // Nach erfolgreichem Abschluss auch die zwischengespeicherten Passwörter löschen.
  erase(stage, (file_size + 4095) / 4096 * 4096);
  memset(data, 0, file_size);
  ESP_LOGI("backup", "Sicherung übernommen.");
}
void backup_register(httpd_handle_t http, const char *token) {
  server = http; csrf = token;
  jobs = xQueueCreate(1, sizeof(Job));
  configASSERT(jobs);
  const esp_timer_create_args_t args = {restart, nullptr, ESP_TIMER_TASK, "backup_restart", false};
  ESP_ERROR_CHECK(esp_timer_create(&args, &restart_timer));
  for (const char *path : {"/api/backup/export", "/api/backup/restore"}) {
    httpd_uri_t u{}; u.uri = path; u.method = HTTP_POST; u.handler = handler;
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &u));
  }
  configASSERT(xTaskCreatePinnedToCore(worker, "backup", 12288, nullptr, 3, nullptr, 0) == pdPASS);
}

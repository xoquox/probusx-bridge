#pragma once
#include "esp_http_server.h"
// Vor dem Laden der Einstellungen aufrufen. Unvollständige Uploads werden nie angewendet.
void backup_apply_pending();
void backup_register(httpd_handle_t server, const char *token);

#include "unode_status.h"

#ifdef USE_ESP32
#include <cstdio>
#include <cstring>
#include "esp_timer.h"
#include "esphome/core/log.h"

namespace esphome {
namespace unode_status {

static const char *const TAG = "unode_status";

void UnodeStatus::setup() {
  // Intentionally without the web_server credentials: the Android app asks for /status with no password.
  web_server_base::global_web_server_base->add_handler_without_auth(this);
}

void UnodeStatus::dump_config() { ESP_LOGCONFIG(TAG, "UNODE /status endpoint: device '%s'", this->device_); }

bool UnodeStatus::canHandle(AsyncWebServerRequest *request) const {
  if (request->method() != HTTP_GET)
    return false;
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  return url.size() == 7 && memcmp(url.c_str(), "/status", 7) == 0;
}

void UnodeStatus::handleRequest(AsyncWebServerRequest *request) {
  char body[160];
  // 64-bit microsecond timer: no 49-day rollover like millis().
  const unsigned long uptime_s = (unsigned long) (esp_timer_get_time() / 1000000LL);
  snprintf(body, sizeof body, "{\"device\":\"%s\",\"status\":\"online\",\"uptime\":%lu}", this->device_, uptime_s);
  request->send(200, "application/json", body);
}

}  // namespace unode_status
}  // namespace esphome
#endif  // USE_ESP32

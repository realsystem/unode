#pragma once
#include "esphome/core/defines.h"

#ifdef USE_ESP32
#include "esphome/core/component.h"
#include "esphome/components/web_server_base/web_server_base.h"

namespace esphome {
namespace unode_status {

/// Serves GET /status as JSON without the web_server password (limited, read-only information).
class UnodeStatus : public Component, public AsyncWebHandler {
 public:
  void set_device(const char *device) { this->device_ = device; }
  void setup() override;
  void dump_config() override;
  /// After web_server (WIFI - 1) has created the HTTP server.
  float get_setup_priority() const override { return setup_priority::WIFI - 2.0f; }

  // NOLINTNEXTLINE(readability-identifier-naming)
  bool canHandle(AsyncWebServerRequest *request) const override;
  // NOLINTNEXTLINE(readability-identifier-naming)
  void handleRequest(AsyncWebServerRequest *request) override;

 protected:
  const char *device_{"ESP32"};
};

}  // namespace unode_status
}  // namespace esphome
#endif  // USE_ESP32

// UNODE network watchdog: local HTTP endpoints, built the same way as esphome/components/unode_status (flashed and
// VERIFIED on the camper node). ESP32 (ESP-IDF) only; needs the ESPHome `web_server` component.
//   GET /status                      no password: the UNODE Monitor phone app sends none; read-only
//   GET|POST /outlet/{0..3}/on|off|reboot   behind the web_server password (add_handler: origin + auth check)
// Routes and JSON are the pure functions in http_api.h (host-tested). Design: docs/watchdog-node.md.
#pragma once
#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_UNODE_WDOG_HTTP)
#include "esphome/core/component.h"
#include "esphome/components/web_server_base/web_server_base.h"

#include "unode_wdog.h"

namespace esphome {
namespace unode_wdog {

class UnodeWdogHttp : public Component {
 public:
  void set_parent(UnodeWdog *p) { this->status_.parent = this->control_.parent = p; }
  void set_control_enabled(bool v) { this->control_on_ = v; }
  void setup() override;
  void dump_config() override;
  /// After web_server (WIFI - 1) has created the HTTP server, as unode_status does.
  float get_setup_priority() const override { return setup_priority::WIFI - 2.0f; }

 protected:
  class StatusHandler : public AsyncWebHandler {
   public:
    UnodeWdog *parent{nullptr};
    // NOLINTNEXTLINE(readability-identifier-naming)
    bool canHandle(AsyncWebServerRequest *request) const override;
    // NOLINTNEXTLINE(readability-identifier-naming)
    void handleRequest(AsyncWebServerRequest *request) override;
  };
  class ControlHandler : public AsyncWebHandler {
   public:
    UnodeWdog *parent{nullptr};
    // NOLINTNEXTLINE(readability-identifier-naming)
    bool canHandle(AsyncWebServerRequest *request) const override;
    // NOLINTNEXTLINE(readability-identifier-naming)
    void handleRequest(AsyncWebServerRequest *request) override;
  };
  StatusHandler status_;
  ControlHandler control_;
  bool control_on_{true};
};

}  // namespace unode_wdog
}  // namespace esphome
#endif

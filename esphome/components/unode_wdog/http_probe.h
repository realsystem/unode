// Optional second health check for the UNODE watchdog: one plain HTTP GET, never blocking.
// A target that answers ping but whose web service is hung (a stuck NVR, a router with a dead web UI) fails this check.
// It uses ESPHome's socket layer (non-blocking connect, write, read), so it works the same on ESP8266 and ESP32.
// Plain HTTP only (no TLS). Any status below `fail_from` (default 500) counts as alive, so a 401 or 404 passes.
#pragma once
#include <stdint.h>

#include <memory>

#include "esphome/components/socket/socket.h"

namespace esphome {
namespace unode_wdog {

class HttpProbe {
 public:
  enum Status : uint8_t { IDLE, RUNNING, OK, FAILED };

  /// host_ip: dotted IPv4 string (also sent as the Host header). Returns false if no socket could be opened.
  bool start(const char *host_ip, uint16_t port, const char *path, uint32_t timeout_ms, uint16_t fail_from, uint32_t now);
  Status poll(uint32_t now);
  void cancel();
  int http_status() const { return this->http_status_; }
  const char *reason() const { return this->reason_; }

 protected:
  enum Stage : uint8_t { CONNECT, SEND, RECV };
  void finish_(Status s, const char *why);
  void parse_status_line_();

  std::unique_ptr<socket::Socket> sock_;
  Status status_{IDLE};
  Stage stage_{CONNECT};
  uint32_t started_{0};
  uint32_t timeout_ms_{0};
  uint16_t fail_from_{500};
  int http_status_{0};
  const char *reason_{""};
  char req_[160];
  uint16_t req_len_{0};
  uint16_t sent_{0};
  char buf_[48];
  uint16_t got_{0};
};

}  // namespace unode_wdog
}  // namespace esphome

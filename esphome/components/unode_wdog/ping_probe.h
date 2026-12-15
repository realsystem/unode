// ICMP echo probe for the UNODE watchdog, one target at a time, never blocking.
//   ESP8266: lwIP raw API (LWIP_RAW=1 and LWIP_ICMP=1 in the Arduino core's lwipopts.h, VERIFIED by reading it).
//   ESP32 family (C3, C5, ...): the ESP-IDF "ping" session API (esp_ping_*), which runs its own task.
// Usage: start(), then poll() on every loop() until it stops returning RUNNING. Call poll() also while idle: on the
// ESP32 it releases a finished session. UNVERIFIED on hardware until the bench tests (docs/watchdog-node.md).
#pragma once
#include <stdint.h>

#include "esphome/core/defines.h"

#ifdef USE_ESP8266
struct raw_pcb;
struct pbuf;
#endif

namespace esphome {
namespace unode_wdog {

class PingProbe {
 public:
  enum Status : uint8_t { IDLE, RUNNING, REPLIED, TIMED_OUT, ERROR };

  PingProbe() = default;
  PingProbe(const PingProbe &) = delete;
  PingProbe &operator=(const PingProbe &) = delete;
  ~PingProbe() { this->cancel(); }

  /// Send up to `count` echo requests, `interval_ms` apart, each waiting `timeout_ms` for its answer.
  /// ip4 is the address in network byte order, as lwIP stores it. Returns false if no probe could be started.
  bool start(uint32_t ip4, uint8_t count, uint32_t timeout_ms, uint32_t interval_ms, uint32_t now);
  /// REPLIED as soon as any reply arrives; TIMED_OUT when the last request got none.
  Status poll(uint32_t now);
  /// Forget the running probe. The result is dropped; resources are freed as soon as the platform allows.
  void cancel();
  /// True while a new start() would be refused (ESP32: until the old session has ended).
  bool busy() const;
#ifdef USE_ESP8266
  /// Called by the lwIP receive callback with the ICMP echo-reply id and the sender's address. True if it is ours.
  bool on_echo_reply(uint16_t id, uint32_t src_ip4);
#endif

 protected:
  Status status_{IDLE};
  uint8_t count_{0};
  uint8_t sent_{0};
  uint32_t timeout_ms_{0};
  uint32_t interval_ms_{0};
  uint32_t started_{0};
  uint32_t last_sent_{0};
  uint32_t ip4_{0};
  volatile bool replied_{false};

#ifdef USE_ESP8266
  bool send_echo_();
  void release_();
  struct raw_pcb *pcb_{nullptr};
  uint16_t id_{0};
  uint16_t seq_{0};
#endif
#ifdef USE_ESP32
  static void on_success_(void *hdl, void *args);
  static void on_end_(void *hdl, void *args);
  void *handle_{nullptr};
  volatile bool ended_{false};
  bool abandoned_{false};
#endif
};

}  // namespace unode_wdog
}  // namespace esphome

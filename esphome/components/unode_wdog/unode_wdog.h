// UNODE network watchdog node: ESPHome glue around the hardware-independent state machine (wdog_core.h).
// Pings one or more LAN targets (optionally a HTTP GET too) and power-cycles a Normally Closed relay when they stop
// answering. Design, wiring and bench tests: docs/watchdog-node.md.
#pragma once
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

#include "http_probe.h"
#include "ping_probe.h"
#include "wdog_core.h"

namespace esphome {
namespace unode_wdog {

class UnodeWdog : public Component {
 public:
  // ---- settings, called by the generated code ---------------------------------------------------------------------
  void set_relay_pin(InternalGPIOPin *pin) { this->relay_pin_ = pin; }
  void set_relay_active_low(bool v) { this->active_low_ = v; }
  void set_status_led_pin(GPIOPin *pin) { this->led_pin_ = pin; }
  void set_dry_run(bool v) { this->dry_run_ = v; }
  void set_mode(wdog_core::Mode m) { this->cfg_.mode = m; }
  void set_health_all_ok(bool v) { this->all_ok_policy_ = v; }
  void add_target(const char *text, uint32_t ip4_net_order) { this->targets_.push_back({text, ip4_net_order}); }
  void set_ping_count(uint8_t v) { this->ping_count_ = v; }
  void set_ping_timeout_ms(uint32_t v) { this->ping_timeout_ms_ = v; }
  void set_boot_grace_ms(uint32_t v) { this->cfg_.boot_grace_ms = v; }
  void set_check_interval_ms(uint32_t v) { this->cfg_.check_interval_ms = v; }
  void set_off_duration_ms(uint32_t v) { this->cfg_.off_duration_ms = v; }
  void set_max_failures(uint8_t v) { this->cfg_.max_failures = v; }
  void set_wifi_fail_timeout_ms(uint32_t v) { this->cfg_.wifi_fail_timeout_ms = v; }
  void clear_backoff_steps() { this->cfg_.backoff_n = 0; }
  void add_backoff_step_ms(uint32_t v) {
    if (this->cfg_.backoff_n < wdog_core::MAX_BACKOFF_STEPS)
      this->cfg_.backoff_ms[this->cfg_.backoff_n++] = v;
  }
  void set_rssi_log_interval_ms(uint32_t v) { this->rssi_log_ms_ = v; }
  void set_http_check(const char *host, uint16_t port, const char *path, uint32_t timeout_ms, uint16_t fail_from) {
    this->http_host_ = host;
    this->http_port_ = port;
    this->http_path_ = path;
    this->http_timeout_ms_ = timeout_ms;
    this->http_fail_from_ = fail_from;
  }

  // ---- Component --------------------------------------------------------------------------------------------------
  void setup() override;
  void loop() override;
  void dump_config() override;
  /// Before the GPIO outputs (HARDWARE): the relay pin must be driven inactive as early as the firmware can.
  float get_setup_priority() const override { return setup_priority::IO; }

  // ---- commands and diagnostics, for the template entities in YAML ----------------------------------------------
  /// Power-cycle now (bench test or maintenance). Honors dry_run. False if a cycle is already running.
  bool request_manual_cycle();
  void set_paused(bool paused);
  bool paused() const { return this->core_.paused(); }
  bool dry_run() const { return this->dry_run_; }
  const char *state_name() const { return wdog_core::state_name(this->core_.state()); }
  const char *last_reason_name() const { return wdog_core::reason_name(this->core_.last_reason()); }
  uint8_t failures() const { return this->core_.failures(); }
  uint8_t max_failures() const { return this->cfg_.max_failures; }
  uint32_t total_reboots() const { return this->core_.total_reboots(); }
  uint8_t cycles_since_ok() const { return this->core_.cycles_since_ok(); }
  uint32_t seconds_to_next_event() const { return this->core_.remaining_ms(millis()) / 1000; }
  uint32_t next_backoff_s() const { return this->core_.next_backoff_ms() / 1000; }
  bool relay_energized() const { return this->core_.relay_on(); }
  bool have_check() const { return this->core_.have_check(); }
  bool last_check_ok() const { return this->core_.last_check_ok(); }
  const std::string &last_check_text() const { return this->last_check_text_; }

 protected:
  struct Target {
    std::string text;
    uint32_t ip4;
  };
  enum Stage : uint8_t { STAGE_PING, STAGE_HTTP };
  struct Persist {
    uint32_t magic;
    uint32_t total_reboots;
    uint8_t cycles_since_ok;
    uint8_t last_reason;
    uint16_t pad;
  };

  void start_check_(uint32_t now);
  void poll_check_(uint32_t now);
  void ping_next_target_(uint32_t now);
  void finish_check_(uint32_t now, bool ok);
  void abort_check_(uint32_t now, const char *why);
  void drive_outputs_(uint32_t now);
  void save_persist_();

  // settings
  InternalGPIOPin *relay_pin_{nullptr};
  GPIOPin *led_pin_{nullptr};
  bool active_low_{true};
  bool dry_run_{false};
  bool all_ok_policy_{false};
  std::vector<Target> targets_;
  uint8_t ping_count_{3};
  uint32_t ping_timeout_ms_{1000};
  uint32_t rssi_log_ms_{60000};
  std::string http_host_;
  uint16_t http_port_{0};  // 0 = no HTTP check
  std::string http_path_{"/"};
  uint32_t http_timeout_ms_{3000};
  uint16_t http_fail_from_{500};
  wdog_core::Config cfg_;

  // run time
  wdog_core::Core core_{cfg_};
  PingProbe ping_;
  HttpProbe http_;
  ESPPreferenceObject pref_;
  bool check_active_{false};
  Stage stage_{STAGE_PING};
  uint8_t target_idx_{0};
  bool ping_wait_start_{false};  // the next target's probe could not start yet (ESP32: old session still ending)
  bool ping_any_ok_{false};
  bool ping_all_ok_{true};
  uint32_t check_started_ms_{0};
  std::string check_text_;
  std::string last_check_text_{"no check yet"};
  wdog_core::State last_state_{wdog_core::BOOT_GRACE};
  bool relay_applied_{false};
  uint32_t last_rssi_log_{0};
};

}  // namespace unode_wdog
}  // namespace esphome

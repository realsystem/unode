// UNODE network watchdog node: ESPHome glue around the hardware-independent state machine (wdog_core.h).
// Up to 4 independent outlets. Each pings its own LAN target (optionally a HTTP GET too) and power-cycles its own
// Normally Closed relay when the target stops answering. Design, wiring and bench tests: docs/watchdog-node.md.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

#include "http_probe.h"
#include "ping_probe.h"
#include "stagger.h"
#include "wdog_core.h"

namespace esphome {
namespace unode_wdog {

class UnodeWdog : public Component {
 public:
  // ---- settings, called by the generated code ---------------------------------------------------------------------
  void set_device(const char *v) { this->device_ = v; }
  void set_relay_active_low(bool v) { this->active_low_ = v; }
  void set_status_led_pin(GPIOPin *pin) { this->led_pin_ = pin; }
  void set_dry_run(bool v) { this->dry_run_ = v; }
  void set_stagger_delay_ms(uint32_t v) { this->gate_.set_delay(v); }
  void set_link_settle_ms(uint32_t v) { this->link_settle_ms_ = v; }
  void set_uplink_reboot_timeout_ms(uint32_t v) { this->uplink_reboot_ms_ = v; }
  void set_manual_off_max_ms(uint32_t v) { this->manual_off_max_ms_ = v; }
  void set_status_log_interval_ms(uint32_t v) { this->log_ms_ = v; }
  void clear_backoff_steps() { this->backoff_n_ = 0; }
  void add_backoff_step_ms(uint32_t v) {
    if (this->backoff_n_ < wdog_core::MAX_BACKOFF_STEPS)
      this->backoff_ms_[this->backoff_n_++] = v;
  }
  void add_outlet(const char *name, bool enabled, const char *target_text, uint32_t target_ip4, InternalGPIOPin *pin,
                  wdog_core::Mode mode, uint32_t boot_grace_ms, uint32_t check_interval_ms, uint32_t off_duration_ms,
                  uint8_t max_failures, uint32_t link_fail_timeout_ms, uint8_t ping_count, uint32_t ping_timeout_ms,
                  uint16_t http_port, const char *http_host, const char *http_path, uint32_t http_timeout_ms,
                  uint16_t http_fail_from);

  // ---- Component --------------------------------------------------------------------------------------------------
  void setup() override;
  void loop() override;
  void dump_config() override;
  /// Before the GPIO outputs (HARDWARE): the relay pins must be driven inactive as early as the firmware can.
  float get_setup_priority() const override { return setup_priority::IO; }

  // ---- commands: nullptr = done, otherwise the reason it was refused ---------------------------------------------
  const char *command_reboot(size_t i);  ///< power-cycle now (off_duration_ms, then grace). Honors dry_run.
  const char *command_off(size_t i);     ///< hold the relay energized (load unpowered) until command_on()
  const char *command_on(size_t i);      ///< release a hold (load powered again, then a grace period)
  void set_paused(size_t i, bool paused);

  // ---- diagnostics, for the template entities in YAML and for the HTTP handler. Out of range = a harmless default. ----
  size_t outlet_count() const { return this->outlets_.size(); }
  bool dry_run() const { return this->dry_run_; }
  const char *device() const { return this->device_.c_str(); }
  uint32_t stagger_delay_ms() const { return this->gate_.delay(); }
  bool link_up() const;  ///< our own uplink: Wi-Fi, or Ethernet with a link and an IP
  const char *outlet_name(size_t i) const;
  const char *outlet_target(size_t i) const;
  bool outlet_enabled(size_t i) const;
  const char *outlet_state_name(size_t i) const;  ///< a state of wdog_core, or DISABLED
  const char *outlet_last_reason_name(size_t i) const;
  uint8_t outlet_failures(size_t i) const;
  uint8_t outlet_max_failures(size_t i) const;
  uint32_t outlet_total_reboots(size_t i) const;
  uint8_t outlet_cycles_since_ok(size_t i) const;
  uint32_t outlet_seconds_to_next_event(size_t i) const;
  uint32_t outlet_next_backoff_s(size_t i) const;
  bool outlet_relay_energized(size_t i) const;  ///< the relay as applied (in DRY_RUN: as it would be applied)
  bool outlet_energize_pending(size_t i) const;  ///< decided, waiting for its turn (stagger)
  bool outlet_paused(size_t i) const;
  bool outlet_have_check(size_t i) const;
  bool outlet_last_check_ok(size_t i) const;
  const std::string &outlet_last_check_text(size_t i) const;

 protected:
  struct Persist {
    uint32_t magic;
    uint32_t total_reboots;
    uint8_t cycles_since_ok;
    uint8_t last_reason;
    uint16_t pad;
  };
  enum Stage : uint8_t { STAGE_PING, STAGE_HTTP };
  struct Outlet {
    // settings
    std::string name;
    std::string target_text;
    uint32_t target_ip4{0};
    bool enabled{true};
    InternalGPIOPin *pin{nullptr};
    uint8_t ping_count{3};
    uint32_t ping_timeout_ms{1000};
    uint16_t http_port{0};
    std::string http_host;
    std::string http_path{"/"};
    uint32_t http_timeout_ms{3000};
    uint16_t http_fail_from{500};
    wdog_core::Config cfg;
    // run time
    wdog_core::Core core{cfg};
    ESPPreferenceObject pref;
    bool applied{false};  // the relay as applied (the pin, or in DRY_RUN what the pin would be)
    wdog_core::State last_state{wdog_core::BOOT_GRACE};
    std::string last_check_text{"no check yet"};
  };

  const Outlet *get_(size_t i) const { return i < this->outlets_.size() ? this->outlets_[i].get() : nullptr; }
  Outlet *get_(size_t i) { return i < this->outlets_.size() ? this->outlets_[i].get() : nullptr; }

  void start_check_(size_t idx, uint32_t now);
  void poll_check_(uint32_t now);
  void ping_start_(uint32_t now);
  void finish_check_(uint32_t now, bool ok);
  void abort_check_(uint32_t now, const char *why);
  void drive_outputs_(uint32_t now);
  void apply_relay_(size_t idx, bool on, uint32_t now);
  void save_persist_(size_t idx);
  void log_status_();
  void check_uplink_recovery_(uint32_t now, bool link_up);

  // settings
  std::string device_{"unode-wdog"};
  GPIOPin *led_pin_{nullptr};
  bool active_low_{true};
  bool dry_run_{false};
  uint32_t link_settle_ms_{10000};
  uint32_t uplink_reboot_ms_{600000};
  uint32_t manual_off_max_ms_{0};
  uint32_t log_ms_{60000};
  uint32_t backoff_ms_[wdog_core::MAX_BACKOFF_STEPS] = {300000, 900000, 1800000, 3600000, 7200000, 14400000, 21600000, 0};
  uint8_t backoff_n_{7};
  std::vector<std::unique_ptr<Outlet>> outlets_;

  // run time
  wdog_core::StaggerGate gate_;
  PingProbe ping_;  // one probe for all outlets: the checks run one after the other
  HttpProbe http_;
  int active_{-1};  // the outlet whose check is running, -1 = the probe is free
  size_t check_rr_{0};
  size_t out_rr_{0};
  Stage stage_{STAGE_PING};
  bool ping_wait_start_{false};  // the probe could not start yet (ESP32: old session still ending)
  uint32_t check_started_ms_{0};
  std::string check_text_;
  uint32_t last_log_{0};
  bool link_down_{false};
  uint32_t link_down_since_{0};
};

}  // namespace unode_wdog
}  // namespace esphome

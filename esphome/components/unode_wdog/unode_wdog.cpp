#include "unode_wdog.h"

#include <cstdio>

#include "esphome/components/network/util.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#ifdef USE_ESP32
#include "sdkconfig.h"
#endif

namespace esphome {
namespace unode_wdog {

static const char *const TAG = "unode_wdog";
static const uint32_t PERSIST_MAGIC = 0x5744F001u;  // outlet 0; outlet n uses PERSIST_MAGIC + n
static const uint32_t PING_INTERVAL_MS = 1000;      // between the echo requests of one probe
static const char *const NO_OUTLET = "no such outlet";

void UnodeWdog::add_outlet(const char *name, bool enabled, const char *target_text, uint32_t target_ip4, InternalGPIOPin *pin,
                           wdog_core::Mode mode, uint32_t boot_grace_ms, uint32_t check_interval_ms, uint32_t off_duration_ms,
                           uint8_t max_failures, uint32_t link_fail_timeout_ms, uint8_t ping_count, uint32_t ping_timeout_ms,
                           uint16_t http_port, const char *http_host, const char *http_path, uint32_t http_timeout_ms,
                           uint16_t http_fail_from) {
  std::unique_ptr<Outlet> o(new Outlet());
  o->name = name;
  o->enabled = enabled;
  o->target_text = target_text;
  o->target_ip4 = target_ip4;
  o->pin = pin;
  o->cfg.mode = mode;
  o->cfg.boot_grace_ms = boot_grace_ms;
  o->cfg.check_interval_ms = check_interval_ms;
  o->cfg.off_duration_ms = off_duration_ms;
  o->cfg.max_failures = max_failures;
  o->cfg.wifi_fail_timeout_ms = link_fail_timeout_ms;
  o->ping_count = ping_count;
  o->ping_timeout_ms = ping_timeout_ms;
  o->http_port = http_port;
  o->http_host = http_host;
  o->http_path = http_path;
  o->http_timeout_ms = http_timeout_ms;
  o->http_fail_from = http_fail_from;
  this->outlets_.push_back(std::move(o));
}

void UnodeWdog::setup() {
  // 1. Zero boot-chatter: every relay pin goes to its inactive level BEFORE it becomes an output, so no relay glitches.
  //    (A pin is high-Z from reset until here; the external pull resistor in docs/watchdog-node.md covers that time.)
  const bool inactive = this->active_low_;
  for (auto &o : this->outlets_) {
    if (o->pin == nullptr)
      continue;
    o->pin->digital_write(inactive);
    o->pin->pin_mode(gpio::FLAG_OUTPUT);
    o->pin->digital_write(inactive);
  }
  if (this->led_pin_ != nullptr) {
    this->led_pin_->setup();
    this->led_pin_->digital_write(false);
  }

  // 2. The state machines. A reset always starts in BOOT_GRACE with every relay released (all loads powered).
  const uint32_t now = millis();
  for (size_t i = 0; i < this->outlets_.size(); i++) {
    Outlet &o = *this->outlets_[i];
    o.cfg.link_settle_ms = this->link_settle_ms_;
    o.cfg.gate_energize = true;  // drive_outputs_() applies the relay (staggered) and confirms it
    o.cfg.manual_off_max_ms = this->manual_off_max_ms_;
    o.cfg.backoff_n = this->backoff_n_;
    for (uint8_t k = 0; k < this->backoff_n_; k++)
      o.cfg.backoff_ms[k] = this->backoff_ms_[k];
    o.core.set_config(o.cfg);
    o.core.begin(now);
    o.last_state = o.core.state();
    // 3. What survives a reset: cycles that did not help (backoff), the power-cycle count, the last reason.
    o.pref = global_preferences->make_preference<Persist>(PERSIST_MAGIC + (uint32_t) i);
    Persist p{};
    if (o.pref.load(&p) && p.magic == PERSIST_MAGIC)
      o.core.restore(p.total_reboots, p.cycles_since_ok, static_cast<wdog_core::Reason>(p.last_reason));
  }
  this->last_log_ = now;
}

void UnodeWdog::save_persist_(size_t idx) {
  Outlet &o = *this->outlets_[idx];
  Persist p{};
  p.magic = PERSIST_MAGIC;
  p.total_reboots = o.core.total_reboots();
  p.cycles_since_ok = o.core.cycles_since_ok();
  p.last_reason = static_cast<uint8_t>(o.core.last_reason());
  o.pref.save(&p);
  global_preferences->sync();  // rare (a power cycle or a recovery), so no flash-wear concern
  o.core.persist_done();
}

bool UnodeWdog::link_up() const { return network::is_connected(); }

void UnodeWdog::loop() {
  App.feed_wdt();  // the loop never blocks, so this runs every pass: a hang ends in the hardware watchdog reset
  const uint32_t now = millis();
  // Our own uplink. The core calls it "wifi" (config keys and reasons keep that name); on this node it is Ethernet or Wi-Fi.
  // For Ethernet, "connected" means the W5500 has a link AND an IP address.
  const bool up = network::is_connected();

  for (auto &o : this->outlets_) {
    if (o->enabled)
      o->core.tick(now, up);
  }

  // The core dropped the running check (a cycle started, monitoring was paused, a hold started): stop the probes too.
  if (this->active_ >= 0 && !this->outlets_[this->active_]->core.check_inflight()) {
    this->ping_.cancel();
    this->http_.cancel();
    this->active_ = -1;
  }
  this->ping_.poll(now);  // also while idle: the ESP32 releases a finished session here

  if (this->active_ >= 0) {
    this->poll_check_(now);
  } else {
    // One check at a time, round robin, so no outlet is starved.
    const size_t n = this->outlets_.size();
    for (size_t k = 0; k < n; k++) {
      const size_t idx = (this->check_rr_ + k) % n;
      Outlet &o = *this->outlets_[idx];
      if (o.enabled && o.core.check_wanted()) {
        this->start_check_(idx, now);
        this->check_rr_ = (idx + 1) % n;
        break;
      }
    }
  }

  this->drive_outputs_(now);

  for (size_t i = 0; i < this->outlets_.size(); i++) {
    if (this->outlets_[i]->core.persist_dirty())
      this->save_persist_(i);
  }
  this->check_uplink_recovery_(now, up);

  if (this->log_ms_ != 0 && (uint32_t) (now - this->last_log_) >= this->log_ms_) {
    this->last_log_ = now;
    this->log_status_();
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Health check of one outlet: ping its target, then, if configured and the ping passed, one HTTP GET.
// Everything is polled from loop(); nothing waits.

void UnodeWdog::start_check_(size_t idx, uint32_t now) {
  Outlet &o = *this->outlets_[idx];
  const bool have_http = o.http_port != 0;
  if (o.target_text.empty() && !have_http) {
    // AP_WATCHDOG without a target: the uplink itself is the health signal and it is up (check_wanted()).
    o.core.check_started(now);
    o.last_check_text = "uplink up (no target)";
    o.core.check_result(now, true);
    return;
  }
  if (this->ping_.busy())
    return;  // ESP32: the previous session is still being released, try again on the next loop
  o.core.check_started(now);
  this->active_ = (int) idx;
  this->check_started_ms_ = now;
  this->check_text_.clear();
  if (o.target_text.empty()) {
    this->stage_ = STAGE_HTTP;
    if (!this->http_.start(o.http_host.c_str(), o.http_port, o.http_path.c_str(), o.http_timeout_ms, o.http_fail_from, now))
      this->abort_check_(now, "HTTP probe could not start");
  } else {
    this->stage_ = STAGE_PING;
    this->ping_start_(now);
  }
}

void UnodeWdog::ping_start_(uint32_t now) {
  Outlet &o = *this->outlets_[this->active_];
  if (this->ping_.busy()) {
    this->ping_wait_start_ = true;  // ESP32: the last session is still ending; poll_check_() retries (time budget applies)
    return;
  }
  this->ping_wait_start_ = false;
  if (!this->ping_.start(o.target_ip4, o.ping_count, o.ping_timeout_ms, PING_INTERVAL_MS, now))
    this->abort_check_(now, "ping could not start");  // not the target's fault: not counted as a failure
}

void UnodeWdog::poll_check_(uint32_t now) {
  Outlet &o = *this->outlets_[this->active_];
  const uint32_t budget =
      (uint32_t) o.ping_count * PING_INTERVAL_MS + o.ping_timeout_ms + (o.http_port != 0 ? o.http_timeout_ms : 0) + 3000;
  if ((uint32_t) (now - this->check_started_ms_) > budget) {
    this->abort_check_(now, "check overran its time budget");
    return;
  }

  if (this->stage_ == STAGE_PING) {
    if (this->ping_wait_start_) {
      this->ping_start_(now);
      return;
    }
    const PingProbe::Status st = this->ping_.poll(now);
    if (st == PingProbe::RUNNING)
      return;
    if (st != PingProbe::REPLIED && st != PingProbe::TIMED_OUT) {
      this->abort_check_(now, "ping could not run");  // ERROR or IDLE: our problem, not the target's
      return;
    }
    const bool ok = st == PingProbe::REPLIED;
    this->check_text_ = o.target_text + (ok ? " ok" : " no reply");
    if (!ok || o.http_port == 0) {
      this->finish_check_(now, ok);
      return;
    }
    this->stage_ = STAGE_HTTP;
    const char *host = o.http_host.empty() ? o.target_text.c_str() : o.http_host.c_str();
    if (!this->http_.start(host, o.http_port, o.http_path.c_str(), o.http_timeout_ms, o.http_fail_from, now))
      this->abort_check_(now, "HTTP probe could not start");
    return;
  }

  // STAGE_HTTP
  const HttpProbe::Status hs = this->http_.poll(now);
  if (hs == HttpProbe::RUNNING)
    return;
  char buf[48];
  if (hs == HttpProbe::OK) {
    snprintf(buf, sizeof buf, ", HTTP %d ok", this->http_.http_status());
    this->check_text_ += buf;
    this->finish_check_(now, true);
  } else {
    snprintf(buf, sizeof buf, ", HTTP failed (%s)", this->http_.reason());
    this->check_text_ += buf;
    this->finish_check_(now, false);
  }
}

void UnodeWdog::finish_check_(uint32_t now, bool ok) {
  Outlet &o = *this->outlets_[this->active_];
  const size_t idx = (size_t) this->active_;
  this->active_ = -1;
  o.last_check_text = this->check_text_;
  o.core.check_result(now, ok);
  if (ok) {
    ESP_LOGD(TAG, "outlet %u '%s': check ok: %s", (unsigned) idx, o.name.c_str(), this->check_text_.c_str());
  } else {
    ESP_LOGW(TAG, "outlet %u '%s': check FAILED (%u/%u in a row): %s", (unsigned) idx, o.name.c_str(), o.core.failures(),
             o.cfg.max_failures, this->check_text_.c_str());
  }
}

void UnodeWdog::abort_check_(uint32_t now, const char *why) {
  Outlet &o = *this->outlets_[this->active_];
  ESP_LOGW(TAG, "outlet '%s': check aborted, not counted as a failure: %s", o.name.c_str(), why);
  this->ping_.cancel();
  this->http_.cancel();
  this->active_ = -1;
  o.core.check_aborted(now);
}

// ---------------------------------------------------------------------------------------------------------------------
// Outputs. The state machines only say what they want; this is where a relay really changes, at most one per
// stagger_delay_ms across all outlets (anti-inrush: several power bricks must never come back on the inverter together).

void UnodeWdog::drive_outputs_(uint32_t now) {
  for (size_t i = 0; i < this->outlets_.size(); i++) {
    Outlet &o = *this->outlets_[i];
    const wdog_core::State s = o.core.state();
    if (s != o.last_state) {
      ESP_LOGI(TAG, "outlet %u '%s': %s -> %s | failed checks %u/%u | cycles without recovery %u | power cycles %u | last reason %s",
               (unsigned) i, o.name.c_str(), wdog_core::state_name(o.last_state), wdog_core::state_name(s), o.core.failures(),
               o.cfg.max_failures, o.core.cycles_since_ok(), (unsigned) o.core.total_reboots(),
               wdog_core::reason_name(o.core.last_reason()));
      o.last_state = s;
    }
  }

  if (this->gate_.allowed(now)) {
    const size_t n = this->outlets_.size();
    for (size_t k = 0; k < n; k++) {
      const size_t idx = (this->out_rr_ + k) % n;
      Outlet &o = *this->outlets_[idx];
      const bool want = o.enabled && o.core.relay_on();
      if (want == o.applied)
        continue;
      this->apply_relay_(idx, want, now);
      this->gate_.note(now);
      this->out_rr_ = (idx + 1) % n;
      break;  // one change per pass; the next one waits for the stagger delay
    }
  }

  if (this->led_pin_ != nullptr) {
    bool any = false;
    for (auto &o : this->outlets_)
      any = any || o->applied;
    this->led_pin_->digital_write(any);
  }
}

void UnodeWdog::apply_relay_(size_t idx, bool on, uint32_t now) {
  Outlet &o = *this->outlets_[idx];
  o.applied = on;
  if (o.pin != nullptr) {
    // DRY_RUN never drives the active level: the pin stays on its inactive level whatever the state machines do.
    const bool level = (on && !this->dry_run_) ? !this->active_low_ : this->active_low_;
    o.pin->digital_write(level);
  }
  if (on) {
    o.core.energized_confirmed(now);  // the off time is counted from here, not from the decision
    if (this->dry_run_) {
      ESP_LOGW(TAG, "outlet %u '%s': DRY_RUN: relay would be ENERGIZED now (load power OFF); the pin is NOT driven", (unsigned) idx,
               o.name.c_str());
    } else {
      ESP_LOGW(TAG, "outlet %u '%s': RELAY ENERGIZED: load power is OFF", (unsigned) idx, o.name.c_str());
    }
  } else if (this->dry_run_) {
    ESP_LOGW(TAG, "outlet %u '%s': DRY_RUN: relay would be released now (load power back ON)", (unsigned) idx, o.name.c_str());
  } else {
    ESP_LOGW(TAG, "outlet %u '%s': relay released: load power is back ON", (unsigned) idx, o.name.c_str());
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Uplink recovery. The W5500 (SPI) or the Wi-Fi stack can stall in a way the driver does not clear by itself. If the
// uplink stays down for a long time, restart the node: setup() runs again, the W5500 is initialised from scratch, and the
// relays (Normally Closed) release, so no load is left unpowered. Not while a relay is energized (a power cycle is running
// or an owner holds a load off): the reboot would end it early.

void UnodeWdog::check_uplink_recovery_(uint32_t now, bool link_up) {
  if (link_up) {
    this->link_down_ = false;
    return;
  }
  if (!this->link_down_) {
    this->link_down_ = true;
    this->link_down_since_ = now;
    return;
  }
  if (this->uplink_reboot_ms_ == 0 || (uint32_t) (now - this->link_down_since_) < this->uplink_reboot_ms_)
    return;
  for (auto &o : this->outlets_) {
    if (o->applied || o->core.relay_on())
      return;
  }
  ESP_LOGE(TAG, "uplink down for %u s: restarting the node to re-initialise it (relays release, loads stay powered)",
           (unsigned) ((now - this->link_down_since_) / 1000));
  App.safe_reboot();
}

void UnodeWdog::log_status_() {
  const bool up = network::is_connected();
#ifdef USE_WIFI
  if (up && wifi::global_wifi_component != nullptr) {
    ESP_LOGI(TAG, "uplink: Wi-Fi up, RSSI %d dBm", (int) wifi::global_wifi_component->wifi_rssi());
  } else {
    ESP_LOGW(TAG, "uplink: Wi-Fi DOWN (no checks, no automatic power cycle)");
  }
#else
  if (up) {
    ESP_LOGI(TAG, "uplink: Ethernet up (link and IP)");
  } else {
    ESP_LOGW(TAG, "uplink: Ethernet DOWN (no checks, no automatic power cycle)");
  }
#endif
  for (size_t i = 0; i < this->outlets_.size(); i++) {
    const Outlet &o = *this->outlets_[i];
    if (!o.enabled)
      continue;
    ESP_LOGI(TAG, "outlet %u '%s' %s | %s | failed checks %u/%u | cycles without recovery %u | power cycles %u", (unsigned) i,
             o.name.c_str(), o.target_text.c_str(), wdog_core::state_name(o.core.state()), o.core.failures(), o.cfg.max_failures,
             o.core.cycles_since_ok(), (unsigned) o.core.total_reboots());
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Commands

const char *UnodeWdog::command_reboot(size_t i) {
  Outlet *o = this->get_(i);
  if (o == nullptr)
    return NO_OUTLET;
  if (!o->enabled)
    return "outlet is disabled";
  if (!o->core.manual_cycle(millis())) {
    ESP_LOGW(TAG, "outlet %u: manual power cycle refused: a cycle or a hold is running", (unsigned) i);
    return "a power cycle or a hold is already running";
  }
  ESP_LOGW(TAG, "outlet %u '%s': manual power cycle requested%s", (unsigned) i, o->name.c_str(), this->dry_run_ ? " (DRY_RUN)" : "");
  return nullptr;
}

const char *UnodeWdog::command_off(size_t i) {
  Outlet *o = this->get_(i);
  if (o == nullptr)
    return NO_OUTLET;
  if (!o->enabled)
    return "outlet is disabled";
  if (o->core.state() == wdog_core::MANUAL_OFF)
    return nullptr;  // idempotent: a Home Assistant switch repeats its command
  o->core.hold_off(millis());
  ESP_LOGW(TAG, "outlet %u '%s': held OFF by the owner until 'on'%s", (unsigned) i, o->name.c_str(),
           this->dry_run_ ? " (DRY_RUN)" : "");
  return nullptr;
}

const char *UnodeWdog::command_on(size_t i) {
  Outlet *o = this->get_(i);
  if (o == nullptr)
    return NO_OUTLET;
  if (!o->enabled)
    return "outlet is disabled";
  if (o->core.release_hold(millis())) {
    ESP_LOGW(TAG, "outlet %u '%s': hold released, load power comes back", (unsigned) i, o->name.c_str());
    return nullptr;
  }
  if (o->core.relay_on())
    return "a power cycle is running; it ends by itself";  // not cut short: the load needs its full off time
  return nullptr;  // idempotent: already powered
}

void UnodeWdog::set_paused(size_t i, bool paused) {
  Outlet *o = this->get_(i);
  if (o == nullptr || !o->enabled)
    return;
  o->core.set_paused(paused, millis());
  ESP_LOGW(TAG, "outlet %u '%s': monitoring %s", (unsigned) i, o->name.c_str(),
           paused ? "PAUSED (no automatic power cycle)" : "resumed");
}

// ---------------------------------------------------------------------------------------------------------------------
// Diagnostics

const char *UnodeWdog::outlet_name(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->name.c_str() : "";
}
const char *UnodeWdog::outlet_target(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->target_text.c_str() : "";
}
bool UnodeWdog::outlet_enabled(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr && o->enabled;
}
const char *UnodeWdog::outlet_state_name(size_t i) const {
  const Outlet *o = this->get_(i);
  if (o == nullptr || !o->enabled)
    return "DISABLED";
  return wdog_core::state_name(o->core.state());
}
const char *UnodeWdog::outlet_last_reason_name(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? wdog_core::reason_name(o->core.last_reason()) : "none";
}
uint8_t UnodeWdog::outlet_failures(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->core.failures() : 0;
}
uint8_t UnodeWdog::outlet_max_failures(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->cfg.max_failures : 0;
}
uint32_t UnodeWdog::outlet_total_reboots(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->core.total_reboots() : 0;
}
uint8_t UnodeWdog::outlet_cycles_since_ok(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->core.cycles_since_ok() : 0;
}
uint32_t UnodeWdog::outlet_seconds_to_next_event(size_t i) const {
  const Outlet *o = this->get_(i);
  return (o != nullptr && o->enabled) ? o->core.remaining_ms(millis()) / 1000 : 0;
}
uint32_t UnodeWdog::outlet_next_backoff_s(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->core.next_backoff_ms() / 1000 : 0;
}
bool UnodeWdog::outlet_relay_energized(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr && o->applied;
}
bool UnodeWdog::outlet_energize_pending(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr && o->enabled && o->core.relay_on() && !o->applied;
}
bool UnodeWdog::outlet_paused(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr && o->core.paused();
}
bool UnodeWdog::outlet_have_check(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr && o->enabled && o->core.have_check();
}
bool UnodeWdog::outlet_last_check_ok(size_t i) const {
  const Outlet *o = this->get_(i);
  return o != nullptr && o->core.last_check_ok();
}
const std::string &UnodeWdog::outlet_last_check_text(size_t i) const {
  static const std::string none;
  const Outlet *o = this->get_(i);
  return o != nullptr ? o->last_check_text : none;
}

void UnodeWdog::dump_config() {
  ESP_LOGCONFIG(TAG, "UNODE network watchdog '%s', %u outlet(s):", this->device_.c_str(), (unsigned) this->outlets_.size());
  ESP_LOGCONFIG(TAG, "  DRY_RUN: %s", this->dry_run_ ? "YES (no relay pin is ever driven active)" : "no");
  ESP_LOGCONFIG(TAG, "  Relay polarity: %s (wire Normally Closed: relay released = load powered)",
                this->active_low_ ? "ACTIVE_LOW" : "ACTIVE_HIGH");
  ESP_LOGCONFIG(TAG, "  Stagger: at most one relay change per %u ms; link settle %u ms; uplink-down restart after %u ms (0 = never)",
                (unsigned) this->gate_.delay(), (unsigned) this->link_settle_ms_, (unsigned) this->uplink_reboot_ms_);
  LOG_PIN("  Status LED pin: ", this->led_pin_);
  for (size_t i = 0; i < this->outlets_.size(); i++) {
    const Outlet &o = *this->outlets_[i];
    ESP_LOGCONFIG(TAG, "  Outlet %u '%s': %s, target %s, mode %s", (unsigned) i, o.name.c_str(), o.enabled ? "enabled" : "DISABLED",
                  o.target_text.empty() ? "(none)" : o.target_text.c_str(),
                  o.cfg.mode == wdog_core::AP_WATCHDOG ? "AP_WATCHDOG" : "TARGET_CHECK");
    LOG_PIN("    Relay pin: ", o.pin);
    ESP_LOGCONFIG(TAG, "    grace %u ms, check every %u ms, cycle after %u failed checks, relay off %u ms, %u echo request(s) %u ms",
                  (unsigned) o.cfg.boot_grace_ms, (unsigned) o.cfg.check_interval_ms, o.cfg.max_failures,
                  (unsigned) o.cfg.off_duration_ms, o.ping_count, (unsigned) o.ping_timeout_ms);
    if (o.http_port != 0) {
      ESP_LOGCONFIG(TAG, "    HTTP check: GET http://%s:%u%s (status < %u is alive, %u ms timeout)",
                    o.http_host.empty() ? o.target_text.c_str() : o.http_host.c_str(), o.http_port, o.http_path.c_str(),
                    o.http_fail_from, (unsigned) o.http_timeout_ms);
    }
  }
  for (uint8_t i = 0; i < this->backoff_n_; i++) {
    ESP_LOGCONFIG(TAG, "  Backoff after cycle #%u that did not help: wait %u s", i + 1, (unsigned) (this->backoff_ms_[i] / 1000));
  }
#ifdef USE_ESP32
  ESP_LOGCONFIG(TAG, "  Hardware (task) watchdog: %d s, panic and reset on timeout (esp32: watchdog_timeout)", CONFIG_ESP_TASK_WDT_TIMEOUT_S);
#else
  ESP_LOGCONFIG(TAG, "  Hardware watchdog: fixed by the ESP8266 SDK (software and hardware WDT), not configurable");
#endif
}

}  // namespace unode_wdog
}  // namespace esphome

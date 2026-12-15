#include "unode_wdog.h"

#include <cstdio>

#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#ifdef USE_ESP32
#include "sdkconfig.h"
#endif

namespace esphome {
namespace unode_wdog {

static const char *const TAG = "unode_wdog";
static const uint32_t PERSIST_MAGIC = 0x5744F001u;
static const uint32_t PING_INTERVAL_MS = 1000;  // between the echo requests of one probe

void UnodeWdog::setup() {
  // 1. Zero boot-chatter: put the pin on its inactive level BEFORE it becomes an output, so the relay never glitches.
  //    (The pin is high-Z from reset until here; the external pull resistor in docs/watchdog-node.md covers that time.)
  const bool inactive = this->active_low_;
  if (this->relay_pin_ != nullptr) {
    this->relay_pin_->digital_write(inactive);
    this->relay_pin_->pin_mode(gpio::FLAG_OUTPUT);
    this->relay_pin_->digital_write(inactive);
  }
  if (this->led_pin_ != nullptr) {
    this->led_pin_->setup();
    this->led_pin_->digital_write(false);
  }

  // 2. The state machine. A reset always starts in BOOT_GRACE with the relay released (target powered).
  this->core_.set_config(this->cfg_);
  this->core_.begin(millis());
  this->last_state_ = this->core_.state();

  // 3. What survives a reset: the number of cycles that did not help (backoff), the power-cycle count, the last reason.
  this->pref_ = global_preferences->make_preference<Persist>(PERSIST_MAGIC);
  Persist p{};
  if (this->pref_.load(&p) && p.magic == PERSIST_MAGIC) {
    this->core_.restore(p.total_reboots, p.cycles_since_ok, static_cast<wdog_core::Reason>(p.last_reason));
  }
  this->last_rssi_log_ = millis();
}

void UnodeWdog::save_persist_() {
  Persist p{};
  p.magic = PERSIST_MAGIC;
  p.total_reboots = this->core_.total_reboots();
  p.cycles_since_ok = this->core_.cycles_since_ok();
  p.last_reason = static_cast<uint8_t>(this->core_.last_reason());
  this->pref_.save(&p);
  global_preferences->sync();  // rare (a power cycle or a recovery), so no flash-wear concern
  this->core_.persist_done();
}

void UnodeWdog::loop() {
  App.feed_wdt();  // the loop never blocks, so this runs every pass: a hang ends in the hardware watchdog reset
  const uint32_t now = millis();
  const bool wifi_up = wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();

  this->core_.tick(now, wifi_up);

  // The core dropped the running check (a cycle started, monitoring was paused): stop the probes too.
  if (this->check_active_ && !this->core_.check_inflight()) {
    this->ping_.cancel();
    this->http_.cancel();
    this->check_active_ = false;
  }
  this->ping_.poll(now);  // also while idle: the ESP32 releases a finished session here

  if (this->check_active_)
    this->poll_check_(now);
  else if (this->core_.check_wanted())
    this->start_check_(now);

  this->drive_outputs_(now);

  if (this->core_.persist_dirty())
    this->save_persist_();

  if (this->rssi_log_ms_ != 0 && (uint32_t) (now - this->last_rssi_log_) >= this->rssi_log_ms_) {
    this->last_rssi_log_ = now;
    if (wifi_up) {
      ESP_LOGI(TAG, "Wi-Fi RSSI %d dBm | %s | failed checks %u/%u | power cycles %u", (int) wifi::global_wifi_component->wifi_rssi(),
               this->state_name(), this->core_.failures(), this->cfg_.max_failures, (unsigned) this->core_.total_reboots());
    } else {
      ESP_LOGW(TAG, "Wi-Fi is down | %s | power cycles %u", this->state_name(), (unsigned) this->core_.total_reboots());
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Health check: ping each target in turn (ANY_OK: stop at the first answer; ALL_OK: stop at the first silence), then,
// if configured and the ping part passed, one HTTP GET. Everything is polled from loop(); nothing waits.

void UnodeWdog::start_check_(uint32_t now) {
  const bool have_http = this->http_port_ != 0;
  if (this->targets_.empty() && !have_http) {
    // AP_WATCHDOG without targets: the Wi-Fi link itself is the health signal and it is up (check_wanted()).
    this->core_.check_started(now);
    this->last_check_text_ = "Wi-Fi link up (no targets)";
    this->core_.check_result(now, true);
    return;
  }
  if (this->ping_.busy())
    return;  // ESP32: the previous session is still being released, try again on the next loop
  this->core_.check_started(now);
  this->check_active_ = true;
  this->check_started_ms_ = now;
  this->check_text_.clear();
  this->ping_any_ok_ = false;
  this->ping_all_ok_ = true;
  this->target_idx_ = 0;
  if (this->targets_.empty()) {
    this->stage_ = STAGE_HTTP;
    const char *host = this->http_host_.c_str();
    if (!this->http_.start(host, this->http_port_, this->http_path_.c_str(), this->http_timeout_ms_, this->http_fail_from_, now))
      this->abort_check_(now, "HTTP probe could not start");
  } else {
    this->stage_ = STAGE_PING;
    this->ping_next_target_(now);
  }
}

void UnodeWdog::ping_next_target_(uint32_t now) {
  const Target &t = this->targets_[this->target_idx_];
  if (this->ping_.busy()) {
    this->ping_wait_start_ = true;  // ESP32: the last session is still ending; poll_check_() retries (time budget applies)
    return;
  }
  this->ping_wait_start_ = false;
  if (!this->ping_.start(t.ip4, this->ping_count_, this->ping_timeout_ms_, PING_INTERVAL_MS, now))
    this->abort_check_(now, "ping could not start");  // not the target's fault: not counted as a failure
}

void UnodeWdog::poll_check_(uint32_t now) {
  const uint32_t per_target = (uint32_t) this->ping_count_ * PING_INTERVAL_MS + this->ping_timeout_ms_;
  const uint32_t budget =
      (uint32_t) this->targets_.size() * per_target + (this->http_port_ != 0 ? this->http_timeout_ms_ : 0) + 3000;
  if ((uint32_t) (now - this->check_started_ms_) > budget) {
    this->abort_check_(now, "check overran its time budget");
    return;
  }

  if (this->stage_ == STAGE_PING) {
    if (this->ping_wait_start_) {
      this->ping_next_target_(now);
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
    const Target &t = this->targets_[this->target_idx_];
    if (!this->check_text_.empty())
      this->check_text_ += ", ";
    this->check_text_ += t.text + (ok ? " ok" : " no reply");
    this->ping_any_ok_ = this->ping_any_ok_ || ok;
    this->ping_all_ok_ = this->ping_all_ok_ && ok;
    this->target_idx_++;
    const bool more = this->target_idx_ < this->targets_.size();
    bool decided = false, ping_ok = false;
    if (this->all_ok_policy_) {
      if (!ok || !more) {
        decided = true;
        ping_ok = ok;
      }
    } else {
      if (ok || !more) {
        decided = true;
        ping_ok = ok;
      }
    }
    if (!decided) {
      this->ping_next_target_(now);
      return;
    }
    if (!ping_ok) {
      this->finish_check_(now, false);
      return;
    }
    if (this->http_port_ == 0) {
      this->finish_check_(now, true);
      return;
    }
    this->stage_ = STAGE_HTTP;
    const char *host = this->http_host_.empty() ? this->targets_[0].text.c_str() : this->http_host_.c_str();
    if (!this->http_.start(host, this->http_port_, this->http_path_.c_str(), this->http_timeout_ms_, this->http_fail_from_, now))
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
  this->check_active_ = false;
  this->last_check_text_ = this->check_text_;
  this->core_.check_result(now, ok);
  if (ok) {
    ESP_LOGD(TAG, "check ok: %s", this->check_text_.c_str());
  } else {
    ESP_LOGW(TAG, "check FAILED (%u/%u in a row): %s", this->core_.failures(), this->cfg_.max_failures, this->check_text_.c_str());
  }
}

void UnodeWdog::abort_check_(uint32_t now, const char *why) {
  ESP_LOGW(TAG, "check aborted, not counted as a failure: %s", why);
  this->ping_.cancel();
  this->http_.cancel();
  this->check_active_ = false;
  this->core_.check_aborted(now);
}

// ---------------------------------------------------------------------------------------------------------------------

void UnodeWdog::drive_outputs_(uint32_t now) {
  (void) now;
  const wdog_core::State s = this->core_.state();
  if (s != this->last_state_) {
    ESP_LOGI(TAG, "state %s -> %s | failed checks %u/%u | cycles without recovery %u | power cycles %u | last reason %s",
             wdog_core::state_name(this->last_state_), wdog_core::state_name(s), this->core_.failures(), this->cfg_.max_failures,
             this->core_.cycles_since_ok(), (unsigned) this->core_.total_reboots(), this->last_reason_name());
    this->last_state_ = s;
  }
  const bool want = this->core_.relay_on();
  if (want == this->relay_applied_)
    return;
  this->relay_applied_ = want;
  if (this->relay_pin_ != nullptr) {
    // DRY_RUN never drives the active level: the pin stays on its inactive level whatever the state machine does.
    const bool level = (want && !this->dry_run_) ? !this->active_low_ : this->active_low_;
    this->relay_pin_->digital_write(level);
  }
  if (this->led_pin_ != nullptr)
    this->led_pin_->digital_write(want);
  if (want) {
    if (this->dry_run_) {
      ESP_LOGW(TAG, "DRY_RUN: relay would be ENERGIZED now (target power OFF for %u ms); the pin is NOT driven",
               (unsigned) this->cfg_.off_duration_ms);
    } else {
      ESP_LOGW(TAG, "RELAY ENERGIZED: target power is OFF for %u ms", (unsigned) this->cfg_.off_duration_ms);
    }
  } else if (this->dry_run_) {
    ESP_LOGW(TAG, "DRY_RUN: relay would be released now (target power back ON)");
  } else {
    ESP_LOGW(TAG, "relay released: target power is back ON");
  }
}

bool UnodeWdog::request_manual_cycle() {
  const bool ok = this->core_.manual_cycle(millis());
  if (ok) {
    ESP_LOGW(TAG, "manual power cycle requested%s", this->dry_run_ ? " (DRY_RUN)" : "");
  } else {
    ESP_LOGW(TAG, "manual power cycle refused: a cycle is already running");
  }
  return ok;
}

void UnodeWdog::set_paused(bool paused) {
  this->core_.set_paused(paused, millis());
  ESP_LOGW(TAG, "monitoring %s", paused ? "PAUSED (no automatic power cycle)" : "resumed");
}

void UnodeWdog::dump_config() {
  ESP_LOGCONFIG(TAG, "UNODE network watchdog:");
  ESP_LOGCONFIG(TAG, "  Mode: %s", this->cfg_.mode == wdog_core::AP_WATCHDOG ? "AP_WATCHDOG" : "TARGET_CHECK");
  ESP_LOGCONFIG(TAG, "  DRY_RUN: %s", this->dry_run_ ? "YES (the relay pin is never driven active)" : "no");
  ESP_LOGCONFIG(TAG, "  Relay polarity: %s (wire Normally Closed: relay released = target powered)",
                this->active_low_ ? "ACTIVE_LOW" : "ACTIVE_HIGH");
  LOG_PIN("  Relay pin: ", this->relay_pin_);
  LOG_PIN("  Status LED pin: ", this->led_pin_);
  ESP_LOGCONFIG(TAG, "  Boot / post-reboot grace: %u ms, check interval: %u ms, relay off for: %u ms", (unsigned) this->cfg_.boot_grace_ms,
                (unsigned) this->cfg_.check_interval_ms, (unsigned) this->cfg_.off_duration_ms);
  ESP_LOGCONFIG(TAG, "  Power cycle after %u failed checks in a row; AP Wi-Fi timeout: %u ms", this->cfg_.max_failures,
                (unsigned) this->cfg_.wifi_fail_timeout_ms);
  ESP_LOGCONFIG(TAG, "  Health policy: %s of %u target(s), %u echo request(s) each, %u ms timeout",
                this->all_ok_policy_ ? "ALL_OK" : "ANY_OK", (unsigned) this->targets_.size(), this->ping_count_,
                (unsigned) this->ping_timeout_ms_);
  for (auto &t : this->targets_) {
    ESP_LOGCONFIG(TAG, "    target %s", t.text.c_str());
  }
  if (this->http_port_ != 0) {
    ESP_LOGCONFIG(TAG, "  HTTP check: GET http://%s:%u%s (status < %u is alive, %u ms timeout)",
                  this->http_host_.empty() && !this->targets_.empty() ? this->targets_[0].text.c_str() : this->http_host_.c_str(),
                  this->http_port_, this->http_path_.c_str(), this->http_fail_from_, (unsigned) this->http_timeout_ms_);
  }
  for (uint8_t i = 0; i < this->cfg_.backoff_n; i++) {
    ESP_LOGCONFIG(TAG, "  Backoff after cycle #%u that did not help: wait %u s", i + 1, (unsigned) (this->cfg_.backoff_ms[i] / 1000));
  }
#ifdef USE_ESP32
  ESP_LOGCONFIG(TAG, "  Hardware (task) watchdog: %d s, panic and reset on timeout (esp32: watchdog_timeout)", CONFIG_ESP_TASK_WDT_TIMEOUT_S);
#else
  ESP_LOGCONFIG(TAG, "  Hardware watchdog: fixed by the ESP8266 SDK (software and hardware WDT), not configurable");
#endif
}

}  // namespace unode_wdog
}  // namespace esphome

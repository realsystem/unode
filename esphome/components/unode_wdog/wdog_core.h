// UNODE network watchdog: the state machine, with no hardware and no ESPHome in it.
// Design: docs/watchdog-node.md. Host test: tools/wdog-test (g++, fake clock).
//
// The relay is wired Normally Closed (NC): relay NOT energized = target load powered. The relay is energized in
// POWER_CYCLING_OFF (ends after off_duration_ms) and in MANUAL_OFF (an owner's hold, ends on command or at the optional cap).
// Every other state, a reset and a boot leave the load powered. Nothing here blocks: the caller runs tick() on every loop() and starts the health checks
// that check_wanted() asks for. All times are millis() values (uint32_t, wrap-safe: only differences are compared).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wdog_core {

enum State : uint8_t {
  BOOT_GRACE,         // after power-up or reset: give the target time to boot, no checks
  MONITORING,         // health checks every check_interval_ms
  POWER_CYCLING_OFF,  // relay energized (target unpowered) for off_duration_ms
  POST_REBOOT_GRACE,  // after a power cycle: give the target time to boot, no checks
  BACKOFF,            // the target is still down after a cycle: wait before the next one (checks go on)
  MANUAL_OFF,         // owner command: relay held energized (load off) until released; no checks, no automatic action
};

enum Mode : uint8_t {
  TARGET_CHECK,  // watch a LAN target; never cycle while our own Wi-Fi is down
  AP_WATCHDOG,   // watch the AP/router we are connected to; cycle it when Wi-Fi stays down
};

enum Reason : uint8_t { REASON_NONE = 0, REASON_PING_FAIL = 1, REASON_WIFI_TIMEOUT = 2, REASON_MANUAL = 3 };

inline const char *state_name(State s) {
  switch (s) {
    case BOOT_GRACE: return "BOOT_GRACE";
    case MONITORING: return "MONITORING";
    case POWER_CYCLING_OFF: return "POWER_CYCLING_OFF";
    case POST_REBOOT_GRACE: return "POST_REBOOT_GRACE";
    case BACKOFF: return "BACKOFF";
    case MANUAL_OFF: return "MANUAL_OFF";
  }
  return "?";
}

inline const char *reason_name(Reason r) {
  switch (r) {
    case REASON_NONE: return "none";
    case REASON_PING_FAIL: return "check_failed";
    case REASON_WIFI_TIMEOUT: return "wifi_timeout";
    case REASON_MANUAL: return "manual";
  }
  return "?";
}

static const size_t MAX_BACKOFF_STEPS = 8;

struct Config {
  Mode mode = TARGET_CHECK;
  uint32_t boot_grace_ms = 300000;       // 5 min, at boot and after every power cycle
  uint32_t check_interval_ms = 60000;    // 60 s
  uint32_t off_duration_ms = 20000;      // relay energized this long
  uint8_t max_failures = 3;              // consecutive failed checks before a power cycle
  uint32_t wifi_fail_timeout_ms = 120000;  // AP_WATCHDOG: Wi-Fi down this long -> cycle the AP
  // Extra wait before the 2nd, 3rd, ... consecutive cycle that did not bring the target back. The last step repeats.
  uint32_t backoff_ms[MAX_BACKOFF_STEPS] = {300000, 900000, 1800000, 3600000, 7200000, 14400000, 21600000, 0};
  uint8_t backoff_n = 7;
  // After our own uplink comes back, wait this long before the next check (ARP, switch learning, DHCP settle).
  uint32_t link_settle_ms = 0;
  // true: the glue code applies the relay itself (it may delay that, e.g. to stagger outlets) and confirms it with
  // energized_confirmed(); the off time is counted from the confirmation. false: the core counts from the decision.
  bool gate_energize = false;
  // MANUAL_OFF ends by itself after this long (0 = until released).
  uint32_t manual_off_max_ms = 0;
};

class Core {
 public:
  explicit Core(const Config &cfg) : cfg_(cfg) {}
  // Before begin(): the glue code collects the settings after construction.
  void set_config(const Config &cfg) { cfg_ = cfg; }

  // Power-up or reset: the load is powered, wait for it to boot.
  void begin(uint32_t now) {
    enter_(BOOT_GRACE, now);
    failures_ = 0;
    check_inflight_ = false;
    armed_ = false;
    paused_ = false;
    off_pending_ = false;
    wifi_up_ = true;
    wifi_down_since_ = now;
    next_check_ = now;
    last_check_ok_ = false;
    have_check_ = false;
  }

  // Values saved by the caller (flash) before the reset. A reset does not forget how many cycles did not help.
  void restore(uint32_t total_reboots, uint8_t cycles_since_ok, Reason last) {
    total_reboots_ = total_reboots;
    cycles_since_ok_ = cycles_since_ok;
    last_reason_ = last;
  }

  // Call on every loop(). wifi_up = our own station link is up.
  void tick(uint32_t now, bool wifi_up) {
    now_ = now;
    if (wifi_up) {
      if (!wifi_up_ && cfg_.link_settle_ms != 0) {  // came back just now: no check for a moment
        const uint32_t t = now + cfg_.link_settle_ms;
        if ((int32_t) (t - next_check_) > 0) next_check_ = t;
      }
      wifi_up_ = true;
    } else if (wifi_up_) {  // went down just now
      wifi_up_ = false;
      wifi_down_since_ = now;
    }
    if (!wifi_up_ && cfg_.mode == TARGET_CHECK) {
      // Interlock: our own uplink is down, so a failed check says nothing about the target. Forget the failures.
      failures_ = 0;
      if (check_inflight_) drop_result_ = true;
    }

    switch (state_) {
      case BOOT_GRACE:
      case POST_REBOOT_GRACE:
        if (elapsed_(now, state_since_) >= cfg_.boot_grace_ms) {
          enter_(MONITORING, now);
          failures_ = 0;
          next_check_ = now;
          // The AP timeout counts from the end of the grace period, not from the moment Wi-Fi dropped.
          if (!wifi_up_) wifi_down_since_ = now;
        }
        break;

      case POWER_CYCLING_OFF:
        if (!off_pending_ && elapsed_(now, state_since_) >= cfg_.off_duration_ms) enter_(POST_REBOOT_GRACE, now);
        break;

      case MANUAL_OFF:
        if (!off_pending_ && cfg_.manual_off_max_ms != 0 && elapsed_(now, state_since_) >= cfg_.manual_off_max_ms)
          enter_(POST_REBOOT_GRACE, now);
        break;

      case BACKOFF:
        if (!paused_ && reached_(now, backoff_until_)) {
          // Waited long enough. One more failed check (or the AP timeout still running) cycles at once.
          enter_(MONITORING, now);
          armed_ = true;
          failures_ = cfg_.max_failures > 0 ? cfg_.max_failures - 1 : 0;
          next_check_ = now;
        }
        break;

      case MONITORING:
        break;
    }

    if (state_ == MONITORING && !paused_ && cfg_.mode == AP_WATCHDOG && !wifi_up_ &&
        elapsed_(now, wifi_down_since_) >= cfg_.wifi_fail_timeout_ms) {
      trigger_(now, REASON_WIFI_TIMEOUT);
    }
  }

  // ---- health checks, run by the caller ---------------------------------------------------------------------------
  // True when the caller should start one check now.
  bool check_wanted() const {
    if (paused_ || check_inflight_ || !wifi_up_) return false;
    if (state_ != MONITORING && state_ != BACKOFF) return false;
    return reached_(now_, next_check_);
  }
  void check_started(uint32_t now) {
    check_inflight_ = true;
    drop_result_ = false;
    check_started_at_ = now;
  }
  // The caller could not run the check (no resources, interrupted). Not a failure.
  void check_aborted(uint32_t now) {
    check_inflight_ = false;
    drop_result_ = false;
    next_check_ = now + cfg_.check_interval_ms;
  }
  void check_result(uint32_t now, bool ok) {
    if (!check_inflight_) return;
    check_inflight_ = false;
    // Keep the cadence of the start times; if the check overran the interval the next one is due at once.
    next_check_ = check_started_at_ + cfg_.check_interval_ms;
    if (reached_(now, next_check_)) next_check_ = now;
    if (drop_result_ || paused_ || (state_ != MONITORING && state_ != BACKOFF)) {
      drop_result_ = false;
      return;
    }
    have_check_ = true;
    last_check_ok_ = ok;
    if (ok) {
      failures_ = 0;
      if (cycles_since_ok_ != 0 || armed_) persist_dirty_ = true;
      cycles_since_ok_ = 0;
      armed_ = false;
      if (state_ == BACKOFF) enter_(MONITORING, now);
    } else if (state_ == MONITORING) {
      if (failures_ < 255) failures_++;
      if (failures_ >= cfg_.max_failures) trigger_(now, REASON_PING_FAIL);
    }
    // BACKOFF + failed check: keep waiting.
  }

  // ---- commands ---------------------------------------------------------------------------------------------------
  // Test or manual power cycle, from any state except a cycle already running. Does not touch the backoff.
  bool manual_cycle(uint32_t now) {
    if (state_ == POWER_CYCLING_OFF || state_ == MANUAL_OFF) return false;
    start_cycle_(now, REASON_MANUAL);
    return true;
  }
  // Owner command "off": hold the relay energized (load unpowered) until release_hold(). Not counted as a power cycle,
  // does not touch the backoff. From a running power cycle it just turns that cycle into a hold.
  void hold_off(uint32_t now) {
    if (state_ == MANUAL_OFF) return;
    const bool already_on = state_ == POWER_CYCLING_OFF && !off_pending_;
    enter_(MANUAL_OFF, now);
    last_reason_ = REASON_MANUAL;
    off_pending_ = !already_on && cfg_.gate_energize;
    failures_ = 0;
    check_inflight_ = false;
    drop_result_ = false;
    have_check_ = false;
    persist_dirty_ = true;
  }
  // Owner command "on": release the hold; the load boots, so a grace period follows. False if not held.
  bool release_hold(uint32_t now) {
    if (state_ != MANUAL_OFF) return false;
    off_pending_ = false;
    enter_(POST_REBOOT_GRACE, now);
    return true;
  }
  // The glue code actually energized the relay now (see Config::gate_energize): the off time starts here.
  void energized_confirmed(uint32_t now) {
    if (!off_pending_ || !relay_on()) return;
    off_pending_ = false;
    state_since_ = now;
  }
  // Maintenance: no automatic cycles while paused. A cycle already running still finishes (the relay never sticks on).
  void set_paused(bool paused, uint32_t now) {
    if (paused == paused_) return;
    paused_ = paused;
    failures_ = 0;
    check_inflight_ = check_inflight_ && !paused;  // a running check is dropped
    drop_result_ = false;
    if (!paused) {
      next_check_ = now + cfg_.check_interval_ms;
      if (!wifi_up_) wifi_down_since_ = now;
      if (state_ == BACKOFF) enter_(MONITORING, now);
      armed_ = false;
    }
  }

  // ---- outputs and diagnostics ------------------------------------------------------------------------------------
  // The relay should be energized (load unpowered). With gate_energize the glue code may apply it a little later.
  bool relay_on() const { return state_ == POWER_CYCLING_OFF || state_ == MANUAL_OFF; }
  bool energize_pending() const { return off_pending_; }
  State state() const { return state_; }
  Reason last_reason() const { return last_reason_; }
  uint8_t failures() const { return failures_; }
  uint32_t total_reboots() const { return total_reboots_; }
  uint8_t cycles_since_ok() const { return cycles_since_ok_; }
  bool paused() const { return paused_; }
  bool have_check() const { return have_check_; }
  bool last_check_ok() const { return last_check_ok_; }
  bool check_inflight() const { return check_inflight_; }
  bool persist_dirty() const { return persist_dirty_; }
  void persist_done() { persist_dirty_ = false; }
  // Milliseconds until the current state ends or the next check starts (0 if due or unknown).
  uint32_t remaining_ms(uint32_t now) const {
    uint32_t until = 0;
    switch (state_) {
      case BOOT_GRACE:
      case POST_REBOOT_GRACE: until = state_since_ + cfg_.boot_grace_ms; break;
      case POWER_CYCLING_OFF: until = state_since_ + cfg_.off_duration_ms; break;
      case MANUAL_OFF: until = cfg_.manual_off_max_ms != 0 ? state_since_ + cfg_.manual_off_max_ms : now; break;
      case BACKOFF: until = backoff_until_; break;
      case MONITORING: until = next_check_; break;
    }
    return reached_(now, until) ? 0 : until - now;
  }
  // The extra wait that the next automatic cycle will sit out (0 = none), for diagnostics.
  uint32_t next_backoff_ms() const { return backoff_wait_ms_(); }

 protected:
  static uint32_t elapsed_(uint32_t now, uint32_t since) { return now - since; }
  static bool reached_(uint32_t now, uint32_t deadline) { return (int32_t) (now - deadline) >= 0; }

  uint32_t backoff_wait_ms_() const {
    if (cycles_since_ok_ == 0 || cfg_.backoff_n == 0) return 0;
    size_t i = cycles_since_ok_ - 1;
    if (i >= cfg_.backoff_n) i = cfg_.backoff_n - 1;
    return cfg_.backoff_ms[i];
  }

  void enter_(State s, uint32_t now) {
    state_ = s;
    state_since_ = now;
  }

  // A failure condition holds. Cycle now, or sit out the backoff first.
  void trigger_(uint32_t now, Reason why) {
    const uint32_t wait = backoff_wait_ms_();
    if (armed_ || wait == 0) {
      start_cycle_(now, why);
      return;
    }
    backoff_until_ = now + wait;
    enter_(BACKOFF, now);
  }

  void start_cycle_(uint32_t now, Reason why) {
    enter_(POWER_CYCLING_OFF, now);
    off_pending_ = cfg_.gate_energize;
    total_reboots_++;
    last_reason_ = why;
    if (why != REASON_MANUAL) {
      if (cycles_since_ok_ < 255) cycles_since_ok_++;
      armed_ = false;
    }
    failures_ = 0;
    check_inflight_ = false;
    drop_result_ = false;
    have_check_ = false;  // the old reading says nothing about the target after a power cycle
    persist_dirty_ = true;
  }

  Config cfg_;
  State state_ = BOOT_GRACE;
  uint32_t state_since_ = 0;
  uint32_t now_ = 0;
  uint32_t next_check_ = 0;
  uint32_t check_started_at_ = 0;
  uint32_t backoff_until_ = 0;
  uint32_t wifi_down_since_ = 0;
  uint32_t total_reboots_ = 0;
  uint8_t failures_ = 0;
  uint8_t cycles_since_ok_ = 0;
  Reason last_reason_ = REASON_NONE;
  bool wifi_up_ = true;
  bool check_inflight_ = false;
  bool drop_result_ = false;
  bool armed_ = false;
  bool paused_ = false;
  bool have_check_ = false;
  bool last_check_ok_ = false;
  bool persist_dirty_ = false;
  bool off_pending_ = false;  // decided to energize, not applied yet (gate_energize)
};

}  // namespace wdog_core

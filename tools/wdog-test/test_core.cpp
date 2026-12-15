// Host test for the UNODE watchdog state machine (esphome/components/unode_wdog/wdog_core.h).
// No hardware, no ESPHome: a fake clock steps the core in 100 ms ticks and plays the role of the glue code
// (starts a check when asked, reports a result after a delay). Run: tools/wdog-test/run.sh
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>

#include "wdog_core.h"

using namespace wdog_core;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                      \
  do {                                                                   \
    if (cond) {                                                          \
      g_pass++;                                                          \
    } else {                                                             \
      g_fail++;                                                          \
      printf("  FAIL line %d: %s\n", __LINE__, #cond);                   \
    }                                                                    \
  } while (0)
#define CHECK_NEAR(a, b, tol)                                                                     \
  do {                                                                                            \
    long long _a = (long long) (a), _b = (long long) (b);                                         \
    if ((_a > _b ? _a - _b : _b - _a) <= (long long) (tol)) {                                     \
      g_pass++;                                                                                   \
    } else {                                                                                      \
      g_fail++;                                                                                   \
      printf("  FAIL line %d: %s = %lld, expected %lld +-%lld\n", __LINE__, #a, _a, _b, (long long) (tol)); \
    }                                                                                             \
  } while (0)

static const uint32_t S = 1000;  // ms per second
static const uint32_t TICK = 100;

struct Sim {
  Config cfg;
  Core core;
  uint32_t t0, now;
  bool target_up = false;
  bool wifi_up = true;
  uint32_t check_latency = 500;
  bool check_active = false;
  uint32_t check_due = 0;
  std::vector<uint32_t> cycle_starts;  // ms since t0
  std::vector<Reason> cycle_reasons;
  State prev = BOOT_GRACE;
  uint32_t relay_on_since = 0, max_relay_on = 0;
  uint32_t checks_run = 0;
  bool relay_in_wrong_state = false;

  explicit Sim(const Config &c, uint32_t start = 0) : cfg(c), core(cfg), t0(start), now(start) { core.begin(now); }

  uint32_t t() const { return now - t0; }

  void step() {
    now += TICK;
    core.tick(now, wifi_up);
    if (check_active && !core.check_inflight()) check_active = false;  // glue: the core dropped the check
    if (check_active && (int32_t) (now - check_due) >= 0) {
      core.check_result(now, target_up);
      check_active = false;
    }
    if (!check_active && core.check_wanted()) {
      core.check_started(now);
      check_active = true;
      check_due = now + check_latency;
      checks_run++;
    }
    State s = core.state();
    if (s == POWER_CYCLING_OFF && prev != POWER_CYCLING_OFF) {
      cycle_starts.push_back(t());
      cycle_reasons.push_back(core.last_reason());
      relay_on_since = now;
    }
    if (s == POWER_CYCLING_OFF) {
      uint32_t on = now - relay_on_since;
      if (on > max_relay_on) max_relay_on = on;
    }
    if (core.relay_on() != (s == POWER_CYCLING_OFF)) relay_in_wrong_state = true;
    prev = s;
  }
  void run(uint32_t ms) {
    for (uint32_t i = 0; i < ms / TICK; i++) step();
  }
  void run_until(State s, uint32_t limit_ms) {
    for (uint32_t i = 0; i < limit_ms / TICK && core.state() != s; i++) step();
  }
};

static Config defaults() { return Config(); }

// ---------------------------------------------------------------------------------------------------------------------
static void test_boot_grace() {
  printf("boot grace: no checks, relay off, then monitoring\n");
  Sim s(defaults());
  CHECK(s.core.state() == BOOT_GRACE);
  CHECK(!s.core.relay_on());
  s.target_up = false;  // even a dead target must not be cycled during the grace period
  s.run(299 * S);
  CHECK(s.core.state() == BOOT_GRACE);
  CHECK(s.checks_run == 0);
  CHECK(s.cycle_starts.empty());
  s.run(2 * S);
  CHECK(s.core.state() == MONITORING);
  CHECK(s.checks_run == 1);
}

static void test_failure_threshold_and_cycle() {
  printf("3 consecutive failed checks -> one power cycle, relay on for off_duration only\n");
  Sim s(defaults());
  s.target_up = false;
  s.run(500 * S);
  CHECK(s.cycle_starts.size() == 1);
  // grace 300 s, checks at 300, 360, 420 s (each result 0.5 s later) -> cycle at ~420.5 s
  CHECK_NEAR(s.cycle_starts[0], 420 * S + 500, 300);
  CHECK(s.cycle_reasons[0] == REASON_PING_FAIL);
  CHECK(s.core.total_reboots() == 1);
  CHECK_NEAR(s.max_relay_on, 20 * S, TICK);
  s.run_until(POST_REBOOT_GRACE, 30 * S);
  CHECK(s.core.state() == POST_REBOOT_GRACE);
  CHECK(!s.core.relay_on());
  CHECK(s.core.persist_dirty());
}

static void test_success_resets_failures() {
  printf("a successful check resets the failure count\n");
  Sim s(defaults());
  s.target_up = false;
  s.run(300 * S + 100);        // grace over, first check starts
  s.run(61 * S);               // fail 1 (300 s), fail 2 (360 s)
  CHECK(s.core.failures() == 2);
  s.target_up = true;
  s.run(60 * S);               // success at 420 s
  CHECK(s.core.failures() == 0);
  s.target_up = false;
  s.run(121 * S);              // fail at 480 and 540: two again, not three
  CHECK(s.core.failures() == 2);
  CHECK(s.cycle_starts.empty());
  s.run(60 * S);               // third in a row
  CHECK(s.cycle_starts.size() == 1);
}

static void test_backoff_schedule() {
  printf("backoff: 1st cycle at once, then +5 min, +15 min, +30 min, +1 h, +2 h, +4 h, +6 h, capped at 6 h\n");
  Sim s(defaults());
  s.target_up = false;
  s.run(40 * 3600 * S);
  const uint32_t w[] = {0, 300, 900, 1800, 3600, 7200, 14400, 21600, 21600};
  CHECK(s.cycle_starts.size() >= 9);
  for (size_t i = 1; i < 9 && i < s.cycle_starts.size(); i++) {
    // gap = off 20 s + grace 300 s + 2 x 60 s of failed checks (the first is at once) + the backoff wait
    uint32_t expect = (20 + 300 + 120 + w[i]) * S;
    CHECK_NEAR(s.cycle_starts[i] - s.cycle_starts[i - 1], expect, 2 * S);
  }
  CHECK(s.core.cycles_since_ok() >= 9);
  CHECK(s.max_relay_on <= 20 * S + TICK);
  CHECK(!s.relay_in_wrong_state);
}

static void test_recovery_resets_backoff() {
  printf("target back -> counters reset; the next failure cycles at once again\n");
  Sim s(defaults());
  s.target_up = false;
  s.run(30 * 60 * S);
  CHECK(s.cycle_starts.size() >= 2);
  CHECK(s.core.cycles_since_ok() >= 2);
  s.target_up = true;
  s.run(30 * 60 * S);
  CHECK(s.core.cycles_since_ok() == 0);
  CHECK(s.core.failures() == 0);
  CHECK(s.core.state() == MONITORING);
  size_t n = s.cycle_starts.size();
  s.target_up = false;
  s.run(4 * 60 * S);  // 3 failed checks, no backoff wait
  CHECK(s.cycle_starts.size() == n + 1);
}

static void test_recovery_during_backoff() {
  printf("target recovers while waiting in BACKOFF -> no further cycle\n");
  Sim s(defaults());
  s.target_up = false;
  s.run_until(POST_REBOOT_GRACE, 600 * S);
  s.run_until(BACKOFF, 900 * S);
  CHECK(s.core.state() == BACKOFF);
  size_t n = s.cycle_starts.size();
  s.target_up = true;
  s.run(2 * 60 * S);
  CHECK(s.core.state() == MONITORING);
  CHECK(s.core.cycles_since_ok() == 0);
  s.run(2 * 3600 * S);
  CHECK(s.cycle_starts.size() == n);
}

static void test_wifi_interlock_target_mode() {
  printf("TARGET_CHECK: own Wi-Fi down -> no cycle, no failure counting\n");
  Sim s(defaults());
  s.target_up = false;
  s.run(310 * S);  // grace over, one failed check
  CHECK(s.core.failures() >= 1);
  s.wifi_up = false;
  s.run(6 * 3600 * S);
  CHECK(s.cycle_starts.empty());
  CHECK(s.core.failures() == 0);
  uint32_t checks = s.checks_run;
  s.run(10 * 60 * S);
  CHECK(s.checks_run == checks);  // no checks while the uplink is down
  s.wifi_up = true;
  s.run(60 * S);
  CHECK(s.cycle_starts.empty());  // needs fresh failures
  s.run(4 * 60 * S);
  CHECK(s.cycle_starts.size() == 1);
}

static void test_wifi_drop_mid_check_dropped() {
  printf("TARGET_CHECK: a result that arrives after Wi-Fi dropped is ignored\n");
  Config c = defaults();
  c.max_failures = 1;
  Sim s(c);
  s.check_latency = 5 * S;
  s.target_up = false;
  s.run(300 * S);  // the first check starts at ~300 s
  CHECK(s.core.check_inflight());
  s.wifi_up = false;
  s.run(10 * S);
  CHECK(s.cycle_starts.empty());
  CHECK(s.core.state() == MONITORING);
}

static void test_ap_watchdog() {
  printf("AP_WATCHDOG: Wi-Fi down for wifi_fail_timeout_ms -> cycle; then grace; then backoff applies\n");
  Config c = defaults();
  c.mode = AP_WATCHDOG;
  Sim s(c);
  s.target_up = true;
  s.run(400 * S);
  CHECK(s.core.state() == MONITORING);
  s.wifi_up = false;
  uint32_t down_at = s.t();
  s.run(125 * S);
  CHECK(s.cycle_starts.size() == 1);
  CHECK(s.cycle_reasons[0] == REASON_WIFI_TIMEOUT);
  CHECK_NEAR(s.cycle_starts[0], down_at + 120 * S, S);
  // The AP is still gone afterwards: the timeout counts again from the end of the grace period
  s.run_until(POST_REBOOT_GRACE, 30 * S);
  uint32_t grace_start = s.t();
  s.run(300 * S + 100 * S);  // grace ends; 100 s of Wi-Fi-down is below the 120 s timeout
  CHECK(s.cycle_starts.size() == 1);
  s.run_until(BACKOFF, 60 * S);
  CHECK(s.core.state() == BACKOFF);
  size_t n = s.cycle_starts.size();
  s.run(305 * S);  // backoff step 1 = 5 min
  CHECK(s.cycle_starts.size() == n + 1);
  (void) grace_start;
  // Wi-Fi back: a successful check resets everything
  s.wifi_up = true;
  s.run_until(MONITORING, 600 * S);
  s.run(120 * S);
  CHECK(s.core.cycles_since_ok() == 0);
}

static void test_ap_mode_ping_failures_count() {
  printf("AP_WATCHDOG: Wi-Fi up but the uplink checks fail -> cycle like in TARGET_CHECK\n");
  Config c = defaults();
  c.mode = AP_WATCHDOG;
  Sim s(c);
  s.target_up = false;
  s.run(500 * S);
  CHECK(s.cycle_starts.size() == 1);
  CHECK(s.cycle_reasons[0] == REASON_PING_FAIL);
}

static void test_manual_cycle() {
  printf("manual cycle: works in grace, does not touch the backoff, refused while cycling\n");
  Sim s(defaults());
  s.target_up = true;
  s.run(10 * S);
  CHECK(s.core.state() == BOOT_GRACE);
  CHECK(s.core.manual_cycle(s.now));
  CHECK(s.core.relay_on());
  CHECK(!s.core.manual_cycle(s.now));
  s.run(19 * S);
  CHECK(s.core.relay_on());
  s.run(2 * S);
  CHECK(!s.core.relay_on());
  CHECK(s.core.state() == POST_REBOOT_GRACE);
  CHECK(s.core.total_reboots() == 1);
  CHECK(s.core.cycles_since_ok() == 0);
  CHECK(s.core.last_reason() == REASON_MANUAL);
}

static void test_pause() {
  printf("pause: no automatic cycle while paused; a cycle that is running still ends\n");
  Sim s(defaults());
  s.target_up = false;
  s.run(310 * S);
  s.core.set_paused(true, s.now);
  s.run(3 * 3600 * S);
  CHECK(s.cycle_starts.empty());
  CHECK(s.core.failures() == 0);
  s.core.set_paused(false, s.now);
  s.run(5 * 60 * S);
  CHECK(s.cycle_starts.size() == 1);
  // pausing in the middle of a cycle must not leave the relay on
  s.run_until(POWER_CYCLING_OFF, 3600 * S);
  s.core.set_paused(true, s.now);
  s.run(25 * S);
  CHECK(!s.core.relay_on());
  CHECK(s.max_relay_on <= 20 * S + TICK);
}

static void test_restore() {
  printf("restore: cycles that did not help before a reset still count\n");
  Sim s(defaults());
  s.core.restore(5, 2, REASON_PING_FAIL);
  s.target_up = false;
  s.run(30 * 60 * S);
  // threshold at ~420 s, then BACKOFF step 2 (15 min) -> cycle at ~420 + 900 s
  CHECK(s.cycle_starts.size() == 1);
  CHECK_NEAR(s.cycle_starts[0], (420 + 900) * S, 3 * S);
  CHECK(s.core.total_reboots() == 6);
}

static void test_wraparound() {
  printf("millis() wrap-around does not change the timing\n");
  // The counter wraps at different moments of the same run: in grace, between checks, in BACKOFF, in a cycle.
  Sim a(defaults(), 0);
  a.target_up = false;
  a.run(5 * 3600 * S);
  CHECK(a.cycle_starts.size() >= 5);
  const uint32_t wrap_after_s[] = {150, 330, 361, 420, 425, 700, 1000, 1300, 2000, 5000, 9000, 12000};
  for (uint32_t w : wrap_after_s) {
    Sim b(defaults(), 0xFFFFFFFFu - w * S);
    b.target_up = false;
    b.run(5 * 3600 * S);
    CHECK(a.cycle_starts.size() == b.cycle_starts.size());
    for (size_t i = 0; i < a.cycle_starts.size() && i < b.cycle_starts.size(); i++) {
      if (a.cycle_starts[i] != b.cycle_starts[i]) {
        CHECK(a.cycle_starts[i] == b.cycle_starts[i]);
        break;
      }
    }
  }
}

static void test_check_aborted() {
  printf("an aborted check is not a failure\n");
  Sim s(defaults());
  s.run(300 * S + 100);
  CHECK(s.core.check_inflight());
  s.core.check_aborted(s.now);
  s.check_active = false;
  CHECK(s.core.failures() == 0);
}

static void test_relay_never_on_outside_cycle() {
  printf("relay is on only inside POWER_CYCLING_OFF, for off_duration_ms, in every scenario\n");
  Config c = defaults();
  c.off_duration_ms = 7 * S;
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  Sim s(c);
  s.target_up = false;
  s.run(24 * 3600 * S);
  CHECK(!s.relay_in_wrong_state);
  CHECK(s.max_relay_on <= 7 * S + TICK);
  CHECK(s.cycle_starts.size() > 5);
}

int main() {
  test_boot_grace();
  test_failure_threshold_and_cycle();
  test_success_resets_failures();
  test_backoff_schedule();
  test_recovery_resets_backoff();
  test_recovery_during_backoff();
  test_wifi_interlock_target_mode();
  test_wifi_drop_mid_check_dropped();
  test_ap_watchdog();
  test_ap_mode_ping_failures_count();
  test_manual_cycle();
  test_pause();
  test_restore();
  test_wraparound();
  test_check_aborted();
  test_relay_never_on_outside_cycle();
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail == 0 ? 0 : 1;
}

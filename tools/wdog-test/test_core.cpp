// Host test for the UNODE watchdog state machine (esphome/components/unode_wdog/wdog_core.h).
// No hardware, no ESPHome: a fake clock steps the core in 100 ms ticks and plays the role of the glue code
// (starts a check when asked, reports a result after a delay). Run: tools/wdog-test/run.sh
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <vector>

#include "http_api.h"
#include "stagger.h"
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

// ---------------------------------------------------------------------------------------------------------------------
// 4-outlet additions: manual hold-off, energize confirmation, link settle, stagger.

static void test_manual_hold() {
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  Sim s(c);
  s.target_up = true;
  s.run(40 * S);
  CHECK(s.core.state() == MONITORING);
  uint32_t checks_before = s.checks_run;
  s.core.hold_off(s.now);
  CHECK(s.core.state() == MANUAL_OFF);
  CHECK(s.core.relay_on());
  CHECK(!s.core.energize_pending());          // gate_energize is off: applied at once
  CHECK(s.core.total_reboots() == 0);         // a hold is not a power cycle
  CHECK(s.core.last_reason() == REASON_MANUAL);
  s.target_up = false;                        // the load is off, so the target is of course down
  s.run(3600 * S);                            // an hour: nothing automatic happens, no checks run
  CHECK(s.core.state() == MANUAL_OFF);
  CHECK(s.core.total_reboots() == 0);
  CHECK(s.checks_run == checks_before);
  CHECK(!s.core.manual_cycle(s.now));         // refused while held
  CHECK(s.core.release_hold(s.now));
  CHECK(!s.core.relay_on());
  CHECK(s.core.state() == POST_REBOOT_GRACE);
  CHECK(!s.core.release_hold(s.now));         // not held any more
  s.target_up = true;
  s.run(31 * S);
  CHECK(s.core.state() == MONITORING);        // the grace period followed
  CHECK(s.core.cycles_since_ok() == 0);       // the backoff was not touched
}

static void test_manual_hold_cap() {
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.manual_off_max_ms = 600 * S;
  Sim s(c);
  s.run(31 * S);
  s.core.hold_off(s.now);
  s.run(599 * S);
  CHECK(s.core.state() == MANUAL_OFF);
  s.run(2 * S);
  CHECK(s.core.state() == POST_REBOOT_GRACE);
  CHECK(!s.core.relay_on());
}

static void test_hold_from_cycle() {
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  Sim s(c);
  s.target_up = false;
  s.run_until(POWER_CYCLING_OFF, 200 * S);
  CHECK(s.core.state() == POWER_CYCLING_OFF);
  const uint32_t n = s.core.total_reboots();
  s.core.hold_off(s.now);
  CHECK(s.core.state() == MANUAL_OFF);
  s.run(100 * S);                              // longer than off_duration: still held
  CHECK(s.core.state() == MANUAL_OFF);
  CHECK(s.core.total_reboots() == n);
}

static void test_energize_confirmation() {
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  c.off_duration_ms = 20 * S;
  c.gate_energize = true;
  Sim s(c);
  s.target_up = false;
  s.run_until(POWER_CYCLING_OFF, 200 * S);
  CHECK(s.core.state() == POWER_CYCLING_OFF);
  CHECK(s.core.energize_pending());
  s.run(60 * S);                               // the glue has not applied it: it never ends by itself
  CHECK(s.core.state() == POWER_CYCLING_OFF);
  CHECK(s.core.energize_pending());
  s.core.energized_confirmed(s.now);
  CHECK(!s.core.energize_pending());
  s.run(19 * S);
  CHECK(s.core.state() == POWER_CYCLING_OFF);  // the off time counts from the confirmation
  s.run(2 * S);
  CHECK(s.core.state() == POST_REBOOT_GRACE);
  // A hold with gating also waits for the confirmation, and the cap counts from it.
  Config h = c;
  h.manual_off_max_ms = 100 * S;
  Sim t(h);
  t.run(31 * S);
  t.core.hold_off(t.now);
  CHECK(t.core.energize_pending());
  t.run(500 * S);
  CHECK(t.core.state() == MANUAL_OFF);
  t.core.energized_confirmed(t.now);
  t.run(99 * S);
  CHECK(t.core.state() == MANUAL_OFF);
  t.run(2 * S);
  CHECK(t.core.state() == POST_REBOOT_GRACE);
}

static void test_link_settle() {
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  c.link_settle_ms = 20 * S;
  Sim s(c);
  s.target_up = true;
  s.run(40 * S);
  CHECK(s.core.state() == MONITORING);
  s.wifi_up = false;
  s.run(30 * S);
  uint32_t checks_down = s.checks_run;
  s.wifi_up = true;
  s.run(15 * S);                               // inside the settle time: no check
  CHECK(s.checks_run == checks_down);
  s.run(10 * S);                               // after it: checks resume
  CHECK(s.checks_run > checks_down);
  // Down and up again inside one check interval does not make the next check earlier.
  Config d = c;
  d.link_settle_ms = 0;
  Sim t(d);
  t.run(40 * S);
  t.wifi_up = false;
  t.run(1 * S);
  t.wifi_up = true;
  t.run(10 * S);
  CHECK(t.checks_run >= 1);
}

// Four outlets and the glue's stagger rule, as in unode_wdog.cpp: at most one relay change per stagger_delay_ms.
struct Multi {
  static const int N = 4;
  Config cfg;
  std::vector<Core> cores;
  StaggerGate gate;
  bool applied[N] = {false, false, false, false};
  bool target_up[N] = {false, false, false, false};
  bool check_active[N] = {false, false, false, false};
  uint32_t check_due[N] = {0, 0, 0, 0};
  uint32_t energized_at[N] = {0, 0, 0, 0};
  uint32_t now = 0;
  int rr = 0;
  bool link_up = true;
  std::vector<uint32_t> transitions;           // times of every physical relay change
  uint32_t min_off[N] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
  uint32_t cycles_applied[N] = {0, 0, 0, 0};
  int active_slot = -1;                        // one check at a time, like the shared probe

  explicit Multi(const Config &c, uint32_t stagger) : cfg(c) {
    for (int i = 0; i < N; i++) cores.emplace_back(cfg);
    gate.set_delay(stagger);
    for (auto &k : cores) k.begin(now);
  }
  void step() {
    now += TICK;
    for (int i = 0; i < N; i++) cores[i].tick(now, link_up);
    // the shared probe slot
    if (active_slot >= 0) {
      const int i = active_slot;
      if (!cores[i].check_inflight()) {
        active_slot = -1;
      } else if ((int32_t) (now - check_due[i]) >= 0) {
        cores[i].check_result(now, target_up[i]);
        active_slot = -1;
      }
    }
    if (active_slot < 0) {
      for (int k = 0; k < N; k++) {
        const int i = (rr + k) % N;
        if (cores[i].check_wanted()) {
          cores[i].check_started(now);
          check_due[i] = now + 500;
          active_slot = i;
          rr = (i + 1) % N;
          break;
        }
      }
    }
    // outputs, at most one change per pass and per stagger delay
    if (gate.allowed(now)) {
      for (int k = 0; k < N; k++) {
        const int i = (rr + k) % N;
        const bool want = cores[i].relay_on();
        if (want == applied[i]) continue;
        applied[i] = want;
        gate.note(now);
        transitions.push_back(now);
        if (want) {
          cores[i].energized_confirmed(now);
          energized_at[i] = now;
          cycles_applied[i]++;
        } else {
          const uint32_t off = now - energized_at[i];
          if (off < min_off[i]) min_off[i] = off;
        }
        rr = (i + 1) % N;
        break;
      }
    }
  }
  void run(uint32_t ms) {
    for (uint32_t i = 0; i < ms / TICK; i++) step();
  }
};

static void test_four_outlets_stagger() {
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  c.off_duration_ms = 20 * S;
  c.max_failures = 3;
  c.gate_energize = true;
  Multi m(c, 5 * S);
  // All four targets die together (a switch fell over). Outlet 3 stays healthy (an independent target).
  m.target_up[3] = true;
  m.run(400 * S);
  // 1. The healthy outlet never cycled; the three dead ones all did.
  CHECK(m.cycles_applied[3] == 0);
  CHECK(m.cores[3].total_reboots() == 0);
  for (int i = 0; i < 3; i++) CHECK(m.cycles_applied[i] >= 1);
  // 2. No two physical relay changes closer than the stagger delay.
  uint32_t min_gap = 0xFFFFFFFFu;
  for (size_t k = 1; k < m.transitions.size(); k++) min_gap = std::min(min_gap, m.transitions[k] - m.transitions[k - 1]);
  CHECK(m.transitions.size() >= 6);
  CHECK(min_gap >= 5 * S);
  // 3. Every outlet was off for at least off_duration (staggering only ever makes it longer).
  for (int i = 0; i < 3; i++) CHECK(m.min_off[i] >= 20 * S);
  // 4. And the delay stays bounded: at most (N-1) stagger delays on top.
  for (int i = 0; i < 3; i++) CHECK(m.min_off[i] <= 20 * S + 3 * 5 * S + 2 * TICK);
}

static void test_independent_outlets() {
  // One outlet's target dies and recovers; the others never notice. Backoff counters are per outlet.
  Config c = defaults();
  c.boot_grace_ms = 30 * S;
  c.check_interval_ms = 5 * S;
  c.gate_energize = true;
  Multi m(c, 5 * S);
  m.target_up[0] = true;
  m.target_up[1] = true;
  m.target_up[2] = true;
  m.target_up[3] = false;
  m.run(2000 * S);
  CHECK(m.cores[0].total_reboots() == 0);
  CHECK(m.cores[1].total_reboots() == 0);
  CHECK(m.cores[2].total_reboots() == 0);
  CHECK(m.cores[3].total_reboots() >= 2);
  CHECK(m.cores[3].cycles_since_ok() >= 2);
  CHECK(m.cores[0].cycles_since_ok() == 0);
  m.target_up[3] = true;                        // it recovers: its backoff clears, the others are untouched
  m.run(3 * 3600 * S);
  CHECK(m.cores[3].cycles_since_ok() == 0);
}

static void test_stagger_gate_wrap() {
  StaggerGate g;
  g.set_delay(5000);
  CHECK(g.allowed(100));                        // nothing has switched yet
  g.note(0xFFFFF000u);
  CHECK(!g.allowed(0xFFFFF000u + 4000));
  CHECK(g.allowed(0xFFFFF000u + 5000));         // across the millis() wrap
  CHECK(g.allowed(2000));                       // 6.2 s later, wrapped
  g.set_delay(0);
  g.note(10);
  CHECK(g.allowed(10));                         // delay 0 = off
}

// ---------------------------------------------------------------------------------------------------------------------
// HTTP API: routes and JSON.
static wdog_http::Route route(const char *p, int n = 4) { return wdog_http::parse_path(p, strlen(p), n); }

static void test_http_routes() {
  using namespace wdog_http;
  CHECK(route("/status").action == ACT_STATUS);
  CHECK(route("/outlet/0/on").action == ACT_ON && route("/outlet/0/on").outlet == 0);
  CHECK(route("/outlet/3/off").action == ACT_OFF && route("/outlet/3/off").outlet == 3);
  CHECK(route("/outlet/2/reboot").action == ACT_REBOOT && route("/outlet/2/reboot").outlet == 2);
  CHECK(!route("/outlet/3/reboot").bad_outlet);
  CHECK(route("/outlet/4/on").bad_outlet && route("/outlet/4/on").action == ACT_ON);   // ours, no such outlet: 404
  CHECK(route("/outlet/9/on").bad_outlet);
  CHECK(route("/outlet/2/on", 2).bad_outlet);                                         // only 2 outlets configured
  CHECK(!route("/outlet/1/on", 2).bad_outlet);
  // Everything else is not ours: the ESPHome web server keeps its own pages.
  const char *others[] = {"/", "/status/", "/statusx", "/outlet", "/outlet/", "/outlet/1", "/outlet/1/", "/outlet/1/onn",
                          "/outlet/1/reboo", "/outlet/12/on", "/outlet/a/on", "/outlet//on", "/Outlet/1/on", "/sensor/x",
                          "/outlet/1/on/", "/outlet/-1/on", "/outlet/1/ON", "/switch/outlet_1/toggle"};
  for (const char *o : others) CHECK(route(o).action == ACT_NONE);
  CHECK(wdog_http::parse_path("/outlet/1/on?x=1", 12, 4).action == ACT_ON);           // the caller passes the path only
  CHECK(wdog_http::parse_path("/outlet/1/onXYZ", 12, 4).action == ACT_ON);            // length-bounded, not NUL-terminated
}

static wdog_http::StatusView sample_view() {
  wdog_http::StatusView v;
  v.device = "unode-wdog-02";
  v.uptime_s = 123456;
  v.link_up = true;
  v.dry_run = false;
  v.stagger_ms = 5000;
  v.n_outlets = 4;
  const char *names[] = {"Router", "NVR", "Inverter \"A\"", "Spare\\x"};
  for (int i = 0; i < 4; i++) {
    v.outlets[i].name = names[i];
    v.outlets[i].enabled = i != 3;
    v.outlets[i].target = "192.168.1.10";
    v.outlets[i].state = "MONITORING";
    v.outlets[i].target_ok = i == 0 ? 1 : (i == 1 ? 0 : -1);
    v.outlets[i].failures = (unsigned) i;
    v.outlets[i].max_failures = 3;
    v.outlets[i].reboots = 4000000000ul;
    v.outlets[i].last_reason = "check_failed";
    v.outlets[i].last_check = i == 2 ? "192.168.1.10 ok\tHTTP 200 ok \"x\"" : "192.168.1.10 no reply";
  }
  return v;
}

static void test_http_json() {
  using namespace wdog_http;
  char buf[2048];
  StatusView v = sample_view();
  size_t n = build_status(buf, sizeof buf, v);
  CHECK(n > 0 && n == strlen(buf));
  CHECK(strstr(buf, "\"device\":\"unode-wdog-02\"") != nullptr);       // fields the phone app reads
  CHECK(strstr(buf, "\"status\":\"online\"") != nullptr);
  CHECK(strstr(buf, "\"uptime\":123456") != nullptr);
  CHECK(strstr(buf, "\"link\":\"up\"") != nullptr);
  CHECK(strstr(buf, "\"target_ok\":true") != nullptr && strstr(buf, "\"target_ok\":false") != nullptr &&
        strstr(buf, "\"target_ok\":null") != nullptr);
  CHECK(strstr(buf, "Inverter \\\"A\\\"") != nullptr);                    // quotes escaped
  CHECK(strstr(buf, "Spare\\\\x") != nullptr);                            // backslash escaped
  CHECK(strstr(buf, "\\u0009") != nullptr);                              // control character escaped
  CHECK(strstr(buf, "\"reboots\":4000000000") != nullptr);
  int depth = 0, max_depth = 0;                                          // braces and brackets balance
  bool in_str = false;
  for (size_t i = 0; i < n; i++) {
    char c = buf[i];
    if (in_str) {
      if (c == '\\') i++;
      else if (c == '"') in_str = false;
      continue;
    }
    if (c == '"') in_str = true;
    else if (c == '{' || c == '[') max_depth = std::max(max_depth, ++depth);
    else if (c == '}' || c == ']') depth--;
    CHECK(depth >= 0);
  }
  CHECK(depth == 0 && !in_str && max_depth == 3);
  CHECK(buf[0] == '{' && buf[n - 1] == '}');
  // Too small a buffer: 0, never a cut-off body.
  char tiny[100];
  CHECK(build_status(tiny, sizeof tiny, v) == 0);
  // The worst case still fits the handler's buffer (4 outlets, long names, long check text).
  StatusView w = sample_view();
  static char longname[64], longtext[160];
  memset(longname, 'n', 31); longname[31] = 0;
  memset(longtext, 't', 79); longtext[79] = 0;
  for (int i = 0; i < 4; i++) { w.outlets[i].name = longname; w.outlets[i].last_check = longtext; w.outlets[i].state = "POWER_CYCLING_OFF"; }
  static char big[2048];
  CHECK(build_status(big, sizeof big, w) > 0);
  char rb[160];
  CHECK(build_reply(rb, sizeof rb, true, 2, ACT_REBOOT, "POWER_CYCLING_OFF") > 0);
  CHECK(strstr(rb, "\"ok\":true") != nullptr && strstr(rb, "\"action\":\"reboot\"") != nullptr && strstr(rb, "\"state\"") != nullptr);
  CHECK(build_reply(rb, sizeof rb, false, 1, ACT_ON, "not held") > 0 && strstr(rb, "\"error\":\"not held\"") != nullptr);
  if (const char *dump = getenv("WDOG_JSON_DUMP")) {                   // run.sh validates this with a real JSON parser
    FILE *f = fopen(dump, "w");
    if (f) { fputs(buf, f); fputc('\n', f); fputs(rb, f); fputc('\n', f); fclose(f); }
  }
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
  test_manual_hold();
  test_manual_hold_cap();
  test_hold_from_cycle();
  test_energize_confirmation();
  test_link_settle();
  test_four_outlets_stagger();
  test_independent_outlets();
  test_stagger_gate_wrap();
  test_http_routes();
  test_http_json();
  printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail == 0 ? 0 : 1;
}

// UNODE generator node, ESP32-C3 bench firmware: wake logic only (docs/poc-generator-c3.md, Part B).
// No Wi-Fi, no radio, no Home Assistant. It prints one REPORT line per wake on the USB serial port.
//
// Logic (design: docs/generator-node.md):
//   - wake on a level change of the 5 V sense pin (GPIO3 = D1) or on the heartbeat timer
//   - read the pin; the level counts as stable after it has not changed for 2 s (debounce)
//   - before sleeping, arm the OPPOSITE level as the wake level, then read the pin again; if it changed
//     meanwhile, do not sleep, restart the debounce (test B2)
//   - flap guard: more than 5 pin wakes in 10 minutes -> pin wake is disabled for 10 minutes, timer wake only (test B5)
// UNVERIFIED until run on the bench. The USB port disappears while the board sleeps and comes back at each wake.
#pragma once
#include "esphome.h"
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <time.h>

namespace genbench {

static const char *const TAG = "genbench";
static const gpio_num_t SENSE_PIN = GPIO_NUM_3;  // D1, 5 V sense through 220k/330k

// Kept in RTC memory across deep sleep (cleared at power-up).
RTC_DATA_ATTR static uint32_t boots = 0;
RTC_DATA_ATTR static uint32_t edge_t[8];
RTC_DATA_ATTR static uint8_t edge_n = 0;
RTC_DATA_ATTR static uint32_t guard_until = 0;

static uint32_t t_boot = 0;
static int last_level = -1;
static uint32_t level_since = 0;
static bool reported = false;
static esp_sleep_wakeup_cause_t cause = ESP_SLEEP_WAKEUP_UNDEFINED;
static bool guard_active = false;
// Latest REPORT, for the Home Assistant variant (unode-gen-c3-bench-ha.yaml) to publish once per wake.
static bool report_new = false;
static int rep_level = 0;
static float rep_starter = NAN;
static const char *rep_cause = "";
static uint32_t rep_boot = 0;
static uint32_t rep_t = 0;

static uint32_t now_s() { return (uint32_t) time(nullptr); }

static const char *cause_name(esp_sleep_wakeup_cause_t c) {
  switch (c) {
    case ESP_SLEEP_WAKEUP_GPIO: return "GPIO";
    case ESP_SLEEP_WAKEUP_TIMER: return "TIMER";
    case ESP_SLEEP_WAKEUP_UNDEFINED: return "POWER-ON/RESET";
    default: return "OTHER";
  }
}

// Call once at boot (on_boot).
inline void begin(int flap_n, int flap_window_s) {
  t_boot = millis();
  boots++;
  cause = esp_sleep_get_wakeup_cause();
  uint32_t now = now_s();
  if (cause == ESP_SLEEP_WAKEUP_GPIO) {
    for (int i = 7; i > 0; i--) edge_t[i] = edge_t[i - 1];
    edge_t[0] = now;
    if (edge_n < 8) edge_n++;
    int recent = 0;
    for (int i = 0; i < edge_n; i++)
      if (now - edge_t[i] <= (uint32_t) flap_window_s) recent++;
    if (recent >= flap_n && now >= guard_until) {
      guard_until = now + flap_window_s;
      ESP_LOGW(TAG, "FLAP GUARD ON: %d pin wakes within %d s, pin wake disabled until t+%d s", recent, flap_window_s,
               flap_window_s);
    }
  } else if (cause == ESP_SLEEP_WAKEUP_UNDEFINED) {
    edge_n = 0;
    guard_until = 0;
  }
  guard_active = now < guard_until;
  if (!guard_active && edge_n > 0 && guard_until != 0 && now >= guard_until) {
    edge_n = 0;
    guard_until = 0;
    ESP_LOGW(TAG, "FLAP GUARD OFF (window over)");
  }
}

// Call every 100 ms with the ADC pin volts (GPIO4) and the divider ratio (pin volts / battery volts).
// hold = true keeps the board awake (the HA variant uses it until the report is published or a time limit passes).
inline void step(float adc_pin_v, float div_ratio, uint32_t awake_ms, uint32_t heartbeat_s, uint32_t debounce_ms,
                 bool hold = false) {
  uint32_t t = millis() - t_boot;
  int level = gpio_get_level(SENSE_PIN);
  if (level != last_level) {
    if (last_level != -1) ESP_LOGI(TAG, "pin changed to %s at t=%u ms", level ? "HIGH" : "LOW", (unsigned) t);
    last_level = level;
    level_since = t;
    reported = false;
  }
  bool stable = (t - level_since) >= debounce_ms;
  if (stable && !reported && t >= 2500) {
    reported = true;
    float starter = div_ratio > 0 ? adc_pin_v / div_ratio : NAN;
    report_new = true;
    rep_level = level;
    rep_starter = starter;
    rep_cause = cause_name(cause);
    rep_boot = boots;
    rep_t = t;
    ESP_LOGI(TAG,
             "REPORT boot=%u cause=%s now=%us pin=%s(%s) adc_pin=%.3fV starter=%.2fV guard=%s edges_in_rtc=%u",
             (unsigned) boots, cause_name(cause), (unsigned) now_s(), level ? "HIGH" : "LOW",
             level ? "running" : "stopped", adc_pin_v, starter, guard_active ? "ON" : "off", (unsigned) edge_n);
  }
  if (!(stable && reported && t >= awake_ms) || hold) return;

  // Time to sleep. Arm the opposite level, then check the pin again.
  uint32_t now = now_s();
  gpio_set_direction(SENSE_PIN, GPIO_MODE_INPUT);
  uint64_t sleep_us = (uint64_t) heartbeat_s * 1000000ULL;
  if (guard_active) {
    uint32_t left = guard_until > now ? guard_until - now : 1;
    sleep_us = (uint64_t) left * 1000000ULL;
    ESP_LOGW(TAG, "SLEEP guard on: timer only, %u s", (unsigned) left);
  } else {
    esp_deep_sleep_enable_gpio_wakeup(1ULL << SENSE_PIN, level ? ESP_GPIO_WAKEUP_GPIO_LOW : ESP_GPIO_WAKEUP_GPIO_HIGH);
    int again = gpio_get_level(SENSE_PIN);
    if (again != level) {
      ESP_LOGW(TAG, "EDGE DURING ARMING: pin went %s, restart debounce, not sleeping", again ? "HIGH" : "LOW");
      last_level = again;
      level_since = t;
      reported = false;
      return;
    }
    ESP_LOGI(TAG, "SLEEP armed: wake on %s, timer %u s", level ? "LOW (stop)" : "HIGH (start)", (unsigned) heartbeat_s);
  }
  esp_sleep_enable_timer_wakeup(sleep_us);
  delay(100);
  esp_deep_sleep_start();
}

}  // namespace genbench

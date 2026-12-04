// UNODE generator node, iteration 2 (ESP32-C3, battery, ESP-NOW). Design: docs/generator-node.md sections 5, 8, 9.
// State lives in RTC memory across deep sleep and in flash (NVS) at every stop edge and heartbeat.
// Status: UNVERIFIED until the bench tests (docs/poc-generator-c3.md) and the receiver exist.
#pragma once
#include "esphome.h"
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <esp_private/esp_clk.h>
#include <string.h>

namespace gen {

static const char *const TAG = "gen";
static const gpio_num_t SENSE = GPIO_NUM_3;       // D1: 5 V sense through 220k/330k, wake pin
static const gpio_num_t EN_STARTER = GPIO_NUM_5;  // D3: starter divider switch (N-FET)
static const gpio_num_t EN_PACK = GPIO_NUM_6;     // D4: pack divider switch (N-FET), proposal
static const uint32_t MAGIC = 0x47454E32;         // "GEN2"
static const int BL_MAX = 8;                      // backlog packets
static const int PKT_LEN = 26;

struct Persist {  // flash copy, survives a battery swap
  uint16_t seq;
  uint8_t ch;
  uint8_t pad;
  uint32_t run_s;
  uint32_t start_epoch;
  uint16_t runs;
  uint16_t pad2;
};

struct Rtc {  // RTC memory copy, survives deep sleep
  uint32_t magic;
  uint16_t seq;
  uint8_t ch;
  uint8_t last_level;  // 5 V level at the last report
  uint8_t running;
  uint8_t time_valid;
  uint16_t runs;
  uint32_t run_s;         // completed runs, seconds
  uint32_t start_mono;    // RTC seconds at the start of the current run
  uint32_t start_epoch;   // UTC epoch of the start of the current or last run (0 = unknown)
  uint32_t offset;        // epoch = mono_s() + offset when time_valid
  uint32_t edge_t[8];
  uint8_t edge_n;
  uint32_t guard_until;   // mono seconds
  uint8_t guard_reported;
  uint8_t bl_n;
  uint8_t bl[BL_MAX][PKT_LEN];
  uint32_t boots;
};
RTC_DATA_ATTR static Rtc R;

static ESPPreferenceObject pref;
static uint32_t t_boot = 0;
static esp_sleep_wakeup_cause_t cause = ESP_SLEEP_WAKEUP_UNDEFINED;
static bool power_on = false;
static bool guard_now = false;   // flap guard active during this wake
static bool glitch = false;      // pin changed back inside the debounce time
static bool edge_now = false;    // a start or stop was seen this wake
static uint8_t node_num = 1;
static int loops = 0;

// Packet and radio state.
static uint8_t pkt[PKT_LEN];
static uint16_t pack_mv = 0;
static uint16_t starter_mv = 0xFFFF;
static bool send_ok = false;
static uint8_t attempt = 0, try_ch = 1;
static bool reply_ok = false;
static uint32_t reply_now = 0, reply_next = 0, reply_ms = 0;
static uint8_t bl_fail = 0;

inline uint32_t mono_s() { return (uint32_t) (esp_clk_rtc_time() / 1000000ULL); }
inline uint32_t epoch_now() { return R.time_valid ? mono_s() + R.offset : 0; }
inline int level() { return gpio_get_level(SENSE); }

inline void save() {
  Persist p;
  memset(&p, 0, sizeof p);
  p.seq = R.seq;
  p.ch = R.ch;
  p.run_s = R.run_s;
  p.start_epoch = R.start_epoch;
  p.runs = R.runs;
  pref.save(&p);
  global_preferences->sync();
}

// Call once at boot. flap_n pin wakes within flap_window_s engage the flap guard.
inline void begin(uint8_t start_ch, uint8_t num, int flap_n, int flap_window_s) {
  gpio_hold_dis(EN_STARTER);
  gpio_hold_dis(EN_PACK);
  gpio_deep_sleep_hold_dis();
  gpio_set_direction(SENSE, GPIO_MODE_INPUT);
  t_boot = millis();
  node_num = num;
  cause = esp_sleep_get_wakeup_cause();
  pref = global_preferences->make_preference<Persist>(0x6E0D6702u);
  if (R.magic != MAGIC) {  // power-on or battery swap
    memset(&R, 0, sizeof R);
    R.magic = MAGIC;
    R.ch = start_ch;
    power_on = true;
    Persist p;
    if (pref.load(&p)) {
      R.seq = p.seq;
      if (p.ch >= 1 && p.ch <= 11) R.ch = p.ch;
      R.run_s = p.run_s;
      R.start_epoch = p.start_epoch;
      R.runs = p.runs;
    }
    R.last_level = (uint8_t) level();
    if (R.last_level) {  // 5 V already present at power-on: treat as a run in progress
      R.running = 1;
      R.start_mono = mono_s();
    }
  }
  R.boots++;
  uint32_t now = mono_s();
  if (cause == ESP_SLEEP_WAKEUP_GPIO) {
    for (int i = 7; i > 0; i--) R.edge_t[i] = R.edge_t[i - 1];
    R.edge_t[0] = now;
    if (R.edge_n < 8) R.edge_n++;
    int recent = 0;
    for (int i = 0; i < R.edge_n; i++)
      if (now - R.edge_t[i] <= (uint32_t) flap_window_s) recent++;
    if (recent >= flap_n && now >= R.guard_until) {
      R.guard_until = now + flap_window_s;
      R.guard_reported = 0;
      ESP_LOGW(TAG, "FLAP GUARD ON: %d pin wakes in %d s, pin wake off for %d s", recent, flap_window_s, flap_window_s);
    }
  }
  guard_now = now < R.guard_until;
  if (!guard_now && R.guard_until != 0) {
    R.guard_until = 0;
    R.edge_n = 0;
    ESP_LOGW(TAG, "FLAP GUARD OFF");
  }
  ESP_LOGI(TAG, "wake: boot=%u cause=%s power_on=%d level=%d channel=%u seq=%u backlog=%u time_valid=%u", (unsigned) R.boots,
           cause == ESP_SLEEP_WAKEUP_GPIO ? "GPIO" : cause == ESP_SLEEP_WAKEUP_TIMER ? "TIMER" : "RESET/POWER-ON",
           power_on, level(), R.ch, R.seq, R.bl_n, R.time_valid);
}

// After the 2 s debounce: compare the pin with the last reported level and update the run counters.
inline void decide() {
  int lv = level();
  glitch = false;
  edge_now = false;
  if ((uint8_t) lv == R.last_level) {
    if (cause == ESP_SLEEP_WAKEUP_GPIO && !power_on) {
      glitch = true;
      ESP_LOGW(TAG, "glitch: the pin changed back within the debounce time, no report");
    }
    return;
  }
  edge_now = true;
  uint32_t m = mono_s();
  if (lv) {
    R.running = 1;
    R.start_mono = m;
    R.start_epoch = epoch_now();
    R.runs++;
    ESP_LOGI(TAG, "START edge");
  } else {
    if (R.running) R.run_s += m - R.start_mono;
    R.running = 0;
    ESP_LOGI(TAG, "STOP edge, run total %u s", (unsigned) R.run_s);
    save();  // stop edge: write to flash
  }
  R.last_level = (uint8_t) lv;
}

inline bool report_needed() {
  if (glitch) return false;
  if (guard_now && R.guard_reported && cause != ESP_SLEEP_WAKEUP_TIMER) return false;
  return true;
}

inline void le32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xFF;
}

// Report type 0x10, 26 bytes (docs/generator-node.md section 9).
inline void build_packet() {
  memset(pkt, 0, sizeof pkt);
  pkt[0] = 0x10;
  pkt[1] = 1;
  pkt[2] = 'G';
  pkt[3] = node_num;
  uint16_t s = ++R.seq;
  pkt[4] = s & 0xFF;
  pkt[5] = s >> 8;
  uint32_t ep = epoch_now();
  le32(pkt + 6, ep);
  uint8_t f = 0;
  if (!R.time_valid) f |= 0x01;
  if (level()) f |= 0x04;
  if (edge_now) f |= 0x08;
  if (cause == ESP_SLEEP_WAKEUP_TIMER) f |= 0x10;
  if (power_on) f |= 0x20;
  if (guard_now) f |= 0x40;
  pkt[10] = f;
  pkt[11] = R.ch;
  pkt[12] = pack_mv & 0xFF;
  pkt[13] = pack_mv >> 8;
  pkt[14] = starter_mv & 0xFF;
  pkt[15] = starter_mv >> 8;
  uint32_t total = R.run_s + (R.running ? mono_s() - R.start_mono : 0);
  le32(pkt + 16, total);
  le32(pkt + 20, R.start_epoch);
  pkt[24] = R.runs & 0xFF;
  pkt[25] = R.runs >> 8;
  if (guard_now) R.guard_reported = 1;
  ESP_LOGI(TAG, "REPORT seq=%u flags=0x%02X 5V=%s pack=%umV starter=%umV run_total=%us runs=%u", (unsigned) s, f,
           level() ? "present" : "absent", (unsigned) pack_mv, (unsigned) starter_mv, (unsigned) total, (unsigned) R.runs);
}

inline void store_backlog() {
  if (R.bl_n >= BL_MAX) {
    memmove(R.bl[0], R.bl[1], (BL_MAX - 1) * PKT_LEN);
    R.bl_n = BL_MAX - 1;
  }
  memcpy(R.bl[R.bl_n], pkt, PKT_LEN);
  R.bl_n++;
  ESP_LOGW(TAG, "no acknowledgement: report stored (%u waiting)", R.bl_n);
}

// Take the newest stored report into pkt for a resend (bit 1 = resent, channel updated).
inline void backlog_to_pkt() {
  memcpy(pkt, R.bl[R.bl_n - 1], PKT_LEN);
  pkt[10] |= 0x02;
  pkt[11] = R.ch;
}

// Receiver reply 0x90, 12 bytes: [0x90, 1, 'G', node, UTC now (4), next heartbeat UTC (4)].
inline void on_reply(const uint8_t *d, size_t n) {
  if (n < 12 || d[0] != 0x90 || d[1] != 1 || d[2] != 'G' || d[3] != node_num) return;
  reply_now = (uint32_t) d[4] | ((uint32_t) d[5] << 8) | ((uint32_t) d[6] << 16) | ((uint32_t) d[7] << 24);
  reply_next = (uint32_t) d[8] | ((uint32_t) d[9] << 8) | ((uint32_t) d[10] << 16) | ((uint32_t) d[11] << 24);
  reply_ms = millis();
  reply_ok = true;
}

inline void apply_reply() {
  if (!reply_ok) return;
  uint32_t ref = reply_now + (millis() - reply_ms) / 1000;
  R.offset = ref - mono_s();
  R.time_valid = 1;
  ESP_LOGI(TAG, "clock set from the receiver: epoch %u", (unsigned) ref);
}

// Arm the opposite level and sleep. Returns false (and does not sleep) if the pin changed while arming,
// unless force is true.
inline bool sleep_now(bool force, uint32_t heartbeat_s, uint32_t run_heartbeat_s, uint32_t no_time_retry_s) {
  uint32_t base = R.running ? run_heartbeat_s : heartbeat_s;
  uint32_t secs = base;
  uint32_t now = epoch_now();
  if (!R.time_valid) {
    secs = base < no_time_retry_s ? base : no_time_retry_s;  // no valid time yet: try again soon (default 1 h)
  } else if (reply_ok && reply_next > now + 60 && reply_next - now < secs) {
    secs = reply_next - now;
  }
  gpio_set_direction(SENSE, GPIO_MODE_INPUT);
  int lv = level();
  if (guard_now) {
    uint32_t m = mono_s();
    uint32_t left = R.guard_until > m ? R.guard_until - m : 1;
    if (left < secs) secs = left;
    ESP_LOGW(TAG, "SLEEP (flap guard): timer only, %u s", (unsigned) secs);
  } else {
    esp_deep_sleep_enable_gpio_wakeup(1ULL << SENSE, lv ? ESP_GPIO_WAKEUP_GPIO_LOW : ESP_GPIO_WAKEUP_GPIO_HIGH);
    if (!force && level() != lv) {
      ESP_LOGW(TAG, "EDGE DURING ARMING: pin went %s, not sleeping", level() ? "HIGH" : "LOW");
      return false;
    }
    ESP_LOGI(TAG, "SLEEP: wake on %s or in %u s (heartbeat %s)", lv ? "LOW (stop)" : "HIGH (start)", (unsigned) secs,
             R.running ? "running" : "idle");
  }
  if (cause == ESP_SLEEP_WAKEUP_TIMER || power_on) save();
  gpio_set_level(EN_STARTER, 0);
  gpio_set_level(EN_PACK, 0);
  gpio_hold_en(EN_STARTER);
  gpio_hold_en(EN_PACK);
  gpio_deep_sleep_hold_en();
  esp_sleep_enable_timer_wakeup((uint64_t) secs * 1000000ULL);
  delay(100);
  esp_deep_sleep_start();
  return true;
}

}  // namespace gen

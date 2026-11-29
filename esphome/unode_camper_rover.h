// Renogy Rover over the BT-1 module: request builder, frame reassembly and CRC check.
// Protocol source (cited, community project): https://github.com/mavenius/renogy-bt-esphome
// Modbus RTU, device 255, function 3, read 34 words from register 0x0100 -> 73-byte answer.
// A BLE notification can be shorter than the answer (default 20-byte chunks), so chunks are joined here.
#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>

namespace camper {

static const size_t FRAME_LEN = 73;   // 3 header + 68 data + 2 CRC

static std::vector<uint8_t> rx;       // answer being collected
static std::vector<uint8_t> frame;    // last complete answer with a good CRC
static uint32_t rx_first_ms = 0;
static uint32_t bad_frames = 0;

inline uint16_t crc16(const uint8_t *d, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= d[i];
    for (int b = 0; b < 8; b++) c = (c & 1) ? (c >> 1) ^ 0xA001 : c >> 1;
  }
  return c;
}

inline std::vector<uint8_t> request() {
  std::vector<uint8_t> r = {0xFF, 0x03, 0x01, 0x00, 0x00, 0x22};
  uint16_t c = crc16(r.data(), r.size());
  r.push_back(c & 0xFF);          // CRC low byte first
  r.push_back(c >> 8);
  return r;
}

// Call once per request, before sending it.
inline void start_request(uint32_t now_ms) {
  rx.clear();
  rx_first_ms = now_ms;
}

// Feed one notification. Returns 1 when a complete answer with a good CRC is now in `frame`,
// -1 when a complete answer had a bad CRC (dropped), 0 when more data is needed.
inline int feed(const std::vector<uint8_t> &chunk) {
  rx.insert(rx.end(), chunk.begin(), chunk.end());
  if (rx.size() < FRAME_LEN) return 0;
  if (rx.size() > FRAME_LEN) rx.resize(FRAME_LEN);
  uint16_t want = rx[FRAME_LEN - 2] | (rx[FRAME_LEN - 1] << 8);
  bool ok = rx[0] == 0xFF && rx[1] == 0x03 && crc16(rx.data(), FRAME_LEN - 2) == want;
  if (ok) frame = rx; else bad_frames++;
  rx.clear();
  return ok ? 1 : -1;
}

// TEST ONLY (switch "Camper test data" in the YAML): builds a 73-byte answer with a good CRC and slowly changing
// values (a 10-minute "sun" cycle), so the whole chain can be tested without a Rover. It is fed through feed()
// in two pieces, like real notifications.
inline std::vector<uint8_t> test_answer(uint32_t t_s) {
  std::vector<uint8_t> f(FRAME_LEN, 0);
  f[0] = 0xFF; f[1] = 0x03; f[2] = 68;
  auto put = [&](size_t off, uint16_t v) { f[off] = v >> 8; f[off + 1] = v & 0xFF; };
  float ph = (t_s % 600) / 600.0f;
  float sun = ph < 0.5f ? ph * 2 : (1 - ph) * 2;            // 0..1..0
  put(3, 60 + (uint16_t) (35 * sun));                        // state of charge %
  put(5, 124 + (uint16_t) (20 * sun));                       // battery 12.4..14.4 V
  put(7, (uint16_t) (1500 * sun));                           // charge current up to 15 A
  f[9] = 31; f[10] = 22;                                     // controller / battery temperature C
  put(11, 124); put(13, 120); put(15, 15);                   // load 12.4 V 1.2 A 15 W
  put(17, 180 + (uint16_t) (30 * sun));                      // PV 18..21 V
  put(19, (uint16_t) (1100 * sun));                          // PV up to 11 A
  put(21, (uint16_t) (200 * sun));                           // PV up to 200 W
  put(37, 25); put(41, 310); put(43, 150);                   // Ah in, Wh generated, Wh consumed today
  put(59, 0); put(61, 1234);                                 // 1.234 kWh total
  f[67] = 0x80;                                              // load on
  f[68] = sun > 0.7f ? 2 : (sun > 0.1f ? 4 : 0);             // MPPT, boost, off
  uint16_t c = crc16(f.data(), FRAME_LEN - 2);
  f[FRAME_LEN - 2] = c & 0xFF; f[FRAME_LEN - 1] = c >> 8;
  return f;
}

inline uint16_t u16(size_t off) { return ((uint16_t) frame[off] << 8) | frame[off + 1]; }
inline uint32_t u32(size_t off) { return ((uint32_t) u16(off) << 16) | u16(off + 2); }

// Temperature byte: bit 7 = sign, low 7 bits = degrees C.
inline float temp_c(uint8_t raw) { return (raw & 0x80) ? -(float) (raw & 0x7F) : (float) raw; }

inline const char *charge_state(uint8_t s) {
  switch (s) {
    case 0: return "off";
    case 1: return "activated";
    case 2: return "MPPT";
    case 3: return "equalizing";
    case 4: return "boost";
    case 5: return "float";
    case 6: return "current limit";
    default: return "unknown";
  }
}

}  // namespace camper

// ---------------------------------------------------------------------------------------------------------
// Phone-hotspot test (design: docs/camper-solar.md). With the node's Wi-Fi list replaced by the phone's hotspot,
// this collects what the Wi-Fi driver reports about it:
// association (channel, security, BSSID) and each disconnect (reason, signal). Nothing is stored in the repo.
#if defined(USE_ESP32)
#include "esp_event.h"
#include "esp_wifi.h"

namespace camper {
namespace phone {

static volatile uint8_t assoc = 0;        // 1 once the hotspot accepted the association
static volatile uint8_t channel = 0;
static volatile uint8_t authmode = 0;     // wifi_auth_mode_t
static volatile uint8_t bssid[6] = {0, 0, 0, 0, 0, 0};
static volatile int rssi = 0;             // last signal seen in a disconnect event
static volatile uint8_t attempts = 0;     // disconnect events
static volatile uint8_t hs_fail = 0;      // handshake / auth failures (what a wrong password looks like)
static volatile uint8_t noap = 0;         // "AP not found"
static volatile uint8_t other = 0;
static volatile uint8_t last_reason = 0;
static bool registered = false;
static char target[33] = {0};         // hotspot name to describe

static void handler(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base != WIFI_EVENT) return;
  if (id == WIFI_EVENT_STA_CONNECTED) {
    wifi_event_sta_connected_t *e = (wifi_event_sta_connected_t *) data;
    if (e->ssid_len == strlen(target) && memcmp(e->ssid, target, e->ssid_len) == 0) {
      assoc = 1; channel = e->channel; authmode = e->authmode;
      for (int i = 0; i < 6; i++) bssid[i] = e->bssid[i];
    }
  } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t *e = (wifi_event_sta_disconnected_t *) data;
    attempts = attempts < 250 ? attempts + 1 : attempts;
    last_reason = e->reason;
    if (e->rssi != 0) rssi = e->rssi;
    if (e->reason == WIFI_REASON_NO_AP_FOUND) noap++;
    else if (e->reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || e->reason == WIFI_REASON_HANDSHAKE_TIMEOUT ||
             e->reason == WIFI_REASON_AUTH_FAIL || e->reason == WIFI_REASON_AUTH_EXPIRE ||
             e->reason == WIFI_REASON_CONNECTION_FAIL)
      hs_fail++;
    else other++;
  }
}

// Own Wi-Fi scan (so a hotspot that is visible but never connects can still be described). Result: scan_err (0 = ok),
// scan_total networks heard, and whether `ssid` was among them with its signal, channel and security.
static volatile int scan_err = -1;        // -1 = not tried
static volatile uint8_t scan_total = 0;
static volatile uint8_t scan_found = 0;
static volatile int scan_rssi = 0;
static volatile uint8_t scan_ch = 0;
static volatile uint8_t scan_auth = 0;

inline void scan_once(const char *ssid) {
  wifi_scan_config_t cfg = {};
  cfg.show_hidden = true;
  cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  esp_err_t e = esp_wifi_scan_start(&cfg, true);   // blocks about 2 s
  scan_err = (int) e;
  if (e != ESP_OK) return;
  uint16_t n = 0;
  esp_wifi_scan_get_ap_num(&n);
  wifi_ap_record_t rec[20];
  uint16_t m = n > 20 ? 20 : n;
  esp_wifi_scan_get_ap_records(&m, rec);
  scan_total = n > 250 ? 250 : n;
  for (int i = 0; i < m; i++) {
    if (strcmp((const char *) rec[i].ssid, ssid) == 0) {
      scan_found = 1; scan_rssi = rec[i].rssi; scan_ch = rec[i].primary; scan_auth = rec[i].authmode;
    }
  }
}

inline void begin(const char *ssid) {
  strncpy(target, ssid, sizeof(target) - 1);
  if (registered) return;
  registered = true;
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &handler, nullptr);
}

inline const char *auth_name(uint8_t a) {
  switch (a) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    default: return "other";
  }
}

}  // namespace phone
}  // namespace camper
#endif
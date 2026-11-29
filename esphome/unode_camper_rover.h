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
// Wi-Fi boot sequence report (design: docs/camper-solar.md, "Wi-Fi boot sequence"). On every boot the node spends a
// fixed time on the phone hotspot only, then on Starlink only, then goes to the normal list. This collects, per phase,
// what the Wi-Fi driver reported, so HA can show what was found.
#if defined(USE_ESP32)
#include <cstdio>
#include <cstring>
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"

namespace camper {
namespace wseq {

struct PhaseRes {            // plain data: kept in flash across the reboots between phases
  uint8_t valid, conn, ch, auth, att, hs, noap, other, reason, sc_found, sc_total, sc_ch, sc_auth, pad;
  int16_t rssi, sc_rssi, sc_err;
  uint16_t conn_at;
  uint32_t ip;
};

static_assert(sizeof(PhaseRes) <= 48, "PhaseRes must fit the 48-byte flash slot");
inline void store(uint8_t *dst, const PhaseRes &r) { memcpy(dst, &r, sizeof r); }
inline PhaseRes load(const uint8_t *src) { PhaseRes r; memcpy(&r, src, sizeof r); return r; }

static volatile uint8_t assoc = 0, channel = 0, authmode = 0;
static volatile int rssi = 0;
static volatile uint8_t attempts = 0, hs_fail = 0, noap = 0, other = 0, last_reason = 0;
static volatile int scan_err = -1;
static volatile uint8_t scan_total = 0, scan_found = 0, scan_ch = 0, scan_auth = 0;
static volatile int scan_rssi = 0;
static char target[33] = {0};
static bool registered = false;
static uint8_t conn_ch = 0, conn_auth = 0;
static int conn_rssi = 0;
static uint32_t conn_ip = 0;

static void handler(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base != WIFI_EVENT) return;
  if (id == WIFI_EVENT_STA_CONNECTED) {
    wifi_event_sta_connected_t *e = (wifi_event_sta_connected_t *) data;
    if (e->ssid_len == strlen(target) && memcmp(e->ssid, target, e->ssid_len) == 0) {
      assoc = 1; channel = e->channel; authmode = e->authmode;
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

inline void begin(const char *ssid) {
  strncpy(target, ssid, sizeof(target) - 1);
  if (registered) return;
  registered = true;
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &handler, nullptr);
}

inline void scan_once() {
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
    if (strcmp((const char *) rec[i].ssid, target) == 0) {
      scan_found = 1; scan_rssi = rec[i].rssi; scan_ch = rec[i].primary; scan_auth = rec[i].authmode;
    }
  }
}

// Call once, when the node has just connected: remember channel, security, signal and address.
inline void capture() {
  wifi_ap_record_t rec;
  if (esp_wifi_sta_get_ap_info(&rec) == ESP_OK) { conn_ch = rec.primary; conn_auth = rec.authmode; conn_rssi = rec.rssi; }
  esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t ip;
  if (n && esp_netif_get_ip_info(n, &ip) == ESP_OK) conn_ip = ntohl(ip.ip.addr);
}

inline const char *auth_name(uint8_t a) {
  switch (a) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    default: return "other-sec";
  }
}

inline PhaseRes make_result(uint16_t conn_at) {
  PhaseRes r = {};
  r.valid = 1; r.conn = conn_at > 0; r.conn_at = conn_at;
  r.ch = r.conn ? conn_ch : channel; r.auth = r.conn ? conn_auth : authmode;
  r.rssi = r.conn ? conn_rssi : rssi; r.ip = r.conn ? conn_ip : 0;
  r.att = attempts; r.hs = hs_fail; r.noap = noap; r.other = other; r.reason = last_reason;
  r.sc_found = scan_found; r.sc_total = scan_total; r.sc_ch = scan_ch; r.sc_auth = scan_auth;
  r.sc_rssi = scan_rssi; r.sc_err = scan_err;
  if (!r.conn && assoc) { r.ch = channel; r.auth = authmode; }
  return r;
}

// One short line (HA states are limited to 255 characters).
inline void describe(const PhaseRes &r, const char *label, char *o, size_t n) {
  if (!r.valid) { snprintf(o, n, "%s: not run", label); return; }
  if (r.conn) {
    snprintf(o, n, "%s: connected in %us, ch%u %s %ddBm ip %u.%u.%u.%u", label, (unsigned) r.conn_at, (unsigned) r.ch,
             auth_name(r.auth), (int) r.rssi, (unsigned) (r.ip >> 24), (unsigned) ((r.ip >> 16) & 255),
             (unsigned) ((r.ip >> 8) & 255), (unsigned) (r.ip & 255));
  } else if (r.att > 0) {
    snprintf(o, n, "%s: failed, %u tries, %u not found, %u rejected, last reason %u%s", label, (unsigned) r.att,
             (unsigned) r.noap, (unsigned) r.hs, (unsigned) r.reason, r.sc_found ? ", seen by scan" : "");
  } else if (r.sc_err != 0) {
    snprintf(o, n, "%s: no attempt, own scan error %d", label, (int) r.sc_err);
  } else if (r.sc_found) {
    snprintf(o, n, "%s: seen by scan (ch%u %s %ddBm) but no attempt", label, (unsigned) r.sc_ch,
             auth_name(r.sc_auth), (int) r.sc_rssi);
  } else {
    snprintf(o, n, "%s: not seen (scan heard %u networks)", label, (unsigned) r.sc_total);
  }
}

inline void reset_phase() {
  assoc = 0; channel = 0; authmode = 0; rssi = 0; attempts = 0; hs_fail = 0; noap = 0; other = 0; last_reason = 0;
  scan_err = -1; scan_total = 0; scan_found = 0; scan_ch = 0; scan_auth = 0; scan_rssi = 0;
}

}  // namespace wseq
}  // namespace camper
#endif

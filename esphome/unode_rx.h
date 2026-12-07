// UNODE receiver (ESP32-C3): helpers for the ESP-NOW report 0x10 -> MQTT/Home Assistant path.
// Packet and reply layouts: docs/generator-node.md section 9 and docs/snode-compat.md. Status: UNVERIFIED until bench-tested.
#pragma once
#include "esphome.h"
#include <string.h>

namespace rx {

static const char *const TAG = "rx";

struct Rep {
  uint8_t node = 0;
  uint16_t seq = 0;
  uint32_t epoch = 0;
  uint8_t flags = 0;
  uint8_t ch = 0;
  uint16_t pack_mv = 0;
  uint16_t starter_mv = 0xFFFF;
  uint32_t run_s = 0;
  uint32_t start_epoch = 0;
  uint16_t runs = 0;
  int rssi = 0;
  bool resent = false;
};

static Rep r;
static bool have = false;       // a new valid report is waiting to be published
static bool duplicate = false;  // same seq as the last one (a lost acknowledgement made the node resend)
static uint32_t total = 0, rejected = 0;
static uint8_t allowed_mac[6] = {0, 0, 0, 0, 0, 0};
static uint8_t allowed_node = 1;
static int last_seq = -1;
static std::vector<uint8_t> reply;
static bool have_reply = false;

inline void set_allowed(const char *mac, uint8_t node) {
  unsigned b[6] = {0};
  sscanf(mac, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]);
  for (int i = 0; i < 6; i++) allowed_mac[i] = (uint8_t) b[i];
  allowed_node = node;
}

inline uint32_t u32(const uint8_t *p) {
  return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

// ---- SNODE (soil node) reports 0x01 and install lists 0x02, reply 0x81: docs/08-node-design.md in the SNODE repo ----
struct Sn {
  uint16_t seq = 0;
  uint32_t epoch = 0;     // node RTC UTC, 0 = invalid
  uint8_t flags = 0;      // b0 time invalid, b1 backlog (resent), b2 install mode (button wake)
  uint8_t ch = 0;
  uint16_t mv = 0;        // 0 = not read
  int16_t soil = 0x7FFF;  // soil temperature x100, 0x7FFF = missing
  uint8_t n = 0;          // probe slots in the packet
  int16_t raw[20];        // 0x7FFF = missing
  int rssi = 0;
  bool resent = false;
};
static Sn s;
static uint8_t snode_mac[6] = {0, 0, 0, 0, 0, 0};
static char snode_grove = 'F';
static uint8_t snode_node = 1;
static int s_last_seq = -1;
static bool s_dup = false;
static uint32_t s_total = 0;
static char inst_bus = 'A';
static std::string inst_serials;

inline void set_allowed_snode(const char *mac, char grove, uint8_t node) {
  unsigned b[6] = {0};
  sscanf(mac, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]);
  for (int i = 0; i < 6; i++) snode_mac[i] = (uint8_t) b[i];
  snode_grove = grove;
  snode_node = node;
}

// "snode_f_01" (the SNODE node id, docs/CLAUDE.md in the SNODE repo)
inline std::string snode_id() {
  char b[24];
  snprintf(b, sizeof b, "snode_%c_%02u", (char) tolower(snode_grove), (unsigned) snode_node);
  return b;
}

inline void reject(const uint8_t *src, const uint8_t *d, size_t n) {
  rejected++;
  ESP_LOGW(TAG, "rejected packet type 0x%02X len %u from %02X:%02X:%02X:%02X:%02X:%02X", d[0], (unsigned) n, src[0], src[1], src[2],
           src[3], src[4], src[5]);
}

// Returns 2 for a valid SNODE report, 3 for a valid install list, 0 otherwise (rejected ones are counted).
inline int handle_snode(const uint8_t *src, const uint8_t *d, size_t n, int rssi) {
  bool ok = d[1] == 1 && memcmp(src, snode_mac, 6) == 0 && n >= 6 && d[2] == (uint8_t) snode_grove && d[3] == snode_node;
  if (ok && d[0] == 0x01) ok = n >= 17 && d[16] <= 20 && n == (size_t) (17 + 2 * d[16]);
  if (ok && d[0] == 0x02) ok = (d[5] & 0x7F) <= 10 && n == (size_t) (6 + 4 * (d[5] & 0x7F));
  if (!ok) {
    reject(src, d, n);
    return 0;
  }
  if (d[0] == 0x02) {
    uint8_t k = d[5] & 0x7F;
    inst_bus = (char) d[4];
    inst_serials.clear();
    char b[16];
    for (int i = 0; i < k; i++) {
      snprintf(b, sizeof b, "%s0x%08X", i ? "," : "", (unsigned) u32(d + 6 + 4 * i));
      inst_serials += b;
    }
    if (d[5] & 0x80) inst_serials += ",more";
    return 3;
  }
  s.seq = d[4] | (d[5] << 8);
  s.epoch = u32(d + 6);
  s.flags = d[10];
  s.ch = d[11];
  s.mv = d[12] | (d[13] << 8);
  s.soil = (int16_t) (d[14] | (d[15] << 8));
  s.n = d[16];
  for (int i = 0; i < s.n; i++) s.raw[i] = (int16_t) (d[17 + 2 * i] | (d[18 + 2 * i] << 8));
  s.rssi = rssi;
  s.resent = (s.flags & 0x02) != 0;
  s_dup = (s_last_seq == (int) s.seq) && !s.resent;
  if (!s.resent) s_last_seq = s.seq;
  s_total++;
  total++;
  return 2;
}

// Reply 0x81, 11 bytes: [0x81, grove, node, UTC now (4), next wake UTC (4)]
inline void make_snode_reply(uint32_t now, uint32_t next) {
  reply = {0x81, (uint8_t) snode_grove, snode_node,
           (uint8_t) (now & 0xFF), (uint8_t) ((now >> 8) & 0xFF), (uint8_t) ((now >> 16) & 0xFF), (uint8_t) (now >> 24),
           (uint8_t) (next & 0xFF), (uint8_t) ((next >> 8) & 0xFF), (uint8_t) ((next >> 16) & 0xFF), (uint8_t) (next >> 24)};
  have_reply = true;
}

// Next report time: the next of two local times a day (owner: 05:00 and 17:00), at least 120 s ahead.
// local_since_midnight_s = seconds since local midnight now; ts = UTC epoch now.
inline uint32_t snode_next_wake(uint32_t ts, uint32_t local_since_midnight_s, uint32_t h1, uint32_t h2) {
  uint32_t midnight = ts - local_since_midnight_s;
  uint32_t c[3] = {midnight + h1 * 3600u, midnight + h2 * 3600u, midnight + 86400u + h1 * 3600u};
  for (int i = 0; i < 3; i++)
    if (c[i] > ts + 120) return c[i];
  return c[2];  // a DST change in the next 24 h can shift one wake by 1 h; the next reply corrects it
}

inline std::string snode_topic() { return "unode/" + snode_id(); }

inline void publish_snode_install(mqtt::MQTTClientComponent *c) {
  c->publish(snode_topic() + "/install", "{\"bus\":\"" + std::string(1, inst_bus) + "\",\"serials\":\"" + inst_serials + "\"}", 0, false);
}

inline void publish_snode_states(mqtt::MQTTClientComponent *c) {
  std::string t = snode_topic();
  std::string raw;
  char b[48];
  for (int i = 0; i < s.n; i++) {
    snprintf(b, sizeof b, "%s%d", i ? "," : "", s.raw[i] == 0x7FFF ? -1 : (int) s.raw[i]);  // -1 = missing
    raw += b;
  }
  char st[16];
  if (s.soil == 0x7FFF) snprintf(st, sizeof st, "null");
  else snprintf(st, sizeof st, "%.2f", s.soil / 100.0f);
  char h[320];
  snprintf(h, sizeof h,
           "{\"seq\":%u,\"flags\":%u,\"time_invalid\":%s,\"resent\":%s,\"install_mode\":%s,\"node_epoch\":%u,\"channel\":%u,"
           "\"battery_mv\":%d,\"soil_temp_c\":%s,\"rssi\":%d,\"duplicate\":%s,\"raw\":[",
           (unsigned) s.seq, (unsigned) s.flags, (s.flags & 1) ? "true" : "false", s.resent ? "true" : "false",
           (s.flags & 4) ? "true" : "false", (unsigned) s.epoch, (unsigned) s.ch, s.mv ? (int) s.mv : -1,
           st, s.rssi, s_dup ? "true" : "false");
  c->publish(t + "/report", std::string(h) + raw + "]}", 0, false);
  if (s.resent) return;  // an old state must not overwrite the current one
  if (s.mv) {
    snprintf(b, sizeof b, "%.2f", s.mv / 1000.0f);
    c->publish(t + "/battery_v", b, 0, false);
  }
  if (s.soil != 0x7FFF) {
    snprintf(b, sizeof b, "%.2f", s.soil / 100.0f);
    c->publish(t + "/soil_t", b, 0, false);
  }
  c->publish(t + "/online", "ON", 0, false);
  c->publish(t + "/wake", (s.flags & 4) ? "install mode (button)" : "scheduled", 0, false);
  c->publish(t + "/clock", (s.flags & 1) ? "not set" : "set", 0, false);
  int valid = 0;
  for (int i = 0; i < s.n; i++) if (s.raw[i] != 0x7FFF) valid++;
  snprintf(b, sizeof b, "%d", valid);
  c->publish(t + "/probes", b, 0, false);
  snprintf(b, sizeof b, "%u", (unsigned) s.n);
  c->publish(t + "/slots", b, 0, false);
  snprintf(b, sizeof b, "%d", s.rssi);
  c->publish(t + "/rssi", b, 0, false);
  snprintf(b, sizeof b, "%u", (unsigned) s.ch);
  c->publish(t + "/channel", b, 0, false);
  snprintf(b, sizeof b, "%u", (unsigned) s.seq);
  c->publish(t + "/seq", b, 0, false);
}

// Accept only the exact length of a known version from a source MAC on the node list (a filter, not authentication).
// Returns 1 for a generator report, 2 for an SNODE report, 3 for an SNODE install list, 0 for anything else.
inline int handle(const uint8_t *src, const uint8_t *d, size_t n, int rssi) {
  have = false;
  have_reply = false;
  if (n < 2) return 0;
  if (d[0] == 0x01 || d[0] == 0x02) return handle_snode(src, d, n, rssi);
  if (d[0] != 0x10) return 0;  // not a type of ours, no count
  if (d[1] != 1 || n != 26 || memcmp(src, allowed_mac, 6) != 0 || d[2] != 'G' || d[3] != allowed_node) {
    reject(src, d, n);
    return 0;
  }
  r.node = d[3];
  r.seq = d[4] | (d[5] << 8);
  r.epoch = u32(d + 6);
  r.flags = d[10];
  r.ch = d[11];
  r.pack_mv = d[12] | (d[13] << 8);
  r.starter_mv = d[14] | (d[15] << 8);
  r.run_s = u32(d + 16);
  r.start_epoch = u32(d + 20);
  r.runs = d[24] | (d[25] << 8);
  r.rssi = rssi;
  r.resent = (r.flags & 0x02) != 0;
  duplicate = (last_seq == (int) r.seq) && !r.resent;
  if (!r.resent) last_seq = r.seq;
  total++;
  have = true;
  return 1;
}

// Reply 0x90, 12 bytes: [0x90, 1, 'G', node, UTC now (4), next heartbeat UTC (4)].
inline void make_reply(uint32_t now, uint32_t heartbeat_s) {
  uint32_t next = now + heartbeat_s;
  reply = {0x90, 1, 'G', r.node,
           (uint8_t) (now & 0xFF), (uint8_t) ((now >> 8) & 0xFF), (uint8_t) ((now >> 16) & 0xFF), (uint8_t) (now >> 24),
           (uint8_t) (next & 0xFF), (uint8_t) ((next >> 8) & 0xFF), (uint8_t) ((next >> 16) & 0xFF), (uint8_t) (next >> 24)};
  have_reply = true;
}

inline std::string base_topic() {
  char b[24];
  snprintf(b, sizeof b, "unode/gen_%02u", (unsigned) allowed_node);
  return b;
}

inline const char *wake_text() {
  if (r.flags & 0x40) return "flap guard";
  if (r.flags & 0x20) return "power-on";
  if (r.flags & 0x08) return (r.flags & 0x04) ? "start" : "stop";
  if (r.flags & 0x10) return "timer";
  return "other";
}

// States go out without the retain flag: after an HA restart an entity stays unknown until the next report
// instead of showing an old value as if it were fresh.
inline void publish_states(mqtt::MQTTClientComponent *c) {
  std::string t = base_topic();
  char b[320];
  // Full report as JSON for HA automations (run hours from the event stamps, resent flag included).
  snprintf(b, sizeof b,
           "{\"seq\":%u,\"flags\":%u,\"running\":%s,\"resent\":%s,\"node_epoch\":%u,\"start_epoch\":%u,\"run_s\":%u,\"runs\":%u,"
           "\"pack_mv\":%d,\"starter_mv\":%d,\"channel\":%u,\"rssi\":%d,\"duplicate\":%s}",
           (unsigned) r.seq, (unsigned) r.flags, (r.flags & 0x04) ? "true" : "false", r.resent ? "true" : "false",
           (unsigned) r.epoch, (unsigned) r.start_epoch, (unsigned) r.run_s, (unsigned) r.runs,
           r.pack_mv ? (int) r.pack_mv : -1, r.starter_mv == 0xFFFF ? -1 : (int) r.starter_mv, (unsigned) r.ch, r.rssi,
           duplicate ? "true" : "false");
  c->publish(t + "/report", b, 0, false);
  if (r.resent) return;  // an old state must not overwrite the current one
  c->publish(t + "/running", (r.flags & 0x04) ? "ON" : "OFF", 0, false);
  c->publish(t + "/online", "ON", 0, false);
  if (r.starter_mv != 0xFFFF) {
    snprintf(b, sizeof b, "%.2f", r.starter_mv / 1000.0f);
    c->publish(t + "/starter_v", b, 0, false);
  }
  if (r.pack_mv) {
    snprintf(b, sizeof b, "%.2f", r.pack_mv / 1000.0f);
    c->publish(t + "/pack_v", b, 0, false);
  }
  snprintf(b, sizeof b, "%u", (unsigned) r.run_s);
  c->publish(t + "/run_s", b, 0, false);
  snprintf(b, sizeof b, "%u", (unsigned) r.runs);
  c->publish(t + "/runs", b, 0, false);
  snprintf(b, sizeof b, "%d", r.rssi);
  c->publish(t + "/rssi", b, 0, false);
  snprintf(b, sizeof b, "%u", (unsigned) r.ch);
  c->publish(t + "/channel", b, 0, false);
  snprintf(b, sizeof b, "%u", (unsigned) r.seq);
  c->publish(t + "/seq", b, 0, false);
  c->publish(t + "/wake", wake_text(), 0, false);
  c->publish(t + "/clock", (r.flags & 1) ? "not set" : "set", 0, false);
}

// One discovery message: the generator is its own HA device ("UNODE Generator 01"), not part of the receiver's device.
inline void disc(mqtt::MQTTClientComponent *c, const char *comp, const char *obj, const char *name, const char *eid,
                 const char *state, const char *extra, int expire_s, const char *avail) {
  char nn[8];
  snprintf(nn, sizeof nn, "%02u", (unsigned) allowed_node);
  std::string t = base_topic();
  std::string p = "{\"name\":\"" + std::string(name) + "\",\"unique_id\":\"unode_gen_" + nn + "_" + obj +
                  "\",\"default_entity_id\":\"" + std::string(comp) + "." + eid + "\",\"state_topic\":\"" + t + "/" + state +
                  "\",\"availability_topic\":\"" + avail + "\",\"expire_after\":" + std::to_string(expire_s) + extra +
                  ",\"device\":{\"identifiers\":[\"unode_gen_" + nn +
                  "\"],\"name\":\"UNODE Generator " + nn + "\",\"manufacturer\":\"UNODE\",\"model\":\"ESP32-C3 generator node\"}}";
  c->publish("homeassistant/" + std::string(comp) + "/unode_gen_" + nn + "/" + obj + "/config", p, 0, true);
}

// Discovery is sent one message per call (a timer calls this every 300 ms after each MQTT connect) so a burst does not
// overflow the MQTT client's queue. disc_idx = 0 restarts the sequence.
static int disc_idx = 99;
inline void disc_restart() { disc_idx = 0; }
// One discovery message for the SNODE device ("SNODE F 01"): entity ids follow the SNODE naming (CLAUDE.md of the SNODE repo).
inline void sdisc(mqtt::MQTTClientComponent *c, const char *comp, const char *obj, const char *name, const std::string &eid,
                  const char *state, const char *extra, int expire_s, const char *avail) {
  std::string id = snode_id();
  char g[4];
  snprintf(g, sizeof g, "%c", (char) toupper(snode_grove));
  char nn[8];
  snprintf(nn, sizeof nn, "%02u", (unsigned) snode_node);
  std::string t = snode_topic();
  std::string p = "{\"name\":\"" + std::string(name) + "\",\"unique_id\":\"" + id + "_" + obj + "\",\"default_entity_id\":\"" +
                  std::string(comp) + "." + eid + "\",\"state_topic\":\"" + t + "/" + state + "\",\"availability_topic\":\"" +
                  avail + "\",\"expire_after\":" + std::to_string(expire_s) + extra + ",\"device\":{\"identifiers\":[\"" + id +
                  "\"],\"name\":\"SNODE " + g + " " + nn + "\",\"manufacturer\":\"SNODE\",\"model\":\"soil node\"}}";
  c->publish("homeassistant/" + std::string(comp) + "/" + id + "/" + obj + "/config", p, 0, true);
}

inline void disc_snode_step(mqtt::MQTTClientComponent *c, int i, int expire_s, const char *avail) {
  std::string id = snode_id();
  switch (i) {
    case 0:
      sdisc(c, "sensor", "battery", "Battery", "battery_" + id, "battery_v",
            ",\"device_class\":\"voltage\",\"unit_of_measurement\":\"V\",\"suggested_display_precision\":2", expire_s, avail);
      break;
    case 1:
      sdisc(c, "sensor", "soil_temp", "Soil temperature", "soil_temp_" + id, "soil_t",
            ",\"device_class\":\"temperature\",\"unit_of_measurement\":\"\\u00b0C\",\"suggested_display_precision\":1", expire_s, avail);
      break;
    case 2:  // "Soil frozen" was removed from the screen (owner, 2026-12-04): an empty retained config removes the entity
      c->publish("homeassistant/binary_sensor/" + id + "/frozen/config", "", 0, true);
      break;
    case 3:
      sdisc(c, "binary_sensor", "online", "Online", "online_" + id, "online",
            ",\"device_class\":\"connectivity\",\"payload_on\":\"ON\",\"payload_off\":\"OFF\"", expire_s, avail);
      break;
    case 4:
      sdisc(c, "sensor", "rssi", "Link signal", id + "_rssi", "rssi",
            ",\"device_class\":\"signal_strength\",\"unit_of_measurement\":\"dBm\",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
    case 5:
      sdisc(c, "sensor", "channel", "Radio channel", id + "_channel", "channel", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
    case 6:
      sdisc(c, "sensor", "seq", "Report number", id + "_seq", "seq", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
    case 7:
      sdisc(c, "sensor", "wake", "Last wake", id + "_wake", "wake", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
    case 8:
      sdisc(c, "sensor", "clock", "Node clock", id + "_clock", "clock", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
    case 9:
      sdisc(c, "sensor", "probes", "Probes reporting", id + "_probes", "probes", "", expire_s, avail);
      break;
    case 10:
      sdisc(c, "sensor", "slots", "Probe slots", id + "_slots", "slots", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
  }
}

inline void disc_step(mqtt::MQTTClientComponent *c, int expire_s, const char *avail, int snode_expire_s) {
  if (disc_idx >= 22) return;
  if (disc_idx == 21) {
    char oid[40];
    snprintf(oid, sizeof oid, "online_unode_gen_%02u", (unsigned) allowed_node);
    disc(c, "binary_sensor", "online", "Online", oid, "online", ",\"device_class\":\"connectivity\",\"payload_on\":\"ON\",\"payload_off\":\"OFF\"", expire_s, avail);
    disc_idx++;
    return;
  }
  if (disc_idx == 20) {
    char gid[40];
    snprintf(gid, sizeof gid, "unode_gen_%02u_clock", (unsigned) allowed_node);
    disc(c, "sensor", "clock", "Generator node clock", gid, "clock", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
    disc_idx++;
    return;
  }
  if (disc_idx >= 9) {
    disc_snode_step(c, disc_idx - 9, snode_expire_s, avail);
    disc_idx++;
    return;
  }
  char id[40];
  char nn[8];
  snprintf(nn, sizeof nn, "%02u", (unsigned) allowed_node);
  switch (disc_idx) {
    case 0:
      snprintf(id, sizeof id, "unode_gen_%s_running", nn);
      disc(c, "binary_sensor", "running", "Generator running", id, "running",
           ",\"device_class\":\"running\",\"payload_on\":\"ON\",\"payload_off\":\"OFF\"", expire_s, avail);
      break;
    case 1:
      snprintf(id, sizeof id, "unode_gen_%s_starter_battery", nn);
      disc(c, "sensor", "starter_battery", "Generator starter battery", id, "starter_v",
           ",\"device_class\":\"voltage\",\"unit_of_measurement\":\"V\",\"suggested_display_precision\":2", expire_s, avail);
      break;
    case 2:
      snprintf(id, sizeof id, "battery_unode_gen_%s", nn);
      disc(c, "sensor", "pack", "Generator node battery", id, "pack_v",
           ",\"device_class\":\"voltage\",\"unit_of_measurement\":\"V\",\"suggested_display_precision\":2", expire_s, avail);
      break;
    case 3:
      snprintf(id, sizeof id, "unode_gen_%s_run_total", nn);
      disc(c, "sensor", "run_total", "Generator run time (node total)", id, "run_s",
           ",\"device_class\":\"duration\",\"unit_of_measurement\":\"s\",\"state_class\":\"total_increasing\"", expire_s, avail);
      break;
    case 4:
      snprintf(id, sizeof id, "unode_gen_%s_runs", nn);
      disc(c, "sensor", "runs", "Generator runs counted", id, "runs", ",\"state_class\":\"total_increasing\"", expire_s, avail);
      break;
    case 5:
      snprintf(id, sizeof id, "unode_gen_%s_wake", nn);
      disc(c, "sensor", "wake", "Generator last wake", id, "wake", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
    case 6:
      snprintf(id, sizeof id, "unode_gen_%s_rssi", nn);
      disc(c, "sensor", "rssi", "Generator link signal", id, "rssi",
           ",\"device_class\":\"signal_strength\",\"unit_of_measurement\":\"dBm\",\"entity_category\":\"diagnostic\"", expire_s,
           avail);
      break;
    case 7:
      snprintf(id, sizeof id, "unode_gen_%s_channel", nn);
      disc(c, "sensor", "channel", "Generator radio channel", id, "channel", ",\"entity_category\":\"diagnostic\"", expire_s,
           avail);
      break;
    case 8:
      snprintf(id, sizeof id, "unode_gen_%s_seq", nn);
      disc(c, "sensor", "seq", "Generator report number", id, "seq", ",\"entity_category\":\"diagnostic\"", expire_s, avail);
      break;
  }
  disc_idx++;
}
}  // namespace rx

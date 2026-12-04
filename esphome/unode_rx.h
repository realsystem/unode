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

// Accept only the exact length of a known version from a source MAC on the node list (a filter, not authentication).
inline bool handle(const uint8_t *src, const uint8_t *d, size_t n, int rssi) {
  have = false;
  have_reply = false;
  if (n < 2) return false;
  if (d[0] != 0x10) return false;  // not a generator report: not ours, no count
  if (d[1] != 1 || n != 26 || memcmp(src, allowed_mac, 6) != 0 || d[2] != 'G' || d[3] != allowed_node) {
    rejected++;
    ESP_LOGW(TAG, "rejected packet type 0x%02X len %u from %02X:%02X:%02X:%02X:%02X:%02X", d[0], (unsigned) n, src[0], src[1],
             src[2], src[3], src[4], src[5]);
    return false;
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
  return true;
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
  char b[160];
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
inline void disc_step(mqtt::MQTTClientComponent *c, int expire_s, const char *avail) {
  if (disc_idx >= 9) return;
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

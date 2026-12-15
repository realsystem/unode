// UNODE network watchdog: the local HTTP API as pure functions (route parsing and JSON), so it is host-tested.
// The ESPHome handler (unode_wdog_http.cpp) only connects these to the web server.
//
//   GET  /status                       -> JSON, no password (the UNODE Monitor phone app sends none; same as unode_status)
//   GET|POST /outlet/{0..3}/on         -> release the hold / relay released (load powered)       [web_server password]
//   GET|POST /outlet/{0..3}/off        -> hold the relay energized (load unpowered) until "on"  [web_server password]
//   GET|POST /outlet/{0..3}/reboot     -> power-cycle now (off_duration_ms, then grace)         [web_server password]
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace wdog_http {

static const int MAX_OUTLETS = 4;

enum Action : uint8_t { ACT_NONE, ACT_STATUS, ACT_ON, ACT_OFF, ACT_REBOOT };

struct Route {
  Action action = ACT_NONE;  // ACT_NONE: not ours, let the other handlers look at it
  int outlet = -1;
  bool bad_outlet = false;   // "/outlet/7/on": ours, but there is no such outlet (answer 404)
};

inline const char *action_name(Action a) {
  switch (a) {
    case ACT_ON: return "on";
    case ACT_OFF: return "off";
    case ACT_REBOOT: return "reboot";
    case ACT_STATUS: return "status";
    default: return "none";
  }
}

// path without query string, e.g. "/outlet/2/reboot"
inline Route parse_path(const char *p, size_t n, int n_outlets) {
  Route r;
  if (n == 7 && memcmp(p, "/status", 7) == 0) {
    r.action = ACT_STATUS;
    return r;
  }
  static const char prefix[] = "/outlet/";
  const size_t plen = sizeof(prefix) - 1;
  if (n < plen + 3 || memcmp(p, prefix, plen) != 0) return r;
  // exactly one digit, a slash, then the verb
  const char d = p[plen];
  if (d < '0' || d > '9' || p[plen + 1] != '/') return r;
  const char *verb = p + plen + 2;
  const size_t vlen = n - plen - 2;
  Action a = ACT_NONE;
  if (vlen == 2 && memcmp(verb, "on", 2) == 0) a = ACT_ON;
  else if (vlen == 3 && memcmp(verb, "off", 3) == 0) a = ACT_OFF;
  else if (vlen == 6 && memcmp(verb, "reboot", 6) == 0) a = ACT_REBOOT;
  if (a == ACT_NONE) return r;
  r.action = a;
  r.outlet = d - '0';
  if (r.outlet >= n_outlets || r.outlet >= MAX_OUTLETS) r.bad_outlet = true;
  return r;
}

// A bounded JSON writer: never writes past the buffer, remembers an overflow.
class Json {
 public:
  Json(char *buf, size_t cap) : b_(buf), cap_(cap) {
    if (cap_) b_[0] = 0;
  }
  bool ok() const { return !over_ && cap_ != 0; }
  size_t size() const { return n_; }
  void raw(const char *s) {
    for (; *s; s++) put_(*s);
  }
  void str(const char *s) {  // quoted and escaped
    put_('"');
    for (; s && *s; s++) {
      const unsigned char c = (unsigned char) *s;
      if (c == '"' || c == '\\') {
        put_('\\');
        put_((char) c);
      } else if (c < 0x20) {
        char e[8];
        snprintf(e, sizeof e, "\\u%04x", c);
        raw(e);
      } else {
        put_((char) c);
      }
    }
    put_('"');
  }
  void key(const char *k) {
    sep_();
    str(k);
    put_(':');
    first_ = true;
    after_key_ = true;
  }
  void val_str(const char *k, const char *v) {
    key(k);
    str(v);
    after_val_();
  }
  void val_uint(const char *k, unsigned long v) {
    key(k);
    char t[24];
    snprintf(t, sizeof t, "%lu", v);
    raw(t);
    after_val_();
  }
  void val_bool(const char *k, bool v) {
    key(k);
    raw(v ? "true" : "false");
    after_val_();
  }
  void val_null(const char *k) {
    key(k);
    raw("null");
    after_val_();
  }
  void begin_obj() {
    if (!after_key_) sep_();
    put_('{');
    first_ = true;
    after_key_ = false;
  }
  void end_obj() {
    put_('}');
    first_ = false;
  }
  void key_arr(const char *k) {
    key(k);
    put_('[');
    first_ = true;
    after_key_ = false;
  }
  void end_arr() {
    put_(']');
    first_ = false;
  }

 private:
  void sep_() {
    if (!first_) put_(',');
    first_ = false;
  }
  void after_val_() {
    first_ = false;
    after_key_ = false;
  }
  void put_(char c) {
    if (n_ + 1 < cap_) {
      b_[n_++] = c;
      b_[n_] = 0;
    } else {
      over_ = true;
    }
  }
  char *b_;
  size_t cap_;
  size_t n_ = 0;
  bool over_ = false;
  bool first_ = true;
  bool after_key_ = false;
};

struct OutletView {
  const char *name = "";
  bool enabled = false;
  const char *target = "";
  const char *state = "";
  bool relay_energized = false;
  bool energize_pending = false;
  int target_ok = -1;  // -1 unknown (no check yet), 0 no, 1 yes
  unsigned failures = 0, max_failures = 0, cycles_without_recovery = 0;
  unsigned long reboots = 0;
  const char *last_reason = "";
  unsigned long next_event_s = 0;
  const char *last_check = "";
};

struct StatusView {
  const char *device = "";
  unsigned long uptime_s = 0;
  bool link_up = false;
  bool dry_run = false;
  unsigned long stagger_ms = 0;
  int n_outlets = 0;
  OutletView outlets[MAX_OUTLETS];
};

// Returns the length, or 0 if it did not fit (the caller answers 500, never a cut-off body).
inline size_t build_status(char *buf, size_t cap, const StatusView &v) {
  Json j(buf, cap);
  j.begin_obj();
  j.val_str("device", v.device);
  j.val_str("status", "online");  // the UNODE Monitor app reads device, status and uptime
  j.val_uint("uptime", v.uptime_s);
  j.val_str("link", v.link_up ? "up" : "down");
  j.val_bool("dry_run", v.dry_run);
  j.val_uint("stagger_delay_ms", v.stagger_ms);
  j.key_arr("outlets");
  for (int i = 0; i < v.n_outlets && i < MAX_OUTLETS; i++) {
    const OutletView &o = v.outlets[i];
    j.begin_obj();
    j.val_uint("id", (unsigned long) i);
    j.val_str("name", o.name);
    j.val_bool("enabled", o.enabled);
    j.val_str("target_ip", o.target);
    j.val_str("state", o.state);
    j.val_bool("relay_energized", o.relay_energized);
    j.val_bool("energize_pending", o.energize_pending);
    if (o.target_ok < 0) j.val_null("target_ok");
    else j.val_bool("target_ok", o.target_ok != 0);
    j.val_uint("failures", o.failures);
    j.val_uint("max_failures", o.max_failures);
    j.val_uint("cycles_without_recovery", o.cycles_without_recovery);
    j.val_uint("reboots", o.reboots);
    j.val_str("last_reason", o.last_reason);
    j.val_uint("next_event_s", o.next_event_s);
    j.val_str("last_check", o.last_check);
    j.end_obj();
  }
  j.end_arr();
  j.end_obj();
  return j.ok() ? j.size() : 0;
}

inline size_t build_reply(char *buf, size_t cap, bool ok, int outlet, Action a, const char *state_or_error) {
  Json j(buf, cap);
  j.begin_obj();
  j.val_bool("ok", ok);
  j.val_uint("outlet", (unsigned long) (outlet < 0 ? 0 : outlet));
  j.val_str("action", action_name(a));
  j.val_str(ok ? "state" : "error", state_or_error);
  j.end_obj();
  return j.ok() ? j.size() : 0;
}

}  // namespace wdog_http

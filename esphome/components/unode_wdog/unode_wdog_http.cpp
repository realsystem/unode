#include "unode_wdog_http.h"

#if defined(USE_ESP32) && defined(USE_UNODE_WDOG_HTTP)
#include <cstdio>
#include <cstring>
#include "esp_timer.h"
#include "esphome/core/log.h"

#include "http_api.h"

namespace esphome {
namespace unode_wdog {

static const char *const TAG = "unode_wdog_http";

void UnodeWdogHttp::setup() {
  // /status without the web_server credentials (the phone app sends none); it is read-only.
  web_server_base::global_web_server_base->add_handler_without_auth(&this->status_);
  // The commands go through add_handler(): same-origin check and the web_server password (config validation makes sure
  // that one is set).
  if (this->control_on_)
    web_server_base::global_web_server_base->add_handler(&this->control_);
}

void UnodeWdogHttp::dump_config() {
  ESP_LOGCONFIG(TAG, "UNODE watchdog HTTP: GET /status (no password)%s",
                this->control_on_ ? ", GET|POST /outlet/{0..3}/on|off|reboot (web_server password)" : ", control endpoints OFF");
}

static wdog_http::Route route_of(AsyncWebServerRequest *request, int n_outlets) {
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  return wdog_http::parse_path(url.c_str(), url.size(), n_outlets);
}

bool UnodeWdogHttp::StatusHandler::canHandle(AsyncWebServerRequest *request) const {
  if (request->method() != HTTP_GET)
    return false;
  return route_of(request, this->parent->outlet_count()).action == wdog_http::ACT_STATUS;
}

void UnodeWdogHttp::StatusHandler::handleRequest(AsyncWebServerRequest *request) {
  const UnodeWdog *w = this->parent;
  wdog_http::StatusView v;
  v.device = w->device();
  v.uptime_s = (unsigned long) (esp_timer_get_time() / 1000000LL);  // 64-bit microsecond timer: no 49-day rollover
  v.link_up = w->link_up();
  v.dry_run = w->dry_run();
  v.stagger_ms = w->stagger_delay_ms();
  v.n_outlets = (int) w->outlet_count() < wdog_http::MAX_OUTLETS ? (int) w->outlet_count() : wdog_http::MAX_OUTLETS;
  // Text is copied with a size limit: the JSON buffer is sized for the worst case below.
  static char last_check[wdog_http::MAX_OUTLETS][80];
  for (int i = 0; i < v.n_outlets; i++) {
    wdog_http::OutletView &o = v.outlets[i];
    o.name = w->outlet_name(i);
    o.enabled = w->outlet_enabled(i);
    o.target = w->outlet_target(i);
    o.state = w->outlet_state_name(i);
    o.relay_energized = w->outlet_relay_energized(i);
    o.energize_pending = w->outlet_energize_pending(i);
    o.target_ok = w->outlet_have_check(i) ? (w->outlet_last_check_ok(i) ? 1 : 0) : -1;
    o.failures = w->outlet_failures(i);
    o.max_failures = w->outlet_max_failures(i);
    o.cycles_without_recovery = w->outlet_cycles_since_ok(i);
    o.reboots = w->outlet_total_reboots(i);
    o.last_reason = w->outlet_last_reason_name(i);
    o.next_event_s = w->outlet_seconds_to_next_event(i);
    snprintf(last_check[i], sizeof last_check[i], "%s", w->outlet_last_check_text(i).c_str());
    o.last_check = last_check[i];
  }
  char body[2048];
  const size_t n = wdog_http::build_status(body, sizeof body, v);
  if (n == 0) {
    request->send(500, "application/json", "{\"status\":\"error\"}");
    return;
  }
  request->send(200, "application/json", body);
}

bool UnodeWdogHttp::ControlHandler::canHandle(AsyncWebServerRequest *request) const {
  const auto m = request->method();
  if (m != HTTP_GET && m != HTTP_POST)
    return false;
  const wdog_http::Route r = route_of(request, this->parent->outlet_count());
  return r.action == wdog_http::ACT_ON || r.action == wdog_http::ACT_OFF || r.action == wdog_http::ACT_REBOOT;
}

void UnodeWdogHttp::ControlHandler::handleRequest(AsyncWebServerRequest *request) {
  UnodeWdog *w = this->parent;
  const wdog_http::Route r = route_of(request, w->outlet_count());
  char body[160];
  if (r.bad_outlet) {
    wdog_http::build_reply(body, sizeof body, false, r.outlet, r.action, "no such outlet");
    request->send(404, "application/json", body);
    return;
  }
  const size_t i = (size_t) r.outlet;
  const char *err = nullptr;
  switch (r.action) {
    case wdog_http::ACT_ON: err = w->command_on(i); break;
    case wdog_http::ACT_OFF: err = w->command_off(i); break;
    default: err = w->command_reboot(i); break;
  }
  if (err != nullptr) {
    wdog_http::build_reply(body, sizeof body, false, r.outlet, r.action, err);
    request->send(409, "application/json", body);  // refused: wrong state, not a malformed request
    return;
  }
  wdog_http::build_reply(body, sizeof body, true, r.outlet, r.action, w->outlet_state_name(i));
  request->send(200, "application/json", body);
}

}  // namespace unode_wdog
}  // namespace esphome
#endif

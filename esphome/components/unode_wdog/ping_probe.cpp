#include "ping_probe.h"

#include <string.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP8266
#include <lwip/def.h>
#include <lwip/icmp.h>
#include <lwip/inet_chksum.h>
#include <lwip/ip.h>
#include <lwip/ip_addr.h>
#include <lwip/pbuf.h>
#include <lwip/raw.h>
#endif
#ifdef USE_ESP32
#include <esp_err.h>
#include <lwip/ip_addr.h>
#include <ping/ping_sock.h>
#endif

namespace esphome {
namespace unode_wdog {

static const char *const TAG = "unode_wdog.ping";
static const uint16_t PING_DATA_BYTES = 32;

#ifdef USE_ESP8266
// ---------------------------------------------------------------------------------------------------------------------
// ESP8266: lwIP raw ICMP socket. Pattern after the AsyncPing library; runs in the main loop, nothing blocks.

static u8_t ping_recv_cb(void *arg, struct raw_pcb *pcb, struct pbuf *p, const ip_addr_t *addr) {
  (void) pcb;
  auto *self = static_cast<PingProbe *>(arg);
  if (self == nullptr || p == nullptr || addr == nullptr)
    return 0;
  if (p->len < sizeof(struct ip_hdr))
    return 0;
  const struct ip_hdr *iph = static_cast<const struct ip_hdr *>(p->payload);
  const uint16_t hlen = IPH_HL_BYTES(iph);
  if (p->len < hlen + sizeof(struct icmp_echo_hdr))
    return 0;
  const struct icmp_echo_hdr *ie =
      reinterpret_cast<const struct icmp_echo_hdr *>(static_cast<const uint8_t *>(p->payload) + hlen);
  if (ICMPH_TYPE(ie) != ICMP_ER)
    return 0;
  if (!self->on_echo_reply(ie->id, ip4_addr_get_u32(ip_2_ip4(addr))))
    return 0;  // not ours: leave it to lwIP
  pbuf_free(p);  // eaten: the callback must free it
  return 1;
}

bool PingProbe::on_echo_reply(uint16_t id, uint32_t src_ip4) {
  if (this->status_ != RUNNING || id != this->id_ || src_ip4 != this->ip4_)
    return false;
  this->replied_ = true;
  return true;
}

bool PingProbe::send_echo_() {
  if (this->pcb_ == nullptr)
    return false;
  const uint16_t len = sizeof(struct icmp_echo_hdr) + PING_DATA_BYTES;
  struct pbuf *p = pbuf_alloc(PBUF_IP, len, PBUF_RAM);
  if (p == nullptr)
    return false;
  bool ok = false;
  if (p->len == p->tot_len && p->next == nullptr) {
    auto *ie = reinterpret_cast<struct icmp_echo_hdr *>(p->payload);
    ICMPH_TYPE_SET(ie, ICMP_ECHO);
    ICMPH_CODE_SET(ie, 0);
    ie->chksum = 0;
    ie->id = this->id_;
    this->seq_++;
    ie->seqno = PP_HTONS(this->seq_);
    uint8_t *data = reinterpret_cast<uint8_t *>(ie) + sizeof(struct icmp_echo_hdr);
    for (uint16_t i = 0; i < PING_DATA_BYTES; i++)
      data[i] = (uint8_t) i;
    ie->chksum = inet_chksum(ie, len);
    ip_addr_t dst;
    ip_addr_set_ip4_u32(&dst, this->ip4_);
    ok = raw_sendto(this->pcb_, p, &dst) == ERR_OK;
  }
  pbuf_free(p);
  return ok;
}

void PingProbe::release_() {
  if (this->pcb_ != nullptr) {
    raw_remove(this->pcb_);
    this->pcb_ = nullptr;
  }
}

bool PingProbe::busy() const { return false; }  // a probe is synchronous with the main loop: nothing lingers

bool PingProbe::start(uint32_t ip4, uint8_t count, uint32_t timeout_ms, uint32_t interval_ms, uint32_t now) {
  if (count == 0)
    return false;
  this->release_();
  this->ip4_ = ip4;
  this->count_ = count;
  this->timeout_ms_ = timeout_ms;
  this->interval_ms_ = interval_ms;
  this->sent_ = 0;
  this->seq_ = 0;
  this->replied_ = false;
  this->started_ = now;
  this->id_ = (uint16_t) (random_uint32() & 0xFFFF);
  this->pcb_ = raw_new(IP_PROTO_ICMP);
  if (this->pcb_ == nullptr) {
    ESP_LOGW(TAG, "no raw pcb (out of memory)");
    this->status_ = ERROR;
    return false;
  }
  this->status_ = RUNNING;  // before the first send: the receive callback checks it
  raw_recv(this->pcb_, ping_recv_cb, this);
  raw_bind(this->pcb_, IP_ADDR_ANY);
  if (!this->send_echo_()) {
    ESP_LOGW(TAG, "could not send the echo request");
    this->release_();
    this->status_ = ERROR;
    return false;
  }
  this->sent_ = 1;
  this->last_sent_ = now;
  return true;
}

PingProbe::Status PingProbe::poll(uint32_t now) {
  if (this->status_ != RUNNING)
    return this->status_;
  if (this->replied_) {
    this->release_();
    this->status_ = REPLIED;
    return this->status_;
  }
  if (this->sent_ < this->count_ && (uint32_t) (now - this->last_sent_) >= this->interval_ms_) {
    this->send_echo_();  // a failed send is a lost packet, the next one may work
    this->sent_++;
    this->last_sent_ = now;
  }
  if (this->sent_ >= this->count_ && (uint32_t) (now - this->last_sent_) >= this->timeout_ms_) {
    this->release_();
    this->status_ = TIMED_OUT;
  }
  return this->status_;
}

void PingProbe::cancel() {
  this->release_();
  this->status_ = IDLE;
}
#endif  // USE_ESP8266

#ifdef USE_ESP32
// ---------------------------------------------------------------------------------------------------------------------
// ESP32 family: ESP-IDF ping session (own task). Its callbacks run in that task and only set flags; everything else
// happens in the main loop. A session is deleted only after on_ping_end fired (the task then frees it).

void PingProbe::on_success_(void *hdl, void *args) {
  (void) hdl;
  static_cast<PingProbe *>(args)->replied_ = true;
}

void PingProbe::on_end_(void *hdl, void *args) {
  (void) hdl;
  static_cast<PingProbe *>(args)->ended_ = true;
}

bool PingProbe::busy() const { return this->handle_ != nullptr; }

bool PingProbe::start(uint32_t ip4, uint8_t count, uint32_t timeout_ms, uint32_t interval_ms, uint32_t now) {
  if (count == 0 || this->busy())
    return false;
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  cfg.count = count;
  cfg.interval_ms = interval_ms;
  cfg.timeout_ms = timeout_ms;
  cfg.data_size = PING_DATA_BYTES;
  ip_addr_set_ip4_u32(&cfg.target_addr, ip4);
  esp_ping_callbacks_t cbs;
  memset(&cbs, 0, sizeof(cbs));
  cbs.cb_args = this;
  cbs.on_ping_success = &PingProbe::on_success_;
  cbs.on_ping_end = &PingProbe::on_end_;

  this->ip4_ = ip4;
  this->count_ = count;
  this->timeout_ms_ = timeout_ms;
  this->interval_ms_ = interval_ms;
  this->replied_ = false;
  this->ended_ = false;
  this->abandoned_ = false;
  this->started_ = now;
  esp_ping_handle_t h = nullptr;
  if (esp_ping_new_session(&cfg, &cbs, &h) != ESP_OK || h == nullptr) {
    ESP_LOGW(TAG, "esp_ping_new_session failed");
    this->status_ = ERROR;
    return false;
  }
  this->handle_ = h;
  this->status_ = RUNNING;
  if (esp_ping_start(h) != ESP_OK) {
    ESP_LOGW(TAG, "esp_ping_start failed");
    esp_ping_delete_session(h);  // never started: no end callback will come
    this->handle_ = nullptr;
    this->status_ = ERROR;
    return false;
  }
  return true;
}

PingProbe::Status PingProbe::poll(uint32_t now) {
  if (this->handle_ != nullptr) {
    const uint32_t guard = (uint32_t) this->count_ * this->interval_ms_ + this->timeout_ms_ + 3000;
    const uint32_t age = now - this->started_;
    if (this->ended_) {
      esp_ping_delete_session(this->handle_);  // the ping task frees the session
      this->handle_ = nullptr;
      if (this->status_ == RUNNING)
        this->status_ = this->replied_ ? REPLIED : TIMED_OUT;
    } else if (this->status_ == RUNNING && this->replied_) {
      esp_ping_stop(this->handle_);  // enough: the session ends after the request in flight
      this->status_ = REPLIED;
    } else if (this->status_ == RUNNING && age > guard) {
      ESP_LOGW(TAG, "ping session overran its time budget, stopping it");
      esp_ping_stop(this->handle_);
      this->status_ = TIMED_OUT;
    } else if (age > guard + 10000) {
      ESP_LOGE(TAG, "ping session never ended, dropping it");
      esp_ping_delete_session(this->handle_);
      this->handle_ = nullptr;
    }
  }
  if (this->handle_ == nullptr)
    this->abandoned_ = false;
  return this->status_;
}

void PingProbe::cancel() {
  if (this->handle_ != nullptr) {
    esp_ping_stop(this->handle_);
    this->abandoned_ = true;  // reaped by poll() when the session has ended
  }
  this->status_ = IDLE;
}
#endif  // USE_ESP32

}  // namespace unode_wdog
}  // namespace esphome

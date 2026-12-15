#include "http_probe.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome {
namespace unode_wdog {

static const char *const TAG = "unode_wdog.http";

void HttpProbe::finish_(Status s, const char *why) {
  this->status_ = s;
  this->reason_ = why;
  this->sock_.reset();  // closes the socket
}

void HttpProbe::cancel() {
  this->sock_.reset();
  this->status_ = IDLE;
}

bool HttpProbe::start(const char *host_ip, uint16_t port, const char *path, uint32_t timeout_ms, uint16_t fail_from,
                      uint32_t now) {
  this->cancel();
  this->http_status_ = 0;
  this->reason_ = "";
  this->got_ = 0;
  this->sent_ = 0;
  this->stage_ = CONNECT;
  this->fail_from_ = fail_from;
  this->timeout_ms_ = timeout_ms;
  this->started_ = now;

  int n = snprintf(this->req_, sizeof(this->req_),
                   "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: unode-wdog\r\nConnection: close\r\n\r\n", path, host_ip);
  if (n <= 0 || n >= (int) sizeof(this->req_)) {
    ESP_LOGW(TAG, "request too long (shorten http_check_path)");
    return false;
  }
  this->req_len_ = (uint16_t) n;

  this->sock_ = socket::socket_ip(SOCK_STREAM, IPPROTO_IP);
  if (!this->sock_) {
    ESP_LOGW(TAG, "no socket available");
    return false;
  }
  this->sock_->setblocking(false);
  struct sockaddr_storage ss;
  socklen_t len = socket::set_sockaddr(reinterpret_cast<struct sockaddr *>(&ss), sizeof(ss), host_ip, port);
  if (len == 0) {
    ESP_LOGW(TAG, "bad address %s", host_ip);
    this->sock_.reset();
    return false;
  }
  this->status_ = RUNNING;
  int r = this->sock_->connect(reinterpret_cast<struct sockaddr *>(&ss), len);
  if (r != 0 && errno != EINPROGRESS)
    this->finish_(FAILED, "connect refused");
  return true;
}

void HttpProbe::parse_status_line_() {
  // "HTTP/1.x NNN ..." needs 12 bytes
  if (this->got_ < 12)
    return;
  this->buf_[this->got_] = '\0';
  if (strncmp(this->buf_, "HTTP/1.", 7) != 0 || this->buf_[8] != ' ') {
    this->finish_(FAILED, "not an HTTP answer");
    return;
  }
  int code = (this->buf_[9] - '0') * 100 + (this->buf_[10] - '0') * 10 + (this->buf_[11] - '0');
  this->http_status_ = code;
  if (code >= 100 && code < (int) this->fail_from_)
    this->finish_(OK, "");
  else
    this->finish_(FAILED, "bad status");
}

HttpProbe::Status HttpProbe::poll(uint32_t now) {
  if (this->status_ != RUNNING)
    return this->status_;
  if ((uint32_t) (now - this->started_) >= this->timeout_ms_) {
    this->finish_(FAILED, "timeout");
    return this->status_;
  }
  if (this->stage_ == CONNECT) {
    int err = 0;
    socket::ConnectPollResult pr = socket::poll_connect(*this->sock_, err);
    if (pr == socket::ConnectPollResult::CONNECT_POLL_RESULT_PENDING)
      return this->status_;
    if (pr == socket::ConnectPollResult::CONNECT_POLL_RESULT_ERROR) {
      this->finish_(FAILED, "connect failed");
      return this->status_;
    }
    this->stage_ = SEND;
  }
  if (this->stage_ == SEND) {
    ssize_t w = this->sock_->write(this->req_ + this->sent_, this->req_len_ - this->sent_);
    if (w > 0) {
      this->sent_ += (uint16_t) w;
    } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
      this->finish_(FAILED, "send failed");
      return this->status_;
    }
    if (this->sent_ >= this->req_len_)
      this->stage_ = RECV;
    return this->status_;
  }
  // RECV
  ssize_t r = this->sock_->read(this->buf_ + this->got_, sizeof(this->buf_) - 1 - this->got_);
  if (r > 0) {
    this->got_ += (uint16_t) r;
    this->parse_status_line_();
  } else if (r == 0) {
    this->parse_status_line_();  // closed by the peer
    if (this->status_ == RUNNING)
      this->finish_(FAILED, "closed without status");
  } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
    this->finish_(FAILED, "read failed");
  }
  return this->status_;
}

}  // namespace unode_wdog
}  // namespace esphome

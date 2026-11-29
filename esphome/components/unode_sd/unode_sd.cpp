#include "unode_sd.h"

#ifdef USE_ESP32
#include <cerrno>
#include <cstring>
#include <ctime>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include "driver/sdmmc_host.h"
#include "esp_http_server.h"
#include "esp_vfs_fat.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace unode_sd {

static const char *const TAG = "unode_sd";
static const char *const MOUNT = "/sdcard";
static const char *const PHOTO_DIR = "/sdcard";  // sub-folders could not be created on the test card
static const char *const STATS_FILE = "/sdcard/stats.csv";
static const uint32_t PHOTO_TIMEOUT_MS = 20000;
static const uint8_t SKIP_FRAMES = 3;  // auto exposure / white balance need a few frames after the camera idles

void UnodeSd::setup() {
  // Slot 1, 1-bit: CLK GPIO14, CMD GPIO15, D0 GPIO2 (fixed pins on the ESP32). GPIO4/12/13 stay untouched.
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.flags = SDMMC_HOST_FLAG_1BIT;
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 1;
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
  esp_vfs_fat_sdmmc_mount_config_t mc{};
  mc.format_if_mount_failed = false;  // never format a card on our own
  mc.max_files = 4;
  mc.allocation_unit_size = 16 * 1024;
  esp_err_t err = esp_vfs_fat_sdmmc_mount(MOUNT, &host, &slot, &mc, &this->card_);
  if (err != ESP_OK) {
    this->last_error_ = err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND ? "no card" : esp_err_to_name(err);
    ESP_LOGE(TAG, "SD mount failed: %s", esp_err_to_name(err));
    return;
  }
  this->mounted_ = true;
  if (this->camera_ != nullptr)
    this->camera_->add_listener(this);
  web_server_base::global_web_server_base->add_handler(this);  // with the web_server password
}

void UnodeSd::dump_config() {
  ESP_LOGCONFIG(TAG, "UNODE SD card: %s", this->mounted_ ? "mounted" : this->last_error_.c_str());
  if (this->mounted_ && this->card_ != nullptr)
    ESP_LOGCONFIG(TAG, "  Card: %s, %.1f GB", this->card_->cid.name,
                  (double) this->card_->csd.capacity * this->card_->csd.sector_size / 1e9);
}

std::string UnodeSd::status() {
  if (!this->mounted_)
    return this->last_error_.empty() ? "not mounted" : this->last_error_;
  if (this->pending_)
    return "taking photo";
  uint64_t total = 0, free_b = 0;
  char b[96];
  if (esp_vfs_fat_info(MOUNT, &total, &free_b) == ESP_OK)
    snprintf(b, sizeof b, "ok, %.2f GB free", (double) free_b / 1e9);
  else
    snprintf(b, sizeof b, "ok");
  std::string s = b;
  if (!this->last_error_.empty())
    s += ", last error: " + this->last_error_;
  if (!this->last_photo_.empty())
    s += ", last photo " + this->last_photo_.substr(this->last_photo_.rfind('/') + 1);
  return s;
}

bool UnodeSd::append_line(const char *file, const char *line, const char *header) {
  if (!this->mounted_)
    return false;
  std::string path = std::string(MOUNT) + "/" + file;
  struct stat st;
  const bool is_new = stat(path.c_str(), &st) != 0;
  FILE *f = fopen(path.c_str(), "a");
  if (f == nullptr) {
    this->last_error_ = "cannot open " + std::string(file);
    ESP_LOGE(TAG, "cannot open %s", path.c_str());
    return false;
  }
  if (is_new && header != nullptr)
    fprintf(f, "%s\n", header);
  fprintf(f, "%s\n", line);
  fclose(f);
  return true;
}

bool UnodeSd::take_photo(const std::string &name) {
  if (!this->mounted_ || this->camera_ == nullptr || this->pending_)
    return false;
  this->pending_ = true;
  this->flash_light_(true);  // bright LED on while the exposure settles and the picture is taken
  if (name.empty()) {
    char n[24];
    const time_t now = time(nullptr);
    if (now > 1700000000) {  // clock set by SNTP
      struct tm tm_local;
      localtime_r(&now, &tm_local);
      strftime(n, sizeof n, "%Y%m%d_%H%M%S", &tm_local);
    } else {
      snprintf(n, sizeof n, "up%lu", (unsigned long) (millis() / 1000));
    }
    this->pending_name_ = n;
  } else {
    this->pending_name_ = name;
  }
  this->pending_since_ = millis();
  this->skip_ = SKIP_FRAMES;
  this->camera_->request_image(camera::API_REQUESTER);
  ESP_LOGI(TAG, "photo requested: %s", this->pending_name_.c_str());
  return true;
}

void UnodeSd::on_camera_image(const std::shared_ptr<camera::CameraImage> &image) {
  if (!this->pending_ || !image->was_requested_by(camera::API_REQUESTER))
    return;
  if (millis() - this->pending_since_ > PHOTO_TIMEOUT_MS) {
    this->pending_ = false;
    this->flash_light_(false);
    this->last_error_ = "photo timeout";
    return;
  }
  if (this->skip_ > 0) {
    this->skip_--;
    this->camera_->request_image(camera::API_REQUESTER);
    return;
  }
  const std::string path = std::string(PHOTO_DIR) + "/photo_" + this->pending_name_ + ".jpg";
  this->pending_ = false;
  this->flash_light_(false);
  FILE *f = fopen(path.c_str(), "wb");
  if (f == nullptr) {
    this->last_error_ = "cannot write photo";
    ESP_LOGE(TAG, "cannot open %s: %s", path.c_str(), strerror(errno));
    return;
  }
  const size_t len = image->get_data_length();
  const size_t written = fwrite(image->get_data_buffer(), 1, len, f);
  fclose(f);
  if (written != len) {
    this->last_error_ = "photo write incomplete";
    ESP_LOGE(TAG, "wrote %u of %u bytes to %s", (unsigned) written, (unsigned) len, path.c_str());
    return;
  }
  this->last_error_.clear();
  this->last_photo_ = path;
  if (FILE *l = fopen("/sdcard/last.txt", "w")) {
    fprintf(l, "%s\n", path.c_str());
    fclose(l);
  }
  ESP_LOGI(TAG, "photo saved: %s (%u bytes)", path.c_str(), (unsigned) len);
}

bool UnodeSd::newest_photo_(std::string &path) const {
  if (!this->last_photo_.empty()) {
    path = this->last_photo_;
    return true;
  }
  // After a reboot: the name of the newest photo is kept in LAST.TXT (directory listing is not used).
  FILE *f = fopen("/sdcard/last.txt", "r");
  if (f == nullptr)
    return false;
  char b[96] = {0};
  if (fgets(b, sizeof b, f) == nullptr)
    b[0] = 0;
  fclose(f);
  size_t n = strlen(b);
  while (n > 0 && (b[n - 1] == '\n' || b[n - 1] == '\r'))
    b[--n] = 0;
  if (n == 0)
    return false;
  path = b;
  return true;
}
std::string UnodeSd::last_photo_name() {
  std::string p;
  if (!this->mounted_ || !this->newest_photo_(p))
    return "none";
  return p.substr(p.rfind('/') + 1);
}

// Last non-empty line of stats.csv (the header line does not count).
bool UnodeSd::last_stats_row_(std::string &row) const {
  if (!this->mounted_)
    return false;
  FILE *f = fopen(STATS_FILE, "rb");
  if (f == nullptr)
    return false;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  const long want = size < 400 ? size : 400;
  fseek(f, size - want, SEEK_SET);
  char buf[401];
  const size_t n = fread(buf, 1, want, f);
  fclose(f);
  size_t end = n;
  while (end > 0 && (buf[end - 1] == '\n' || buf[end - 1] == '\r'))
    end--;
  size_t start = end;
  while (start > 0 && buf[start - 1] != '\n')
    start--;
  if (end == start)
    return false;
  row.assign(buf + start, end - start);
  return row.compare(0, 5, "date,") != 0;
}

static std::vector<std::string> split_csv(const std::string &row) {
  std::vector<std::string> v;
  size_t i = 0;
  while (true) {
    size_t j = row.find(',', i);
    if (j == std::string::npos) {
      v.push_back(row.substr(i));
      break;
    }
    v.push_back(row.substr(i, j - i));
    i = j + 1;
  }
  return v;
}

std::string UnodeSd::stats_summary() {
  std::string row;
  if (!this->last_stats_row_(row))
    return "no stats yet";
  auto c = split_csv(row);
  if (c.size() < 10)
    return row;
  auto cell = [&](size_t i, const char *unit) { return c[i].empty() ? std::string("?") : c[i] + unit; };
  return c[0] + " " + c[1] + ": battery " + cell(2, " V") + " (" + cell(3, " %") + "), generation " + cell(4, " Wh") +
         ", consumption " + cell(5, " Wh") + ", charge " + cell(6, " Ah") + ", cabin " + cell(7, " C") + " " +
         cell(8, " %") + ", Wi-Fi " + cell(9, " dBm");
}

static void json_num(std::string &o, const char *key, const std::string &v) {
  o += "\"";
  o += key;
  o += "\":";
  o += v.empty() ? "null" : v;
  o += ",";
}

std::string UnodeSd::camper_json_() {
  std::string o = "{";
  json_num(o, "temp_c", this->temperature_ != nullptr ? num(this->temperature_->state, 1) : "");
  json_num(o, "humidity_pct", this->humidity_ != nullptr ? num(this->humidity_->state, 0) : "");
  const std::string photo = this->last_photo_name();
  o += "\"photo\":" + (photo == "none" ? std::string("null") : "\"" + photo + "\"") + ",";
  o += std::string("\"photo_busy\":") + (this->pending_ ? "true" : "false") + ",";
  o += "\"sd\":\"" + std::string(this->mounted_ ? "ok" : "no card") + "\",";
  if (this->live_)
    o += "\"live\":" + this->live_() + ",";
  std::string row;
  if (this->last_stats_row_(row)) {
    auto c = split_csv(row);
    if (c.size() >= 10) {
      static const char *const keys[] = {"battery_v", "soc_pct", "generation_wh", "consumption_wh", "charge_ah",
                                         "cabin_c",   "cabin_humidity_pct", "wifi_dbm"};
      o += "\"stats\":{\"date\":\"" + c[0] + "\",\"time\":\"" + c[1] + "\",";
      for (int i = 0; i < 8; i++)
        json_num(o, keys[i], c[2 + i]);
      o.back() = '}';  // replaces the last comma
      o += ",";
    }
  }
  if (o.back() == ',')
    o.back() = '}';
  else
    o += "}";
  return o;
}

static const char PAGE[] = R"HTML(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>UNODE Camper</title>
<style>body{font-family:system-ui,sans-serif;margin:16px;max-width:680px}h1{font-size:1.3em}
.card{border:1px solid #8884;border-radius:10px;padding:12px;margin:12px 0}
button{font-size:1em;padding:10px 16px;border-radius:8px;border:0;background:#2563eb;color:#fff}
button:disabled{opacity:.5}img{max-width:100%;border-radius:8px;margin-top:8px}.big{font-size:1.6em}
td{padding:2px 12px 2px 0}</style></head><body><h1>UNODE Camper</h1>
<div class="card"><div class="big" id="env">...</div></div>
<div class="card"><b>Solar controller</b><table id="l"></table></div>
<div class="card"><button id="b">Take photo</button> <span id="m"></span><br>
<img id="p" alt=""></div>
<div class="card"><b>Last daily stats</b><table id="s"></table></div>
<p><a href="/">All entities</a> &middot; <a href="/sd/stats.csv">stats.csv</a></p>
<script>
var last=null;
function v(x,u){return x===null||x===undefined?'?':x+u}
async function load(){
 try{var j=await (await fetch('/camper.json')).json();
 document.getElementById('env').textContent=v(j.temp_c,' \u00b0C')+'   '+v(j.humidity_pct,' %');
 var L=j.live,lt='';
 if(!L||!L.rover_link)lt='<tr><td>Not connected to the solar controller</td></tr>';
 else lt='<tr><td>Battery</td><td>'+v(L.battery_v,' V')+', '+v(L.battery_a,' A')+' ('+v(L.soc_pct,' %')+')</td></tr>'+
 '<tr><td>Solar panel</td><td>'+v(L.pv_w,' W')+' ('+v(L.pv_v,' V')+', '+v(L.pv_a,' A')+')</td></tr>'+
 '<tr><td>Load</td><td>'+v(L.load_w,' W')+' ('+v(L.load_v,' V')+', '+v(L.load_a,' A')+'), '+L.load_output+'</td></tr>'+
 '<tr><td>Charging</td><td>'+L.charge_state+'</td></tr>'+
 '<tr><td>Today</td><td>'+v(L.generation_today_wh,' Wh in')+', '+v(L.consumption_today_wh,' Wh out')+', '+v(L.charge_today_ah,' Ah')+'</td></tr>'+
 '<tr><td>Total generation</td><td>'+v(L.generation_total_kwh,' kWh')+'</td></tr>'+
 '<tr><td>Temperature</td><td>battery '+v(L.battery_temp_c,' °C')+', controller '+v(L.controller_temp_c,' °C')+'</td></tr>';
 document.getElementById('l').innerHTML=lt;
 var b=document.getElementById('b');b.disabled=j.photo_busy;
 document.getElementById('m').textContent=j.photo_busy?'taking photo...':(j.photo||'no photo yet');
 if(j.photo&&j.photo!==last){last=j.photo;document.getElementById('p').src='/sd/latest.jpg?'+j.photo}
 var t='';if(j.stats){var s=j.stats;t='<tr><td>When</td><td>'+s.date+' '+s.time+'</td></tr>'+
 '<tr><td>Battery</td><td>'+v(s.battery_v,' V')+' ('+v(s.soc_pct,' %')+')</td></tr>'+
 '<tr><td>Generation</td><td>'+v(s.generation_wh,' Wh')+'</td></tr>'+
 '<tr><td>Consumption</td><td>'+v(s.consumption_wh,' Wh')+'</td></tr>'+
 '<tr><td>Charge</td><td>'+v(s.charge_ah,' Ah')+'</td></tr>'+
 '<tr><td>Cabin</td><td>'+v(s.cabin_c,' \u00b0C')+', '+v(s.cabin_humidity_pct,' %')+'</td></tr>'}
 else t='<tr><td>no stats yet</td></tr>';
 document.getElementById('s').innerHTML=t}catch(e){}
}
document.getElementById('b').onclick=async function(){this.disabled=true;
 await fetch('/camper/photo',{method:'POST',body:'x'});setTimeout(load,1500)};
load();setInterval(load,2000);
</script></body></html>)HTML";

// Routes: 1 /sd/latest.jpg, 2 /sd/stats.csv, 3 /camper.json, 4 /camper (page), 5 POST /camper/photo
static int route(AsyncWebServerRequest *request) {
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  const char *u = url.c_str();
  if (request->method() == HTTP_POST)
    return strcmp(u, "/camper/photo") == 0 ? 5 : 0;
  if (request->method() != HTTP_GET)
    return 0;
  if (strcmp(u, "/sd/latest.jpg") == 0)
    return 1;
  if (strcmp(u, "/sd/stats.csv") == 0)
    return 2;
  if (strcmp(u, "/camper.json") == 0)
    return 3;
  if (strcmp(u, "/camper") == 0)
    return 4;
  return 0;
}

bool UnodeSd::canHandle(AsyncWebServerRequest *request) const { return route(request) != 0; }

void UnodeSd::handleRequest(AsyncWebServerRequest *request) {
  const int r = route(request);
  if (r == 3) {
    request->send(200, "application/json", this->camper_json_().c_str());
    return;
  }
  if (r == 4) {
    request->send(200, "text/html", PAGE);
    return;
  }
  if (r == 5) {
    const bool ok = this->take_photo("");
    request->send(ok ? 202 : 409, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
    return;
  }
  const bool photo = r == 1;
  std::string path;
  if (photo) {
    if (!this->newest_photo_(path)) {
      request->send(404, "text/plain", "no photo yet");
      return;
    }
  } else {
    path = STATS_FILE;
  }
  FILE *f = fopen(path.c_str(), "rb");
  if (f == nullptr) {
    request->send(404, "text/plain", "not found");
    return;
  }
  // Streamed in 4 KB chunks straight from the card (a photo is far bigger than free RAM).
  httpd_req_t *req = *request;
  httpd_resp_set_type(req, photo ? "image/jpeg" : "text/csv");
  char *buf = new char[1024];
  size_t n, total = 0;
  esp_err_t err = ESP_OK;
  const uint32_t t0 = millis();
  while (err == ESP_OK && (n = fread(buf, 1, 1024, f)) > 0) {
    err = httpd_resp_send_chunk(req, buf, n);
    total += n;
  }
  if (err == ESP_OK)
    err = httpd_resp_send_chunk(req, nullptr, 0);
  ESP_LOGD(TAG, "sent %u bytes of %s in %u ms, result %s", (unsigned) total, path.c_str(), (unsigned) (millis() - t0),
           esp_err_to_name(err));
  delete[] buf;
  fclose(f);
}

}  // namespace unode_sd
}  // namespace esphome
#endif  // USE_ESP32

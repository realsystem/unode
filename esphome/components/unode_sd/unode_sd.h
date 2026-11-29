#pragma once
#include "esphome/core/defines.h"

#ifdef USE_ESP32
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include "esphome/core/component.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/esp32_camera/esp32_camera.h"
#include "esphome/components/output/binary_output.h"
#include "esphome/components/sensor/sensor.h"
#include "sdmmc_cmd.h"

namespace esphome {
namespace unode_sd {

/// Number as text for a CSV cell: empty when the value is not known (NaN).
inline std::string num(float v, int decimals = 1) {
  if (std::isnan(v))
    return "";
  char b[24];
  snprintf(b, sizeof b, "%.*f", decimals, v);
  return b;
}

/// Number as JSON: `null` when the value is not known (NaN).
inline std::string jnum(float v, int decimals = 1) {
  std::string s = num(v, decimals);
  return s.empty() ? "null" : s;
}

/// microSD (SDMMC 1-bit) + camera snapshot to a file + read-only file download (with the web_server password).
class UnodeSd : public Component, public AsyncWebHandler, public camera::CameraListener {
 public:
  void set_camera(esp32_camera::ESP32Camera *camera) { this->camera_ = camera; }
  void set_temperature(sensor::Sensor *s) { this->temperature_ = s; }
  void set_humidity(sensor::Sensor *s) { this->humidity_ = s; }
  /// Output that lights the flash LED (GPIO4) while a photo is taken.
  void set_flash(output::BinaryOutput *o) { this->flash_ = o; }
  /// Returns the JSON object with the live Rover values for /camper.json ("live").
  void set_live(std::function<std::string()> f) { this->live_ = std::move(f); }
  void setup() override;
  void dump_config() override;
  /// After web_server (WIFI - 1) has created the HTTP server.
  float get_setup_priority() const override { return setup_priority::WIFI - 2.0f; }

  bool mounted() const { return this->mounted_; }
  /// Appends one line (newline added) to a file on the card; writes `header` first when the file is new.
  bool append_line(const char *file, const char *line, const char *header = nullptr);
  /// Saves one JPEG as /sdcard/photo_<name>.jpg (the first frames are skipped so exposure can settle).
  /// Empty name: the local date and time (or the uptime when the clock is not set yet).
  bool take_photo(const std::string &name);
  /// File name of the newest photo, "none" if there is none.
  std::string last_photo_name();
  /// Last row of stats.csv as one readable line ("no stats yet" if the file has no row).
  std::string stats_summary();
  /// "ok, 29.5 GB free, last photo 20261129_0930.jpg" / "no card" / "busy": for a text sensor.
  std::string status();

  void on_camera_image(const std::shared_ptr<camera::CameraImage> &image) override;
  // NOLINTNEXTLINE(readability-identifier-naming)
  bool canHandle(AsyncWebServerRequest *request) const override;
  // NOLINTNEXTLINE(readability-identifier-naming)
  void handleRequest(AsyncWebServerRequest *request) override;

 protected:
  bool newest_photo_(std::string &path) const;
  bool last_stats_row_(std::string &row) const;
  std::string camper_json_();

  void flash_light_(bool on) {
    if (this->flash_ != nullptr) {
      if (on) this->flash_->turn_on(); else this->flash_->turn_off();
    }
  }
  output::BinaryOutput *flash_{nullptr};
  std::function<std::string()> live_;
  sensor::Sensor *temperature_{nullptr};
  sensor::Sensor *humidity_{nullptr};

  esp32_camera::ESP32Camera *camera_{nullptr};
  sdmmc_card_t *card_{nullptr};
  bool mounted_{false};
  bool pending_{false};
  uint8_t skip_{0};
  uint32_t pending_since_{0};
  std::string pending_name_;
  std::string last_photo_;
  std::string last_error_;
};

}  // namespace unode_sd
}  // namespace esphome
#endif  // USE_ESP32

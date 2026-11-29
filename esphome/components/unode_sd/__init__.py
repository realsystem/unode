"""UNODE SD card + camera snapshot helper for the ESP32-CAM (AI-Thinker).

Mounts the on-board microSD slot (SDMMC slot 1, 1-bit mode: CLK GPIO14, CMD GPIO15, D0 GPIO2) at /sdcard and gives the
YAML lambdas: append_line() (daily stats CSV), take_photo() (saves a JPEG from the camera to /sdcard/photos), status().
It also serves two read-only files behind the web_server password: GET /sd/latest.jpg and GET /sd/stats.csv.
ESP32 (ESP-IDF) only, needs `web_server` and `esp32_camera`. GPIO4/12/13 stay free (1-bit mode); the DHT11 uses GPIO13.
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32, esp32_camera, output, sensor
from esphome.const import CONF_ID

DEPENDENCIES = ["web_server_base", "esp32_camera"]

unode_sd_ns = cg.esphome_ns.namespace("unode_sd")
UnodeSd = unode_sd_ns.class_("UnodeSd", cg.Component)

CONF_CAMERA_ID = "camera_id"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(UnodeSd),
        cv.Required(CONF_CAMERA_ID): cv.use_id(esp32_camera.ESP32Camera),
        cv.Optional("temperature_id"): cv.use_id(sensor.Sensor),   # shown on /camper and /camper.json
        cv.Optional("humidity_id"): cv.use_id(sensor.Sensor),
        cv.Optional("live"): cv.returning_lambda,   # JSON object text for /camper.json "live" (the Rover values)
        cv.Optional("flash_id"): cv.use_id(output.BinaryOutput),   # flash LED, on while a photo is taken
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    for comp in ("fatfs", "sdmmc", "esp_driver_sdmmc", "vfs"):
        esp32.include_builtin_idf_component(comp)
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cam = await cg.get_variable(config[CONF_CAMERA_ID])
    cg.add(var.set_camera(cam))
    if "temperature_id" in config:
        cg.add(var.set_temperature(await cg.get_variable(config["temperature_id"])))
    if "live" in config:
        lam = await cg.process_lambda(config["live"], [], return_type=cg.std_string)
        cg.add(var.set_live(lam))
    if "flash_id" in config:
        cg.add(var.set_flash(await cg.get_variable(config["flash_id"])))
    if "humidity_id" in config:
        cg.add(var.set_humidity(await cg.get_variable(config["humidity_id"])))

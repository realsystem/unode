"""UNODE /status endpoint: GET /status -> {"device":"<name>","status":"online","uptime":<seconds>}.

Used by the UNODE Monitor Android app to check that a node is alive. ESP32 (ESP-IDF) only, needs `web_server`.
The endpoint is intentionally NOT behind the web_server password (the app does not send one); it only reports the node
name, that it is online, and the uptime in seconds.
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["web_server_base"]

unode_status_ns = cg.esphome_ns.namespace("unode_status")
UnodeStatus = unode_status_ns.class_("UnodeStatus", cg.Component)

CONF_DEVICE = "device"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(UnodeStatus),
        cv.Optional(CONF_DEVICE, default="ESP32"): cv.string,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_device(config[CONF_DEVICE]))

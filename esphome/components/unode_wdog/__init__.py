"""UNODE network watchdog: ping one or more LAN targets and power-cycle a Normally Closed relay when they stop answering.

Design, wiring, pins and bench tests: docs/watchdog-node.md. The state machine itself is wdog_core.h (host-tested in
tools/wdog-test). Used by esphome/unode-wdog-*.yaml; every setting there is a substitution (tunables, repo convention).

    unode_wdog:
      id: wd
      relay_pin: GPIO5
      relay_polarity: ACTIVE_LOW        # ACTIVE_LOW | ACTIVE_HIGH (how the relay module is switched on)
      dry_run: true                     # log and blink the LED, never drive the relay pin active
      status_led_pin: {number: GPIO2, inverted: true}
      mode: TARGET_CHECK                # TARGET_CHECK | AP_WATCHDOG
      targets: "192.168.1.1,192.168.1.50"
"""

from esphome import pins
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INVERTED, CONF_MODE

CODEOWNERS = []
DEPENDENCIES = ["wifi"]
AUTO_LOAD = ["socket"]

unode_wdog_ns = cg.esphome_ns.namespace("unode_wdog")
UnodeWdog = unode_wdog_ns.class_("UnodeWdog", cg.Component)
wdog_core_ns = cg.global_ns.namespace("wdog_core")
Mode = wdog_core_ns.enum("Mode")
MODES = {"TARGET_CHECK": Mode.TARGET_CHECK, "AP_WATCHDOG": Mode.AP_WATCHDOG}

CONF_RELAY_PIN = "relay_pin"
CONF_RELAY_POLARITY = "relay_polarity"
CONF_DRY_RUN = "dry_run"
CONF_STATUS_LED_PIN = "status_led_pin"
CONF_TARGETS = "targets"
CONF_HEALTH_POLICY = "health_policy"
CONF_PING_COUNT = "ping_count"
CONF_PING_TIMEOUT_MS = "ping_timeout_ms"
CONF_BOOT_GRACE_MS = "boot_grace_ms"
CONF_CHECK_INTERVAL_MS = "check_interval_ms"
CONF_OFF_DURATION_MS = "off_duration_ms"
CONF_MAX_FAILURES = "max_failures"
CONF_WIFI_FAIL_TIMEOUT_MS = "wifi_fail_timeout_ms"
CONF_BACKOFF_SCHEDULE_S = "backoff_schedule_s"
CONF_RSSI_LOG_INTERVAL_MS = "rssi_log_interval_ms"
CONF_HTTP_CHECK_PORT = "http_check_port"
CONF_HTTP_CHECK_HOST = "http_check_host"
CONF_HTTP_CHECK_PATH = "http_check_path"
CONF_HTTP_CHECK_TIMEOUT_MS = "http_check_timeout_ms"
CONF_HTTP_FAIL_STATUS_FROM = "http_fail_status_from"

MAX_TARGETS = 4
MAX_BACKOFF_STEPS = 8
MAX_RELAY_OFF_MS = 600000  # a relay held on for more than 10 min is a wiring or a config mistake


def _csv(value):
    """A list, or a comma separated string (so a substitution can carry it); empty string = empty list."""
    if value is None:
        return []
    if isinstance(value, str):
        return [v.strip() for v in value.split(",") if v.strip()]
    return cv.ensure_list(value)


def _targets(value):
    out = [str(cv.ipv4address(v)) for v in _csv(value)]
    if len(out) > MAX_TARGETS:
        raise cv.Invalid(f"at most {MAX_TARGETS} targets")
    return out


def _backoff_seconds(value):
    out = [cv.int_range(min=1, max=7 * 24 * 3600)(v) for v in _csv(value)]
    if len(out) > MAX_BACKOFF_STEPS:
        raise cv.Invalid(f"at most {MAX_BACKOFF_STEPS} backoff steps")
    return out


def _relay_pin(value):
    value = pins.internal_gpio_output_pin_schema(value)
    if value.get(CONF_INVERTED):
        raise cv.Invalid(
            "do not invert the relay pin, set relay_polarity: ACTIVE_LOW or ACTIVE_HIGH instead"
        )
    return value


def _ms_range(minimum, maximum):
    return cv.int_range(min=minimum, max=maximum)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(UnodeWdog),
            cv.Required(CONF_RELAY_PIN): _relay_pin,
            cv.Optional(CONF_RELAY_POLARITY, default="ACTIVE_LOW"): cv.one_of(
                "ACTIVE_LOW", "ACTIVE_HIGH", upper=True
            ),
            cv.Optional(CONF_DRY_RUN, default=False): cv.boolean,
            cv.Optional(CONF_STATUS_LED_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_MODE, default="TARGET_CHECK"): cv.one_of(
                "TARGET_CHECK", "AP_WATCHDOG", upper=True
            ),
            cv.Optional(CONF_TARGETS, default=""): _targets,
            cv.Optional(CONF_HEALTH_POLICY, default="ANY_OK"): cv.one_of(
                "ANY_OK", "ALL_OK", upper=True
            ),
            cv.Optional(CONF_PING_COUNT, default=3): cv.int_range(min=1, max=10),
            cv.Optional(CONF_PING_TIMEOUT_MS, default=1000): _ms_range(200, 10000),
            cv.Optional(CONF_BOOT_GRACE_MS, default=300000): _ms_range(0, 24 * 3600 * 1000),
            cv.Optional(CONF_CHECK_INTERVAL_MS, default=60000): _ms_range(5000, 3600 * 1000),
            cv.Optional(CONF_OFF_DURATION_MS, default=20000): _ms_range(1000, MAX_RELAY_OFF_MS),
            cv.Optional(CONF_MAX_FAILURES, default=3): cv.int_range(min=1, max=100),
            cv.Optional(CONF_WIFI_FAIL_TIMEOUT_MS, default=120000): _ms_range(10000, 24 * 3600 * 1000),
            cv.Optional(
                CONF_BACKOFF_SCHEDULE_S, default="300,900,1800,3600,7200,14400,21600"
            ): _backoff_seconds,
            cv.Optional(CONF_RSSI_LOG_INTERVAL_MS, default=60000): _ms_range(0, 24 * 3600 * 1000),
            # Optional HTTP GET after the ping part passed. Port 0 = off.
            cv.Optional(CONF_HTTP_CHECK_PORT, default=0): cv.int_range(min=0, max=65535),
            cv.Optional(CONF_HTTP_CHECK_HOST, default=""): cv.string,
            cv.Optional(CONF_HTTP_CHECK_PATH, default="/"): cv.string_strict,
            cv.Optional(CONF_HTTP_CHECK_TIMEOUT_MS, default=3000): _ms_range(500, 20000),
            cv.Optional(CONF_HTTP_FAIL_STATUS_FROM, default=500): cv.int_range(min=101, max=600),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["esp32", "esp8266"]),
)


def _final_validate(config):
    mode = config[CONF_MODE]
    targets = config[CONF_TARGETS]
    http_on = config[CONF_HTTP_CHECK_PORT] != 0
    if mode == "TARGET_CHECK" and not targets:
        raise cv.Invalid("mode TARGET_CHECK needs at least one target (a LAN IPv4 address)", [CONF_TARGETS])
    if http_on and not targets and not config[CONF_HTTP_CHECK_HOST]:
        raise cv.Invalid(
            "http_check_port needs a target or an http_check_host to ask", [CONF_HTTP_CHECK_PORT]
        )
    if not config[CONF_HTTP_CHECK_PATH].startswith("/") or len(config[CONF_HTTP_CHECK_PATH]) > 64:
        raise cv.Invalid(
            "http_check_path must start with / and be at most 64 characters", [CONF_HTTP_CHECK_PATH]
        )
    if config[CONF_HTTP_CHECK_HOST]:
        cv.ipv4address(config[CONF_HTTP_CHECK_HOST])
    # The longest ping part of one check must fit well inside the check interval.
    per_target = config[CONF_PING_COUNT] * 1000 + config[CONF_PING_TIMEOUT_MS]
    worst = len(targets) * per_target + (config[CONF_HTTP_CHECK_TIMEOUT_MS] if http_on else 0)
    if worst >= config[CONF_CHECK_INTERVAL_MS]:
        raise cv.Invalid(
            f"one check can take {worst} ms (targets x (ping_count x 1000 + ping_timeout_ms) + HTTP), "
            f"which is not below check_interval_ms ({config[CONF_CHECK_INTERVAL_MS]})",
            [CONF_CHECK_INTERVAL_MS],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def _ip4_net_order(text):
    a, b, c, d = (int(x) for x in text.split("."))
    return a | (b << 8) | (c << 16) | (d << 24)  # lwIP keeps IPv4 in network order; both targets are little endian


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    relay = await cg.gpio_pin_expression(config[CONF_RELAY_PIN])
    cg.add(var.set_relay_pin(relay))
    cg.add(var.set_relay_active_low(config[CONF_RELAY_POLARITY] == "ACTIVE_LOW"))
    if CONF_STATUS_LED_PIN in config:
        led = await cg.gpio_pin_expression(config[CONF_STATUS_LED_PIN])
        cg.add(var.set_status_led_pin(led))
    cg.add(var.set_dry_run(config[CONF_DRY_RUN]))
    cg.add(var.set_mode(MODES[config[CONF_MODE]]))
    cg.add(var.set_health_all_ok(config[CONF_HEALTH_POLICY] == "ALL_OK"))
    for t in config[CONF_TARGETS]:
        cg.add(var.add_target(t, _ip4_net_order(t)))
    cg.add(var.set_ping_count(config[CONF_PING_COUNT]))
    cg.add(var.set_ping_timeout_ms(config[CONF_PING_TIMEOUT_MS]))
    cg.add(var.set_boot_grace_ms(config[CONF_BOOT_GRACE_MS]))
    cg.add(var.set_check_interval_ms(config[CONF_CHECK_INTERVAL_MS]))
    cg.add(var.set_off_duration_ms(config[CONF_OFF_DURATION_MS]))
    cg.add(var.set_max_failures(config[CONF_MAX_FAILURES]))
    cg.add(var.set_wifi_fail_timeout_ms(config[CONF_WIFI_FAIL_TIMEOUT_MS]))
    cg.add(var.clear_backoff_steps())
    for seconds in config[CONF_BACKOFF_SCHEDULE_S]:
        cg.add(var.add_backoff_step_ms(seconds * 1000))
    cg.add(var.set_rssi_log_interval_ms(config[CONF_RSSI_LOG_INTERVAL_MS]))
    cg.add(
        var.set_http_check(
            config[CONF_HTTP_CHECK_HOST],
            config[CONF_HTTP_CHECK_PORT],
            config[CONF_HTTP_CHECK_PATH],
            config[CONF_HTTP_CHECK_TIMEOUT_MS],
            config[CONF_HTTP_FAIL_STATUS_FROM],
        )
    )

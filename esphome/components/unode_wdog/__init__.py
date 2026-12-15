"""UNODE network watchdog: up to 4 independent Normally Closed outlets, each pinging its own LAN target.

Design, wiring, pins and bench tests: docs/watchdog-node.md. The state machine is wdog_core.h (host-tested in
tools/wdog-test). Used by esphome/unode-wdog-*.yaml; every setting there is a substitution (tunables, repo convention).

    unode_wdog:
      id: wd
      device: unode-wdog-02             # name in /status
      dry_run: true                     # log and blink the LED, never drive a relay pin active
      relay_polarity: ACTIVE_LOW        # ACTIVE_LOW | ACTIVE_HIGH (how the relay module is switched on)
      stagger_delay_ms: 5000            # at most one relay change per this time, across all outlets
      outlets:
        - {name: Router, enabled: true, target_ip: 192.168.1.1, gpio: GPIO0}
        - {name: NVR,    enabled: true, target_ip: 192.168.1.20, gpio: GPIO1, off_duration_ms: 30000}

Every timer given at the top level is the default of all outlets; an outlet may override it.
"""

from esphome import pins
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INVERTED, CONF_MODE, CONF_NAME
from esphome.core import CORE
import esphome.final_validate as fv

CODEOWNERS = []
DEPENDENCIES = ["network"]  # the uplink is Wi-Fi or Ethernet (W5500); the node needs one of them
AUTO_LOAD = ["socket"]

unode_wdog_ns = cg.esphome_ns.namespace("unode_wdog")
UnodeWdog = unode_wdog_ns.class_("UnodeWdog", cg.Component)
UnodeWdogHttp = unode_wdog_ns.class_("UnodeWdogHttp", cg.Component)
wdog_core_ns = cg.global_ns.namespace("wdog_core")
Mode = wdog_core_ns.enum("Mode")
MODES = {"TARGET_CHECK": Mode.TARGET_CHECK, "AP_WATCHDOG": Mode.AP_WATCHDOG}

CONF_HTTP_ID = "http_id"
CONF_DEVICE = "device"
CONF_OUTLETS = "outlets"
CONF_ENABLED = "enabled"
CONF_TARGET_IP = "target_ip"
CONF_GPIO = "gpio"
CONF_RELAY_POLARITY = "relay_polarity"
CONF_DRY_RUN = "dry_run"
CONF_STATUS_LED_PIN = "status_led_pin"
CONF_STAGGER_DELAY_MS = "stagger_delay_ms"
CONF_LINK_SETTLE_MS = "link_settle_ms"
CONF_UPLINK_REBOOT_TIMEOUT_MS = "uplink_reboot_timeout_ms"
CONF_MANUAL_OFF_MAX_MS = "manual_off_max_ms"
CONF_HTTP_ENDPOINTS = "http_endpoints"
CONF_HTTP_CONTROL = "http_control"
CONF_PING_COUNT = "ping_count"
CONF_PING_TIMEOUT_MS = "ping_timeout_ms"
CONF_BOOT_GRACE_MS = "boot_grace_ms"
CONF_CHECK_INTERVAL_MS = "check_interval_ms"
CONF_OFF_DURATION_MS = "off_duration_ms"
CONF_MAX_FAILURES = "max_failures"
CONF_WIFI_FAIL_TIMEOUT_MS = "wifi_fail_timeout_ms"
CONF_BACKOFF_SCHEDULE_S = "backoff_schedule_s"
CONF_STATUS_LOG_INTERVAL_MS = "status_log_interval_ms"
CONF_HTTP_CHECK_PORT = "http_check_port"
CONF_HTTP_CHECK_HOST = "http_check_host"
CONF_HTTP_CHECK_PATH = "http_check_path"
CONF_HTTP_CHECK_TIMEOUT_MS = "http_check_timeout_ms"
CONF_HTTP_FAIL_STATUS_FROM = "http_fail_status_from"

MAX_OUTLETS = 4
MAX_BACKOFF_STEPS = 8
MAX_RELAY_OFF_MS = 600000  # a relay held on for more than 10 min is a wiring or a config mistake
MAX_NAME_LEN = 32
DAY_MS = 24 * 3600 * 1000


def _csv(value):
    """A list, or a comma separated string (so a substitution can carry it); empty string = empty list."""
    if value is None:
        return []
    if isinstance(value, str):
        return [v.strip() for v in value.split(",") if v.strip()]
    return cv.ensure_list(value)


def _backoff_seconds(value):
    out = [cv.int_range(min=1, max=7 * 24 * 3600)(v) for v in _csv(value)]
    if len(out) > MAX_BACKOFF_STEPS:
        raise cv.Invalid(f"at most {MAX_BACKOFF_STEPS} backoff steps")
    return out


def _target_ip(value):
    """One IPv4 address, or empty (only allowed for a disabled outlet or AP_WATCHDOG; checked in final validation)."""
    if value is None or (isinstance(value, str) and not value.strip()):
        return ""
    return str(cv.ipv4address(value))


def _relay_pin(value):
    value = pins.internal_gpio_output_pin_schema(value)
    if value.get(CONF_INVERTED):
        raise cv.Invalid(
            "do not invert a relay pin, set relay_polarity: ACTIVE_LOW or ACTIVE_HIGH instead"
        )
    return value


def _ms_range(minimum, maximum):
    return cv.int_range(min=minimum, max=maximum)


# Settings that exist at the top level (the default of every outlet) and may be overridden per outlet.
# name -> (validator, default)
_PER_OUTLET = {
    CONF_MODE: (cv.one_of("TARGET_CHECK", "AP_WATCHDOG", upper=True), "TARGET_CHECK"),
    CONF_PING_COUNT: (cv.int_range(min=1, max=10), 3),
    CONF_PING_TIMEOUT_MS: (_ms_range(200, 10000), 1000),
    CONF_BOOT_GRACE_MS: (_ms_range(0, DAY_MS), 300000),
    CONF_CHECK_INTERVAL_MS: (_ms_range(5000, 3600 * 1000), 60000),
    CONF_OFF_DURATION_MS: (_ms_range(1000, MAX_RELAY_OFF_MS), 20000),
    CONF_MAX_FAILURES: (cv.int_range(min=1, max=100), 3),
    CONF_WIFI_FAIL_TIMEOUT_MS: (_ms_range(10000, DAY_MS), 120000),  # "Wi-Fi" = our own uplink (Wi-Fi or Ethernet)
    # Optional HTTP GET after the ping passed. Port 0 = off. The host defaults to the outlet's target_ip.
    CONF_HTTP_CHECK_PORT: (cv.int_range(min=0, max=65535), 0),
    CONF_HTTP_CHECK_HOST: (cv.string, ""),
    CONF_HTTP_CHECK_PATH: (cv.string_strict, "/"),
    CONF_HTTP_CHECK_TIMEOUT_MS: (_ms_range(500, 20000), 3000),
    CONF_HTTP_FAIL_STATUS_FROM: (cv.int_range(min=101, max=600), 500),
}

def _blank_ok(validator):
    """An outlet setting left blank ("" from an unset substitution) means: use the top-level default."""

    def check(value):
        if value is None or (isinstance(value, str) and not value.strip()):
            return None
        return validator(value)

    return check


def _resolve(outlet, config):
    """The outlet's own value of every per-outlet setting, else the top-level default."""
    return {k: (outlet.get(k) if outlet.get(k) is not None else config[k]) for k in _PER_OUTLET}


OUTLET_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=MAX_NAME_LEN)),
        cv.Optional(CONF_ENABLED, default=True): cv.boolean,
        cv.Optional(CONF_TARGET_IP, default=""): _target_ip,
        cv.Required(CONF_GPIO): _relay_pin,
        **{cv.Optional(k): _blank_ok(validator) for k, (validator, _default) in _PER_OUTLET.items()},
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(UnodeWdog),
            cv.GenerateID(CONF_HTTP_ID): cv.declare_id(UnodeWdogHttp),
            cv.Optional(CONF_DEVICE, default="unode-wdog"): cv.string_strict,
            cv.Required(CONF_OUTLETS): cv.All(
                cv.ensure_list(OUTLET_SCHEMA), cv.Length(min=1, max=MAX_OUTLETS)
            ),
            cv.Optional(CONF_RELAY_POLARITY, default="ACTIVE_LOW"): cv.one_of(
                "ACTIVE_LOW", "ACTIVE_HIGH", upper=True
            ),
            cv.Optional(CONF_DRY_RUN, default=False): cv.boolean,
            cv.Optional(CONF_STATUS_LED_PIN): pins.gpio_output_pin_schema,
            # Anti-inrush: at most one relay may change state per this time, in either direction, across all outlets.
            cv.Optional(CONF_STAGGER_DELAY_MS, default=5000): _ms_range(0, 10 * 60 * 1000),
            # After our own uplink comes back, no check for this long.
            cv.Optional(CONF_LINK_SETTLE_MS, default=10000): _ms_range(0, 10 * 60 * 1000),
            # Uplink down this long (and no relay energized): reboot the node to re-initialise the W5500 / Wi-Fi. 0 = never.
            cv.Optional(CONF_UPLINK_REBOOT_TIMEOUT_MS, default=600000): cv.Any(
                cv.one_of(0, int=True), _ms_range(60000, DAY_MS)
            ),
            # A manual "off" (HTTP/MQTT) ends by itself after this long. 0 = held until "on".
            cv.Optional(CONF_MANUAL_OFF_MAX_MS, default=0): _ms_range(0, 7 * DAY_MS),
            cv.Optional(CONF_BACKOFF_SCHEDULE_S, default="300,900,1800,3600,7200,14400,21600"): _backoff_seconds,
            cv.Optional(CONF_STATUS_LOG_INTERVAL_MS, default=60000): _ms_range(0, DAY_MS),
            # GET /status (no password, for the UNODE Monitor app and HA) and /outlet/N/{on,off,reboot} (web_server password).
            cv.Optional(CONF_HTTP_ENDPOINTS, default=False): cv.boolean,
            cv.Optional(CONF_HTTP_CONTROL, default=True): cv.boolean,
            **{cv.Optional(k, default=default): validator for k, (validator, default) in _PER_OUTLET.items()},
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["esp32", "esp8266"]),
)


def _final_validate(config):
    outlets = config[CONF_OUTLETS]

    # Resolve each outlet's settings (its own, else the top-level default) and check them.
    resolved = []
    for i, o in enumerate(outlets):
        r = _resolve(o, config)
        resolved.append(r)
        path = [CONF_OUTLETS, i]
        if o[CONF_ENABLED]:
            if r[CONF_MODE] == "TARGET_CHECK" and not o[CONF_TARGET_IP]:
                raise cv.Invalid(
                    f"outlet '{o[CONF_NAME]}' is enabled with mode TARGET_CHECK, so it needs a target_ip",
                    path + [CONF_TARGET_IP],
                )
            http_on = r[CONF_HTTP_CHECK_PORT] != 0
            if http_on and not o[CONF_TARGET_IP] and not r[CONF_HTTP_CHECK_HOST]:
                raise cv.Invalid(
                    "http_check_port needs a target_ip or an http_check_host to ask", path + [CONF_HTTP_CHECK_PORT]
                )
            if not r[CONF_HTTP_CHECK_PATH].startswith("/") or len(r[CONF_HTTP_CHECK_PATH]) > 64:
                raise cv.Invalid(
                    "http_check_path must start with / and be at most 64 characters", path + [CONF_HTTP_CHECK_PATH]
                )
            if r[CONF_HTTP_CHECK_HOST]:
                cv.ipv4address(r[CONF_HTTP_CHECK_HOST])
            worst = _worst_check_ms(o, r)
            if worst >= r[CONF_CHECK_INTERVAL_MS]:
                raise cv.Invalid(
                    f"one check of outlet '{o[CONF_NAME]}' can take {worst} ms (ping_count x 1000 + ping_timeout_ms "
                    f"+ HTTP), which is not below its check_interval_ms ({r[CONF_CHECK_INTERVAL_MS]})",
                    path + [CONF_CHECK_INTERVAL_MS],
                )

    # The checks of all enabled outlets share one probe and run one after the other.
    active = [(o, r) for o, r in zip(outlets, resolved) if o[CONF_ENABLED] and o[CONF_TARGET_IP]]
    if len(active) > 1:
        total = sum(_worst_check_ms(o, r) for o, r in active)
        shortest = min(r[CONF_CHECK_INTERVAL_MS] for _o, r in active)
        if total >= shortest:
            raise cv.Invalid(
                f"the checks of the enabled outlets run one after the other and can take {total} ms in the worst case, "
                f"which is not below the shortest check_interval_ms ({shortest}); raise the interval or lower "
                "ping_count / ping_timeout_ms",
                [CONF_CHECK_INTERVAL_MS],
            )

    # Pins: all different, none the status LED.
    seen = {}
    for i, o in enumerate(outlets):
        num = o[CONF_GPIO]["number"]
        if num in seen:
            raise cv.Invalid(
                f"outlets {seen[num]} and {i} use the same gpio ({num})", [CONF_OUTLETS, i, CONF_GPIO]
            )
        seen[num] = i
    led = config.get(CONF_STATUS_LED_PIN)
    if led is not None and led["number"] in seen:
        raise cv.Invalid("status_led_pin is also an outlet gpio", [CONF_STATUS_LED_PIN])

    if config[CONF_HTTP_ENDPOINTS]:
        if not CORE.is_esp32:
            raise cv.Invalid(
                "http_endpoints is ESP32 only (the handler follows esphome/components/unode_status, ESP-IDF)",
                [CONF_HTTP_ENDPOINTS],
            )
        full = fv.full_config.get()
        web = full.get("web_server")
        if web is None:
            raise cv.Invalid(
                "http_endpoints needs the 'web_server:' component (it owns the HTTP server and the password)",
                [CONF_HTTP_ENDPOINTS],
            )
        if config[CONF_HTTP_CONTROL] and "auth" not in web:
            raise cv.Invalid(
                "http_control (/outlet/N/on|off|reboot) needs a password: add 'auth:' to web_server, or set "
                "http_control: false to serve only the read-only /status",
                [CONF_HTTP_CONTROL],
            )
    return config


def _worst_check_ms(o, r):
    """Longest time one check of an outlet can take: pings, plus the HTTP GET if configured."""
    ping = r[CONF_PING_COUNT] * 1000 + r[CONF_PING_TIMEOUT_MS]
    return ping + (r[CONF_HTTP_CHECK_TIMEOUT_MS] if r[CONF_HTTP_CHECK_PORT] != 0 else 0)


FINAL_VALIDATE_SCHEMA = _final_validate


def _ip4_net_order(text):
    if not text:
        return 0
    a, b, c, d = (int(x) for x in text.split("."))
    return a | (b << 8) | (c << 16) | (d << 24)  # lwIP keeps IPv4 in network order; both targets are little endian


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_device(config[CONF_DEVICE]))
    cg.add(var.set_relay_active_low(config[CONF_RELAY_POLARITY] == "ACTIVE_LOW"))
    if CONF_STATUS_LED_PIN in config:
        led = await cg.gpio_pin_expression(config[CONF_STATUS_LED_PIN])
        cg.add(var.set_status_led_pin(led))
    cg.add(var.set_dry_run(config[CONF_DRY_RUN]))
    cg.add(var.set_stagger_delay_ms(config[CONF_STAGGER_DELAY_MS]))
    cg.add(var.set_link_settle_ms(config[CONF_LINK_SETTLE_MS]))
    cg.add(var.set_uplink_reboot_timeout_ms(config[CONF_UPLINK_REBOOT_TIMEOUT_MS]))
    cg.add(var.set_manual_off_max_ms(config[CONF_MANUAL_OFF_MAX_MS]))
    cg.add(var.set_status_log_interval_ms(config[CONF_STATUS_LOG_INTERVAL_MS]))
    cg.add(var.clear_backoff_steps())
    for seconds in config[CONF_BACKOFF_SCHEDULE_S]:
        cg.add(var.add_backoff_step_ms(seconds * 1000))

    for o in config[CONF_OUTLETS]:
        r = _resolve(o, config)
        pin = await cg.gpio_pin_expression(o[CONF_GPIO])
        cg.add(
            var.add_outlet(
                o[CONF_NAME],
                o[CONF_ENABLED],
                o[CONF_TARGET_IP],
                _ip4_net_order(o[CONF_TARGET_IP]),
                pin,
                MODES[r[CONF_MODE]],
                r[CONF_BOOT_GRACE_MS],
                r[CONF_CHECK_INTERVAL_MS],
                r[CONF_OFF_DURATION_MS],
                r[CONF_MAX_FAILURES],
                r[CONF_WIFI_FAIL_TIMEOUT_MS],
                r[CONF_PING_COUNT],
                r[CONF_PING_TIMEOUT_MS],
                r[CONF_HTTP_CHECK_PORT],
                r[CONF_HTTP_CHECK_HOST],
                r[CONF_HTTP_CHECK_PATH],
                r[CONF_HTTP_CHECK_TIMEOUT_MS],
                r[CONF_HTTP_FAIL_STATUS_FROM],
            )
        )

    if config[CONF_HTTP_ENDPOINTS]:
        cg.add_define("USE_UNODE_WDOG_HTTP")
        http = cg.new_Pvariable(config[CONF_HTTP_ID])
        await cg.register_component(http, {})
        cg.add(http.set_parent(var))
        cg.add(http.set_control_enabled(config[CONF_HTTP_CONTROL]))

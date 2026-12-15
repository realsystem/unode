# UNODE watchdog: a network watchdog that power-cycles a hung router, NVR or server

Status: written 2026-12-15. Config, code generation, the state machine (host test) and the ESP8266 lwIP code were checked in a Claude
cloud session; **nothing has been compiled for a chip, flashed or run on hardware** (the PlatformIO registry is blocked there).
Everything about hardware behaviour is UNVERIFIED until the bench tests in section 9 pass. Claims are VERIFIED (read from a source or
run here, with the source named) or UNVERIFIED (needs a test). Node ids: `unode_wdog_00` (ESP8266 bench), `unode_wdog_01` (ESP32-C3),
`unode_wdog_02` (ESP32-C5).

## 1. What it is, and how it sits in UNODE

An always-powered node that pings one or more LAN targets (and optionally does an HTTP GET). When they stop answering it energizes a
relay for 20 s, which cuts the power of the target and brings it back. Wired **Normally Closed (NC)**: relay not energized = target
powered, so a crashed, reset or unpowered node never leaves the target off.

| UNODE convention | How the watchdog follows it |
|---|---|
| One ESPHome YAML per node, MQTT with HA discovery, not the native API | `esphome/unode-wdog-esp8266.yaml`, `-c3.yaml`, `-c5.yaml`, each a few lines on top of the shared package `unode-wdog-common.yaml` (package, not a node: do not compile it alone) |
| Custom C++ goes in `esphome/components/` (like `unode_status`, `unode_sd`) | `components/unode_wdog/`: `wdog_core.h` (state machine, no hardware), `unode_wdog.*` (ESPHome glue), `ping_probe.*` (ICMP), `http_probe.*` (optional HTTP GET) |
| Tunables in `substitutions`, set from field data | Every setting is a substitution; override one build with `esphome -s name value compile ...` |
| Node id `unode_<purpose>_<nn>`, topics `unode/<node>/...` | `unode_wdog_00/01/02`, topic prefix `unode/wdog_00` etc. |
| Same secrets file | `secrets.yaml` as for the other nodes, no new secrets |
| Persisted counters (flash write interval) | power-cycle count and backoff step are saved when they change (rare), `esp8266: restore_from_flash: true`, `flash_write_interval: 10min` |
| Repo gotcha: GPIO0/2/15 are boot-strapping pins | the relay uses none of them (section 3) |

**Build system (deviation from the generic request):** UNODE is ESPHome, not PlatformIO/Arduino. So "build flags" are substitutions:
`dry_run` (DRY_RUN), `relay_polarity` (ACTIVE_LOW or ACTIVE_HIGH), `relay_pin`, and the `esp8266` / `esp32` blocks of the three variant files
are the build environments. No PlatformIO `platformio.ini` exists in this repo and none was added.

**Rule exception to decide (section 10, item 1):** `docs/control-node.md` and `docs/autonomy-integration.md` say a relay is owner-only and no
automation presses it. The watchdog acts by itself on a local failure. It is bounded (20 s), local (no HA, no Autonomy, no internet) and
fail-safe (NC), but it is still the first UNODE node that acts alone. It is **not** on the Autonomy allowlist; the HA buttons stay owner-only.

## 2. Wiring (Normally Closed)

```
 supply A (always on) ---- ESP node 5 V         the node is NOT powered through the relay
 supply B -- fuse -- relay COM
                     relay NC  ------------------ target (router, NVR, ...)      relay not energized: COM-NC closed, target ON
                     relay NO  ------------------ (unused)                      relay energized:     COM-NC open,   target OFF
 relay IN  <-- GPIO (relay_pin) --- 10k --- 3V3 (ACTIVE_LOW module)  or  10k --- GND (ACTIVE_HIGH module)
```

- **The 10k resistor at the relay IN pin is required.** From reset until `setup()` runs (a few hundred ms) the GPIO is high-Z and the
  firmware cannot hold it. Pull to the inactive level: 3V3 for an active-low module (most opto modules), GND for active-high.
  UNVERIFIED how long that window is on each chip; measure it in test W8.
- Active-low module: IN high = relay released. Many modules also have their own pull-up; the external one costs 1 resistor and removes the doubt.
- If the node itself is powered from the router you cycle (AP_WATCHDOG, or a router that feeds the node over PoE or USB), it cuts its own power
  and cannot finish the cycle. Power the node from supply A. UNVERIFIED for any setup on site.
- Low-voltage loads first. Mains needs a relay rated for it (contact ratings are not the safe rating for inductive loads), a fuse, an enclosure
  and, where the code requires, an electrician (same rule as `docs/control-node.md` section 5).
- A router that restarts only to find the NC contact closed again after 20 s is the normal case. Some devices need longer to discharge: raise `off_duration_ms`.

## 3. Pins

Strapping pins per ESPHome's own tables (VERIFIED, `esphome/components/esp32/gpio_esp32_c3.py` and `_c5.py`, ESPHome 2026.11.3): **C3: GPIO2, 8, 9.
C5: GPIO2, 7, 27, 28.** `esphome config` raises no pin warning for the pins below.

| Variant | Relay pin | Why | Status LED | Avoided |
|---|---|---|---|---|
| ESP8266 NodeMCU / Wemos D1 mini | **GPIO5 (D1)** | not a boot pin, no wake pulse | onboard LED GPIO2 (D4, active low) | GPIO0, GPIO2 (boot mode; only the onboard LED is on it), GPIO15 (boot), GPIO16 (high at boot, deep-sleep wake pulse) |
| ESP32-C3 (XIAO ESP32C3: D1) | **GPIO3** | not a strapping pin, not USB (18/19), not the UART0 boot log (20/21) | none | GPIO2 (D0), GPIO8 (D8), GPIO9 (D9) |
| ESP32-C5 | **GPIO3** | not in ESPHome's C5 strapping list | none | GPIO2, 7, 27, 28 |

`docs/control-node.md` puts relays on D6/D7 (GPIO12/13). The watchdog follows the request (D1/GPIO5); it is a separate firmware, so the
two never share a board. Change `relay_pin` in the variant file to move it. The XIAO ESP32C3 may have an on-board user LED
(UNVERIFIED: not looked up), so none is configured.

**Zero boot-chatter.** `UnodeWdog::setup()` runs before the GPIO outputs (setup priority IO) and does `digital_write(inactive)`, then
`pin_mode(OUTPUT)`, then `digital_write(inactive)` again. VERIFIED by reading ESPHome: `digital_write` is `digitalWrite` (ESP8266) and `gpio_set_level`
(ESP32), which write the output latch regardless of direction; `pin_mode` only sets the direction (`esp32/gpio.cpp`, `esp8266/gpio.cpp`). So the pin
is driven inactive from the first instant it becomes an output. In DRY_RUN the pin is never driven active at all.

## 4. State machine

`wdog_core.h`, no `delay()`, `loop()` never blocks (the checks are polled, the ESP32 ping runs in its own task).

```
 reset / power-up
        |
   BOOT_GRACE --boot_grace_ms--> MONITORING <---------------------------------------------+
                                  | check every check_interval_ms                          |
                                  | max_failures failed checks in a row                    | any successful check
                                  v                                                        | (also during BACKOFF)
   (first cycle: at once)  POWER_CYCLING_OFF --off_duration_ms--> POST_REBOOT_GRACE --boot_grace_ms--> MONITORING
   (later cycles: wait)           ^                                                        |
                          BACKOFF --extra wait--+-- target still down: next failed check cycles at once
```

| State | Relay | Checks | Leaves when |
|---|---|---|---|
| `BOOT_GRACE` | released | none | `boot_grace_ms` (300 000) |
| `MONITORING` | released | every `check_interval_ms` (60 000) | `max_failures` (3) failed checks in a row, or the AP timeout |
| `POWER_CYCLING_OFF` | **energized** | none | `off_duration_ms` (20 000) |
| `POST_REBOOT_GRACE` | released | none | `boot_grace_ms` |
| `BACKOFF` | released | yes (to notice a recovery) | the wait ends, or a check succeeds |

Rules (all covered by `tools/wdog-test`):
- Any successful check resets the failure count and the backoff.
- **Backoff:** the first cycle after a recovery is at once. If the target is still down after a cycle, the next cycle waits an extra step from
  `backoff_schedule_s` (default 5 min, 15 min, 30 min, 1 h, 2 h, 4 h, 6 h; the last step repeats). The request's example (5 min, 15, 30, 1 h, cap 6 h)
  is not a pure doubling, so the schedule is a list. A dead target is cycled about every 12 min, 22 min, 37 min, 1 h 7 min, 2 h 7 min, 4 h 7 min, then every 6 h 7 min
  (grace 5 min and 2 min of checks included). The backoff step survives a reset (saved in flash).
- **Wi-Fi interlock, `mode: TARGET_CHECK` (default):** while the node's own Wi-Fi is down it does not check, forgets the failures and never cycles; ESPHome reconnects on its own.
  A result that arrives after Wi-Fi dropped is ignored. After reconnecting it needs fresh failures.
- **`mode: AP_WATCHDOG`:** Wi-Fi down for `wifi_fail_timeout_ms` (120 000) cycles the AP/router (reason `wifi_timeout`). The timeout counts again from the end of the grace period,
  and the same backoff applies. With Wi-Fi up, pings of `targets` still count (no targets = the Wi-Fi link alone is the health signal).
- **Manual cycle** ("Test power cycle"): runs at once from any state except a running cycle, skips the grace periods, does not touch the backoff.
- **Pause** ("Monitoring paused"): no automatic cycle; a running cycle still ends. Always off after a reset.
- The relay is energized only in `POWER_CYCLING_OFF`, never longer than `off_duration_ms` (max 10 min by config validation).
  A reset in the middle of a cycle releases the relay at once and the node does **not** re-energize it at boot (fail-safe; the target gets a shorter off time).

## 5. Health check

- **ICMP ping** to 1 to 4 IPv4 targets in turn, `ping_count` (3) echo requests 1 s apart, `ping_timeout_ms` (1000). `health_policy: ANY_OK` (default): healthy if any target answers.
  `ALL_OK`: every target must answer. ESP8266: lwIP raw ICMP socket (`LWIP_RAW=1` and `LWIP_ICMP=1` in core 3.x lwipopts.h, VERIFIED by reading it; code type-checked against those headers).
  ESP32 family: ESP-IDF `esp_ping` session, callbacks only set flags (UNVERIFIED: not compiled here).
- **Optional HTTP GET** (`http_check_port` not 0): runs after the ping part passed, plain HTTP/1.0, non-blocking through ESPHome's socket layer (the same on both chips).
  A status below `http_fail_status_from` (500) counts as alive, so 401 and 404 pass; no answer, a reset or 5xx fails. Use it for an NVR whose web service hangs while it still answers ping.
- A check that could not run (no memory, no socket, overran its time budget) is **aborted, not counted as a failure**. The node never cycles because of its own problem.
- The sum of one check's worst case must stay below `check_interval_ms`; the config validation refuses a combination that does not.

## 6. MCU self-protection and observability

- **Hardware watchdog.** ESP32 family: `watchdog_timeout: 15s` in the variant file (ESPHome's own option, range 5 to 60 s; ESPHome enables the task WDT with panic, VERIFIED in `esp32/__init__.py`).
  `loop()` calls `App.feed_wdt()` every pass and never blocks, so a hang ends in a reset after 15 s.
  **ESP8266: not configurable.** The Arduino core's `ESP.wdtEnable(ms)` ignores the value and only restarts the SDK software watchdog, and the hardware watchdog is fixed
  (VERIFIED in `Esp.cpp`: "don't stop software watchdog too long (less than 6 seconds), otherwise it will trigger hardware watchdog reset"). So the 15 to 30 s request cannot be met on the ESP8266:
  it resets after a few seconds of hang instead, which is stricter. Exact times UNVERIFIED (bench test W9).
- **Wi-Fi resilience:** `reboot_timeout: 0s` for Wi-Fi and MQTT (the node must not reboot because the uplink is gone), `power_save_mode: none`, ESPHome's own reconnect, fallback hotspot as on the other nodes. RSSI and state are logged every 60 s and exposed as "WiFi signal".
- **Diagnostics** (HA entities over MQTT; names are stable):

| Entity | Meaning |
|---|---|
| Watchdog state | `BOOT_GRACE`, `MONITORING`, `POWER_CYCLING_OFF`, `POST_REBOOT_GRACE`, `BACKOFF` |
| Consecutive failures | failed checks in a row |
| Power cycles | total since first boot (survives resets) |
| Cycles without recovery | the backoff step |
| Last power cycle reason | `none`, `check_failed`, `wifi_timeout`, `manual` |
| Next event in / Next backoff wait | seconds |
| Last check | e.g. `192.168.1.1 ok, HTTP 200 ok` or `192.168.1.1 no reply` |
| Target reachable, Relay energized, Dry run | binary |
| Reset reason | chip reset reason (watchdog resets show here) |
| WiFi signal, Uptime, Node status | as on the other nodes |
| Test power cycle (button), Monitoring paused (switch), Restart (button) | owner-only commands |

  Without HA (bench): `mosquitto_pub -t unode/wdog_00/button/test_power_cycle/command -m PRESS` and `-t unode/wdog_00/switch/monitoring_paused/command -m ON`. ESPHome has no serial input,
  so the serial console (`esphome logs`) is read-only: it shows every state change, every check and the RSSI.

## 7. Build

```
cd esphome                                        # secrets.yaml from secrets.yaml.example, as for the other nodes
esphome config  unode-wdog-esp8266.yaml           # also -c3 and -c5
esphome run     unode-wdog-esp8266.yaml --device COM3
esphome -s targets 192.168.1.1,192.168.1.50 -s dry_run false run unode-wdog-c3.yaml --device COM4
```
After editing a header in `components/unode_wdog/`, run `compile` before `upload` (ESPHome keeps a build copy).

| Substitution (default) | Meaning |
|---|---|
| `mode` (TARGET_CHECK) | `TARGET_CHECK` or `AP_WATCHDOG` |
| `targets` ("192.168.1.1") | 1 to 4 IPv4 addresses, comma separated. Set your own. AP_WATCHDOG may leave it empty |
| `health_policy` (ANY_OK) | `ANY_OK` or `ALL_OK` |
| `ping_count` (3), `ping_timeout_ms` (1000) | echo requests per target, wait per request |
| `http_check_port` (0 = off), `_host`, `_path`, `_timeout_ms`, `http_fail_status_from` | optional HTTP check |
| `boot_grace_ms` (300000), `check_interval_ms` (60000), `max_failures` (3), `off_duration_ms` (20000) | the timers |
| `wifi_fail_timeout_ms` (120000) | AP_WATCHDOG timeout |
| `backoff_schedule_s` ("300,900,1800,3600,7200,14400,21600") | up to 8 steps, seconds |
| `relay_polarity` (ACTIVE_LOW) | `ACTIVE_LOW` or `ACTIVE_HIGH` |
| `dry_run` (true on ESP8266, false on C3/C5) | log and blink the LED, never drive the relay pin active |
| `relay_pin`, `node_id`, `name` | per variant |

Offline check that the host test and the secrets are fine: `tools/wdog-test/run.sh` (g++ only), and the `!secret` check in CLAUDE.md run on the three variant files.

## 8. ACL example (UNVERIFIED, not tested on a broker)

`homeassistant/mosquitto/accesscontrollist.example` has a commented block for `unode_wdog_01`: the node may write its own states and read only its command topics, so a copy of its
firmware cannot press its own buttons.

## 9. Bench checklist: ESP8266 first, then C3 / C5

Use short timers on the bench: `-s boot_grace_ms 20000 -s check_interval_ms 5000 -s off_duration_ms 5000 -s backoff_schedule_s 20,40,80`
(`check_interval_ms` must stay above the worst check time: with 1 target, 3 requests, 1 s timeout that is 4 s). Use a multimeter for continuity
and a scope or logic analyzer on the relay IN pin where the test says so. Target for the tests: a PC or phone you can switch off, or an unused address such as 192.168.1.250.

| # | Test (ESP8266, `dry_run true` unless stated) | Pass when |
|---|---|---|
| W0 | `esphome config` for the three files; flash the ESP8266; node appears in HA/MQTT, log shows the config dump | no errors, "DRY_RUN: YES" in the dump |
| W1 | **DRY_RUN.** Point `targets` at a dead address. Watch the relay IN pin with the module connected | after boot grace and 3 failed checks the log says "DRY_RUN: relay would be ENERGIZED" for `off_duration_ms`, the onboard LED lights for the same time, the pin stays at the inactive level (3.3 V for ACTIVE_LOW) the whole time, no click |
| W2 | Detection: target alive, then switch it off | exactly `max_failures` failed checks, then one cycle; "Last power cycle reason" = `check_failed` |
| W3 | Reset of the count: fail twice, bring the target back, fail twice again | no cycle; a third failure in a row cycles |
| W4 | Interlock (TARGET_CHECK): target dead, then switch the AP off | no checks, no cycle, failures back to 0, "WiFi signal" log shows Wi-Fi down; after Wi-Fi returns it needs fresh failures |
| W5 | AP_WATCHDOG: `-s mode AP_WATCHDOG -s wifi_fail_timeout_ms 30000`, switch the AP off | cycle 30 s after Wi-Fi dropped, reason `wifi_timeout`; no second cycle until grace + timeout |
| W6 | Backoff: dead target, schedule `20,40,80` | cycles at once, then +20 s, +40 s, +80 s, +80 s (plus grace and check time); "Cycles without recovery" counts up; bring the target back: counter returns to 0 and the next failure cycles at once |
| W7 | **NC polarity, real relay** (`-s dry_run false`), a lamp or the multimeter on COM-NC, relay module powered | idle: COM-NC closed (lamp on); during the cycle open for `off_duration_ms`; no click at idle. If the relay clicks at idle the polarity is wrong: switch `relay_polarity` |
| W8 | **Boot glitch.** Scope or logic analyzer on relay IN, lamp on COM-NC. Press reset, power-cycle the node, OTA flash, trigger W9 | the pin never leaves the inactive level, the lamp never flickers. Repeat once without the 10k resistor to see what it saves; record the high-Z time from reset to `setup()` |
| W9 | **WDT recovery.** Temporarily add a button `on_press: lambda: while (true) {}` to the variant file, press it | the node resets by itself (ESP8266: a few seconds, ESP32: 15 s), "Reset reason" shows a watchdog reset, state = `BOOT_GRACE`, relay inactive, the Power cycles count unchanged. Remove the button afterwards |
| W9b | Reset during a cycle: press "Test power cycle", trigger W9 within the off time | the relay releases at the reset and is **not** energized again at boot |
| W10 | Persistence: after W6 (counter above 0) reset the node | "Cycles without recovery" and "Power cycles" keep their values; the next failure waits the saved backoff step |
| W11 | "Monitoring paused" on, dead target | no cycle while paused; after a reset the switch is off |
| W12 | HTTP check (`-s http_check_port 80`) against a device with a web page | stop only its web service: ping still ok, HTTP fails, check fails, cycle after `max_failures` |
| W13 | Manual "Test power cycle" | runs at once, reason `manual`, backoff unchanged, a second press during the cycle is refused (log) |
| W14 | 7 days on the bench | no reboot loop, RSSI log steady, no unexplained cycle |

Then repeat W1, W2, W5 to W9b and W14 on the **ESP32-C3** (the `esp_ping` branch is new there), then build and run `unode-wdog-c5.yaml` on a C5. Record the result of every
row in this table with the date, as `docs/farm-test-checklist.md` does.

## 10. Open decisions and known gaps

1. **Autonomy / owner-only rule** (section 1): confirm that a local, bounded, fail-safe automatic cycle is allowed for this node, and keep it off the Autonomy allowlist.
2. **Board for production:** all three XIAO ESP32C3 boards are assigned (`docs/boards.md`). The production watchdog needs a fourth C3 or one reassigned; the C5 boards are free of ESP-NOW work.
3. **Backoff schedule** is a list that follows the example in the request; say if a pure doubling is wanted.
4. **ESP8266 watchdog timeout** cannot be 15 to 30 s (section 6).
5. **UNVERIFIED until built:** compile for all three chips (never run here), the `esp_ping` branch, `LWIP_RAW` ICMP behaviour with ESPHome's lwIP variant on a real ESP8266, the pin high-Z window, WDT times, C5 support in the toolchain version the owner has.
6. **Not built:** an HA package with alerts (use `binary_off_for` on "Node status", and `sensor_low`-style alerts on "Cycles without recovery" from `homeassistant/blueprints`); a serial command console.
7. **What was verified in a Claude cloud session (2026-12-15):** `tools/wdog-test/run.sh` (97 checks; 7 deliberately broken copies of the state machine were all caught);
   `esphome config` and `esphome compile --only-generate` for the three variant files, plus the validators (bad IP, no targets, too many targets, a check longer than the interval, strapping pins);
   a host type check of the glue and the HTTP probe against ESPHome's headers; a type check of the ESP8266 lwIP code against the Arduino core's lwIP headers.

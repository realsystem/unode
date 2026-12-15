# UNODE watchdog: a 4-outlet network watchdog that power-cycles hung routers, NVRs and servers

Status: updated 2026-12-15. Production target: **ESP32-C3 + W5500 wired Ethernet, 4 independent Normally Closed outlets**
(`esphome/unode-wdog-c3.yaml`, node `unode_wdog_02`). Bench target: **ESP8266, Wi-Fi, DRY_RUN** (`unode-wdog-esp8266.yaml`,
`unode_wdog_00`). Config, code generation, the state machine, the stagger and the HTTP routes/JSON were checked in a Claude cloud session;
**nothing has been compiled into firmware, flashed or run on hardware** (the PlatformIO registry is blocked there). Everything about hardware
behaviour is UNVERIFIED until the bench tests in section 9 pass. Claims are VERIFIED (read from a source or run here, with the source named)
or UNVERIFIED (needs a test).

## 1. What it is, and how it sits in UNODE

An always-powered node with up to four outlets. Each outlet pings its own LAN target (optionally also one HTTP GET). When that target stops
answering, the outlet's relay is energized for 20 s, which cuts the power of what it feeds and brings it back. Wired **Normally Closed (NC)**:
relay not energized = load powered, so a crashed, reset or unpowered node never leaves a load off. The outlets are independent: their own
state machine, counters, backoff and persistence; they share the uplink interlock, one probe (checks run one after the other) and the stagger.

| UNODE convention | How the watchdog follows it |
|---|---|
| One ESPHome YAML per node, MQTT with HA discovery, not the native API | `unode-wdog-c3.yaml` (production) and `unode-wdog-esp8266.yaml` (bench) on top of the package `unode-wdog-common.yaml`; the Wi-Fi bench adds `unode-wdog-wifi.yaml`; `unode-wdog-outlet.yaml` holds one outlet's entities (included once per outlet with `vars: {n: 0..3}`). The packages are not nodes: do not compile them alone |
| Custom C++ in `esphome/components/` (like `unode_status`, `unode_sd`) | `components/unode_wdog/`: `wdog_core.h` (state machine, no hardware), `stagger.h` (anti-inrush gate), `http_api.h` (routes + JSON), `unode_wdog.*` (glue), `unode_wdog_http.*` (web handlers), `ping_probe.*`, `http_probe.*` |
| `/status` for the UNODE Monitor Android app | same handler pattern as `unode_status` (VERIFIED flashed on the camper); the JSON keeps `device`, `status`, `uptime` and adds the outlets |
| Tunables in `substitutions` | every setting is a substitution, per outlet `o0_` to `o3_` (section 8) |
| Node id `unode_<purpose>_<nn>`, topics `unode/<node>/...` | `unode_wdog_00` (bench), `unode_wdog_02` (production); topic prefix `unode/wdog_02` |
| HA: reusable blueprints, one package per node type | `homeassistant/packages/wdog.yaml` (alerts), ACL block in `homeassistant/mosquitto/accesscontrollist.example` |
| Secrets in `esphome/secrets.yaml` (git-ignored) | two new keys for the HTTP login: `wdog_http_user`, `wdog_http_password` |

**Build system.** UNODE is ESPHome, not PlatformIO/Arduino/ESP-IDF projects. The "build flags" of the request are substitutions:
`dry_run` (DRY_RUN), `relay_polarity` (ACTIVE_LOW / ACTIVE_HIGH), `oN_pin`, `stagger_delay_ms`. `esp_task_wdt` is ESPHome's `esp32: watchdog_timeout`.

**What changed against the first version (PR #39):** the C5 variant is gone; the production target is the C3 with a W5500 (no Wi-Fi); one outlet became
four; the XIAO ESP32C3 board was replaced (see 3); `targets` / `health_policy` (several targets per outlet) became one `target_ip` per outlet;
`wifi_fail_timeout_ms` and the reason `wifi_timeout` keep their names but mean "our own uplink" (Wi-Fi or Ethernet).

**Rule exception to decide (section 10, item 1).** `docs/control-node.md` and `docs/autonomy-integration.md` say a relay is owner-only and nodes never act on
their own. The watchdog acts by itself on a local failure (bounded 20 s, local, fail-safe) and the owner can hold an outlet off by command. It is
**not** on the Autonomy allowlist; `/outlet/N/*` and the MQTT switches are owner commands (password, ACL).

## 2. Wiring (Normally Closed, one relay per outlet)

```
 supply A (always on) ---- node 5 V           the node is NOT powered through a relay, nor from the switch it may cycle
 supply B (inverter) -- fuse -- relay COM
                         relay NC  ----------- load N        relay released: COM-NC closed, load ON
                         relay NO  ----------- (unused)      relay energized: COM-NC open,   load OFF
 relay IN  <-- GPIO (oN_pin) --- 10k --- module logic VCC (ACTIVE_LOW)  or  10k --- GND (ACTIVE_HIGH)
 JD-VCC opto board: remove the VCC-JD-VCC jumper, VCC = 3V3, JD-VCC = 5 V relay supply.
```
- **The 10k resistor at every relay IN is required.** From reset until `setup()` runs (a few hundred ms) the GPIOs float and the firmware cannot hold them.
  With the board's logic VCC at 3V3 a 3.3 V GPIO high really is "off"; on a 5 V-VCC active-low module a 3.3 V high can leave the opto LED conducting
  and the relay may click even when the firmware is right. UNVERIFIED how long the floating window is on each chip; measure it (P3).
- Four power bricks on a 500 VA inverter: the node staggers the relays (section 4), but fuse and size every outlet for its load. Mains needs a relay rated for it,
  a fuse, an enclosure and, where the code requires, an electrician (same rule as `docs/control-node.md` section 5).
- W5500 module: SCK, MISO, MOSI, CS, 3V3, GND. RST tied to the module's reset (EN / RC), INT left unwired (section 6).

## 3. Pins

Strapping pins from ESPHome's own table (VERIFIED, `esphome/components/esp32/gpio_esp32_c3.py`, ESPHome 2026.11.3): **C3: GPIO2, 8, 9.**
`esphome config` raises no pin warning for the pins below, and rejects GPIO12 (flash/SPI) with an error (VERIFIED by running it).

| Function | ESP32-C3 production | ESP8266 bench | Why |
|---|---|---|---|
| W5500 SCK / MISO / MOSI / CS | GPIO4 / 5 / 6 / 7 | (no Ethernet: Wi-Fi) | not strapping, not flash (11-17), not USB (18/19), not UART0 (20/21). GPIO4 to 7 are also the JTAG pins; JTAG here is the USB-Serial/JTAG, so they are free |
| Outlet 0 | GPIO0 | GPIO5 (D1) | |
| Outlet 1 | GPIO1 | GPIO4 (D2) | C3: not strapping. ESP8266: not a boot pin |
| Outlet 2 | GPIO3 | GPIO14 (D5) | |
| Outlet 3 | GPIO10 | GPIO12 (D6) | |
| Status LED (DRY_RUN) | none | onboard GPIO2 (D4, active low) | the ESP8266 LED is on a boot pin; nothing external is on it |
| Avoided | GPIO2, 8, 9 (strapping); 18/19 USB; 20/21 UART0 (the log) | GPIO0, 2, 15 (boot), GPIO16 (high at boot, wake pulse) | |

**Board.** GPIO0 and GPIO1 must be on pads: the ESP32-C3-DevKitM-1 (ESPHome's default C3 board id, `board: esp32-c3-devkitm-1`) has them. The **Seeed XIAO ESP32C3
does not** (its D0 to D10 are GPIO2-10, 20, 21: the alias table in ESPHome's `boards.py` has no GPIO0/1, VERIFIED), so the pin map of the request is not
possible on a XIAO; outlets 0 and 1 would have to move to GPIO20/21 (UART0) or other pads. All three UNODE XIAO boards are in use anyway (`docs/boards.md`). The DevKitM-1 logs on UART0;
a native-USB-only board (SuperMini, XIAO) needs `-s logger_uart USB_SERIAL_JTAG`.

`docs/control-node.md` puts relays on D6/D7 (GPIO12/13) of the ESP8266; the watchdog is a separate firmware on its own board, so the two never share one.

**Zero boot-chatter.** `UnodeWdog::setup()` runs before the GPIO outputs (setup priority IO) and, for every outlet pin, does `digital_write(inactive)`, then `pin_mode(OUTPUT)`,
then `digital_write(inactive)` again. VERIFIED by reading ESPHome: `digital_write` is `digitalWrite` (ESP8266) / `gpio_set_level` (ESP32), which write the output
latch regardless of direction; `pin_mode` only sets the direction. In DRY_RUN a pin is never driven active at all.

## 4. State machine (per outlet)

`wdog_core.h`, no `delay()`; `loop()` never blocks (checks are polled, the ESP32 ping runs in its own task). Five states of the request plus one owner command state.

```
 reset / power-up
        |
   BOOT_GRACE --boot_grace_ms--> MONITORING <--------------------------------------------+
                                  | check every check_interval_ms                         | any successful check
                                  | max_failures failed checks in a row                   | (also during BACKOFF)
                                  v                                                       |
   (first cycle: at once)  POWER_CYCLING_OFF --off_duration_ms--> POST_REBOOT_GRACE --boot_grace_ms--> MONITORING
   (later cycles: wait)           ^
                          BACKOFF --extra wait--+-- target still down: next failed check cycles at once
   owner "off" ----> MANUAL_OFF (relay held, nothing automatic) --owner "on"--> POST_REBOOT_GRACE
```

| State | Relay | Checks | Leaves when |
|---|---|---|---|
| `BOOT_GRACE` | released | none | `boot_grace_ms` (300 000) |
| `MONITORING` | released | every `check_interval_ms` (60 000) | `max_failures` (3) failed checks in a row, or the AP timeout |
| `POWER_CYCLING_OFF` | **energized** | none | `off_duration_ms` (20 000), counted from when the relay really switched |
| `POST_REBOOT_GRACE` | released | none | `boot_grace_ms` |
| `BACKOFF` | released | yes (to notice a recovery) | the wait ends, or a check succeeds |
| `MANUAL_OFF` | **energized** | none | owner "on" (or `manual_off_max_ms`, default never) |
| `DISABLED` | never driven | none | (outlet `enabled: false`; shown in entities and `/status`) |

Rules (covered by `tools/wdog-test`):
- Any successful check resets the failure count and the backoff of **that outlet only**.
- **Backoff:** the first cycle after a recovery is at once. If the target is still down after a cycle, the next cycle first waits a step of `backoff_schedule_s`
  (default 5 min, 15, 30, 1 h, 2 h, 4 h, 6 h; the last step repeats). It is a list because the request's example (5, 15, 30, 60 min, cap 6 h) is not a pure doubling.
  The step survives a reset (saved in flash, per outlet). **Backoff is per outlet**: one dead target never slows another outlet.
- **Link interlock (default `mode: TARGET_CHECK`).** While our own uplink is down (Ethernet: no link or no IP) **no outlet** checks, counts failures or cycles; the failure counts are
  forgotten and a result that arrives after the drop is ignored. When the uplink returns, no check runs for `link_settle_ms` (10 s: ARP, switch learning), and fresh failures are needed.
  VERIFIED here: `network::is_connected()` is true for Ethernet only in the CONNECTED state (link and IP; `ethernet_component.h`).
- **`mode: AP_WATCHDOG`** (per outlet): our uplink down for `wifi_fail_timeout_ms` (120 000) cycles that outlet (reason `wifi_timeout`), for a relay that feeds the switch/router the cable goes to.
  With the uplink up, pings of its `target_ip` still count; with no target the uplink alone is the health signal.
- **Anti-inrush stagger.** At most **one relay change per `stagger_delay_ms` (5000) across all four outlets**, in either direction (energize and release; the release is when the power brick inrushes).
  Outlets that want to switch at the same moment take turns (round robin). Because the off time is counted from the real switch time, staggering only ever makes an outlet's off time **longer**: by up to
  3 x the stagger (15 s) for the 4th outlet to energize, and its release can wait the same. A reset in the middle releases every relay at once (fail-safe, shorter off time, and a simultaneous
  inrush: unavoidable, it is the reset). In DRY_RUN the same turns are taken (and logged).
- **Manual commands** (MQTT buttons/switches, HTTP): `reboot` = one cycle now from any state except a cycle or a hold (skips the grace periods, does not touch the backoff, not counted as a recovery);
  `off` = hold the relay energized until `on` (not a power cycle, no checks, never automatic; from a running cycle it just becomes the hold); `on` = release the hold, a grace period follows; during a running
  cycle `on` answers "a power cycle is running" (the load gets its full off time). `off` and `on` are idempotent. **Pause** = no automatic cycle for that outlet; always off after a reset.
- The relay is energized only in `POWER_CYCLING_OFF` (max 10 min by config validation) and `MANUAL_OFF` (an owner's choice; a reset or crash ends it and powers the load). The node never re-energizes a relay at boot.

## 5. Health check

- **ICMP ping** to the outlet's `target_ip`: `ping_count` (3) echo requests 1 s apart, `ping_timeout_ms` (1000), over whatever interface the target is on (the W5500 on the C3). One answer is enough.
  ESP8266: lwIP raw ICMP socket (`LWIP_RAW=1`, `LWIP_ICMP=1` in the Arduino core's lwipopts.h, VERIFIED by reading it; code type-checked against those headers).
  ESP32: ESP-IDF `esp_ping` session, callbacks only set flags. **UNVERIFIED: `esp_ping` over the W5500 interface** (P1).
- **Optional HTTP GET** per outlet (`http_check_port` not 0): after the ping passed, plain HTTP/1.0 through ESPHome's non-blocking socket layer. A status below `http_fail_status_from` (500) counts as alive.
- **One probe, one check at a time**, round robin over the enabled outlets. Config validation requires the sum of the worst-case check times of all enabled outlets to stay below the shortest `check_interval_ms`
  (defaults: 4 x 4 s = 16 s < 60 s; VERIFIED by running the validator, which rejects 16 s against a 12 s interval).
- A check that could not run (no memory, no socket, overran its time budget) is **aborted, not counted as a failure**.

## 6. MCU self-protection and the W5500

- **Hardware watchdog.** ESP32: `watchdog_timeout: 15s` (ESPHome's own option, range 5 to 60 s; it enables the task WDT with panic, VERIFIED in `esp32/__init__.py`); `loop()` calls `App.feed_wdt()` every pass and never blocks.
  **ESP8266: not configurable.** `ESP.wdtEnable(ms)` ignores the value and only restarts the SDK software watchdog; the hardware WDT is fixed (VERIFIED in the core's `Esp.cpp`). So the 15 to 30 s of the request cannot be met there:
  it resets after a few seconds of hang instead. Exact times UNVERIFIED (B8, P7).
- **IP address.** DHCP by default. A fixed address is ESPHome's `ethernet: manual_ip` (commented block in `unode-wdog-c3.yaml`). **ESPHome has no "DHCP, then static fallback"** (VERIFIED: the schema has only `manual_ip`);
  the request's fallback is therefore not built. Give the node a DHCP reservation, or a static address. No lease = no uplink: nothing is checked or cycled, and nothing is left unpowered.
- **INT is not wired.** ESPHome polls the W5500 (VERIFIED: `polling_interval: 10ms` in the resolved config). `reset_pin` is unset (RST tied to the module's reset).
- **Recovery.** ESPHome restarts the link on its own on link events. If the uplink stays down for `uplink_reboot_timeout_ms` (10 min; 0 = never) **and no relay is energized**, the node restarts itself
  (`App.safe_reboot()`): setup() runs again and the W5500 is initialised from scratch; every relay releases, no load stays unpowered. This is a node restart, not a driver-level W5500 re-init
  (ESPHome offers none). A cable left unplugged therefore restarts the node about every 10 min; harmless, and it logs. UNVERIFIED on hardware (P6).
- `reboot_timeout: 0s` for MQTT (the node must not reboot because the broker is gone), 15 s MQTT keepalive (the broker marks the node offline about 22 s after it vanishes).
- **Status log** every 60 s: uplink state (Wi-Fi: RSSI) and, per enabled outlet, state, failures, cycles without recovery, power cycles.

## 7. Interfaces

**MQTT / Home Assistant** (names stable; the device is "UNODE Watchdog 02" so ids look like `sensor.unode_watchdog_02_outlet_0_power_cycles`, UNVERIFIED):

| Entity | Meaning |
|---|---|
| Outlet N state | `BOOT_GRACE`, `MONITORING`, `POWER_CYCLING_OFF`, `POST_REBOOT_GRACE`, `BACKOFF`, `MANUAL_OFF`, `DISABLED` |
| Outlet N consecutive failures / power cycles / cycles without recovery | counters (power cycles total and the backoff step survive resets) |
| Outlet N last power cycle reason / last check | `none`, `check_failed`, `wifi_timeout`, `manual`; e.g. `192.168.1.1 ok, HTTP 200 ok` |
| Outlet N target reachable / relay energized | binary (reachable is unknown after boot and after a cycle) |
| Outlet N power (switch) | ON = load powered. OFF = hold the relay energized until ON. **Owner command.** A reset leaves it ON |
| Outlet N reboot (button), Outlet N monitoring paused (switch) | owner commands |
| Uplink, Dry run, Node status, Uptime, Reset reason, Free heap, Restart | whole node |

**HTTP, ESP32 only** (`http_endpoints: "true"`, built as `unode_status`; needs `web_server:`):

| Request | Auth | Answer |
|---|---|---|
| `GET /status` | none (the Android app sends none; read-only) | 200 `{"device":"unode-wdog-02","status":"online","uptime":123,"link":"up","dry_run":false,"stagger_delay_ms":5000,"outlets":[{"id":0,"name":"Router","enabled":true,"target_ip":"192.168.1.1","state":"MONITORING","relay_energized":false,"energize_pending":false,"target_ok":true,"failures":0,"max_failures":3,"cycles_without_recovery":0,"reboots":2,"last_reason":"check_failed","next_event_s":41,"last_check":"192.168.1.1 ok"}, ...]}` (JSON checked with a real parser) |
| `GET` or `POST /outlet/{0..3}/on` | web_server login | 200 `{"ok":true,"outlet":0,"action":"on","state":"..."}`; 409 if a power cycle is running; 404 no such outlet |
| `GET` or `POST /outlet/{0..3}/off` | web_server login | hold the load off until `on`. Idempotent |
| `GET` or `POST /outlet/{0..3}/reboot` | web_server login | one power cycle now; 409 if a cycle or hold is running |

`/status` shows IPs and counts without a password (as the camper's does for name, online and uptime): it is LAN-only, read-only. Control needs the web_server login (config validation refuses to build with
`http_control` and no `auth:`). `http_auth_type: digest` is the default; Home Assistant's `rest_command` speaks only basic auth (password in clear on the LAN), so use curl `--digest` or MQTT, see `homeassistant/packages/wdog.yaml`.
The handlers follow `unode_status` (VERIFIED flashed there) and type-check on the host against a stand-in of the ESP-IDF web API; **UNVERIFIED against the real ESP-IDF build**.
GET for state-changing endpoints is for `curl` / `command_line` convenience; `add_handler` also applies ESPHome's same-origin check for browsers.

## 8. Build and settings

```
cd esphome                                           # secrets.yaml from secrets.yaml.example, as for the other nodes
esphome config  unode-wdog-c3.yaml                   # also -esp8266
esphome run     unode-wdog-c3.yaml --device COM4 -s o0_enabled true -s o0_target 192.168.1.1 -s o0_name Router
esphome run     unode-wdog-esp8266.yaml --device COM3     # DRY_RUN: -s dry_run false to fire the real relays
```
After editing a header in `components/unode_wdog/`, run `compile` before `upload`. **All outlets ship disabled**: nothing is power-cycled until you enable it.

| Substitution (default) | Meaning |
|---|---|
| `oN_enabled` ("false"), `oN_name`, `oN_target`, `oN_pin` | per outlet N = 0..3: on/off, name (max 32), target IPv4, relay GPIO |
| `oN_boot_grace_ms`, `oN_check_interval_ms`, `oN_max_failures`, `oN_off_duration_ms` ("" = the node default) | per-outlet overrides |
| `boot_grace_ms` (300000), `check_interval_ms` (60000), `max_failures` (3), `off_duration_ms` (20000) | node defaults |
| `ping_count` (3), `ping_timeout_ms` (1000), `http_check_*`, `http_fail_status_from` (500) | health check |
| `mode` (TARGET_CHECK), `wifi_fail_timeout_ms` (120000) | link interlock / AP_WATCHDOG |
| `backoff_schedule_s` ("300,900,1800,3600,7200,14400,21600") | up to 8 steps |
| `stagger_delay_ms` (5000), `link_settle_ms` (10000), `uplink_reboot_timeout_ms` (600000), `manual_off_max_ms` (0) | whole node |
| `relay_polarity` (ACTIVE_LOW), `dry_run` (false; true on the ESP8266) | relays |
| `board`, `logger_uart`, `eth_clock_speed` (20MHz), `http_endpoints` (true on the C3), `http_control`, `http_auth_type` (digest) | C3 variant |

## 9. Bench-test and Home Assistant checklist

Short bench timers: `-s boot_grace_ms 20000 -s check_interval_ms 6000 -s off_duration_ms 5000 -s backoff_schedule_s 20,40,80` (one check takes 4 s with the defaults: keep the interval above the sum over enabled outlets).
Targets: things you can switch off (a PC, a phone), or an unused address such as 192.168.1.250. A multimeter for continuity, a scope or logic analyzer for the pin tests. Record the date and result of every row.

**ESP8266 bench (DRY_RUN unless the row says otherwise)**

| # | Test | Pass when |
|---|---|---|
| B0 | `esphome config` for both files, flash, enable two outlets with targets | no errors; "DRY_RUN: YES" in the config dump; entities appear; note "Free heap" (under about 10 kB: drop the outlet 2/3 packages) |
| B1 | **DRY_RUN pins.** Dead target on outlet 0, relay module attached, meter/scope on its IN | after grace and 3 failed checks the log says "DRY_RUN: relay would be ENERGIZED", the onboard LED lights for the off time; the pin stays at the inactive level the whole time, no click |
| B2 | **Independent outlets.** Two targets, kill only one | exactly `max_failures` failed checks, then a cycle of that outlet only (reason `check_failed`); the other keeps `MONITORING`; recover the first: its counters return to 0 |
| B3 | **Stagger.** Enable all four, kill all four targets within a few seconds | the log shows relay changes (energize and release) each at least 5 s apart (use `-s stagger_delay_ms 5000`), every outlet "energized" for at least `off_duration_ms`; none starves |
| B4 | Backoff: dead target, schedule `20,40,80` | cycles at once, then +20 s, +40 s, +80 s, +80 s; the per-outlet counter climbs; a recovery clears only that outlet |
| B5 | **Link interlock (Wi-Fi bench).** Target dead, then switch the AP off for several intervals | no checks, no cycle, failures 0, "Uplink" off; after the AP is back no check for 10 s, then fresh failures are needed |
| B6 | Commands over MQTT (`mosquitto_pub -t unode/wdog_00/button/outlet_0_reboot/command -m PRESS`, the "Outlet N power" switch) | reboot runs at once (reason `manual`, backoff unchanged); power OFF holds (`MANUAL_OFF`, no cycles however long), ON releases and a grace follows; pause stops automatic cycles and is off after a reset |
| B7 | Persistence after B4 | per-outlet "cycles without recovery" and "power cycles" survive a reset; the next failure waits the saved step |
| B8 | **WDT recovery.** Temporarily add a button with `on_press: lambda: while (true) {}`, press it | the node resets by itself (ESP8266: a few seconds), "Reset reason" shows a watchdog reset, all outlets in `BOOT_GRACE`, pins inactive, counters unchanged. Remove the button |

**ESP32-C3 + W5500 production (first with `-s dry_run true`, then false with lamps or loads)**

| # | Test | Pass when |
|---|---|---|
| P1 | **Ethernet bring-up.** W5500 wired, flash over USB, enable outlet 0 with a live target | link and IP in the log, MQTT connects, entities appear, "Uplink" on, a check succeeds (`... ok`: this proves `esp_ping` over the W5500). `curl http://<node>/status` returns the JSON with no password; `curl .../outlet/0/reboot` returns 401; with `--digest -u` returns 200 |
| P2 | **NC polarity, real relays**, a lamp on each COM-NC | idle: all four lamps on and no relay clicks; a cycle opens only that outlet's contact for the off time. A click at idle = wrong `relay_polarity` |
| P3 | **Zero boot-chatter.** Scope or logic analyzer on each relay IN (at least outlets 0 and 3) and a lamp on COM-NC; press reset, power-cycle the node, OTA-flash, run B8's WDT hang | no pin ever leaves its inactive level, no lamp flickers. Repeat once without the 10k resistors: record how long the floating window lasts and what the relay does |
| P4 | **Link-down interlock.** Target dead, pull the Ethernet cable for 5 intervals, replug | no checks, no cycle, failures 0 while out; after replug no check for 10 s, then 3 fresh failures before a cycle. Repeat with the switch powered off |
| P5 | **Staggered reboots.** Four dead targets at once (all four enabled, real relays, ideally the real 500 VA inverter with an ammeter) | relay edges at least 5 s apart on two scope channels, each outlet off at least 20 s, the inverter never sees two bricks start together; record the peak current |
| P6 | **W5500 recovery.** Hot-plug the cable 20 times; then remove the W5500's 3V3 for 11 minutes with all relays idle | never a hang or a stuck relay; after 10 min the node restarts itself once (log "restarting the node"), the W5500 comes back, no load was unpowered. With an outlet energized the restart is held back |
| P7 | **WDT recovery.** The B8 hang button | reset after about 15 s, "Reset reason" shows it, relays inactive during and after, counters unchanged |
| P8 | **Reset during a cycle**: press an outlet's reboot, hit the hang button inside the off time | the relay releases at the reset and is NOT energized again at boot |
| P9 | AP_WATCHDOG on the outlet that feeds the switch the node is connected to: `-s o0_target "" -s mode AP_WATCHDOG -s wifi_fail_timeout_ms 30000`, pull the cable | the outlet cycles 30 s after the link dropped (reason `wifi_timeout`); the link returns without a reset of the node |
| P10 | 7 days on the bench with one flapping target | no reboot loop, no unexplained cycle, "Free heap" steady |

**Home Assistant**

| # | Test | Pass when |
|---|---|---|
| H1 | Discovery | about 50 entities under one device "UNODE Watchdog 02"; note the real entity ids and fix `homeassistant/packages/wdog.yaml` if they differ |
| H2 | "Outlet N power" OFF then ON; "Outlet N reboot" | as B6 on the C3; HA shows `MANUAL_OFF` then the grace; the switch shows ON again after a reset of the node |
| H3 | Alerts | the three automations of the package exist without errors; a cycle gives "power-cycled an outlet"; three failed recoveries give "not recovering"; unplugging the node for 10 min gives "node offline" |
| H4 | `rest_command` / curl against `/outlet/N/reboot` with the node's login | 200 and a cycle; wrong password 401; `/status` readable without one |
| H5 | UNODE Monitor Android app | finds the node (mDNS `_http._tcp`) and shows it online (UNVERIFIED over Ethernet) |
| H6 | ACL block (if used) | the node publishes and receives only under `unode/wdog_02/`; another MQTT user cannot press its buttons |

## 10. Open decisions and known gaps

1. **Autonomy / owner-only rule** (section 1): confirm that a local, bounded, fail-safe automatic cycle and an owner-held "off" are allowed for this node, and that it stays off the Autonomy allowlist.
2. **Board:** the pin map needs a C3 board with GPIO0 and GPIO1 (DevKitM-1 class), not a XIAO; all three UNODE XIAO boards are assigned (`docs/boards.md`), so a new board is needed either way.
3. **Deviations from the request:** no DHCP-then-static fallback (ESPHome has none); W5500 recovery is a node restart after 10 min, not a driver re-init; `LINK_UP` is "link and IP"; the ESP8266 cannot do Ethernet, the HTTP endpoints or a 15 to 30 s WDT;
   the ESP8266 bench runs the same 4 outlets over Wi-Fi in DRY_RUN; one `target_ip` per outlet; the backoff is a list, not a pure doubling.
4. **`/status` without a password** shows target IPs and counts on the LAN (needed for the Android app). `http_control: "false"` serves only that.
5. **Manual `off` has no limit by default** (`manual_off_max_ms: 0`): a forgotten "off" leaves a load unpowered until someone sends "on" (a reset also ends it). Set a cap if that is not wanted.
6. **UNVERIFIED until built and flashed:** compile of both variants (never run here), the `esp_ping` branch and ICMP over the W5500, the ESP-IDF web handlers, the floating-pin window, WDT times, the stagger on real relays and a real inverter, HA entity ids, the Android app over Ethernet.
7. **Verified in a Claude cloud session (2026-12-15):** `tools/wdog-test/run.sh` (state machine, hold-off, energize confirmation, link settle, 4-outlet stagger, wrap-around, HTTP routes and JSON checked with Python's JSON parser; 10 deliberately broken copies of the new logic were all caught);
   `esphome config` and `compile --only-generate` for both variants; the validators (missing target, duplicate/flash/strapping pins, interval vs worst-case check time for one and for four outlets, ESP8266 + HTTP, HTTP without password, name length);
   host type checks of the glue (with and without Wi-Fi) and of the HTTP handler against a stand-in of the ESP-IDF web API (negative control: an injected bug is caught); the ESP8266 lwIP ping code against the Arduino core's headers.

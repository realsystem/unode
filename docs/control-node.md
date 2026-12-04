# UNODE control: a universal ESP8266 node (temperature, humidity, gas, relays)

Status: design draft (2026-12-04), nothing built. The goal (owner): one cheap, always-powered node that connects a simple
temperature/humidity sensor, a gas detector and relays, and can be reused for different jobs. Hardware: the owner's ESP8266
NodeMCU boards (3 on hand, `docs/boards.md`). Claims are VERIFIED (owner or a source) or UNVERIFIED (needs a test).
Node id: `unode_ctl_01` (proposed).

## 1. Rules

- Always powered (USB 5 V or a 12 V to 5 V buck) and inside Wi-Fi range. No deep sleep: an ESP8266 cannot wake from deep sleep on a
  pin, and this node does not need to (VERIFIED, `docs/generator-node.md` section 2).
- MQTT with Home Assistant discovery, not the ESPHome native API (repo convention). Firmware: ESPHome, platform `esp8266`, board
  `nodemcuv2`, like `esphome/unode-gen-poc.yaml`.
- **Sensors observe, relays act.** Sensor entities are read-only observations (Autonomy: `docs/autonomy-integration.md`). The relays
  are the only thing on this node that acts. Until an Autonomy grant and gateway exist, they are owner-only: pressed from the HA
  dashboard, never from an automation or an agent. This repeats the rule in `docs/autonomy-integration.md`.
- Relays are **off at power-up, after a reset and when the MQTT link is lost for too long** (section 5). The node never turns
  a relay ON by itself.
- The gas reading is **not a safety device** (section 4).
- Nothing here modifies the monitored equipment unless the owner wires a load to a relay on purpose.

## 2. Hardware

| Part | Notes |
|---|---|
| NodeMCU ESP-12E (ESP8266) | 3.3 V logic, 2.4 GHz Wi-Fi only, one analog input A0 |
| Temperature/humidity: AHT20, BME280 or SHT31 on I2C | Preferred over the DHT11 (low accuracy, slow). AHT20 is the cheapest. UNVERIFIED which the owner has |
| Gas: an MQ-series module (MQ-2 LPG/smoke, MQ-4 methane, MQ-7 or MQ-9 carbon monoxide) | Analog out to A0, optional digital out. Heater needs 5 V, about 150 mA (UNVERIFIED for the module on hand) |
| Relay module, 1 or 2 channels, opto-isolated | Prefer a module with separate relay power (JD-VCC). Most are active-low (relay on when the pin is low) |
| Power | 5 V, at least 1 A if gas heater and relays share the supply |

Pins (NodeMCU labels; keep away from the boot pins, repo gotcha: GPIO0, GPIO2, GPIO15):

| Function | Pin | Why |
|---|---|---|
| I2C SDA / SCL | D2 (GPIO4) / D1 (GPIO5) | the usual ESP8266 I2C pins, no boot role |
| Gas analog | A0 | the NodeMCU divides 3.3 V down to the 1 V ADC (VERIFIED for the common board, UNVERIFIED for the owner's). An MQ module can output up to 5 V: add a divider so A0 never sees more than 3.3 V |
| Gas digital (optional) | D5 (GPIO14) | the module's DO output is 5 V logic: divider |
| Relay 1, relay 2 | D6 (GPIO12), D7 (GPIO13) | not boot-strapping pins, so a relay does not pulse during boot |
| Relay 3 (optional) | D0 (GPIO16) | high at boot, which means off for an active-low module. D0 cannot do interrupts or PWM, fine for a relay |

## 3. Entities (stable names; HA discovery)

| Entity | Type | Source |
|---|---|---|
| Temperature, Humidity | sensor | the I2C sensor, filtered (median of several reads) |
| Gas level | sensor | A0 in volts and a relative percent, **not ppm** (section 4) |
| Gas alert | binary sensor | the gas level above a threshold (`gas_alert_v`) for a few reads; the alerting itself is done by an HA automation from the blueprints (HA owns alerts) |
| Relay 1, Relay 2 | switch | `restore_mode: ALWAYS_OFF`, an inverted output for active-low modules |
| Node status | binary sensor | the broker last-will, like the camper node |
| Wi-Fi signal, Uptime, Restart | diagnostics | as on the camper node |

Tunables go in `substitutions`: `gas_alert_v`, `gas_warmup_s`, `failsafe_off_s`, `max_on_s`.

## 4. Gas detector: what it is and is not

- MQ sensors are a heated metal-oxide element. They need a **burn-in of 24 to 48 h** on first power and 1 to 3 minutes of warm-up
  after each power-up. They drift, respond to many gases (alcohol, hydrogen, smoke, humidity), and need calibration for ppm. Cited
  datasheet values are not in this repo yet (UNVERIFIED; add them when the module is chosen).
- So this node reports a **relative gas level** and a threshold alert. It is a "something changed in the air" indicator. It is **not**
  a carbon-monoxide or propane safety alarm. For safety use a certified alarm (carbon monoxide to UL 2034, propane to UL 1484) and
  treat this node only as an extra remote notice.
- The first job decides the sensor: LPG or propane (MQ-2 is a weak choice, MQ-6 is better matched), methane (MQ-4), carbon
  monoxide (MQ-7 and MQ-9 need a switched heater cycle that this plan does not include).

## 5. Relays: control rules

- **Default off:** off at power-up and after every reset. Check with a meter before any load is connected (test C3).
- **Failsafe off (proposal, needs the owner's decision):** if the MQTT link is down for more than `failsafe_off_s` (default 600 s,
  0 = keep the state), the node turns its relays off. Turning off is the safe direction and is not a decision of the node. The reverse,
  turning on without a command, is never allowed.
- **Maximum on-time (proposal):** `max_on_s` per relay (0 = no limit). When it expires the relay goes off, and HA shows why.
- **Commands only from HA:** the MQTT ACL (`homeassistant/mosquitto/accesscontrollist.example`) must let only the HA user publish
  to the node's relay command topics. The node's own user may read them and publish its states. Test C6.
- **Loads:** start with low voltage (12 V valve, fan, a lamp). Mains is not part of this design: a mains load needs a rated relay, a
  fuse, an enclosure and, where the code requires, an electrician. The relay contact rating (typically 10 A) is not the safe rating for
  every load (inductive loads, motors, are lower).
- **HA side:** the relays are not on the Autonomy allowlist. A dashboard card for the owner, nothing else. No automation presses
  them in this iteration.

## 6. Limits (all UNVERIFIED until tested)

2.4 GHz only (the camper Wi-Fi shows the channel can be crowded), one analog input, about 80 KB of RAM. A power loss stops everything and
the node comes back with the relays off. ESPHome still supports the ESP8266 but with less headroom than the ESP32, so keep the
firmware small (no camera, no BLE, no web server).

## 7. Bench tests

| # | Test | Pass when |
|---|---|---|
| C1 | Temperature and humidity against a reference thermometer, 24 h | within the sensor's stated accuracy; stable |
| C2 | Gas burn-in, then clean-air baseline and a response test (an alcohol swab held near the sensor, no gas is released) | the level rises and falls back; the baseline is steady after warm-up |
| C3 | Relay state at power-up, reset and Wi-Fi loss, with a meter and no load | off every time, no pulse during boot |
| C4 | Command round trip from the HA dashboard, then with HA stopped | the relay follows HA; with HA down it keeps its state until the failsafe |
| C5 | Failsafe: stop the broker | the relays go off after `failsafe_off_s`; they do not come back on by themselves |
| C6 | ACL: another MQTT user publishes to a relay topic (pattern: `tools/mqtt-acl-test.py`) | refused |
| C7 | 7 days on the bench | no reboot loop, link drops recover |

## 8. Open decisions

1. Which temperature/humidity sensor and which gas sensor (and for which gas).
2. How many relays and which first load.
3. The failsafe policy (section 5): off after link loss, maximum on-time.
4. Where the first node goes, and whether the Wi-Fi reaches it.
5. Whether a gas threshold may ever drive an automatic action (the current answer is no, owner-only).

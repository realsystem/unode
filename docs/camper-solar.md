# UNODE camper node (iteration 2): standalone solar charger monitor, plan

A node that lives inside a small truck camper, reads the Renogy Rover 40 charge controller over its Bluetooth
module, and shows the data on the owner's phone **without a Raspberry Pi and without Home Assistant (HA)**.
Later the same node takes other vehicle sensors (see "Later add-ons").

Claims are marked VERIFIED (owner, vendor or cited source) or UNVERIFIED (needs a test).
Status: design decided 2026-11-28. Bench firmware `esphome/unode-camper-poc.yaml` (+ `unode_camper_rover.h`) written.
The board is an ESP32-CAM (camera unused); the owner chose it over ESP8266 + CC2541 (see "Why ESP32").
Bench so far (2026-11-28, VERIFIED): the config compiles with ESPHome 2026.11.0 (ESP-IDF, 66 % of flash), the CRC routine
reproduces the known request bytes `FF 03 01 00 00 22 D1 F1`, the flashed node boots, joins Wi-Fi and serves its web page and
event stream with all entities.
Real Rover read (2026-11-28, VERIFIED, seen on the node page): the node found the BT-1 (name `BT-TH-<8 hex>`, about -60 dBm
at a few metres), connected, and showed battery 13.2 V / 100 %, PV 18.3 V 0.16 A 3 W, charging state MPPT, totals, Rover link ON.
**Not yet done:** comparison of each value with the Renogy app, long-run stability (Wi-Fi + Bluetooth together), hotspot.

## Why ESP32 (not ESP8266 + a BLE module)

BC417 is classic Bluetooth, not BLE, so it cannot talk to the BT-1. A CC2541 (HM-10 type) can be a BLE central, but its
stock firmware talks to one serial characteristic, while the BT-1 needs writes to `FFD1` and notifications from `FFF1`:
UNVERIFIED that any module firmware does that. One ESP32 does BLE and Wi-Fi in a single chip, matches the later
ESP32-C3 move, and needs no UART bridge. Decided by the owner 2026-11-28.

## Owner decisions (VERIFIED, from the owner)

| Topic | Decision |
|---|---|
| Controller | Renogy Rover 40 with the **BT-1** Bluetooth module (phone app already works with it) |
| Power | Camper 12 V, through a fuse and a 12 V to 5 V converter |
| Phone link | Either the node's **own Wi-Fi hotspot** or **joining the camper's Starlink Wi-Fi**. The phone talks to the node either way. The phone app is designed later |
| HA | **Also** report to the home HA (MQTT) when the camper is in range of home Wi-Fi. HA is optional, never required |

## Why this is a different kind of node

The other nodes follow "node, then Wi-Fi/ESP-NOW, then HA does the logging and alerting". The camper node
must work with nothing else running, so it breaks three rules of the farm design. This is intended and only
applies to this node (CLAUDE.md has a matching note):

| Farm rule | Camper node |
|---|---|
| HA does all logging and alerting | The node keeps a short history itself and serves it to the phone |
| MQTT only, no ESPHome native API | The phone interface is the node's own HTTP/event stream (see "Phone interface"); MQTT is used only for the optional home HA link |
| Powered by solar/primary cells, tiny budget | Powered by the camper battery it monitors, so its own draw matters (see "Power") |

Kept from the farm design: monitoring only (no wiring into the controller), stable HA entity names, tunables in
`substitutions`, node id `unode_camper_01`, SNODE/UNODE contract untouched (this node does not use ESP-NOW and does
not need the SNODE receiver).

## Architecture

```
Rover 40 --RJ12--> BT-1 dongle ~~BLE~~> ESP32 (unode_camper_01) ~~Wi-Fi~~> phone app (later)
                                           |                         \--> home HA over MQTT (optional)
                                           +-- 12 V fuse -> 5 V buck (camper battery)
```

- **Board: ESP32 (classic or C3), not ESP8266.** The ESP8266 has no Bluetooth. ESP32 does BLE and Wi-Fi on one
  radio; ESPHome's BLE client is meant to coexist with Wi-Fi at the default scan settings (VERIFIED, comment in
  the cited community config). Throughput and stability with BLE, hotspot and station running together are
  UNVERIFIED: first bench test.
- **No wiring to the controller.** Only the BT-1's own wireless link is used, so the Rover is never modified.
- **BT-1 allows one Bluetooth connection at a time (UNVERIFIED, usual for BLE peripherals).** While the node is
  connected, the Renogy phone app probably cannot connect to the same BT-1. The node's own phone app replaces it.
  Test: connect the node, then try the Renogy app.

## Reading the Rover (BT-1 protocol)

VERIFIED from the cited community project ([mavenius/renogy-bt-esphome](https://github.com/mavenius/renogy-bt-esphome),
tested there with a Rover on a BT module, ESPHome BLE client):

- Write the request to service `FFD0`, characteristic `FFD1`. Notifications come back on service `FFF0`,
  characteristic `FFF1`.
- Request (Modbus RTU, device 255, function 3): read 34 words from register `0x0100`. Poll every 30 s there.
- Answer is 73 bytes or more. Fields (big-endian words, byte offsets in the answer):

| Value | Offset | Scale |
|---|---|---|
| Battery state of charge | 3 | 1 % |
| Battery voltage | 5 | 0.1 V |
| Battery (charge) current | 7 | 0.01 A |
| Controller / battery temperature | 9 / 10 | 1 °C, bit 7 = negative |
| Load voltage / current / power | 11 / 13 / 15 | 0.1 V / 0.01 A / 1 W |
| PV voltage / current / power | 17 / 19 / 21 | 0.1 V / 0.01 A / 1 W |
| Max charge / discharge power today | 33 / 35 | 1 W |
| Charge / discharge Ah today | 37 / 39 | 1 Ah |
| Generation / consumption today | 41 / 43 | 1 Wh |
| Generation total | 59 (4 bytes) | 0.001 kWh |
| Load on/off | byte 67, bit 7 | |
| Charging state | byte 68 | 0 off, 1 activated, 2 MPPT, 3 equalize, 4 boost, 5 float, 6 current limit |

- Same register block is used by the Python reader [cruscio/renogy-bt](https://github.com/cruscio/renogy-bt)
  (Rover/Wanderer series). Not yet checked against the owner's Rover: UNVERIFIED until the bench test.
- Fault and alarm bits (registers near `0x0121`) and the battery type (`0xE004`) are in the Renogy Modbus
  document. They are **not** in the cited config: UNVERIFIED, to be added after reading the Renogy document.
- The same project can switch the load output (Modbus write to `0x010A`). Not in v1: monitoring only. If added,
  off by default, with a confirm step in the phone app.
- The module's Bluetooth address (MAC) is needed once. It is read from a scan, not from the repo. Never commit it.

## Phone interface

The app comes later, so the node must offer an interface that stays stable and works the same on the node's
hotspot and on Starlink Wi-Fi:

- **Same address either way:** mDNS name `unode-camper-01.local` plus a fixed fallback address on the hotspot
  (192.168.4.1 is the usual default ESP hotspot address: UNVERIFIED for ESPHome 2026.11, check on the bench).
- **Interface:** ESPHome `web_server` (HTTP REST `GET /sensor/<id>` and a live event stream), entity ids frozen
  like the HA names. The app is a client of that; a plain browser page works from day one. Whether the ESPHome
  native API is a better fit for the app is open (see Open items).
- **Hotspot and Starlink at once:** ESPHome starts the hotspot only as a fallback when the Wi-Fi client cannot
  connect (UNVERIFIED for 2026.11; to confirm). Planned behavior: join Starlink if it is in range, otherwise
  start the hotspot after a timeout. A switch to force the hotspot is a later option.
- **Security:** hotspot password and web page login come from the private `.env` file (never committed; see "Secrets and building"). Anything the app
  can change (load switch, later) needs its own login.
- **History:** the app asks for it, the node does not need HA. Keep a ring buffer in RAM (for example 5-minute
  samples for 24 h) and daily totals from the controller (generation today, Ah today). Survives only until a
  restart; flash storage of history is a later decision (flash wear, see CLAUDE.md persisted counters rule).

## Home Assistant link (MQTT), both ends

Same transport as the generator node (Mosquitto add-on on the HA Pi, MQTT discovery), so HA needs no new integration.

**Node end** (`esphome/unode-camper-poc.yaml`):
- Joins the home Wi-Fi when in range (list of networks, home first), connects to the broker, publishes discovery and state.
- Topics: `unode/camper_01/<type>/<entity>/state` (retained discovery under `homeassistant/...`), availability on
  `unode/camper_01/status` (`online`, last will `offline`). Keepalive 15 s, so the broker marks the node offline
  about 22 s after it disappears (same rule as the generator node).
- The node never depends on the broker: `reboot_timeout: 0s` for Wi-Fi and MQTT (the ESPHome default reboots after 15 min
  without a connection, which would be wrong in a camper far from home). Away from home the broker is unreachable and
  the node just keeps serving its own page.
- When the Rover stops answering (3 polls), values are set to unknown on the page and sent as `nan` over MQTT; "Rover link"
  turns OFF. How HA shows `nan` is UNVERIFIED (HA end test below).
- Entity names are the stable HA names: "Camper battery voltage", "Camper battery percentage", "Camper charge current",
  "Camper PV power" (and PV voltage/current), "Camper load power" (and voltage/current), "Camper charging state",
  "Camper generation today", "Camper consumption today", "Camper charge Ah today", "Camper generation total",
  "Camper battery temperature", "Camper controller temperature", "Camper load output", "Rover link", "Node status";
  diagnostics: WiFi signal, Uptime, Wi-Fi network, Wi-Fi SSID, IP address.
- A "Camper test data" switch (made-up Rover values through the same parser) was used for the first broker tests and
  then **removed** (2026-11-28) now that the real Rover is read.

**HA end** (`homeassistant/camper.yaml`, a package):
- Entities come from discovery. The package adds an alert-enable switch, a low-battery voltage setting
  (default 12.0 V, UNVERIFIED: set from the real battery) and two alerts: battery low (below the setting for 10 min)
  and "solar controller not reachable" (Rover link OFF for 10 min while the node is online).
- "Node offline" is deliberately **not** an alert: the camper is normally away from home Wi-Fi.
- Notification service is `notify.notify` (change to the phone's service).

**Test results (2026-11-28, ESP32-CAM, home Wi-Fi, broker on the HA Pi, no Rover)**

| Test | Result |
|---|---|
| Node connects, publishes discovery for all entities and `status online` | VERIFIED (read from the broker) |
| (with the since-removed test-data switch on) all values arrive on their state topics within one poll and match the generator (for example battery 12.7 V, PV 18.5 V, state `boost`, Rover link ON) | VERIFIED (broker) |
| (switch off) Rover link OFF after 3 polls (about 20 s), numeric values `nan`, charging state `unknown` | VERIFIED (broker) |
| HA shows the entities under one device "UNODE Camper" with correct units | UNVERIFIED until checked in HA |
| HA handling of `nan`; the two alerts firing | UNVERIFIED until checked in HA |
| Broker marks the node offline after power is pulled (last will) | UNVERIFIED |
## Wi-Fi boot sequence: phone hotspot, then Starlink, then normal (with a report)

Decided 2026-11-28 (owner). Reason: a plain priority list did not make the node join the phone hotspot after a restart
(the owner saw no client on the phone), and ESPHome gives no report of what it found.

- **Every boot** runs three phases, kept across the reboots in between by a counter in flash:
  1. **Phone hotspot only, 3 minutes** (`probe_s: 180`). The node stays the whole time even after it connected, so it shows
     as a client on the phone.
  2. **Starlink only, 3 minutes.**
  3. **Normal list**, ordered home (10), Starlink (5), phone hotspot (1): the node joins home, reconnects to MQTT and HA
     shows the report. Away from home this phase lands on Starlink or the phone.
- A power cycle during a phase repeats that phase. The first 6 minutes after any restart are therefore spent off the home
  network (HA sees the node offline for about 6.5 minutes). This is a diagnostic mode: when the Wi-Fi order is settled,
  the sequence is to be removed.
- **Report** in the existing HA text sensor "Camper phone hotspot test" (kept for continuity), one short line per phase,
  for example `PHONE: connected in 12s, ch4 WPA2/WPA3 -67dBm ip 10.x.x.x | STARLINK: not seen (scan heard 9 networks)`.
  Cases: connected (time, channel, security, signal, address), failed (tries, not found, rejected, last reason code,
  "seen by scan"), no attempt (seen by an own Wi-Fi scan at 15, 60 and 120 s, or not seen with the number of networks
  heard). An HA notification repeats it (`homeassistant/camper.yaml`).
- Earlier, with a temporary switch, the node joined the phone hotspot in 12 s (channel 4, WPA2/WPA3-PSK, -67 dBm) and
  returned on its own (VERIFIED from the broker, 2026-11-28). A first run with the hotspot not reachable ended
  `did not connect`, cause not established.
- UNVERIFIED: that the hotspot `UNODE-Camper` starts when no network can be joined; the sequence itself (new code).

## Secrets and building

Secrets are not in the repo and not in ESPHome's `secrets.yaml`. The camper YAML reads them with `!env_var`, and
`tools/camper-build.py` loads one private `.env` file (default `../home_automation/.env`, or `UNODE_ENV_FILE`) and passes only
the 14 keys this node needs to ESPHome: `python tools/camper-build.py check | compile | upload [host] | run [host]`.
Values are never printed. The `.env` file also holds secrets for other projects; they are not read.

## MQTT access control (own user, own topics)

Why: the node's firmware contains its MQTT password (anyone with physical access can read the ESP32's flash, UNVERIFIED here,
but usual for ESP32 without flash encryption). With the shared broker user, a stolen node
could read and write every topic on the Pi. With an ACL it can only touch its own.

- Files: `homeassistant/mosquitto/accesscontrollist.example` (rules) and the two-file setup of the official Mosquitto app
  ([docs](https://github.com/home-assistant/addons/blob/master/mosquitto/DOCS.md)): `/share/mosquitto/acl.conf` with
  `acl_file /share/mosquitto/accesscontrollist`, the rules file next to it, and `customize: {active: true, folder: mosquitto}`.
- Camper user `unode_camper`: read/write `unode/camper_01/#`, write its own discovery `homeassistant/+/unode-camper-01/+/config`,
  read `homeassistant/status`. Nothing else. `addons` and `homeassistant` stay unrestricted (required by HA).
- **Danger:** with an ACL active, every MQTT user not listed gets no access. List all existing clients first.
- Rollout, in this order (so nothing breaks half-way):
  1. Mosquitto app configuration: add a local login `unode_camper` with a new password (`logins:`), restart the app.
  2. Put that user and password in `.env` as `mqtt_user` / `mqtt_password`; `python tools/camper-build.py run`; check the node
     reconnects (HA shows it online). The ACL is not active yet, so this step is safe.
  3. Create the two files in `/share/mosquitto/` (add all other existing users to the rules file), enable `customize`, restart the app.
  4. `python tools/mqtt-acl-test.py` must print `RESULT: as expected`; check HA still shows the entities and the generator node.
- Baseline before any ACL (VERIFIED 2026-11-28, with the shared user): the test shows 5 of 9 checks `ALLOWED` that must be denied,
  so the test detects the missing ACL. The ACL itself is UNVERIFIED until step 4.

## Power (UNVERIFIED arithmetic)

- An ESP32 with Wi-Fi hotspot and BLE client draws roughly 100 to 150 mA at 5 V (about 0.5 to 0.75 W).
  Through a buck converter at 85 % that is about 0.6 to 0.9 W from the 12 V battery, about 1.2 to 1.8 Ah/day.
- On a small camper battery that is noticeable if the camper sits unused for weeks. Options for later:
  Wi-Fi power-save when no phone is connected, polling every 30 to 60 s, or a low-voltage cut-off
  (turn the node off below about 11.8 V; number to be set from the battery chemistry, UNVERIFIED).
- The node must tolerate vehicle 12 V: 5 V buck rated for at least 24 V input (load-dump spikes), a fuse near the
  battery, and a reverse-polarity diode. Battery chemistry and capacity: owner to say.

## Steps

1. **Bench: read the Rover.** ESP32 devkit on USB, ESPHome config based on the cited project, log the raw answer in
   the camper next to the Rover. Compare each value with the Renogy phone app. Record the BT-1 address.
2. **Bench: Wi-Fi + BLE together.** Phone on the hotspot while the node reads the Rover every 5 s. Check dropped
   reads and web page latency. Then the same on Starlink Wi-Fi.
3. **Firmware:** `esphome/unode-camper-poc.yaml` with the values above, stable entity ids, MQTT as optional.
4. **Fault bits and battery type** from the Renogy Modbus document.
5. **Install:** fused 12 V feed, 5 V buck, small box, antenna position away from the metal roof if possible.
6. **Phone app** (separate design).

## Later add-ons (not designed yet)

Second battery or chassis voltage (ADC with a resistor divider), fridge or cabin temperature, door switch,
tilt/shock sensor, GPS, a relay for a load. Each one gets its own entry here when the owner picks it. Anything that
connects to the vehicle's wiring (OBD-II, CAN) is read-only unless the owner decides otherwise.

## Open items

- Rover 40 firmware version and whether the BT-1 is the original one: ask the owner to look at the Renogy app.
- Battery type (lead-acid, AGM, LiFePO4) and size: sets cut-off voltage and the "low battery" alert level.
- Phone interface choice: ESPHome `web_server` stream vs ESPHome native API for the future app.
- Hotspot plus Starlink behavior, and which network wins at home (see above).
- Where the node sits in the camper (BLE range to the Rover, Wi-Fi coverage).

# UNODE camper node (iteration 2): design and status

A node that lives inside a small truck camper. Its main job is to read the Renogy Rover 40 solar charge controller over
its Bluetooth module and show the data on the owner's phone **without a Raspberry Pi and without Home Assistant (HA)**.
It also reports the cabin temperature and humidity (DHT11), takes photos and saves daily stats to an SD card, and reports to
the home HA over MQTT when it is in range. Later it takes other vehicle sensors (see "Later add-ons").
(The home's own solar system, the Enphase microinverters, is a different thing and lives in the `home_automation` repo.)

## Docs for the camper node

| Doc | What it covers |
|---|---|
| this file | design, decisions and status of the node: Rover protocol, phone interface, MQTT link, Wi-Fi, power, DHT11, SD card |
| `docs/poc-camper.md` | bench guide: parts, wiring, build and flash (the IO0 wire), LED meanings, what a healthy log looks like, troubleshooting |
| `docs/camper-wiring.svg` (`.png`) | wiring drawing: ESP32-CAM, DHT11, 5 V supply, USB-serial adapter, flash wire |
| `homeassistant/README.md` | the Home Assistant side: dashboard (two views), photo camera, node-offline alerts, the unique-id problem |
| `homeassistant/packages/camper.yaml`, `homeassistant/mosquitto/accesscontrollist.example` | HA settings and alerts; MQTT access rules for the node |
| `android/README.md` | the phone app that finds the node and shows its status |
| `docs/autonomy-integration.md` | how the nodes fit the Autonomy platform (independent sensors) |

Claims are marked VERIFIED (owner, vendor or cited source) or UNVERIFIED (needs a test).
Status: design decided 2026-11-28. Bench firmware `esphome/unode-camper-poc.yaml` (+ `unode_camper_rover.h`) written.
Bench state as of 2026-12-02 (crash and watchdog fixes, the open Wi-Fi link problem): see `docs/poc-camper.md`, "Known problems".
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
| Controller / battery temperature | 9 / 10 | 1 Â°C, bit 7 = negative |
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
- **Phone app:** the UNODE Monitor Android app lives in `android/` of this repo; it uses the `/status` endpoint below.
- **`/status` for the phone app (VERIFIED 2026-11-28, flashed):** `GET http://<node>/status` returns
  `{"device":"unode-camper-01","status":"online","uptime":<seconds>}` (HTTP 200, `application/json`) with **no password**, because the
  UNODE Monitor app sends none. It comes from the local ESPHome component `esphome/components/unode_status` (ESP32 only, registered
  without the web_server auth on purpose; it exposes only name, online and uptime). Everything else on the web server still answers
  401 without the password, and `POST /status` is 404. The node advertises `_http._tcp` on port 80 as `unode-camper-01`, which is what
  the app's mDNS browse sees. Answer time from the PC: about 100-200 ms.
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
  diagnostics: WiFi signal, Uptime, Wi-Fi SSID, IP address.
- A "Camper test data" switch (made-up Rover values through the same parser) was used for the first broker tests and
  then **removed** (2026-11-28) now that the real Rover is read.

**HA end** (`homeassistant/packages/camper.yaml`, a package built from the reusable blueprints in `homeassistant/blueprints/`; see `homeassistant/README.md`):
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
## Wi-Fi: phone hotspot, then Starlink, then home; SOS on the LED; hostname

Decided 2026-11-28 (owner), replacing a first idea (a timed boot sequence with a report, removed).

- **Rule:** join whichever of the three networks is available, highest priority first: phone hotspot (10), the camper's Starlink (5),
  home (1). Names and passwords are in the private `.env`. A network that is not in range is skipped. Away from home the broker
  is unreachable and MQTT simply waits.
- **MQTT discovery is off by default** (VERIFIED on the bench 2026-12-01): with discovery on, the task watchdog reset the chip 4-9 s after every successful MQTT connect (also on the morning's firmware plus only the crash fix, and with the MQTT log topic off). With it off the node stayed up 7+ min with MQTT connected, over a Wi-Fi link that lost 15-47 % of pings and dropped the broker connection every minute or two. The retained discovery messages already on the broker keep the entities alive in HA. To publish them again (new HA install, broker lost its data) set `mqtt_discovery: "true"` in the YAML and flash once. The root cause (probably blocking publishes over a lossy link) is not found; the weak link itself (power, antenna or board) is not fixed.
- **Status blink** (owner request 2026-12-01, VERIFIED on the bench: the owner saw it): the red LED (GPIO33) gives one short blink (100 ms) every 5 s while a Wi-Fi network is joined. No blink and no SOS means the node is off or hung. (Before this, the LED blinked once per Rover reading; that was removed so the two signals cannot be confused.)
- **SOS:** if none of the three can be joined for 45 s, the red LED (GPIO33) sends SOS in Morse (... --- ...), repeated until a
  network is joined. After a while the node also starts its own hotspot `UNODE-Camper` (UNVERIFIED for this build).
- **What was seen** (VERIFIED, owner and broker, 2026-11-28): the node joined the phone hotspot in 12 s (channel 4, WPA2/WPA3-PSK,
  -67 dBm), and in a later run showed as a client on both the phone hotspot and Starlink, with its web page reachable by IP.
- **Lesson from the removed boot sequence** (VERIFIED: it was flashed and the node never rejoined home): after the last phase the node did
  not come back to the home Wi-Fi even with the phone hotspot and Starlink off. The cause was not found, so the sequence code was
  removed instead of fixed. Whether the plain priority list prefers priority over signal strength when several networks are in
  range is UNVERIFIED.
- **Hostname:** the node's name is `unode-camper-01` (ESPHome uses it as the DHCP hostname and announces it with mDNS).
  VERIFIED 2026-11-28: from the Windows PC on the home Wi-Fi, both `unode-camper-01.local` and `unode-camper-01` resolve.
  VERIFIED (owner): on the **phone** (on its own hotspot, the node joined to it) `http://unode-camper-01.local` did **not** open;
  the IP address did. So on the phone, use the IP address (shown in the HA sensor "IP address" and, while on the phone
  hotspot, in the phone's hotspot client list). Not tested: Starlink. Likely cause (UNVERIFIED): Android browsers do not
  resolve `.local` names. The future phone app can find the node itself (Android service discovery) instead of using a name.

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

## Cabin temperature and humidity (DHT11)

Implemented in `esphome/unode-camper-poc.yaml` (compiles; VERIFIED on the bench 2026-12-01: cabin temperature and humidity readings appeared in HA with this wiring).
- Wiring drawing (ESP32-CAM, DHT11, 5 V supply, USB-serial adapter, flash wire): `docs/camper-wiring.svg` (PNG copy `docs/camper-wiring.png`). The pin rows follow the usual AI-Thinker layout; check them against your board's silk-screen.
- Wiring: data to GPIO13 (free on the ESP32-CAM, not a boot-strapping pin), VCC to 3V3, GND to GND; a bare 3-pin part
  needs a 4.7-10 k pull-up from data to 3V3 (breakout boards have one).
- HA entities (MQTT discovery): "Camper cabin temperature", "Camper cabin humidity"; read every 30 s, `expire_after: 120s`
  so a dead sensor shows unavailable.
- DHT11 limits (datasheet): 0-50 C (+-2 C), 20-80 %RH (+-5 %). It reads nothing below 0 C, so it is no use for freezing
  checks; a DHT22 or DS18B20 would be the upgrade (same pin idea, one YAML change).

## SD card, daily stats and photo

Implemented in `esphome/components/unode_sd` (local component) and `unode-camper-poc.yaml`. VERIFIED on the bench
2026-11-29 (AI-Thinker ESP32-CAM, 16 GB card): mount, stats row, photo, download over Wi-Fi, HA camera, phone app tests.
- **Card:** on-board slot in SDMMC 1-bit mode (CLK GPIO14, CMD GPIO15, D0 GPIO2). FAT32, up to 32 GB. Long file names are
  enabled in the sdkconfig. Sub-folders could not be created on the test card, so files sit in the card root:
  `stats.csv`, `photo_<YYYYMMDD_HHMMSS>.jpg`, `last.txt` (name of the newest photo). Remove the card to flash over USB
  (it holds GPIO2 high); flashing over Wi-Fi is unaffected.
- **Daily stats:** at 23:55 local time (SNTP, `timezone` substitution) one CSV row: battery V, charge %, generation Wh,
  consumption Wh, charge Ah, cabin temperature and humidity, Wi-Fi dBm. Empty cell = Rover not answering. The button
  "Save stats now" writes a row immediately.
- **Photo:** button "Take photo" (HA, `/camper` page, phone app). 1280x1024 JPEG (~40 KB), the first 3 frames are dropped so
  exposure settles. The camera is idle between photos (`idle_framerate: 0 fps`).
- **Node endpoints (all behind the web_server login except `/status`):** `GET /camper` (page: temperature, humidity, photo
  button, last photo, last stats), `GET /camper.json`, `POST /camper/photo`, `GET /sd/latest.jpg`, `GET /sd/stats.csv`.
- **HA:** MQTT entities "Take photo", "Save stats now", "Camper last daily stats", "Camper last photo", "SD card"; the
  photo itself is a Generic Camera (still image URL `http://unode-camper-01.local/sd/latest.jpg`, digest login), see
  `homeassistant/README.md`.
- **Phone app:** a Camper card (temperature, humidity, Take photo, last photo, last stats). It needs the node login, stored
  on the phone with the password encrypted by the Android Keystore. The app answers the digest challenge, so the password
  is never sent.
- **Memory (important):** camera + SD + BLE + Wi-Fi do not fit in internal RAM; with the default settings a photo download
  stalled and MQTT dropped. Fixed with `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` (Wi-Fi/lwip buffers in PSRAM) and
  `power_save_mode: none` (the node is always on 12 V). `psram:` is therefore required, so GPIO16 (PSRAM chip select) is not
  usable.
- **MQ-6 gas sensor: not implemented.** No safe free pin on the ESP32-CAM (ADC2 pins do not work with Wi-Fi, GPIO12 is a
  boot-strapping pin, GPIO4 drives the flash LED, GPIO16 is the PSRAM chip select). An ADS1115 on the camera I2C bus
  (GPIO26/27) would be the way if it comes back; it is not a certified gas alarm either way.

## Later add-ons (not designed yet)

Second battery or chassis voltage (ADC with a resistor divider), fridge temperature, door switch,
tilt/shock sensor, GPS, a relay for a load. Each one gets its own entry here when the owner picks it. Anything that
connects to the vehicle's wiring (OBD-II, CAN) is read-only unless the owner decides otherwise.

## Open items

- Rover 40 firmware version and whether the BT-1 is the original one: ask the owner to look at the Renogy app.
- Battery type (lead-acid, AGM, LiFePO4) and size: sets cut-off voltage and the "low battery" alert level.
- Phone interface choice: ESPHome `web_server` stream vs ESPHome native API for the future app.
- Hotspot plus Starlink behavior, and which network wins at home (see above).
- Where the node sits in the camper (BLE range to the Rover, Wi-Fi coverage).

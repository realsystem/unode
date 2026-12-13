# Generator shed: propane tanks on the generator node (design proposal)

Extends the generator node `unode_gen_01` (`docs/generator-node.md`) so that the one ESP32-C3 in the shed watches the generator
**and** the shed's two 40 lb propane tanks, plus an optional shed temperature. Status (2026-12-12): **design only**. Nothing here is built
or tested; every claim that is not an owner fact is a proposal and UNVERIFIED until the tests in section 9 pass.

## 1. Facts (VERIFIED, owner)

- The generator shed has two 40 lb propane tanks.
- Each tank has a Mopeka Pro Check sensor (Bluetooth Low Energy, CR2032 cell).
- The trailer's own tanks are already in Home Assistant through the Pi's Bluetooth; the shed tanks are not.
- The generator node is battery only (3x L91 lithium AA, no charging), sleeps, and reaches HA only through ESP-NOW and the UNODE receiver
  (`docs/data-path.md`). It has no Wi-Fi and no HA connection of its own.

## 2. Why not a Bluetooth proxy

An ESPHome `bluetooth_proxy` must stay awake and needs Wi-Fi and the native API (UNVERIFIED: ESPHome docs, to confirm). The generator node is
asleep almost all the time, has no Wi-Fi, and the repo rule is MQTT, not the native API. A proxy would need a separate always-on board in the
shed with its own power. Instead the node reads the tanks itself, which needs no extra board and no power at the shed.

## 3. Design

On each timer heartbeat (6 h while the generator is off, 30 min while it runs, decisions 5 and 9) and, proposed, on each start/stop wake:

1. Wake as today, read the starter battery and the pack.
2. Start a **passive** BLE scan (`esp32_ble_tracker`, scan on demand, `active: false`) with the ESPHome `mopeka_pro_check` platform,
   `tank_type: 40LB_V`, one entry per tank MAC.
3. Stop the scan as soon as both tanks have been heard, or after a time limit (proposed 10 s, tune on the bench).
4. Read the shed temperature (optional DS18B20, powered only while awake).
5. Stop BLE, start ESP-NOW, send the generator report `0x10` (unchanged), then the new shed-tanks report `0x12`.
6. Wait for the reply `0x90`, sleep.

BLE and ESP-NOW share the one radio, so they run one after the other, never together. The watchdog limit (25 s awake) must grow by the scan
limit (proposed 35 s); a start or stop event is still sent first if the scan is skipped on an edge wake (open question 2).

Mopeka values per tank (from the ESPHome `mopeka_pro_check` platform): level (%), distance (mm), sensor temperature (°C), CR2032 battery
level (%), signal quality, ignored reads. The platform's level calibration is for propane only (UNVERIFIED for these tanks; check against
a weighed tank).

## 4. Pins (XIAO ESP32C3, proposal)

| Pin | Use |
|---|---|
| D1 / GPIO3 | 5 V sense and wake (unchanged) |
| D2 / GPIO4, D3 / GPIO5 | starter ADC and divider enable (unchanged) |
| D0 / GPIO2, D4 / GPIO6 | pack ADC and divider enable (unchanged) |
| **D5 / GPIO7** | DS18B20 data, 4.7 kΩ pull-up to the switched 3.3 V (new, optional) |
| **D10 / GPIO10** | DS18B20 power, switched by the GPIO (new, optional) |
| D8 / GPIO8, D9 / GPIO9 | left free: strapping pins, GPIO9 is the BOOT button |
| D6 / GPIO21, D7 / GPIO20 | spare (UART) |

The tanks need no pins: only the radio and the board's external antenna, which also helps reception through the shed wall.
Owner has a 5-pack of waterproof DS18B20 probes (from the shopping list; confirm before building).

## 5. Packet `0x12`, shed tanks (proposal; also in `docs/snode-compat.md` and the SNODE copy, which change together)

Node to receiver, little-endian, 26 bytes:

| Byte | Field |
|---|---|
| 0 | type `0x12` |
| 1 | version 1 |
| 2 | purpose code, ASCII `G` |
| 3 | node number (1-99) |
| 4-5 | sequence number: the same number as the `0x10` report of the same wake |
| 6-9 | node clock, UTC epoch (0 = not valid) |
| 10 | flags: bit 0 tank 1 heard, bit 1 tank 2 heard, bit 2 shed temperature valid, bit 3 scan stopped by the time limit |
| 11 | scan time, in 0.1 s |
| 12-17 | tank 1: level % (`0xFF` = not heard), sensor temperature °C as int8 (`0x7F` = none), battery % (`0xFF` = none), signal quality code, distance mm (2 bytes) |
| 18-23 | tank 2: same layout |
| 24-25 | shed temperature, 0.01 °C as int16 (`0x7FFF` = none) |

Rules:
- **Never resent from the backlog** (like the pump report `0x11`): a missed tank report is dropped, so an old level is never replayed. The next
  heartbeat brings a fresh one.
- No reply of its own: the `0x90` reply to the `0x10` report of the same wake is enough.
- The signal-quality code mapping to the ESPHome sensor is UNVERIFIED (check the platform source before coding).

## 6. Receiver changes (needed)

The receiver accepts only the types it knows and drops the rest without counting (`unode_rx.h`, `handle()`: `if (d[0] != 0x10) return 0;`;
VERIFIED by reading the code, 2026-12-12). Without a change, `0x12` never reaches HA. A longer `0x10` would not avoid this, because the
receiver accepts only the exact length of a known version. The change is an addition:

- `handle_tanks()` next to `handle_snode()`: type `0x12`, version 1, exactly 26 bytes, purpose `G`, source MAC `gen_mac` and the node
  number; anything else of type `0x12` is counted as "Packets rejected".
- MQTT: JSON on `unode/gen_01/tanks` (not retained) and state topics; discovery for the new entities on the existing device **UNODE Generator 01**.
- The tank entities expire after `expire_s` (6.5 h) and depend on the receiver's status topic, like the generator entities (fresh or unavailable).
- **Unchanged:** `0x10` decoding, the `0x90` reply, SNODE handling, all existing entity names.

Flashing order does not matter: an old receiver ignores `0x12` (the generator keeps working, tanks missing); a new receiver with an old node
never gets `0x12` (tank entities stay unavailable). The receiver is on USB power in the trailer, so it can be flashed over USB or OTA.

## 7. Home Assistant entities (proposal)

Device **UNODE Generator 01**. Names follow the existing `unode_gen_01_*` pattern; `n` = 1 or 2:

| Entity | Name |
|---|---|
| `sensor.unode_gen_01_tank_n_level` | Shed propane tank n (%) |
| `sensor.unode_gen_01_tank_n_temperature` | Shed propane tank n temperature |
| `sensor.unode_gen_01_tank_n_battery` | Shed propane tank n sensor battery |
| `sensor.unode_gen_01_tank_n_quality` | Shed propane tank n signal quality |
| `sensor.unode_gen_01_shed_temperature` | Shed temperature (only if the DS18B20 is fitted) |

Alerts (blueprint `sensor_low`): tank level low, Mopeka battery low; proposed "propane low while the generator runs" if the tanks feed the
generator (open question 1). Thresholds are owner decisions.

## 8. Power and build (UNVERIFIED, to measure)

| Item | Per day |
|---|---|
| Current design (decision 9) | about 1.4 mAh |
| BLE scan at about 80 mA for 5-10 s, 4 heartbeats while off | about 0.4-0.9 mAh |
| Same, about 8 extra heartbeats per 4 h run | about 0.9-1.8 mAh |
| **Total** | **about 2.3-4 mAh, about 2-3 years on 3x L91** (today: about 5 years) |

The scan current and how often a Pro Check broadcasts decide the real figure; stopping as soon as both tanks are heard is the main saving.
Scanning only while running plus once a day brings it back near 4 years (open question 2).

Build: keep `framework: esp-idf` (already set) and do not disable Bluetooth sdkconfig options. BLE and ESP-NOW in one image is large; the
node is flashed over USB only, so the partition table may drop the OTA slot if the image does not fit 4 MB (UNVERIFIED until compile).

## 9. Tests

| # | Test | Result |
|---|---|---|
| T1 | `esphome config` and `compile` of the node with BLE + `mopeka_pro_check`; image size and partition | UNVERIFIED |
| T2 | Bench: both Pro Checks heard by a passive scan; time to hear both; how often each broadcasts | UNVERIFIED |
| T3 | Scan current and awake time per wake, measured | UNVERIFIED |
| T4 | BLE stop then ESP-NOW: `0x10` and `0x12` acknowledged, `0x90` received, on several wakes | UNVERIFIED |
| T5 | Receiver: `0x12` accepted, JSON and entities in HA; wrong length or MAC rejected and counted | UNVERIFIED |
| T6 | Levels match a weighed tank (empty, half, full) | UNVERIFIED |
| T7 | Tank entities go unavailable after `expire_s` when the node or one tank is silent | UNVERIFIED |
| T8 | In the shed: both tanks heard through the box and the tank metal; cold-weather scan | UNVERIFIED |

## 10. Limits

- Tank levels refresh only at the heartbeat: every 6 h with the generator off, every 30 min while it runs. Not in HA's own Mopeka integration.
- Still no "engine running, AC tripped" detection (decision 4).
- The node now depends on two more battery devices (the Mopeka CR2032 cells); a dead tank sensor shows as "not heard", not as a level.

## 11. Open questions for the owner

1. Do these two tanks feed the generator (propane)? If yes, add "propane low while running".
2. Is about 2-3 years per AA set acceptable, or scan only while running plus once a day (about 4 years)? Scan on start/stop wakes too?
3. Fit the shed temperature sensor (DS18B20)?
4. Alert thresholds: tank level low, Mopeka battery low.

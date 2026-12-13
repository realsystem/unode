# UNODE generator node: design (iteration 1 POC, iteration 2 battery node)

A node that watches a farm generator: is it running, how many hours has it run, how healthy is the starter battery, and is the node itself alive.
It only observes. It never starts, stops or controls the generator, and it never changes the equipment (external ports only).

Claims are marked **VERIFIED** (owner, a bench test, or a cited source) or **UNVERIFIED** (needs a test or the owner's confirmation).
Everything in sections 4 to 13 that is not an owner decision is a **proposal** and therefore UNVERIFIED until the tests in section 13 pass.
Site details (location, visit dates) are deliberately not written in this repo.

Status (2026-12-04): iteration 1 (ESP8266 POC on USB power) was built and tested on the bench; its Home Assistant entities were removed on
2026-12-04 and the node is kept as a spare. Iteration 2 (battery only, deep sleep, ESP-NOW) now has **firmware on a bench XIAO ESP32C3**
(`esphome/unode-gen-c3.yaml`) and a **receiver** (`esphome/unode-receiver.yaml`, `docs/receiver.md`). On the desk, powered by USB with no
dividers wired: the node wakes on its timer, sends report `0x10`, the receiver acknowledges it and replies `0x90`, the node's clock is set,
and the values appear in Home Assistant (VERIFIED, bench, 2026-12-04). Not yet verified: the 5 V pin wake, the flap guard, the run counters
on a real start and stop, the starter and pack readings, battery life, and anything in the field. See "Verified so far" in section 13.

## Docs for the generator node

| Doc | What it covers |
|---|---|
| this file | the design: requirements, signals, hardware, power budget, firmware logic, packets, Home Assistant mapping, tests, open decisions |
| `docs/poc-generator.md` | iteration 1 setup guide: wiring, flashing, calibration, alerts |
| `esphome/unode-gen-poc.yaml` | iteration 1 firmware (ESP8266) |
| `esphome/unode-gen-c3.yaml`, `esphome/unode_gen_node.h` | iteration 2 firmware (ESP32-C3, deep sleep, ESP-NOW); bench timings are set with `-s` on the command line |
| `esphome/unode-gen-c3-bench.yaml`, `esphome/unode-gen-c3-bench-ha.yaml` | Part B wake-logic test firmware (USB log; and the same with Wi-Fi/MQTT to HA) |
| `docs/shed-tanks.md` | proposal: the same node also reads the shed's two Mopeka Pro Check propane tanks (passive BLE scan on each heartbeat) and an optional shed temperature, new packet `0x12` |
| `docs/receiver.md` | the UNODE receiver (ESP32-C3): what it does, how to build it, what is verified |
| `docs/network.svg` | picture of the verified path: generator node, ESP-NOW, receiver, MQTT, Home Assistant |
| `docs/snode-compat.md` | the SNODE contract: packet types `0x10-0x1F` / `0x90-0x9F`, MQTT topics (`docs/data-path.md`), power terms, what is reused from SNODE |
| `docs/autonomy-integration.md` | what the Autonomy platform may read from the node (allowlist, fresh-or-invalid rule) |
| `homeassistant/README.md`, `homeassistant/dashboards/unode.json` | the Home Assistant side and the `/unode-hub` UNODE dashboard (receiver and generator node); blueprints `binary_off_for` and `sensor_low` |

## 1. Rules this node follows (VERIFIED, owner decisions and repo conventions)

- Monitoring only. Control is optional, only through a relay module, and out of scope here (section 15).
- Never modify the generator: use its external ports only. The starter-battery connector is **sense only, never a power source**.
- Node id `unode_gen_01` (pattern `unode_<purpose>_<nn>`).
- Power variant **battery only** (owner, 2026-11-25): primary lithium AA cells, no charging. It wakes on the generator's USB/AC 5 V change and on a timer that also reads the starter battery.
- Stay compatible with SNODE: ESP-NOW to the shared receiver (the UNODE receiver, `docs/data-path.md`), UNODE packet types `0x10-0x1F` and `0x90-0x9F`; HA gets MQTT topics, not events.
- Stay independent for Autonomy: the node never signs, never joins a mesh, never acts. Readings are **fresh or marked unavailable**, never replayed.
- Nothing may depend on the internet (it sleeps for part of the day at the site).
- Keep the Home Assistant names stable: "Generator running", "Generator run hours", "Node status".
- Run unattended for long periods, through winter; state operating limits (section 12).

## 2. Iteration 1: the ESP8266 POC (what exists)

| Item | State |
|---|---|
| Board and sensor | ESP-12E devkit (ESP8266 NodeMCU) + SW-420 vibration module on D7/GPIO13; optional 5 V sense on D5/GPIO14 through a 10 kΩ / 20 kΩ divider. Board and SW-420 bench test 2026-11-23: VERIFIED |
| Power | USB power bank or charger, no deep sleep, Wi-Fi fully awake. **An ESP8266 cannot wake from deep sleep on a pin** (timer wake only, with GPIO16 wired to RST), so event alerts need it awake: this is why iteration 2 moves to an ESP32-C3 (VERIFIED, ESPHome limitation recorded in `CLAUDE.md`) |
| Detection | vibration pulses per minute (10 s windows) above `run_threshold` (default 5, UNVERIFIED, set from field data). "Generator running" turns ON after 20 s of continuous vibration and OFF after 60 s without any (hysteresis in a lambda; chained `delayed_on`/`delayed_off` filters glitch) |
| Run hours | minutes counted while running, persisted in flash (written at most every 10 min); survives reboots |
| Transport | Wi-Fi + MQTT to the Mosquitto broker on the Home Assistant Pi, discovery on, broker last-will gives "Node status" |
| HA entities | Vibration pulses per minute, Vibration raw, Generator running, Generator run hours, WiFi signal, Uptime, Node status, Restart (device "UNODE Generator POC") |
| Dashboard | the iteration 1 entities were removed from the owner's HA on 2026-12-04; the generator now appears in the UNODE dashboard `/unode-hub` (`homeassistant/dashboards/unode.json`) |
| Known gaps | thresholds and alert delays UNVERIFIED (no field run yet); the entity unique ids are still the old ESPHome style (`ESP` + type + name), which collided with the camper node: convert with `discovery_unique_id_generator: mac` (and remove the old registry entries first) when the node is next flashed; the optional 5 V sense block in the YAML is commented out |

## 3. Requirements for iteration 2

| # | Requirement | Source |
|---|---|---|
| R1 | Detect start and stop of the generator within about a minute and report it | owner |
| R2 | Count run hours across stops, reboots and battery swaps | iteration 1 behavior |
| R3 | Report the starter battery voltage (sense only) | owner |
| R4 | Report the node's own pack voltage and health; "node offline" alert | owner, repo convention |
| R5 | Battery only (3x lithium AA, no charging), at least about 5 years per set (target) | owner, SNODE compat |
| R6 | Work at the design minimum temperature (-27 °C, proxy; UNVERIFIED for the site) | SNODE shared constraints |
| R7 | ESP-NOW to the SNODE receiver with channel follow; no Wi-Fi association | owner |
| R8 | Fresh-or-invalid readings; stable HA names; no keys on the node | Autonomy note |
| R9 | No installation work beyond clamps, a USB tap and two battery sense wires | repo convention |

## 4. Architecture

```
 generator USB 5 V --(divider)--> GPIO3 (wake pin, level wake)          3x L91 AA --[P-FET]--> pack
 starter battery --(fuse, series R, switched divider)--> GPIO4 (ADC)           |
                                                                    ESP32-C3 board (XIAO on the bench)
   deep sleep ~ all the time                                                   |  ESP-NOW (channel follow)
   wakes: 5 V edge, 6 h timer, power-on                                        v
                                                                  UNODE receiver at the trailer (ESP32-C3)
                                                                               |  MQTT (unode/gen_01/...)
                                                                               v
                                                              Home Assistant: package -> entities -> alerts
```

The node sleeps almost all of the time and wakes only on a start or stop edge, on a heartbeat timer, or at power-on. It never joins Wi-Fi.

## 5. Signals and how "running" is decided

| Signal | Meaning | Use in iteration 2 |
|---|---|---|
| Generator USB 5 V present (GPIO3, level wake) | the generator is producing power | **primary** start/stop signal (owner decision G1). UNVERIFIED that this USB output is live only while the engine runs: check on the real unit |
| Vibration (SW-420) | the engine shakes | iteration 1 only. A SW-420 module draws a few mA continuously (UNVERIFIED, measure): far too much for a 3-cell budget, so it is **not** in the iteration 2 node (decision 4) |
| Starter battery voltage (ADC) | health of the battery that cranks the engine | read at every wake; rest voltage is meaningful only when the engine is off |
| Pack voltage (ADC) | the node's own batteries | read at every wake |

Debounce: after an edge wake the node waits 2 s and reads the pin again (iteration 1 used the same 2 s filter). If the level changed back it is a glitch: it re-arms the wake and sleeps without reporting.

## 6. Hardware (proposal, UNVERIFIED until built)

Reused from the SNODE variant B design (`snode` repo `docs/08-node-design.md`, design log D6, D23):

| Block | Part idea | Notes |
|---|---|---|
| MCU | ESP32-C3. Bench: Seeed XIAO ESP32C3 (u.FL antenna). Field board: open (SNODE D44) | ESP32-C3 deep-sleep wake on a GPIO works on GPIO0-GPIO5 only (UNVERIFIED: from the ESP-IDF documentation, confirm on the bench); the board's sleep current is dominated by its regulator and LED (UNVERIFIED, measure) |
| Pack | 3x Energizer L91 lithium AA in series (3.6-5.4 V), P-FET reverse-polarity protection | rated -40 to 60 °C |
| 5 V sense | divider **220 kΩ over 330 kΩ** to GPIO3 (about 3.0 V at 5 V in, about 9 µA while the generator runs) | the iteration 1 divider (10 kΩ / 20 kΩ) draws about 167 µA whenever 5 V is present: fine on USB power, too much for a battery (about 0.67 mAh/day for a 4 h run). Values are a proposal; keep the pin below 3.3 V at the highest 5 V the generator can output |
| Starter-battery sense | fuse or PTC at the battery, series resistor, TVS to ground, **divider switched by a GPIO N-FET** so it draws nothing while asleep, to GPIO4 (ADC1) | a 12 V lead-acid battery reads 12.0-14.8 V; ratio about 1:5 keeps the ADC below about 3 V. Automotive surges on the sense line need the TVS (UNVERIFIED part choice) |
| Pack sense | divider through a switched path (as SNODE: read only while awake) to a third ADC pin | |
| Antenna | short u.FL or PCB antenna, near-invisible; receiver has the tall antenna | SNODE rule: no masts in the field |
| Enclosure | small sealed box on or beside the generator, off the ground | exhaust and muffler kept away |
| Wires out | USB-A breakout (5 V and GND only) to the generator's USB port; two wires to the starter battery's sense point | external ports only |

Wiring drawing: `docs/generator-wiring.svg` (PNG copy `docs/generator-wiring.png`). It adds D4/GPIO6 as the pack-divider enable and the resistor values, which are proposals.

Pin map on the XIAO (all UNVERIFIED): D1/GPIO3 = 5 V sense and wake; D2/GPIO4 = starter ADC; D3/GPIO5 = starter divider enable;
D0/GPIO2 = pack ADC enable or spare (GPIO2 is a strapping pin). Wake-capable pins are GPIO0-GPIO5.

## 7. Power budget (proposal, UNVERIFIED until measured)

| Item | Calculation | mAh/day |
|---|---|---|
| Deep sleep, board | 43 µA x 24 h (the figure in the SNODE design log for the XIAO; UNVERIFIED for this build) | 1.03 |
| Wakes | 4 heartbeats + about 4 edge events a day = 8 wakes x about 15 µAh (SNODE's phases without the probe bus: boot 3.5 + send/wait 8.9 + reads about 1; UNVERIFIED) | 0.12 |
| Margin on wakes (retries, channel search) | x2 | 0.24 |
| 5 V divider while running | 9 µA x 4 h running a day | 0.04 |
| **Total** | | **about 1.3** |

Usable pack: 3000 mAh x 80 % (cold, cut-off) = 2400 mAh, so about 1,800 days, **about 5 years** (matches the "about 1.3 mAh/day, about 5 years" in `docs/snode-compat.md`). Plan a swap every 3 years until measured.
The big item is the board's own sleep current. Options if it misses the target: a field board with a very low-quiescent regulator (SNODE D44), or RTC power gating (G2). G2 was **rejected by the owner** (needs an edge-detect circuit for multi-day runs and gains little). Chip-level deep-sleep current is only a few µA per Espressif (UNVERIFIED, check the datasheet); the rest is the board.

## 8. Firmware behavior (proposal)

Wake reasons: **5 V edge**, **timer** (heartbeat, default 6 h; 30 min while 5 V is present, decision 9), **power-on** (first boot or after a battery swap).

1. Wake. Read the wake reason, then the 5 V level (debounce 2 s).
2. Update state: on a start edge store the start time; on a stop edge compute the run length and add it to the total. Keep the state in RTC memory and write it to flash (NVS) on every stop edge and every heartbeat (at most about 10 writes a day, far below flash wear limits).
3. Read the pack voltage and the starter-battery voltage (enable the divider, wait for it to settle, read about 8 samples, trimmed mean, disable).
4. Send one ESP-NOW report (section 9), starting on the last good channel, retrying the same packet every 1 s and hopping only after 6 failed tries, saving the channel that worked. This is the SNODE sender v2, bench-tested (`snode` repo `docs/poc-espnow-bench.md`: cold start 40-45 s, restart on the stored channel with no search). A full channel search must fit the awake-time watchdog or be split over wakes (open item, same as SNODE).
5. Wait up to about 2 s for the receiver's reply (UTC time and next heartbeat time). Correct the clock; resend stored unsent reports (up to 8).
6. **Arm the opposite wake level** (if 5 V is present now, wake when it falls; if absent, wake when it rises), set the timer, save state, deep sleep. If the pin changed while arming, loop once more instead of sleeping (this closes the race).
7. Watchdog: if awake more than 25 s for any reason, go to deep sleep with the timer armed (a fault must not drain the pack).

Flap guard: more than 5 edge wakes in 10 minutes means a chattering 5 V line (a loose contact): the node stops waking on the pin for 10 minutes, reports once with a flag, and sleeps.

No receiver reply: keep the schedule from the last sync and store the report. No valid time (power-on): retry every hour until a receiver answers.

**Two clocks.** The node's own clock is the ESP32 RTC without a crystal and can drift by a few percent (UNVERIFIED), so a 4 h run could be off by minutes. Proposal: Home Assistant is authoritative. It stamps the start and stop events when the receiver forwards them (a start report is sent immediately) and computes the run hours from those; the node's own total (`run_s`) is a cross-check and covers missed events. Decide in open decision 2.

## 9. Radio and packets (proposal; listed as proposed in `docs/snode-compat.md` and the SNODE copy, which change together)

Generator report, node to receiver, type `0x10`, little-endian:

| Byte | Field |
|---|---|
| 0 | type `0x10` |
| 1 | version 1 |
| 2 | purpose code, ASCII `G` |
| 3 | node number (1-99) |
| 4-5 | sequence number (missing numbers = lost reports) |
| 6-9 | node clock, UTC epoch (0 = not valid) |
| 10 | flags: bit 0 time invalid, bit 1 resent from backlog, bit 2 5 V present now, bit 3 woke on an edge, bit 4 woke on the timer, bit 5 power-on, bit 6 flap guard active |
| 11 | channel used |
| 12-13 | pack voltage, mV |
| 14-15 | starter battery, mV (`0xFFFF` = not read) |
| 16-19 | total run seconds on the node |
| 20-23 | start time of the current or last run (UTC epoch, 0 = none) |
| 24-25 | number of runs counted |

Receiver reply type `0x90`, 12 bytes, little-endian: `[0x90, version 1, 'G', node number, UTC now (4 bytes), next heartbeat UTC (4 bytes)]` (written 2026-12-04, as built; the same text is in `docs/snode-compat.md`). The reply is sent as a broadcast, like the SNODE reply `0x81`; the node accepts it only when the purpose and node number match. The UNODE receiver (`docs/receiver.md`) handles `0x10`/`0x90` and, since 2026-12-04, the SNODE packets `0x01`/`0x02` with reply `0x81`: one receiver firmware for both projects. ESP-NOW range: reliable to about 20 m through walls and a yard, edge about -93 dBm (SNODE bench, VERIFIED); the walk test at the generator spot is still to do. An ESP32 sender is required (an ESP8266 sender's unicast was never acknowledged on the SNODE bench, cause not found).

## 10. Home Assistant side (proposal)

**As built (bench, 2026-12-04):** the owner's HA uses MQTT and not the ESPHome native API, so the receiver does not send the HA event `esphome.unode_report`. It publishes over MQTT instead:
- `unode/gen_01/report`: the full report as JSON (`seq`, `flags`, `running`, `resent`, `node_epoch`, `start_epoch`, `run_s`, `runs`, `pack_mv`, `starter_mv`, `channel`, `rssi`, `duplicate`), not retained. This is what the run-hours automation will read (decision 2: HA stamps the events).
- MQTT discovery creates a separate HA device "UNODE Generator 01" with these entities, which expire after 6.5 h (fresh or unavailable): `binary_sensor.unode_gen_01_running` ("Generator running"), `sensor.unode_gen_01_starter_battery`, `sensor.battery_unode_gen_01` (node pack), `sensor.unode_gen_01_run_total` (node total, a cross-check), `sensor.unode_gen_01_runs`, and diagnostics: last wake, link signal, radio channel, report number. A resent report (flag bit 1) updates only the JSON topic, never the entities, so an old state cannot look current.
- Not built yet: "Generator run hours" (the HA package), "Node status"/`online_unode_gen_01`, the alerts below. The names in the table keep the design intent; the as-built entity ids are the ones above.

Original design (not used, superseded by the MQTT path above): the receiver would turn each packet into the event `esphome.unode_report` with: node id `unode_gen_01`, seq, flags, channel, `pack_mv`, `starter_mv`, `run_s`, `start_epoch`, `runs`, rssi. A package in `homeassistant/packages/generator.yaml` (to write) builds the entities:

| Entity | From |
|---|---|
| `binary_sensor` "Generator running" (name unchanged) | flag bit 2 of the latest report; unavailable when no report for about 6.5 h (heartbeat plus margin) |
| `sensor` "Generator run hours" (name unchanged) | run hours per decision 2 |
| `sensor` "Generator starter battery" | `starter_mv`; meaningful at rest only (flag it while running) |
| `sensor.battery_unode_gen_01` | `pack_mv` (the SNODE pattern in `docs/snode-compat.md`) |
| `binary_sensor.online_unode_gen_01` and "Node status" | a report arrived within 6.5 h |

**Watch mode (proposal):** an input_boolean "Generator watch" that the owner turns on when going to sleep with the generator running. While it is on, a stop report (5 V edge) sends a critical push at once, and a missing heartbeat counts as a failure. This needs no extra hardware: the stop is seen by the 5 V edge. Its latency is the time the USB port holds 5 V after the engine stops (test A3). It cannot see an AC trip with the engine still running (decision 4).

Alerts (blueprints `binary_off_for` and `sensor_low` already exist): generator started, generator stopped, **long run** (owner sets the hours), **node overdue** (no report in about 7 h), **starter battery low**, **pack low** (threshold from the discharge curve; the node cuts out near 3.6 V). Push priority and `ttl 0` settings follow the other automations.

The Autonomy allowlist (`docs/autonomy-integration.md`) lists "Vibration pulses per minute" and "WiFi signal" for the generator; they disappear in iteration 2 and the list is updated when it ships. Iteration 1 keeps working until then.

**Migration:** keep the entity names, so dashboards and automations stay valid. The run-hours counter continues from the iteration 1 value: initialize the HA helper (or the node total) with it once.

## 11. Installation (proposal)

1. Fix the box rigidly near the generator, off the ground, away from the muffler and exhaust, antenna pointing toward the trailer.
2. Plug the USB-A breakout into the generator's USB port; check with a meter that 5 V appears only while the engine runs (decision 3).
3. Connect the starter-battery sense wires at the battery's SAE connector or terminals through the fuse; never draw power from it.
4. Insert the three cells; the node boots, sends a power-on report and waits for the receiver's time reply.
5. Run the generator once and compare "Generator running", the run hours and the starter voltage with a stopwatch and a meter.

## 12. Operating limits (all UNVERIFIED until tested; "rated" = manufacturer rating)

| Limit | Value | Set by |
|---|---|---|
| Temperature | -40 to 60 °C rated; design point -27 °C | cells (L91 rated -40 to 60 °C), board parts |
| Battery life | target about 5 years; plan a swap every 3 | budget in section 7 |
| Pack voltage | 3.6-5.4 V | low end: the board's 3.3 V rail through the diode |
| Link distance | about 20 m proven on the bench; site distance not walked | ESP-NOW range |
| Reports | heartbeat every 6 h, plus start and stop events | budget, freshness rule |
| Generator 5 V sense | generator USB output up to about 5.5 V, with the pin voltage kept below 3.3 V | divider values |
| Starter battery range | about 0-16 V | divider ratio |
| Time accuracy | run hours from HA event stamps; node clock a few percent (UNVERIFIED) | RTC without a crystal |
| Awake time | at most 25 s per wake | watchdog |
| Engine running, AC tripped | not detected if the USB 5 V stays on | no vibration or AC sense in this iteration (decision 4) |

## 13. Test plan

Step-by-step bench guide, split into what can be done now at the generator with a meter (Part A), the simplified bench with a XIAO (Part B) and the production circuit (Part C): `docs/poc-generator-c3.md`.

| # | Test | Pass when |
|---|---|---|
| G1 | Deep-sleep current of the chosen board on 3 cells, meter with 1 µA resolution (SNODE method T2) | about 50 µA or less; if not, choose a lower-leakage board |
| G2 | Wake on a rising and on a falling 5 V edge, 1,000 cycles from a bench supply, including edges that arrive while the node is arming | no missed edge, no stuck state |
| G3 | Flap test: toggle 5 V rapidly | flap guard engages, node sleeps, no battery drain beyond budget |
| G4 | Starter-battery ADC vs a meter at 11, 12, 13, 14.5 V; divider off-state leakage | within about 50 mV; leakage below 1 µA |
| G5 | Divider current at 5 V and the pin voltage at 4.5-5.5 V | pin stays within 2.5-3.3 V |
| G6 | ESP-NOW report to the receiver, cold start and restart; receiver switched off for two wakes, then on | reports arrive with the stored channel; backlog is resent in order |
| G7 | HA mapping: event to entities, unavailable after 6.5 h without a report, alerts fire | as designed |
| G8 | Time: node clock drift over 24 h; run length on a real generator run vs a stopwatch | HA-derived hours within a minute per hour of run time |
| G9 | Cold test in a freezer (-20 °C or lower) with the real pack | no resets, voltage reads sane |
| G10 | Field: walk test at the generator spot, then a full run with start, stop and a heartbeat | link margin and entities correct |

**Verified so far (bench, USB powered, 2026-12-04; nothing in the field):**
- G6, partly: with no receiver the node scans channels 1-11, stores the report (backlog up to 8) and sleeps; with the receiver on, reports arrive (about -21 to -30 dBm on the desk), the receiver replies `0x90`, the node sets its clock (the report's time field is valid and its "time invalid" flag clears), and the entities in HA update. Not yet seen: the backlog being resent after the receiver comes back, the channel changing after a router channel change, a cold start timed against the 25 s watchdog.
- G7, partly: the entities exist in HA, show "unavailable" until the first report, and carry the 6.5 h expiry in their discovery message; the expiry itself and the alerts were not exercised.
- Receiver restart and the "UNODE receiver" Status entity (up/unavailable) were exercised; the offline push (2 minutes) was applied to HA but not triggered.
- G2, G3, G4, G5, G8, G9, G10: not run. The 5 V pin wake, the 2 s debounce, the flap guard and the run counters need the wiring in `docs/generator-bench.svg`.

**Two bench findings worth remembering:** (1) the first receiver build cut the JSON report topic at 159 characters (a buffer 160 bytes long); fixed with a 320-byte buffer. (2) With the bench timers the node scans every channel on each wake while no receiver answers, so it stays awake for many seconds (estimated 15 to 20 s, not measured): fine on USB, not for batteries (the real design stores the channel and skips the scan once a receiver acknowledges).

## 14. Open decisions for the owner

1. **Field board** (SNODE D44): the bench XIAO's sleep current may decide the budget; a lower-leakage board changes the life estimate.
2. **Authoritative run hours:** DECIDED 2026-12-03 (owner): derived in Home Assistant from event stamps; the node only sends start/stop events.
3. **What the generator's USB 5 V really does:** DECIDED 2026-12-03 (owner): live only while running, so it is the run signal. UNVERIFIED with a meter on the real unit: check this before building the final node (test G-series).
4. **Vibration sensor:** DECIDED 2026-12-03 (owner): not in this iteration. Known gap: if the engine keeps running but the AC output trips (overload, fault) and the USB 5 V stays on, the node reports "running". Whether the USB or 12 V port survives such a trip is UNVERIFIED (test A9). A later iteration may add a low-power accelerometer and an AC-present signal (a small charger in a generator AC outlet).
5. **Heartbeat interval:** DECIDED 2026-12-03 (owner): 6 h (shorter means earlier "offline" and a higher power budget).
6. **ESP-NOW encryption:** not decided for the SNODE/UNODE packets; the node holds no keys today (Autonomy rule), so confirm what the receiver and radio need.
7. **Receiver timeline:** UNODE packet handling in the shared receiver is future work; until then iteration 1 over Wi-Fi is the only working path.
8. **Alert thresholds:** long-run hours, starter-battery low, pack low.
9. **Heartbeat while running:** DECIDED 2026-12-03 (owner): timer 6 h while 5 V is absent, 30 min while 5 V is present, so a lost stop report is noticed within 30 minutes of a run. Cost: about 8 extra wakes a day for a 4 h run, about 0.12 mAh/day (total about 1.4, still about 5 years, UNVERIFIED until measured).

## 15. Out of scope

Starting or stopping the generator, fuel level (except the shed propane tanks, proposed in `docs/shed-tanks.md`), oil or temperature sensing, AC output measurement (the optional "5 V present / AC lost while running" block in the iteration 1 YAML is the only electrical sense here), and anything that signs or acts on its own.

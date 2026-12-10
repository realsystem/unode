# UNODE pump node (iteration 2): ESP32-CAM, small solar panel, supercapacitor buffer

Design for `unode_pump_01`: an ESP32-CAM that watches the indicator lights of the solar well-pump controller and reports their
states to Home Assistant. It is powered by a small solar panel through a supercapacitor buffer, with **no battery**, and runs only
while the sun shines. This document replaces the "Power" arithmetic in `docs/vision-addon.md` (continuous camera, 10 W panel, 4+ cells)
for the pump node. The camera and light-reading findings in `docs/vision-addon.md` stay the reference.

Claims are marked VERIFIED (seen on the owner's bench or cited from a source) or UNVERIFIED (arithmetic, proposal, not tested).
Status: **design only**. There is no pump-node firmware, no power board and no field test yet.

## 1. Rules this node follows (owner decisions and repo conventions)

- **Solar only, no battery** (owner, 2026-11-25): a panel and a supercapacitor. The node is dark at night; Home Assistant treats night
  silence as normal. Freeze alerts come from the weather station, not from this node.
- **Core is an ESP32-CAM** (owner, 2026-12-03). The camera reads the controller's front-panel lights.
- **No electrical tap on the controller** (RPS tech support, VERIFIED): the controller judges water from the response to a pulsed probe
  signal, so any added path could make it read "wet" and run the pump dry. The node only looks at the lights. It never touches the probe
  wires, never controls the pump.
- Node id `unode_pump_01`. Keep the Home Assistant name "Pump running" stable.
- Stay compatible with SNODE: ESP-NOW to the shared receiver (the UNODE receiver), UNODE packet types `0x10-0x1F` / `0x90-0x9F`; HA gets MQTT topics, not events (`docs/data-path.md`).
- Stay independent for Autonomy: the node never signs or acts. Readings are **fresh or marked unavailable**, never replayed.
- Nothing depends on the internet.
- Images are for setup only (phone hotspot on site). Only light states cross the radio.

## 2. What is already known (evidence)

### 2.1 Camera and light reading (VERIFIED on the bench, see `docs/vision-addon.md`)

| Finding | Value |
|---|---|
| Camera clock | **8 MHz** (default 20 MHz made the stream 14x slower: the clock interfered with this board's Wi-Fi). 10 MHz was worse than 20. May depend on the router channel |
| Frame size | 320x240, JPEG quality 25: **8.5 frames/s** (mean of repeats 8.47 and 8.42) over Wi-Fi. At 800x600: 1.2-4.6 frames/s |
| Blink needs | at least 4 frames/s over at least 5 s (cycle about 2.2 s) |
| Steady or blinking | decide from how much each light's reading **swings** over time, not from one brightness threshold: blinking MPPT swing about 35, steady POWER about 8. Glow of neighbouring LEDs overlaps at 320x240 (about 14 px between LEDs) |
| Lit and unlit LEDs | lit LEDs are green or red; the centre looks white (overexposed), judge the colour of the glow. **Unlit LEDs look amber/yellow, not dark**. Glare on the label can fake an "on" |
| Flash LED | keep off when reading lights (it washes them out) |
| Ribbon | after flashing, `Got invalid frame from camera!` was fixed by re-seating the camera ribbon |
| Controller modes seen | pumping: POWER, PUMP steady green, MPPT blinking green (about 1.0 s on / 1.2 s off); tank full: POWER steady green, TANK FULL steady red, PUMP and MPPT off. ERROR, LOW PWR, WELL LOW never seen lit |

### 2.2 The phone-animation test (what it proves and what it does not)

How it was run (`tools/cam-link-test/blink_probe.py`, results in `tools/cam-link-test/results/`): the ESP32-CAM looked at a phone lying on its
side that played an animation of the RPS panel (photo from the manufacturer, POWER and PUMP steady, MPPT blinking 1.00 s on / 1.20 s off).
The camera streamed frames and a script on the PC found the lit lights and timed them.

- VERIFIED: the camera measured MPPT **0.99 s on / 1.19 s off** (cycle 2.18 s over 13 cycles at 8.6 frames/s), and in five repeats
  0.94-1.03 s on, 1.17-1.21 s off, cycle 2.15-2.21 s, 10-13 cycles each.
- VERIFIED: POWER and PUMP read steady in four of five runs; in one run POWER showed false transitions from the neighbouring glow.
- VERIFIED: the tuned build kept its frame rate over two reboots.

It does **not** prove: reading the lights **on the camera** (the analysis ran on the PC from a stream, so the on-device reader is not written),
the **real controller** (a phone screen is not an LED in a box: no sun glare, no lens reflections, no dirt), outdoor light, the other
three lights (ERROR, LOW PWR, WELL LOW), or red.

### 2.3 Lessons from the camper node (same board type, VERIFIED 2026-12-01 to 2026-12-03, `docs/poc-camper.md`)

- **Thin 5 V power browns the board out.** An adapter or a PC port could not feed Wi-Fi and the camera: 54 reboots in 110 s. This is why the
  buffer must hold a **stiff 5 V rail** with a low-impedance capacitor at the board.
- **A weak Wi-Fi link was never fixed** on the camper board. This node avoids Wi-Fi: ESP-NOW only, no association, and processing on the
  camera so no video crosses the link.
- A burst of MQTT discovery messages triggered a task-watchdog reset (root cause not found). No MQTT on this node.
- An ESPHome 2026.11.0 bug (`web_server` plus a Wi-Fi `ap:` without `captive_portal:`) crashes the node. Not relevant unless the setup mode uses the ESPHome web server.

## 3. Requirements

| # | Requirement | Source |
|---|---|---|
| R1 | Report the controller's lights (at least POWER, PUMP, MPPT, TANK FULL, ERROR, LOW PWR, WELL LOW) as off / steady / blinking, and the meaning: pumping, tank full, well low, fault | owner |
| R2 | Start and stop **cleanly** with changing sun: no brownout loops, no half-finished reports | owner |
| R3 | Solar only, a small panel, a supercapacitor buffer, no battery | owner |
| R4 | Run only while the sun is on the panel; night silence is normal | owner |
| R5 | No wire on the controller's probes or terminals; the camera only looks | RPS tech support, VERIFIED |
| R6 | Report within about a minute of a change while running (alert delay is the reading interval) | proposal |
| R7 | ESP-NOW to the UNODE receiver, about 90 m, channel follow; no Wi-Fi association during normal work | owner, SNODE compat |
| R8 | Fresh-or-invalid readings; stable HA names; no keys on the node | Autonomy note |
| R9 | A phone hotspot or local Wi-Fi mode only for setup: aim the camera, set the profile, see the image | `docs/vision-addon.md` |
| R10 | Survive rain, dust, sun on the lens, condensation, a cold start in the morning | field |

## 4. Architecture

```
 solar panel (about 6 V, 3 W class)
     | reverse-blocking diode (stops night discharge into the panel)
     v
 charger / panel regulator (limits the stack to 5.4 V)
     v
 supercapacitor stack  2 x 3 F / 2.7 V in series = 1.5 F, 5.4 V max (balanced)   <- the "small buffer"
     |
 voltage supervisor with hysteresis  (start at about 5.0 V, stop at about 2.5 V)   <- clean start and stop
     v
 buck-boost converter, 5.0 V out
     |--- 470-1000 uF low-ESR capacitor at the board's 5V pin
     v
 ESP32-CAM (OV2640)  --looks at-->  RPS pump controller front panel (7 lights)
     |  ESP-NOW, channel follow (no Wi-Fi association)
     v
 UNODE receiver at the trailer (ESP32-C3)  ->  MQTT unode/unode_pump_01/...  ->  entities and alerts
```

Part ideas (all UNVERIFIED, not chosen): a buck-boost with a programmable enable threshold, or a supervisor IC plus load switch, and a
balanced 2-cell supercapacitor stack. The SNODE variant A power design uses a supercapacitor with a TI BQ25570 harvester and TPS61099 boost,
but that is a light-sensor design: `docs/snode-compat.md` already says the camera version (about 0.9 W) is beyond it. The BQ25570 is a low-current harvester (about 100 mA class, UNVERIFIED), far under the camera's peaks.

Fallback for a first bench build (UNVERIFIED): a panel-input buck module set to about 5.25 V with a large supercapacitor on the 5 V rail. It
is simpler but leaves only the 5.25 to 4.4 V band as usable energy (the board's 3.3 V regulator needs the 5V pin above about 4.4 V), so it needs
a much larger capacitor.

## 5. How the node behaves (state machine, proposal)

| State | What happens |
|---|---|
| DARK | no sun, stack empty, node off. Nothing is reported; HA expects silence at night |
| CHARGING | sun on the panel, the stack charges, the supervisor keeps the ESP32-CAM **off** until about 5.0 V. Cloud edges just slow the charging |
| START | the supervisor releases the load; the ESP32-CAM boots (watch for brownout), starts the camera (8 MHz clock, ribbon check), restores the stored ESP-NOW channel |
| READ | capture frames for about 6 s (at least 8 frames/s target), decide each light's state (section 7) |
| REPORT | one ESP-NOW packet (section 8), retries on the same channel, wait about 1-2 s for the receiver's reply (time, next wake) |
| SLEEP | deep sleep about 20 s (board about 6 mA at 5 V, UNVERIFIED), then READ again. Cycle about 30 s |
| LOW | the stack falls below about 3.0 V (sun gone): send one last report with the "going down" flag, then stop reading and let the supervisor cut at about 2.5 V |

Rules:

- **Never start from an empty stack.** The supervisor, not firmware, holds the board off until the stack is full. A start needs only one full
  read-and-report window of stored energy.
- **A window is never abandoned half-way by the sun**: the stack holds enough for a whole window (section 6). If the voltage still
  falls too far, firmware aborts, reports "going down" and sleeps.
- **Channel search must not run from the buffer.** SNODE measured a cold-start channel search of about 170 s (and a 40-45 s cold start in the generator design notes), far more than the stack holds. The node stores its last good channel in flash and restarts on it. If a search is needed it is cut
  into slices of about 10 s per window. First install: set the channel during setup (R9). UNVERIFIED.
- **The clock is not valid after every start** (no battery, no RTC crystal). Home Assistant stamps events when the receiver forwards them;
  the node's own time is a cross-check (as in the generator design).
- Flap guard: if the node restarts more than a few times in an hour (a supply that keeps dropping), it stops reading for a while and reports once.
- Watchdog: more than about 25 s awake outside the READ window means abort and sleep.

## 6. Power and the buffer (UNVERIFIED arithmetic, measure on the bench)

Inputs (AI-Thinker figures from `docs/vision-addon.md`): about 180 mA at 5 V awake with the flash off (0.9 W), deep sleep about 6 mA at 5 V (0.03 W).
Peaks during Wi-Fi/ESP-NOW transmission are higher: size the 5V-pin capacitor for them.

| Item | Calculation | Energy |
|---|---|---|
| One awake window | boot and camera start 2.5 s + read 6 s + report 1 s = 9.5 s x 0.9 W | 8.6 J |
| From the buffer | 8.6 J / 0.85 converter efficiency | about 10 J |
| Sleep between windows | 20 s x 0.03 W | 0.6 J |
| **Average, 30 s cycle** | about 9.2 J per 30 s | **about 0.3 W** (continuous reading would be 0.9 W) |

Buffer: usable energy between 5.0 V (start) and 2.5 V (stop) of a 1.5 F stack is 1/2 x 1.5 x (5.0^2 - 2.5^2) = **14 J**, 1.4 times one window. Check the ESR
of the chosen cells (peaks of 300-400 mA across the stack's ESR) and the balancing leakage. A bigger stack lengthens charging and
raises cost; a smaller one risks a half-finished window in passing clouds. Charging the stack from 2.5 to 5.0 V takes 14 J: about 30 s at
0.5 W net from the panel, about a minute at 0.25 W.

Panel: about **3 W, 6 V class** is enough for 0.3 W average if the net input is above about 0.4 W, so from roughly 15 % of full sun
(UNVERIFIED: depends on the panel's low-light curve, tilt, dirt and the converter's minimum input). The earlier plan (10 W, 4+ cells, continuous camera) is
dropped for the pump node. Continuous reading would need about 1 W net, so about a 6-10 W panel.

On the 5 V rail: 470-1000 uF low-ESR at the board's `5V` pin and 100 nF ceramic (the cure for brownouts on the camper board, UNVERIFIED here).
Overnight, the node is dark: leakage of the stack only needs to be small enough that the supervisor does not release at dawn into a half-empty stack.

## 7. Reading the lights on the camera (proposal)

Profile (from `docs/vision-addon.md`): one file per controller model, with the region of each light and what its states mean. The RPS profile is
built from the front-panel photo: lights in one column at x = 0.775 of the enclosure width, POWER at y = 0.283 of its height, pitch 0.044
(VERIFIED from the photo). Frame 320x240 first; if the lights are too close together (about 14 px apart), try 640x480. On-device the
frame rate is probably not limited by Wi-Fi (UNVERIFIED), so larger frames may still reach 8 frames/s: test it (P3).

Per light, over one READ window (about 50 frames):
1. Take the brightness and the hue of the region around the light's centre, looking at the glow colour (green or red), not the white centre.
2. **Swing** = how much the reading moves over the window. Small swing and bright: steady on. Small swing and dim or yellow: off. Large swing: blinking.
3. Cross-check with neighbours: a steady light next to a blinking one must not read as blinking (the failure seen in the phone test, run 1).
4. Report **unknown** (not off) if the picture is bad: too dark, too bright, lens covered, region mismatch (the reference mark moved).

Meaning table for HA (the RPS meanings are inferred, UNVERIFIED): POWER on + PUMP steady = pumping; MPPT blinking while pumping is normal; TANK FULL red =
tank full; WELL LOW, ERROR and LOW PWR colours and behaviour are **unknown** until the manual or a fault test.

Honest gap: the on-device reader, the exposure behaviour in real daylight and the decision thresholds are not written or tested. The thresholds
(swing about 35 vs 8, brightness about 20-60) come from the phone test and must be re-derived from the real controller.

## 8. Radio and packets (proposal; the contract is in `docs/snode-compat.md` and the SNODE copy `docs/11-unode-compat.md`, which change together)

ESP-NOW, unicast to the SNODE receiver, channel follow as in SNODE. All integers are little-endian. Byte 0 is the type, byte 1 the version. A receiver
drops a packet with an unknown type or version, a wrong length, or a source MAC that is not on its node list (a filter, not authentication: the link is not
authenticated, which is why the pump entities are `untrusted`, section 10).

### 8.1 Pump report, type `0x11`, version 1, node to receiver, 28 bytes

| Byte | Field | Notes |
|---|---|---|
| 0 | type | `0x11` (`0x10` is the generator) |
| 1 | version | 1 |
| 2 | purpose | ASCII `P` |
| 3 | node number | 1-99 (`unode_pump_01` is 1) |
| 4 | boot id | counter kept in flash, incremented **once per start** (one flash write a day); with `seq` it identifies a report |
| 5 | profile id | which controller profile the lights follow: 1 = `rps-100v-universal` |
| 6-7 | seq | starts at 0 after each start, +1 per report |
| 8-11 | node clock | UTC epoch seconds, 0 = not valid (it is not valid after every start until the receiver's reply arrives) |
| 12 | flags | bit 0 time invalid, bit 1 reserved (0: a pump report is **never resent**, a missed report is dropped, so old states are never replayed), bit 2 first report after a start, bit 3 going down (the stack is low, last report of this sun period), bit 4 picture bad (too dark, too bright, lens covered), bit 5 flap guard active, bit 6 alignment lost (the reference mark or the regions do not match the profile), bit 7 setup mode (states not reliable) |
| 13 | channel | ESP-NOW channel used |
| 14-15 | buffer mV | supercapacitor stack voltage |
| 16-17 | panel mV | `0xFFFF` = not read |
| 18-19 | light states | 2 bits per light, light *i* at bits 2*i* and 2*i*+1: 0 off, 1 steady, 2 blinking, 3 **unknown**. Bits 14-15 are 0 |
| 20 | green mask | bit *i* = light *i* glows green |
| 21 | red mask | bit *i* = light *i* glows red (a lit light with neither bit set is another colour or not judged) |
| 22 | confidence | 0-100 for the whole reading; 0 with every light unknown when the picture is bad |
| 23 | frames | frames analysed in the window |
| 24 | window | length of the window in 0.1 s steps (60 = 6.0 s) |
| 25-26 | seconds since start | of this sun period, saturates at 65535 |
| 27 | reserved | 0 |

Light order for profile 1 (from the front-panel photo): 0 POWER, 1 PUMP, 2 MPPT, 3 ERROR, 4 LOW PWR, 5 TANK FULL, 6 WELL LOW. Another controller gets another profile id and its own
list; the packet layout does not change.

A reading needs at least 4 frames/s over at least 5 s to tell steady from blinking (section 2.1). The node sends states as **unknown** when the window had fewer frames than that (the
`frames` and `window` bytes let the receiver check), never as off.

### 8.2 Receiver reply, type `0x91`, version 1, receiver to node, 11 bytes

| Byte | Field |
|---|---|
| 0 | type `0x91` |
| 1 | version 1 |
| 2 | boot id echoed |
| 3 | reserved 0 |
| 4-5 | seq echoed (the receiver processed this report) |
| 6-9 | UTC epoch seconds now |
| 10 | the receiver's current channel (for channel follow) |

The node waits about 1-2 s for it after each report. No reply is not an error: the node keeps its schedule, keeps `time invalid` until a reply comes, and never queues
old reports. (The generator report 0x10 does queue and resend, because a stop event must not be lost; pump states must never be replayed.)

### 8.3 What the receiver does with it

- Accept only the exact length (28 for version 1), a known purpose and a node number on its list. Count and drop the rest.
- Drop a duplicate (same boot id and seq) and use the pair to count lost reports.
- Publish over MQTT (topic `unode/unode_pump_01/report`, JSON, as the generator does; `docs/data-path.md`) with: `node` = `unode_pump_01`, `type` 0x11, `boot_id`, `seq`, `flags`, `channel`, `buffer_mv`, `panel_mv`, the decoded states per
  light name, `green_mask`, `red_mask`, `confidence`, `frames`, `window_ds`, `since_start_s`, and the receiver's rssi. HA stamps the arrival time (`reported_at`).
- Reply 0x91 with the receiver's UTC clock and channel. The receiver has no UNODE handling yet (future work, one firmware for both projects).

### 8.4 Range and radio

ESP-NOW range: clean to about 20 m through walls and a yard, edge near -93 dBm, 30 m mostly lost (SNODE bench, VERIFIED). The pump site is about **90 m** (SNODE's worst
case 105 m): UNVERIFIED, needs a walk test at the pump spot, and probably a better antenna on the ESP32-CAM (the antenna selection resistor and an external antenna are untested).
An ESP32 sender is required (an ESP8266's unicast was never acknowledged on the SNODE bench).
## 9. Home Assistant side (proposal)

A package `homeassistant/packages/pump.yaml` (to write) builds entities from the MQTT topic `unode/unode_pump_01/report` (node id `unode_pump_01`; replaces the earlier event design):

| Entity | From |
|---|---|
| `binary_sensor` "Pump running" (name unchanged) | PUMP steady (and POWER on) in the latest report; unavailable while the node is dark |
| `binary_sensor` "Tank full" | TANK FULL red steady |
| `binary_sensor` "Well low" | WELL LOW lit (colour to be learned) |
| `binary_sensor` "Pump controller fault" | ERROR or LOW PWR lit (to be learned) |
| `sensor` "Pump controller state" | pumping / tank full / idle / fault / unknown |
| `sensor.buffer_unode_pump_01` | stack voltage, mV (the SNODE `battery_` pattern, here without a battery) |
| `binary_sensor.online_unode_pump_01` and "Node status" | a report arrived within the expected interval while the sun is up |

**Silence rules.** "Offline" is a failure only when the sun entity says daylight (for example from one hour after sunrise to one hour before sunset)
and no report arrived for about 10 minutes. Outside that window silence is normal and entities show "unavailable" without an alert.
A dark node on a sunny midday means a shaded, dirty or broken panel or a dead supply.

Alerts (blueprints `binary_off_for` and `sensor_low` exist): well low, tank full (information), controller fault, **node dark in daylight**, **pump
not running in daylight with the tank not full and the well not low** (threshold set by the owner), buffer voltage low at report time. Push priority
and `ttl 0` follow the other automations.

Autonomy: see section 10. The pump entities are not on the allowlist yet.

## 10. Autonomy alignment (`docs/autonomy-integration.md`)

UNODE stays independent: a sensor behind the HA adapter (`adapter:ha`), which reads HA entities against an allowlist. This node follows the same rules as the others.

| Autonomy rule | How the pump node meets it |
|---|---|
| Observation node, read-only; nothing acts | The node only looks at the lights and never controls the pump. The setup page (phone hotspot or local Wi-Fi, section 11) is owner-only, behind a login like the camper's `/camper*` pages, reachable **only in setup mode**, and has no buttons that act on the pump. Its images, the camera and any setup control are **not** on the allowlist and no automation may use them |
| No node keys, no signing on the node | The node holds no Autonomy key and signs nothing. Signing, if ever added, belongs on the Pi at the receiver (the place named in `docs/autonomy-integration.md`, "Open work") |
| Identity `unode_<purpose>_<nn>` | `unode_pump_01`; observations are `adapter:ha` with `subject` = the HA entity id |
| **Fresh or invalid** | Entities become **unavailable** when no report arrived for about 3 minutes (proposal: six 30 s windows). A stale "Pump running" is never replayed, at night or in daylight. Within a report, a light the camera could not judge is **unknown**, never "off" (section 7). Silence in daylight raises an alert; silence at night does not, but the entities are unavailable either way |
| **Say how old** | Each entity carries the attributes `reported_at` (HA stamp when the receiver forwarded the event) and `age_s`; the node's own clock is not valid after every start, so HA stamps the time (section 5) and the node sends only a sequence number and `seconds since start` |
| Units fixed in the node (SI) | The packet carries millivolts; HA exposes volts. No units other than V and seconds are involved |
| Node health for mesh peers | `binary_sensor.online_unode_pump_01` and "Node status" are **report freshness**, not a broker last-will (there is no MQTT on this node) |
| **Trust class** | See below |

**Trust class.** `docs/autonomy-integration.md` says readings about the node's own domain are `trusted` and anything derived from a photo is `untrusted`.
The pump states are derived from camera frames, and the radio link is not authenticated yet (decision 9 in section 14). Until both are settled, mark all pump
entities **`untrusted`** in the allowlist (the camera-derived states: Pump running, Tank full, Well low, Pump controller fault, Pump controller state) and treat
only the node's own health (buffer voltage, Node status) as `trusted`. Mitigations that make a later promotion possible: the reader is a fixed algorithm, not a model;
no image and no free text leave the node (only light states, voltage, counters); the report carries a confidence value and an "unknown" state; test P7 and P8 compare the states
with the real controller. Promoting the states to `trusted` is a decision for the owner and for the Autonomy repository, not for this document.

**Allowlist entry to add** to `docs/autonomy-integration.md` (marked "proposed, node not built"):

| Node | Entities (HA names, keep stable) | Meaning | Trust |
|---|---|---|---|
| Pump `unode_pump_01` | Pump running, Tank full, Well low, Pump controller fault, Pump controller state | what the controller's lights show | untrusted |
| | Pump buffer voltage, Node status | supercapacitor stack voltage, report freshness | trusted |

Not on the allowlist: the camera, setup images, setup controls, any free text.
## 11. Installation (proposal)

1. Panel: south facing, tilted for the site, clean, near the node box (short thick wires from the panel to the node).
2. Camera: fixed bracket, **no movement between the camera and the controller panel**, a lens hood or shade against direct sun, a lens window
   in a sealed box with desiccant, the flash LED never on. Focus at the planned distance (the OV2640 lens ring); check the lights are separable.
3. Never add anything to the controller: no stickers on its lights, no wires.
4. Setup mode: phone hotspot or the local Wi-Fi, see the image, adjust the profile regions, store the ESP-NOW channel, then switch to normal.
5. Check: run the pump through a start and a stop and compare the node's states with what you see.

## 12. Operating limits (all UNVERIFIED until tested; "rated" = manufacturer rating)

| Limit | Value | Set by |
|---|---|---|
| Temperature | ESP32-CAM rated -20 to 70 C (UNVERIFIED in an unheated box); supercapacitor and OV2640 ratings to be checked | board, cells |
| Operation | daylight only, from roughly 15 % of full sun (arithmetic, section 6) | panel, converter |
| Reading interval | about 30 s, so alerts are about a minute late | power budget |
| Link distance | about 20 m proven on the SNODE bench; 90 m not walked | ESP-NOW range |
| Lights | POWER, PUMP, MPPT, TANK FULL known; ERROR, LOW PWR, WELL LOW unknown | controller behaviour |
| Awake time | at most about 25 s outside a READ window | watchdog |

## 13. Test plan

| # | Test | Pass when |
|---|---|---|
| P1 | Charge the stack from a current-limited bench supply that stands in for the panel (0.25, 0.5, 1 W); time to start voltage; check the supervisor releases once, with hysteresis | start at about 5.0 V, no chatter |
| P2 | **Start and stop 100 cycles**: interrupt the supply mid-window (at READ, at REPORT, at boot) | no brownout loop, no corrupt state, a "going down" report when the window can finish |
| P3 | On-device frame rate at 320x240, 640x480 and 800x600 with the 8 MHz clock, flash off | 8 frames/s or more at the chosen size |
| P4 | **Repeat the phone-animation test, on the device**: the camera decides the states itself and reports them (replaces the PC analysis) | POWER and PUMP steady, MPPT blinking, cycle within 0.1 s of 2.2 s, 10 runs, no false blink |
| P5 | Current and energy per window on the 5 V rail (USB power meter or scope on the rail) and deep-sleep current | within about 20 % of section 6 |
| P6 | Stack capacity and ESR: energy between 5.0 and 2.5 V against the 1.5 F calculation; leakage over 12 h | at least 12 J, leakage low enough not to false-start at dawn |
| P7 | The real RPS controller indoors (powered as designed, panel simulated or real): all four known modes; then a fault case for ERROR, LOW PWR, WELL LOW | states match, colours learned |
| P8 | Outdoors: sun glare on the label, lens reflections, shade, dawn and dusk, rain, condensation overnight | no false "on", "unknown" when the picture is bad |
| P9 | ESP-NOW report to the SNODE receiver at the pump spot, cold start with the stored channel; receiver off for a few windows | reports arrive; backlog handling as designed |
| P10 | Walk test at 90 m: signal margin, and whether the board antenna is enough | RSSI better than about -85 dBm with margin, or external antenna decided |
| P11 | HA mapping: event to entities, silence outside daylight is not an alert, "dark in daylight" fires. **Autonomy check:** stop the node and see that the entities become unavailable within about 3 minutes with no replayed value, and that eported_at and ge_s are right | as designed |
| P12 | Sun-cycle soak: a week on the panel in real weather, count restarts and missed windows | restarts only at dawn and dusk, no loops |

## 14. Open decisions for the owner

1. **Panel size and voltage:** about 3 W, 6 V class (proposed) versus the earlier 10 W / continuous reading plan.
2. **Reading schedule:** a 6 s window every 30 s (proposed, 0.3 W average) or continuous reading (0.9 W, about a 6-10 W panel).
3. **Buffer design:** a 1.5 F stack with a buck-boost (proposed) or the simpler rail-capacitor fallback for a first bench build.
4. **Firmware path:** an ESPHome external component (reuses tooling) or a standalone ESP-IDF program (reuses the SNODE ESP-NOW sender, host-testable light reader). Proposed: standalone, with the reader as a C module with host tests.
5. **Radio:** ESP-NOW only during normal work (proposed). Does the site also have Wi-Fi that reaches the node for setup?
6. **Real controller:** get the RPS manual or run a fault test for ERROR, LOW PWR and WELL LOW (colours, steady or blinking); do POWER and PUMP blink while starting?
7. **Alert rules:** the daylight window for "offline", how long the pump may stay stopped before an alert, what the tank-full notification should do.
8. **Antenna:** external antenna on the ESP32-CAM for the 90 m link (needs the antenna-selection resistor change on the board).
9. **ESP-NOW encryption:** same open point as the generator node (no keys on the node today).
10. **Receiver timeline:** UNODE packet handling in the shared receiver is future work; until then the only working path is Wi-Fi + MQTT (iteration 1 style) at the pump, if Wi-Fi reaches it.

11. **Trust class for the pump states** (Autonomy): DECIDED 2026-12-03 (owner): keep them `untrusted` (section 10). Reconsider only after P7, P8 and an authenticated radio link, together with the Autonomy repository.

## 15. Out of scope

Controlling or starting the pump, any wire on the probe terminals or the controller's board, video over the radio, night operation, a battery,
freeze or frost detection (the weather station), water level measurement of its own.

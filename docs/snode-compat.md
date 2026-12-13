# UNODE ↔ SNODE compatibility note

UNODE and SNODE (soil-moisture nodes, https://github.com/realsystem/snode) are separate projects
that must stay compatible (owner decision, 2026-11-25). The reference copy of this contract is
`docs/11-unode-compat.md` in the SNODE repo (design log D45 there). Change both in the same change set.

## Independence
- Since 2026-12-05 both projects use one receiver, the UNODE receiver (`docs/data-path.md`). The SNODE nodes need only a receiver that speaks their packets; the old SNODE receiver POC is retired.
- Hardware (owner, 2026-12-04; list: `docs/boards.md`): the owner's 3 ESP32-C3 boards go to the receiver, the UNODE generator node and an SNODE sender (no spare for a second SNODE yet). ESP32-CAM x2 are for the camper and pump nodes, ESP32-C5 x3 for Wi-Fi Guard and other independent projects, ESP8266 x3 for UNODE POC jobs. The receiver is one C3 in the trailer, called "unode" by the owner (it serves the other nodes). The generator node is a sender like an SNODE. More C3 boards are bought later. Neither project depends on the other.

## Shared radio path (iteration 2: decided by owner, 2026-11-25)
- UNODE nodes report over ESP-NOW to the receiver at the trailer (the UNODE receiver) (LoRa deferred until both projects are field-tested), with SNODE's channel follow
  (the node saves its last good channel; on a missed acknowledgement it scans channels 1-11).
- Pump node is about 90 m (~300 ft) from the trailer; SNODE's worst-case link is 105 m.
  UNVERIFIED for the pump site: needs a walk test there.
- ESP-NOW costs much less energy per report than Wi-Fi + MQTT (SNODE measured about 7.7 mC vs 108.6 mC).
- The old SNODE receiver POC had no UNODE handling and is retired. Since 2026-12-04 the **UNODE receiver** (`esphome/unode-receiver.yaml`, `docs/receiver.md`) is the one receiver for both projects: it handles `0x10` (reply `0x90`) and the SNODE `0x01`/`0x02` (reply `0x81`) and forwards over MQTT. Bench-verified with a bare-C3 SNODE sender.
- Iteration 1 UNODE stays on Wi-Fi + MQTT.

## Packet namespace (byte 0 = type, byte 1 = version)
| Type | Direction | Owner |
|---|---|---|
| 0x01, 0x02 | node → receiver | SNODE (report, install list) |
| 0x81 | receiver → node | SNODE (time + next wake) |
| **0x10** | node → receiver | **UNODE**: generator report, 26 bytes (docs/generator-node.md section 9). Bench-verified 2026-12-04 with the UNODE receiver |
| **0x11** | node → receiver | **UNODE**: pump report, 28 bytes, *proposed* (docs/pump-node.md section 8) |
| **0x12** | node → receiver | **UNODE**: generator shed tanks (two propane tanks + shed temperature), 26 bytes, *proposed* (docs/shed-tanks.md section 5) |
| **0x13-0x1F** | node → receiver | **UNODE (reserved)** |
| **0x90** | receiver → node | **UNODE**: generator reply, 12 bytes: `[0x90, 1, 'G', node, UTC now (4), next heartbeat UTC (4)]`, sent as a broadcast. Bench-verified 2026-12-04 |
| **0x91** | receiver → node | **UNODE**: pump reply, 11 bytes (boot id and seq echo, UTC now, channel), *proposed* |
| **0x92-0x9F** | receiver → node | **UNODE (reserved)** |
- The SNODE POC receiver drops any type other than 0x01/0x02 (VERIFIED by reading its code).

## UNODE packet rules (the rules for 0x10 and 0x90 are bench-verified with one node and one receiver; the rest is proposed, UNVERIFIED)
- Byte 0 = type, byte 1 = version, integers little-endian. A receiver accepts only the exact length of a known version and a source MAC on its node list, and drops
  the rest (the list is a filter, not authentication).
- Layouts are owned by the UNODE docs named in the table above; any change to a layout, a type number or a rule here is made in both repos together.
- **Freshness (Autonomy):** the pump report 0x11 and the shed-tanks report 0x12 are never resent: a missed report is dropped, so an old state is never replayed. The generator report 0x10 may be resent from a
  short backlog (flag bit 1), because a stop event must not be lost; HA stamps the arrival time of every report.
- The radio link is not authenticated and not encrypted (open decision, see the node docs). Entities derived from a camera reading, such as the pump controller's lights,
  are untrusted for Autonomy (docs/autonomy-integration.md).
## HA and IDs
- Node IDs: `unode_<purpose>_<nn>`, e.g. `unode_gen_01`, `unode_pump_01` (SNODE uses `snode_<grove>_<nn>`).
- The HA events `esphome.unode_report`, `esphome.snode_report` and `esphome.snode_install` are not produced. The UNODE receiver forwards over MQTT (the owner's HA does not use the native API): topic `unode/<purpose>_<nn>/report` (JSON) and MQTT discovery for a device "UNODE Generator 01".
- Iteration-2 entity pattern: `sensor.battery_unode_<id>`, `binary_sensor.online_unode_<id>`.
  Iteration 1 uses MQTT discovery names ("Generator running", "Node status"); aligning them is open.

## Power variant terms (shared)
- **Solar only**: panel + supercapacitor, no battery. **Battery only**: primary cells (e.g. lithium AA), no charging.
- `unode_pump`: **solar only** (owner, 2026-11-25). It runs in daylight only, like the pump; HA must treat
  night silence as normal, and freeze alerts come from the weather station.
- `unode_gen`: **battery only** (owner, 2026-11-25): primary lithium cells, no charging. It wakes on the
  generator's USB/AC 5 V change (start/stop) and on a timer (heartbeat + starter-battery reading).

## Reused from SNODE (owner: minimize work, reuse ideas and findings)
Proposed, all UNVERIFIED until bench tests; details live in the SNODE repo.
| UNODE need | Reuse from SNODE | SNODE ref |
|---|---|---|
| MCU for iteration 2 | ESP32-C3 (XIAO ESP32C3 on the bench); ESP8266 stays iteration-1 POC only | D5, D44 |
| `unode_gen` pack | 3x Energizer L91 AA, reverse-polarity P-FET, pack voltage divider read only while awake | D6 variant B, `08-node-design.md` |
| `unode_gen` wake | **G1 (owner decision):** ESP32-C3 deep sleep, GPIO level wake on the 5 V sense (opposite level armed before sleep) + timer. ~1.3 mAh/day with ESP-NOW, ~5 years on 3x L91 (UNVERIFIED; measure board sleep current with SNODE's T2 method). G2 (SNODE RTC power gating) rejected: needs an edge-detect circuit for multi-day runs, no practical life gain | D11, D23 |
| `unode_pump` storage | Supercapacitor + TI BQ25570 harvester + TPS61099 boost: fits the light-sensor version; the camera version (~0.9 W) is beyond it: open | D28, D23, variant A |
| Radio | ESP-NOW to the UNODE receiver, channel follow | D27, D30, D31 |
| ESP-NOW bench results | ESP32 to ESP32 test, 0 % loss over one hour at 1-3 m, cold-start search about 170 s; clean link to 20 m through walls and a yard, edge near -93 dBm, 30 m mostly lost; router-channel-change test still open | SNODE docs/poc-espnow-bench.md |
| Receiver | Same receiver firmware gains UNODE packet types 0x10-0x1F (one firmware, not two) | `firmware/receiver/` |
| Tests | Sleep/off current method (T2), walk-test method (T9/T12) at the pump and generator spots | `05-poc-plan.md` |

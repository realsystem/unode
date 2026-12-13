# UNODE receiver (ESP32-C3)

The always-on board in the trailer that receives the UNODE nodes' ESP-NOW reports and forwards them to Home Assistant over MQTT.
The owner calls it "unode" (it serves the other nodes); in HA the device is **UNODE receiver**, the firmware name is `unode-rx-01`.
Status (2026-12-04): built and tested on the bench with the generator node. Claims are VERIFIED (seen on the bench) or UNVERIFIED.
Picture of the path: `docs/network.svg`. Board choice and stock: `docs/boards.md`. Packets: `docs/generator-node.md` section 9 and
`docs/snode-compat.md`.

## 1. What it does

- Joins the site Wi-Fi (2.4 GHz). ESP-NOW then runs on the router's channel; nodes find that channel by channel follow
  (saved channel first, then 1-11). VERIFIED: the node found the receiver on channel 1.
- Handles two node families (UNODE generator and SNODE soil nodes). Accepts the generator report `0x10` only if it is exactly 26 bytes, version 1, purpose `G`, from the listed node MAC and node
  number. Everything else of type `0x10` is counted as "Packets rejected"; other types are ignored.
- **SNODE (added 2026-12-04):** accepts the report `0x01` (version 1, exactly 17 + 2 x probe-slot-count bytes, at most 20 slots) and the install list `0x02` only from the listed SNODE MAC, grove and node number; anything else of those types is rejected and counted. It replies `0x81` (11 bytes: `[0x81, grove, node, UTC now (4), next wake UTC (4)]`, broadcast) where the next wake is the next of two local times a day (`snode_wake1_h` 5 and `snode_wake2_h` 17, at least 120 s ahead). Local time needs the substitution `snode_tz` (POSIX zone, default `UTC`; set it at flash time with `-s`, the repo does not record the site). A resent report (flag bit 1) only updates the JSON topic. HA device "SNODE F 01" with entities named as the SNODE repo defines: `sensor.battery_snode_f_01`, `sensor.soil_temp_snode_f_01`, `binary_sensor.online_snode_f_01` (on after a report, unavailable after `snode_expire_s`, 13.5 h), plus last wake (scheduled or install mode), node clock (set or not set), link signal, radio channel, report number, probes reporting and probe slots (the same stats the generator has). The earlier `soil_frozen` entity was retired (an empty retained discovery message removes it from HA): freezing is decided in HA from the soil temperature. For quick bench tests the substitution `snode_test_s` (default 0) makes the `0x81` reply set the next wake to now plus that many seconds instead of the 05:00 and 17:00 schedule; leave it at 0 for the field. The full report, with the raw probe values (-1 = missing), goes to `unode/snode_f_01/report` as JSON; install lists go to `unode/snode_f_01/install`. Mapping slots to tree ids and the per-tree `soil_raw_*` and `soil_moisture_*` entities are HA-side work (`config/probes.yaml` in the SNODE repo), not done.
- The generator also has `binary_sensor.online_unode_gen_01` (on after a report, unavailable after `expire_s`) and a node clock entity, so both node types show Online, Node battery, last wake, node clock, link signal, radio channel and report number on the UNODE dashboard.
- Replies with `0x90` (12 bytes: UTC now and the next heartbeat) as a broadcast. The time comes from SNTP; once set, the clock keeps
  running if the internet sleeps. If it has no time yet it sends no reply and the node keeps its own schedule.
- Publishes over MQTT (not the ESPHome native API): `unode/gen_01/report` (JSON, not retained) and the state topics; sends MQTT
  discovery (one message every 300 ms after each connect, and again when HA announces itself) for the device **UNODE Generator 01**.
- Generator entities expire after 6.5 h (`expire_s`) and depend on the receiver's own status topic: if the receiver is off, they show
  unavailable (fresh or unavailable). States are not retained, so after an HA restart an entity stays unknown until the next report.
- A resent report (flag bit 1) and a duplicate (same sequence number) never overwrite a current state.

## 2. Entities of the receiver (device "UNODE receiver")

| Entity | Meaning |
|---|---|
| `binary_sensor.unode_receiver_status` | **the up-and-running indicator**: Connected while the receiver is on Wi-Fi and the MQTT broker, unavailable when it is off. The offline push (2 minutes) is the automation "Nodes: offline and back online" in the owner's `home_automation` repo |
| `sensor.unode_receiver_last_report` | time of the last accepted node report |
| `sensor.unode_receiver_reports_received`, `..._packets_rejected` | counters since power-on |
| `sensor.unode_receiver_wi_fi_signal`, `..._uptime`, `..._ip_address`, `..._mac_address` | diagnostics |

Dashboard: UNODE (`/unode-hub`, `homeassistant/dashboards/unode.json`), and the "UNODE" row of the Overview.

## 3. Build, flash, check

- Secrets: `esphome/secrets.yaml` (git-ignored): `wifi_ssid`, `wifi_password`, `ota_password`, `mqtt_broker`, `mqtt_user`, `mqtt_password`.
- Substitutions at the top of `esphome/unode-receiver.yaml`: `gen_mac` (the node's Wi-Fi MAC, the node list), `gen_node`, `gen_heartbeat_s`, `expire_s`.
- From `esphome/`: `python -m esphome compile unode-receiver.yaml`, then `upload ... --device COMx` (USB), or over Wi-Fi once it runs.
- The USB log prints one `status:` line every 30 s (`wifi=up mqtt=up utc=valid reports=N rejected=N`) and a line per report. In steady
  state the USB log is otherwise silent, so a silent port does not mean a dead board; check HA or that status line.
- The node's `receiver_mac` must equal this board's Wi-Fi MAC (HA entity "MAC address").

## 4. Gotchas found on the bench (2026-12-04)

- **BOOT button held or stuck:** the board then restarts into download mode (`boot:0x0 (USB_BOOT) ... wait usb download`), never runs the
  firmware and prints nothing. It looks like a dead receiver. Release the button, unplug, replug without pressing anything.
- **A header-only change is not picked up by `upload`:** ESPHome keeps a build copy of the `includes` files. Run `compile` first, then `upload`, and
  check the copy in `esphome/.esphome/build/<name>/src/`. (This cost a wrong "fix" of the report-buffer bug once.)
- **Same board, two firmwares, one HA device:** HA identifies an MQTT device by the board's MAC address. Two firmwares on one board (the bench
  test firmware and the receiver) merged into one device, and removing the "old" device removed the receiver's entities too. They came
  back when the receiver restarted and sent its discovery again. Remove old entities one by one, or expect a restart of the receiver afterward.
- **A reused entity id:** an old entity with the same unique id keeps its old entity id (the receiver's uptime came back as
  `sensor.unode_generator_poc_uptime`); rename it in the entity registry.
- **Report JSON cut at 159 characters:** the first build used a 160-byte buffer. Now 320 bytes. VERIFIED fixed (181-character report received).
- **A sleeping node's USB port disappears** between wakes; flash it right after a reset or with BOOT + RESET.

## 5. Limits and open points

- Handles the generator report (`0x10`) and the SNODE packets (`0x01`, `0x02`, reply `0x81`). The old SNODE receiver POC is retired. The pump report
  `0x11` and its reply `0x91` are not built. The shed-tanks report `0x12` (`docs/shed-tanks.md`) is proposed: today it would be dropped, so it needs a new handler and entities. The path as a whole: `data-path.md`.
- The node list holds one generator MAC and one SNODE MAC. More nodes need a list in the firmware, one entity set per node, and a decision about discovery.
- No encryption or authentication: the MAC list is a filter, not security (open decision 6, `docs/generator-node.md`).
- The clock depends on SNTP. A cold start while the internet sleeps leaves the receiver without a time until it returns; nodes then
  keep their own schedule and retry hourly.
- Range was tested only on the desk (-21 to -30 dBm). The walk test at the generator spot and at the pump is still to do.
- The receiver is one point of failure for all nodes; the Status entity and the 2 minute push are the mitigation.
- Receiver MAC and IP are not written in this repo; read them from HA.

## 6. Tests

| # | Test | Result |
|---|---|---|
| R1 | Joins Wi-Fi and MQTT, SNTP time valid, entities and the generator device appear in HA | VERIFIED (bench) |
| R2 | A node report is accepted, published and replied to; the node sets its clock | VERIFIED (bench) |
| R3 | Status goes unavailable when the receiver is off and the push arrives after 2 minutes | partly: Status verified on restarts; the push was applied but not triggered |
| R4 | An unknown MAC, a wrong length or a wrong version is rejected and counted | UNVERIFIED (not run) |
| R5 | A resent report and a duplicate do not change the entities | UNVERIFIED (logic written, not run) |
| R6 | HA restart: the discovery is sent again, the entities come back after the next report | UNVERIFIED |
| R7 | 7 days running, no reset; Wi-Fi drop recovery | UNVERIFIED |
| R9 | SNODE bench sender (no probes) to the receiver: acknowledged, JSON and entities in HA, reply `0x81` with the time and the next wake received by the sender | VERIFIED (bench, 2026-12-04; battery, soil temperature and frozen stay unavailable because the bench sender has no sensors) |
| R10 | SNODE report with real probes and RTC, install list `0x02`, resent backlog, rejected unknown SNODE MAC | UNVERIFIED |
| R8 | Range: walk test from the trailer to the generator spot and to the pump | UNVERIFIED |

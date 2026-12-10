# The one data path (proven 2026-12-05 to 2026-12-07)

This is the only path for every node report, for UNODE and SNODE. It is what is flashed and running; all other descriptions in the docs are history or future work and say so.

```
 generator node  unode_gen_01   (ESP32-C3, sleeps)  --\
 SNODE sender    snode_f_01     (ESP32-C3)           ---+-- ESP-NOW, channel follow, unicast to the receiver MAC
 pump node       unode_pump_01  (design, not built)  --/
                                                         v
 UNODE receiver  unode-rx-01  (ESP32-C3, USB powered, Wi-Fi to the router)
    - accepts only listed MACs and exact packet lengths, counts the rest as rejected
    - replies by broadcast: 0x90 to the generator, 0x81 to the SNODE (UTC time from SNTP, next wake)
                                                         v  MQTT (Mosquitto on the HA Pi), user and ACL per device
 Home Assistant: MQTT discovery entities (expire_after), UNODE dashboard, Overview tiles, alerts
                                                         v
 farm layer (farm_automation: quality flags, alerts, heartbeat), then the Autonomy observer (read-only)
```

## Rules
1. **One receiver:** `unode-rx-01` (`esphome/unode-receiver.yaml`, `docs/receiver.md`). There is no second receiver. The SNODE repo's `snode-receiver-poc.yaml` (ESPHome native API, HA events) is a bench tool from the early POC and is not used.
2. **One transport to HA:** MQTT. The owner's HA does not use the ESPHome native API, so the HA events `esphome.unode_report`, `esphome.snode_report` and `esphome.snode_install` are **not produced**. Anything that says "event" in an older design means the MQTT topics below.
3. **Topics:** `unode/<node>/report` (full report as JSON, not retained), per-value state topics, `unode/snode_f_01/install` (install lists), `unode-rx-01/status` (availability, broker last-will). Discovery creates the entities.
4. **Fresh or unavailable:** every node entity has `expire_after` (generator 6.5 h, SNODE 13.5 h); states are never retained.
5. **Entity names:** `sensor.battery_<node>`, `binary_sensor.online_<node>`, generator: `binary_sensor.unode_gen_01_running`, `sensor.unode_gen_01_starter_battery`; SNODE: `sensor.soil_temp_snode_f_01`; common stats `sensor.<node>_wake|clock|rssi|channel|seq` (SNODE also `_probes`, `_slots`). The receiver: `binary_sensor.unode_receiver_status` and friends.
6. **What HA derives (not on the receiver):** per-tree `soil_raw_*`, `soil_moisture_*` and the frozen flag (SNODE repo `config/probes.yaml`, `calibration.yaml`) and generator run hours. Not built yet; the raw probe values are in the topic `unode/snode_f_01/report` (array `raw`, -1 = missing).
7. **Replies are the only downlink.** Nodes get time and next wake and nothing else. No keys, no commands (Autonomy rules, `docs/autonomy-integration.md`).

## What was proven on the bench with this path
- Generator: reports every 2 min for hours, no gaps in the report numbers, link -21 to -30 dBm, channel follow 1 to 3 to 4, entities and dashboard in HA, flashed with field timers on 2026-12-07.
- SNODE bench sender (no probes): same path, reply `0x81` with time and next wake, entities in HA.
- Receiver: about 2.4 h without reset, 0 rejected packets, then reflashed on 2026-12-07.

## Not proven yet
Real probes and RTC, install list `0x02`, resend of stored reports, rejection of an unknown SNODE MAC, the 5 V wake and run counters, battery and starter readings (no dividers), the 05:00/17:00 schedule over a day. These are the farm test items (`docs/farm-test-checklist.md`).

## Changing the path
Change `docs/receiver.md` and this file together, then the same change goes to `snode/docs/11-unode-compat.md` and `farm_automation/docs/device-inventory.md`.

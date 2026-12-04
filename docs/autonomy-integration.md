# UNODE and Autonomy

How UNODE fits the Autonomy platform (https://github.com/realsystem/autonomy, `design/repository-mapping.md`).
Owner decision, 2026-11-29: UNODE stays **independent**. It is a source of observations, not an Autonomy component.

## Role
- A UNODE is a sensor. In Autonomy terms it sits behind the HA adapter (C20, `adapter:ha`): the Field Station add-on reads
  HA entities against an allowlist and wraps them as signed observations. The node itself never signs, never joins the mesh
  and never runs agent code. Signatures, canonical JSON and `seq` counters belong on the Pi, not on an ESP.
- Observation nodes are read-only (see CLAUDE.md "Monitoring only"). The only things that act are the optional relay
  and the camper "Take photo" / "Save stats now" buttons. Until an Autonomy grant and gateway exist, these stay owner-only
  (web login, HA button) and no automation or agent may press them.
- Mesh peers (ADR-018) only need node health. That already exists: broker LWT "Node status" and the heartbeat.

## Identity
- Node id `unode_<purpose>_<nn>` (e.g. `unode_camper_01`) is also the Autonomy name part (`<kind>:<name>`, lowercase letters,
  digits, hyphens). In Autonomy documents write it as `adapter:ha` observations with `subject` = the HA entity id.
- No node keys, no registry entry (UNVERIFIED: revisit only if a node is ever made an `adapter` component).

## Entities the adapter may read (allowlist)
| Node | Entities (HA names, keep stable) | Meaning |
|---|---|---|
| Generator `unode_gen_01` (iteration 2, bench since 2026-12-04; the iteration 1 ESP8266 entities were removed from the owner's HA) | Generator running, Generator starter battery, Generator node battery (`battery_unode_gen_01`), Generator run time (node total), Generator runs counted, Generator link signal (as built, `docs/generator-node.md` section 10); "Generator run hours" and "Node status" follow with the HA package | 5 V sense flag from the node's report, voltages, counters; each entity expires after 6.5 h without a report (unavailable, not stale) |
| UNODE receiver `unode-rx-01` | Status (Connected or unavailable), Last report, Reports received, Packets rejected, Wi-Fi signal, Uptime | Broker last-will of the receiver; report counters. Trusted: readings about its own domain. The generator entities above depend on this status |
| Camper `unode_camper_01` | Camper Battery voltage / percentage, PV power/voltage/current, Load power/voltage/current, Charge current, Charging state, Generation today/total, Consumption today, Charge Ah today, Cabin temperature, Cabin humidity, Rover link, Last daily stats, Last photo, SD card, Node status | Solar controller values, cabin DHT11, SD card state |
| Pump `unode_pump_01` (proposed, node not built; `docs/pump-node.md` section 10) | Pump running, Tank full, Well low, Pump controller fault, Pump controller state (**untrusted**: derived from camera frames, radio not authenticated yet); Pump buffer voltage, Node status (trusted) | Controller indicator lights read by an ESP32-CAM; supercapacitor stack voltage; report freshness (no broker last-will on ESP-NOW nodes) |
| Soil (SNODE, future) | `sensor.soil_raw_<tree id>`, `sensor.soil_temp_snode_<id>`, `sensor.battery_snode_<id>` | See SNODE docs |

Not on the allowlist: buttons (Take photo, Save stats now, Restart), the camera, text of photo names. Photo content is
`untrusted` if any model ever reads it.

## Rules a reading must follow
1. **Fresh or invalid.** A value is either current or marked unavailable. Never replay the last value as if it were live.
   - Camper: when the Rover is not connected the node reports `rover_link` false and the values null ("Not connected"), never 0.
   - Wi-Fi or broker down: HA marks the entities unavailable through the LWT.
2. **Say how old.** Stats rows carry date and time. Live camper values have no timestamp yet (UNVERIFIED gap):
   add `live.age_s` or `live.time` to `/camper.json` when the adapter starts to consume it.
3. **Units fixed in the node**, converted only in HA display (HA shows °F here; the node and the adapter use SI: °C, V, A, W, Wh).
4. **Trust:** readings about the node's own domain are `trusted`. Anything derived from a photo is `untrusted` (this includes light states a camera reads from equipment, such as the pump controller's lights, until the owner and the Autonomy repository decide otherwise).

## Credentials (per node, least privilege)
- MQTT: one user per node, ACL allows only `unode/<node>/#` (example in `homeassistant/`; rollout on the Pi still to do).
- Camper web: HTTP digest login on `/camper*` and `/sd/*`; `/status` stays open (name and IP only).

## Open work
- Apply the MQTT ACLs on the Pi and test each node.
- Add a freshness field to the live camper values.
- Mapping entry in the Autonomy repo (`repository-mapping.md`: keep independent, observation source).
- SNODE/UNODE receiver (ESP-NOW to HA): the one place where Autonomy-side signing could be added, on a Pi-class device.

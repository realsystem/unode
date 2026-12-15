# UNODE in Home Assistant (reusable for any HA and any UNODE type)

Kept apart from the firmware on purpose: `esphome/` is what runs on the boards (one firmware per node type), this folder is what
a Home Assistant (HA) needs. Nodes talk MQTT with HA discovery, so **entities appear by themselves**; nothing here is needed to
see them. This folder holds the parts that are the same for every HA and every node type, so a second HA (the farm) can reuse them.

| Folder | What | Reused by |
|---|---|---|
| `blueprints/automation/unode/` | Generic alerts with inputs: `sensor_low.yaml` (number below a limit for N minutes), `binary_off_for.yaml` (binary sensor off for N minutes) | every node type |
| `packages/` | One file per node type: its helpers (alert switch, limits) and its alerts, made from the blueprints. `camper.yaml` and `wdog.yaml` (network watchdog) today | one HA per node you own |
| `mosquitto/` | Example ACL for the Home Assistant Mosquitto app (own user and topics per node) | any HA with that app |

What does **not** belong here (keep it in the HA owner's own repo): which HA it is, the notify service of a phone, thresholds chosen for a
real battery, real user names and passwords (never in git), and the script that applies things to that HA.

## Add a new node type (generator, pump, ...)

1. Copy `packages/camper.yaml` to `packages/<type>.yaml`; rename the helper ids; point the `use_blueprint` inputs at the new entities
   (`sensor.unode_<device>_<entity>`, `binary_sensor.unode_<device>_<entity>`; `<device>` is the node's friendly name).
2. Farm generator example: `binary_off_for` on "Node status" gives "generator node offline"; `sensor_low` on the starter battery voltage.
3. A new kind of alert (for example "running too long") becomes a new blueprint here, not a copy inside a package.

## Install on an HA

With file access (`/config`): copy `blueprints/automation/unode/*.yaml` to `/config/blueprints/automation/unode/` and `packages/<type>.yaml` to
`/config/packages/`; add once to `configuration.yaml`: `homeassistant: packages: !include_dir_named packages`; restart HA.
Without file access, an apply script can import the blueprints from GitHub (the files' `source_url` is set) and create the helpers and
automations through the API, as the owner's `home_automation` repo does for solar.

Check after install: Settings, Automations: "Camper battery low" and "Camper solar controller not reachable" exist and open without errors.
Nothing here has been loaded in a real HA yet (UNVERIFIED).

## Entity names (VERIFIED in the owner's HA, 2026-11-28)

`sensor.unode_camper_camper_battery_voltage`, `binary_sensor.unode_camper_rover_link`, `sensor.unode_camper_wi_fi_ssid`,
`sensor.unode_camper_ip_address`. Rover values go `unavailable` about 45 s after the Rover stops answering (the node sets an expiry), so
alerts that watch them ignore a silent Rover.

Camper node entities added with the SD card and camera (VERIFIED 2026-11-29): `sensor.unode_camper_camper_cabin_temperature`,
`sensor.unode_camper_camper_cabin_humidity` (shown in the HA unit system, so 20.9 C appears as 69.6 F),
`button.unode_camper_take_photo`, `button.unode_camper_save_stats_now`, `sensor.unode_camper_camper_last_daily_stats`
(last row of stats.csv on the SD card), `sensor.unode_camper_camper_last_photo`, `sensor.unode_camper_sd_card`.

## Camper photo in HA (Generic Camera, one time)

The photo is a file on the node, so HA reads it as a Generic Camera, not through MQTT. Settings, Devices & services, Add
integration, "Generic Camera": Still Image URL `http://unode-camper-01.local/sd/latest.jpg`, user and password = the node
web login, advanced: authentication `digest`, verify SSL off. The same steps can be done through the config-flow REST API
(`/api/config/config_entries/flow`, handler `generic`); that is how the owner's HA was set up. Press "Take photo" (button
above) and the camera shows the new picture on its next refresh. The entry stores the node login in the owner's HA only, not
in this repo. If `.local` does not resolve on a HA, use the node's IP address instead.

## Camper dashboard

`dashboards/camper.json` is the Lovelace config of the owner's "Camper" dashboard (URL `/camper-unode`): battery, solar and load
gauges, Rover values, today/total energy, 24 h history, cabin temperature and humidity, the last photo with Take photo and Save
stats now buttons, and the node's Wi-Fi/IP. It uses the entity ids above. To reuse it on another HA: Settings, Dashboards, Add
dashboard (the URL needs a hyphen), open it, three dots, Raw configuration editor, paste the file (JSON is valid YAML). A dashboard
can also be created and filled with the websocket calls `lovelace/dashboards/create` and `lovelace/config/save`.

## Camper dashboard: two views (2026-12-01)

`dashboards/camper.json` now has two views in one dashboard (`/camper-unode`): "Camper" (power, solar, load, cabin, photo) and "Node health" (online, Wi-Fi signal gauge and 24 h history, uptime, IP and network, solar-controller link, restart, SD card, last photo and stats row). The health view works on the bench with no solar controller attached.

### Unique ids: fixed for the camper node (VERIFIED 2026-12-01)

ESPHome builds the MQTT discovery `unique_id` as `ESP` + type + name (for example `ESPsensoruptime`), without the node name, so two nodes that both have "Uptime", "WiFi signal", "Node status" or "Restart" collide and HA silently ignores the second. The Generator POC owns those four ids, so the camper node's four entities were missing in HA. `unode-camper-poc.yaml` now sets `discovery_unique_id_generator: mac` under `mqtt:`, which makes every unique id `<mac>-<type>-<name>`.

Migration done on the owner's HA (the same steps apply to any node you convert): 1) remove the node's old MQTT entities from the entity registry (`config/entity_registry/remove`, so the entity ids are free again), 2) flash the node (`python tools/camper-build.py upload <ip>`), 3) the node re-registers all entities under the same entity ids, plus the four that were missing (`sensor.unode_camper_uptime`, `sensor.unode_camper_wifi_signal`, `binary_sensor.unode_camper_node_status`, `button.unode_camper_restart`). History is kept because it is stored per entity id. The generator node still uses the old style ids (it was not changed); convert it the same way when it is next flashed, and do it before adding a third node.

## UNODE dashboard

`dashboards/unode.json` is the UNODE dashboard (`/unode-hub`, title "UNODE"; the URL needs a hyphen). Section 1 is the **receiver**: `binary_sensor.unode_receiver_status` (Connected, or Unavailable when the receiver is off the Wi-Fi or the MQTT broker; the offline push is in the owner's `home_automation` repo, `node_alerts`), Last report, reports received, packets rejected, Wi-Fi signal, uptime, IP and MAC. Section 2 is the **generator node** `unode_gen_01` (entities `unode_gen_01_*` and `battery_unode_gen_01`, created by the receiver's MQTT discovery; unavailable until the node reports, and again after 6.5 h without a report). The older generator dashboard (ESP8266 POC, then the C3 bench entities) was removed from the owner's HA on 2026-12-04; its layouts are in git history.
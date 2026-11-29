# UNODE in Home Assistant (reusable for any HA and any UNODE type)

Kept apart from the firmware on purpose: `esphome/` is what runs on the boards (one firmware per node type), this folder is what
a Home Assistant (HA) needs. Nodes talk MQTT with HA discovery, so **entities appear by themselves**; nothing here is needed to
see them. This folder holds the parts that are the same for every HA and every node type, so a second HA (the farm) can reuse them.

| Folder | What | Reused by |
|---|---|---|
| `blueprints/automation/unode/` | Generic alerts with inputs: `sensor_low.yaml` (number below a limit for N minutes), `binary_off_for.yaml` (binary sensor off for N minutes) | every node type |
| `packages/` | One file per node type: its helpers (alert switch, limits) and its alerts, made from the blueprints. `camper.yaml` today | one HA per node you own |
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

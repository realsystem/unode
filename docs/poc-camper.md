# Camper node POC: bench guide (iteration 2)

How to wire, build, flash, read and troubleshoot the camper node on the bench: an ESP32-CAM (AI-Thinker) with a DHT11 and an
SD card, running `esphome/unode-camper-poc.yaml`. The node's design and decisions are in `docs/camper-node.md`; this guide is
the hands-on companion, in the same role as `docs/poc-generator.md` for the generator.

Claims are marked VERIFIED (seen on the owner's bench, with the date) or UNVERIFIED (not tested). Most of the troubleshooting
below was found on 2026-12-01 and 2026-12-02 after a power cut left the node crash-looping.

## 1. What you need

| Item | Notes |
|---|---|
| ESP32-CAM, AI-Thinker type (4 MB flash, PSRAM) | no reset pin on the header: flashing needs IO0 to GND at power-up |
| USB-serial adapter, 3.3 V logic (CP210x, CH340 or FTDI) | carries TX, RX and GND only, **not power**. Needs its driver on the PC |
| 5 V supply, at least 1 A, with a short thick cable | feeds the board's `5V` pin. Thin USB power browns the board out (see section 9) |
| DHT11 temperature and humidity sensor | 3-pin module (has the pull-up) or a bare 4-pin chip with a 4.7-10 kΩ resistor |
| microSD card, FAT-formatted | daily stats and photos; optional for the bench |
| Jumper wire for IO0, plus jumper wires | the flash wire is temporary |
| Optional: 470-1000 µF capacitor and 100 nF ceramic | across `5V`/`GND` at the board: the usual cure for ESP32-CAM Wi-Fi flakiness (UNVERIFIED here) |
| Optional: Renogy Rover 40 with the BT-1 module | without it the node still runs; the solar values stay unavailable |
| Windows PC with Python and ESPHome (see `docs/poc-generator.md`, step 2) | and the repo cloned |

## 2. Wiring

Drawing: `docs/camper-wiring.svg` (PNG copy `docs/camper-wiring.png`). Summary:

| From | To |
|---|---|
| 5 V supply (+) / (–) | board `5V` / `GND` |
| DHT11 data / power / ground | `GPIO13` / `3V3` / `GND` (power it from 3V3, not 5 V) |
| adapter `TXD` / `RXD` / `GND` | board `U0R` / `U0T` / `GND`; **the adapter's `GND` must be common with the supply's `GND`** |
| `IO0` to `GND` | only while flashing |

The adapter's own 5 V or 3.3 V wire stays unconnected. Pin rows follow the usual AI-Thinker layout: check them against your
board's silk-screen (UNVERIFIED for clones).

## 3. Secrets and build tool

The node's secrets (Wi-Fi names and passwords, MQTT login, OTA password, web login, Rover address) are not in the repo and not
in `secrets.yaml`. They come from one private `.env` file through `tools/camper-build.py`:

```
python tools/camper-build.py check      # lists which keys were found (values are never shown)
python tools/camper-build.py compile
python tools/camper-build.py upload COM3          # USB (or: upload <node IP> for over the air)
python tools/camper-build.py logs --device COM3   # serial log
```
The `.env` path defaults to `../home_automation/.env` (override with `UNODE_ENV_FILE`). Never print or commit it: its lines are
`key: "value"`, so a careless `grep` shows the passwords.

## 4. First flash over USB (the IO0 wire)

1. Power the board from the 5 V supply, adapter connected (TX, RX, common GND).
2. Connect a wire from `IO0` to `GND`, then press **RST** (or power-cycle the board). The chip is now in its bootloader.
3. `python tools/camper-build.py upload COM3` (replace the port). It writes about 1.6 MB in about 30 s and says "Hash of data verified".
4. **Remove the IO0 wire and press RST.** If the wire stays on, the chip boots into download mode again and is **completely silent**:
   no log, no Wi-Fi, no MQTT. That looked like a dead node for a while on 2026-12-01 (VERIFIED).
5. Read the log (section 5) and wait for Wi-Fi and MQTT.

`esptool ... No serial data received` means the chip did not enter its bootloader: the IO0 wire or the RST press is missing, or
TX/RX/GND is wrong (VERIFIED).

## 5. Reading the serial log

Use `python tools/camper-build.py logs --device COM3`, or any terminal at 115200 baud. Opening the port can reset some adapters.
A healthy start prints the ESP-IDF bootloader lines, then ESPHome lines: the Wi-Fi scan, `Connecting to '<ssid>'`, `Connected`,
`MQTT ... Connected`, and from then on only occasional lines (the default level is INFO). A node that never prints after the
bootloader lines, or prints `Rebooting...` repeatedly, is in trouble: see section 9.

Noise (random bytes, no text) means the adapter's `GND` is not common with the board, or the baud rate is wrong. Total silence
means download mode (IO0 wire) or no power.

## 6. Later updates over Wi-Fi

`python tools/camper-build.py upload <node IP>` works while the link is healthy (about 20 s, VERIFIED at -59 to -63 dBm on 2026-12-01).
On the weak link described in section 10 it crawls (about 0.5 % in 15 s): use USB then. The node's address comes from DHCP and
changed from `10.0.0.28` to `10.0.0.33` (another device took the old address): use `unode-camper-01.local` or reserve the
address in the router. The IP is also shown in the log and in the "IP address" entity.

## 7. Check it in Home Assistant

The device **UNODE Camper** appears under Settings, Devices & services, MQTT. Entities (names are stable): Node status, Uptime,
WiFi signal, IP address, Wi-Fi SSID, Camper cabin temperature and humidity, SD card, Camper last photo, buttons Take photo and Save
stats now, and the solar values (unavailable until a Rover answers). Dashboard `/camper-unode` ("Camper" and "Node health" views).
The node-offline and back-online pushes come from the automation described in `homeassistant/README.md`.

**MQTT discovery is off by default** in the firmware (substitution `mqtt_discovery`): the entities live on through the retained
discovery messages on the broker. After a new Home Assistant install, or if the broker loses its data, set `mqtt_discovery: "true"`
in the YAML and flash once (see section 9, "watchdog").

## 8. The red LED

| LED (GPIO33, on the back of the board) | Meaning |
|---|---|
| one short blink (100 ms) every 5 s | running, Wi-Fi joined (VERIFIED on the bench 2026-12-01) |
| three short, three long, three short, repeated | SOS: no Wi-Fi network could be joined for 45 s |
| dark | off, hung, or in download mode |

The bright white LED on the camera side (GPIO4) is the photo flash.

## 9. Troubleshooting (what each symptom meant on the bench)

| Symptom | Cause found | What to do |
|---|---|---|
| No output at all after flashing | IO0 wire still connected: chip is in download mode (VERIFIED) | remove the wire, press RST |
| `esptool: No serial data received` | chip not in the bootloader (no IO0 wire / no RST), or TX/RX/GND wrong | connect IO0 to GND, press RST; check wiring |
| Random bytes on the serial port | adapter `GND` not common with the board's `GND` (when the board has its own supply) (VERIFIED) | connect the grounds |
| `Guru Meditation Error ... LoadProhibited`, backtrace in `WebServer::end_captive` / `WiFiComponent::disable_ap_`, reboot loop right after `Connected` | ESPHome 2026.11.0 bug: `web_server` plus a Wi-Fi `ap:` without `captive_portal:` (VERIFIED 2026-12-01; found with `addr2line` on the build's ELF) | the YAML now has `captive_portal:` (fixed) |
| `Brownout detector was triggered` over and over (54 reboots in 110 s) | weak 5 V: the USB-serial adapter or a PC port cannot feed Wi-Fi and the camera (VERIFIED 2026-12-01) | power the `5V` pin from a proper supply of at least 1 A; add the 470-1000 µF capacitor |
| `flash read err` and `POWERON_RESET` followed by a watchdog reset at power-up | unstable supply at start-up (seen once) | same as above (UNVERIFIED) |
| `Task watchdog got triggered` (CPU 1, loopTask), 4-9 s after `MQTT ... Connected`, then a reboot | the burst of about 30 MQTT discovery messages at connect (VERIFIED 2026-12-01: reproduced on the morning's firmware plus the crash fix; with the MQTT log topic off and discovery on it still reset 9 s after connecting; with both off the node stayed up 7+ min and later 5+ hours) | discovery is off by default; to republish set `mqtt_discovery: "true"` and flash once. Root cause not found |
| `esp-tls ... select() timeout`, `MQTT connect failed`, `No PING_RESP`, repeated reconnects | lossy Wi-Fi link to the broker (section 10) | see section 10 |
| `Disconnected ... Association Expired` / `4-Way Handshake Timeout` / `Handshake Failed` | the access point often does not hear the node (section 10) | see section 10 |
| Entities missing in HA (Uptime, WiFi signal, Node status, Restart) | ESPHome's default unique ids (`ESP` + type + name) collided with the generator node (VERIFIED) | fixed: `discovery_unique_id_generator: mac` |
| Node unreachable at its old IP | DHCP gave the address to another device (VERIFIED: `.28` became `.33`) | use `unode-camper-01.local` or look at the log / HA |
| Over-the-air upload times out or crawls | weak link | flash over USB |

## 10. Known problems (2026-12-02)

**Weak Wi-Fi link on the bench: not fixed.** With external 5 V power the node joins NETGEAR02 (channel 2 on a crowded 2.4 GHz band)
at -63 to -74 dBm, but pings to it lose 6 to 47 % of the packets with delays up to about 3 s, it is repeatedly dropped by the access
point ("Handshake Failed", "Association Expired"), and its MQTT connection drops every minute or two. It stays up through that
since the discovery change (5.4 h without a reset, VERIFIED 2026-12-02). Before the power cut the same node ran for hours at -59 to
-63 dBm and took an over-the-air update in 19 s.

What was ruled out (VERIFIED, 2026-12-01 and 2026-12-02): the firmware changes made since (the morning's firmware plus only the crash
fix shows the same link), Bluetooth (the owner confirms it ran well with Bluetooth before), the ESP32-C5 Wi-Fi sensor on the same PC
(unplugging it changed nothing), and the router (unchanged). The receiver and the C5 only talk to the PC's own serial port and the
broker. The node hears the access point fine but the access point often does not hear the node, which points at the transmit side:
power wiring or capacitor, the antenna selection resistor or connector, or the board itself. Not yet tried: the capacitor at
`5V`/`GND`, shorter and thicker power wires, a second ESP32-CAM board, a lower Wi-Fi `output_power`, stopping the receiver and
moving the board away from the PC's USB 3 ports to rule out noise.

## 11. Record for later

- Ping loss and delay (`ping -n 30 <node>`) and the Wi-Fi signal in HA, per power supply and wiring tried.
- Uptime between resets, and the reset reason from the log.
- Whether the Rover connects and how long Wi-Fi and Bluetooth run together without a reset.
- Whether the node survives a real 12 V power cut and comes back by itself (the offline and back-online pushes should fire).

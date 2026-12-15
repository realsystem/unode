# Board assignment (the owner's stock)

Which ESP board is used for what. Quantities are what the owner has on hand (VERIFIED, owner, 2026-12-04). This is a stock plan for the
POC and first versions, not a production bill of materials. Production quantities (for example one SNODE per 20 trees) are bought later.

| Board | On hand | Used for | Notes |
|---|---|---|---|
| ESP32-CAM (AI-Thinker) | 2 | **Camper node** (`unode_camper_01`) and **pump node** (`unode_pump_01`) | One each. Both need the camera. The camper board was swapped for the second one on 2026-12-04 (same link behaviour, so the board is not the cause of the Wi-Fi flaps). Flashing needs IO0 to GND. |
| ESP32-C3 (Seeed XIAO ESP32C3) | 3 | **The receiver** (the ESP-NOW to Home Assistant bridge in the trailer), **the generator node** (`unode_gen_01`), and **SNODE sender** boards | See "C3 count" below. u.FL antenna, USB-Serial/JTAG (no IO0 wire), GPIO deep-sleep wake on GPIO0-5. |
| ESP32-C5 | 3 | **Wi-Fi Guard** and other independent projects | One is the Wi-Fi Guard sensor (COM8 on the PC, receiver is a scheduled task). Dual-band, but not used for ESP-NOW nodes. |
| ESP8266 (NodeMCU ESP-12E) | 3 | **UNODE control** (`docs/control-node.md`: temperature/humidity, gas, relays), the **iteration 1 generator POC** (`esphome/unode-gen-poc.yaml`) and the candidates below | Wi-Fi only (no pin wake from deep sleep), 2.4 GHz only, one 1 V ADC pin. Mains or USB powered jobs only. |

## The receiver

- One ESP32-C3 with an external antenna, in the trailer, USB powered. It receives ESP-NOW from the SNODEs and the generator node (the pump
  node later) and forwards to Home Assistant. Design and packet types: `docs/snode-compat.md`; the old SNODE receiver POC
  (`firmware/receiver/snode-receiver-poc.yaml` in the SNODE repo) is a retired bench tool: `docs/data-path.md`.
- **Name (owner decision, 2026-12-04): the receiver is called "unode"**, because it serves as the universal node for the other nodes. The
  project and the repo keep the name UNODE, so the technical docs still say "the receiver" when they mean the role. **Built as:**
  firmware and ESPHome name `unode-rx-01`, HA device "UNODE receiver" (entities `unode_receiver_*`); `unode` alone would clash with the
  MQTT user `unode`. Built and bench-tested on 2026-12-04: `docs/receiver.md`, `esphome/unode-receiver.yaml`.
- Why the C3: same chip family and toolchain as the senders, a u.FL connector for a roof antenna, also the board of the old SNODE receiver POC. The ESP8266 cannot do ESP-NOW with the ESP32 nodes through ESPHome, and the C5 is the Wi-Fi Guard board.
- The ESP32-CAM also works as a receiver for a POC (the SNODE POC lists it) but wastes the camera boards, which are the scarce ones.

## C3 count (owner decision, 2026-12-04: buy more later)

The three C3 boards on hand are enough for now, one each:

1. the receiver,
2. one SNODE sender,
3. the generator node. It is also a sender: it sends the generator report (packet 0x10) over ESP-NOW to the receiver, the same way an
   SNODE sends its report. The difference is only the wake trigger (5 V sense and timer, not an RTC alarm) and the packet type.

In use on 2026-12-04: the receiver (the board that first ran the Part B bench tests) and the generator node. The third board is an SNODE bench sender (`snode/firmware/node/snode_bench_c3.yaml`, no probes) reporting to the receiver. More C3 boards (a second SNODE, a spare for the two-chip receiver fallback,
a spare generator board) are bought later.

## ESP8266: UNODE control and candidate jobs

**UNODE control** (owner decision, 2026-12-04): the ESP8266 is the universal node for simple temperature/humidity and gas sensors and
for relays. Design draft: `docs/control-node.md`. Nothing is built yet.

Other candidate jobs for the remaining boards (proposed, none decided). The ESP8266 cannot sleep on a pin and speaks only Wi-Fi, so
it fits jobs that are always powered and inside Wi-Fi range.

| # | Job | Why the ESP8266 fits | Open points |
|---|---|---|---|
| 1 | **Attended-night generator watch**: the existing iteration 1 node (SW-420 vibration, optional 5 V sense) on USB power while the owner is on site, reporting over Wi-Fi/MQTT | Already built and flashed (`unode-gen-poc.yaml`). Closes the gap the C3 node has: engine running with the AC tripped and the USB 5 V still on (`docs/generator-node.md`, decision 4). Vibration is only needed while the owner is on site | Wi-Fi must reach the generator spot (UNVERIFIED). Needs the HA "Generator watch" mode with a push when vibration stops (not written). The HA entities were removed on 2026-12-04, they return with the node |
| 2 | **Wi-Fi link probe**: a USB-powered board moved to the camper spot, the pump and the generator box, logging RSSI, reconnects and MQTT round-trip for some hours | Active measurement of the real client link, for the unresolved camper flapping and the 90 m pump range. The Wi-Fi Guard (C5) watches the air passively; this measures what a client actually gets | Needs a small firmware (not written). Does not replace the walk test for ESP-NOW |
| 3 | **Trailer sensors** (door, water leak, mains-present) | Same as UNODE control: cheap, always powered, in Wi-Fi range | Covered by `docs/control-node.md` once its sensor list is chosen |
| 4 | **Network watchdog**: 4 outlets, each pings a LAN target and power-cycles a Normally Closed relay (`esphome/unode-wdog-c3.yaml`, bench `unode-wdog-esp8266.yaml`, `docs/watchdog-node.md`) | Always powered, wired: **ESP32-C3 + W5500 Ethernet** in production, ESP8266 over Wi-Fi in DRY_RUN on the bench. The pin map needs GPIO0 and GPIO1 on pads (ESP32-C3-DevKitM-1 class), which the XIAO ESP32C3 does not have | Written, nothing flashed. No board assigned: the three XIAO C3 boards are used above, so this needs a C3 DevKit-class board and a W5500 module |

Suggested order: UNODE control is the owner's chosen job. Of the others, 1 first (it exists and answers a decision), 2 when the camper link work resumes.
The ESP8266 is not a candidate for a battery node, for ESP-NOW to the receiver, or for the pump (needs the camera).

## Not decided

- Pump report `0x11` in the receiver, a node list for more than one generator or SNODE, and HA mapping of SNODE slots to tree ids (`docs/receiver.md` section 5).
- Which other ESP8266 jobs, if any, besides UNODE control.

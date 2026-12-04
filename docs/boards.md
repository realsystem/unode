# Board assignment (the owner's stock)

Which ESP board is used for what. Quantities are what the owner has on hand (VERIFIED, owner, 2026-12-04). This is a stock plan for the
POC and first versions, not a production bill of materials. Production quantities (for example one SNODE per 20 trees) are bought later.

| Board | On hand | Used for | Notes |
|---|---|---|---|
| ESP32-CAM (AI-Thinker) | 2 | **Camper node** (`unode_camper_01`) and **pump node** (`unode_pump_01`) | One each. Both need the camera. The camper board was swapped for the second one on 2026-12-04 (same link behaviour, so the board is not the cause of the Wi-Fi flaps). Flashing needs IO0 to GND. |
| ESP32-C3 (Seeed XIAO ESP32C3) | 3 | **The receiver** (the ESP-NOW to Home Assistant bridge in the trailer), **the generator node** (`unode_gen_01`), and **SNODE sender** boards | See "C3 count" below. u.FL antenna, USB-Serial/JTAG (no IO0 wire), GPIO deep-sleep wake on GPIO0-5. |
| ESP32-C5 | 3 | **Wi-Fi Guard** and other independent projects | One is the Wi-Fi Guard sensor (COM8 on the PC, receiver is a scheduled task). Dual-band, but not used for ESP-NOW nodes. |
| ESP8266 (NodeMCU ESP-12E) | 3 | **Iteration 1 generator POC** (`esphome/unode-gen-poc.yaml`) and the candidates below | Wi-Fi only (no pin wake from deep sleep), 2.4 GHz only, one 1 V ADC pin. Mains or USB powered jobs only. |

## The receiver

- One ESP32-C3 with an external antenna, in the trailer, USB powered. It receives ESP-NOW from the SNODEs and the generator node (the pump
  node later) and forwards to Home Assistant. Design and packet types: `docs/snode-compat.md`; the SNODE receiver POC is
  `firmware/receiver/snode-receiver-poc.yaml` in the SNODE repo.
- The owner calls it "unode". In the docs it is "the receiver", because UNODE already names the whole project. Proposed node id:
  `unode_rx_01` (follows `unode_<purpose>_<nn>`). UNVERIFIED: not yet agreed.
- Why the C3: same chip family and toolchain as the senders, a u.FL connector for a roof antenna, listed as a supported board in the
  SNODE receiver POC. The ESP8266 cannot do ESP-NOW with the ESP32 nodes through ESPHome, and the C5 is the Wi-Fi Guard board.
- The ESP32-CAM also works as a receiver for a POC (the SNODE POC lists it) but wastes the camera boards, which are the scarce ones.

## C3 count (open)

Three C3 boards are enough for the POC, with no spare:

1. the receiver,
2. the generator node (iteration 2 is a C3, `docs/generator-node.md`),
3. one SNODE sender.

Not covered: a second SNODE, a spare for the two-chip receiver fallback (ESP-NOW on one chip, Wi-Fi on a second; SNODE design log), a
spare for the generator. Decide whether to buy more C3 boards before the SNODE POC. The XIAO ESP32C3 used as the generator bench
board (Part B) is one of these three.

## ESP8266: candidate jobs (proposed, none decided)

Three boards that cannot sleep on a pin and speak only Wi-Fi fit jobs that are always powered and inside Wi-Fi range.

| # | Job | Why the ESP8266 fits | Open points |
|---|---|---|---|
| 1 | **Attended-night generator watch**: the existing iteration 1 node (SW-420 vibration, optional 5 V sense) on USB power while the owner is on site, reporting over Wi-Fi/MQTT | Already built and flashed (`unode-gen-poc.yaml`). Closes the gap the C3 node has: engine running with the AC tripped and the USB 5 V still on (`docs/generator-node.md`, decision 4). Vibration is only needed while the owner is on site | Wi-Fi must reach the generator spot (UNVERIFIED). Needs the HA "Generator watch" mode with a push when vibration stops (not written). The HA entities were removed on 2026-12-04, they return with the node |
| 2 | **Wi-Fi link probe**: a USB-powered board moved to the camper spot, the pump and the generator box, logging RSSI, reconnects and MQTT round-trip for some hours | Active measurement of the real client link, for the unresolved camper flapping and the 90 m pump range. The Wi-Fi Guard (C5) watches the air passively; this measures what a client actually gets | Needs a small firmware (not written). Does not replace the walk test for ESP-NOW |
| 3 | **Trailer sensors**: temperature and humidity, door, water leak, mains-present, powered from the trailer | Cheap, always powered, in Wi-Fi range, no sleeping needed | Nothing designed; the camper node already reports cabin temperature |

Suggested order: 1 first (it exists and answers a decision), 2 when the camper link work resumes, 3 only if a real need appears.
The ESP8266 is not a candidate for a battery node, for ESP-NOW to the receiver, or for the pump (needs the camera).

## Not decided

- The receiver node id (`unode_rx_01` is a proposal).
- More C3 boards (see "C3 count").
- Which ESP8266 job, if any.

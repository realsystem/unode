# Generator node (ESP32-C3): bench test plan

How to test the iteration 2 generator node (`docs/generator-node.md`) in steps, from what you can do today with a meter at the
generator, to the full production circuit. The production wiring is `docs/generator-wiring.svg`; the simplified bench wiring is
`docs/generator-bench.svg`. Claims are marked VERIFIED (seen on the owner's bench) or UNVERIFIED (not tested yet).

There is **no ESP32-C3 firmware in the repo yet** (design only; `esphome/unode-gen-poc.yaml` is the iteration 1 ESP8266 node). Part B
needs a small bench firmware that still has to be written (see "Firmware needed").

## What you can do when

| Part | What | Needs | Can start |
|---|---|---|---|
| A | Measure the real generator: USB port, starter battery, a real run | a multimeter, two resistors, a stopwatch, a phone for photos | **now** (you have a similar generator) |
| B | Bench the wake logic and the sense inputs | XIAO ESP32C3, USB-A breakout or a cut USB cable, a few resistors, a USB charger, optional 9-12 V supply | after A1 and the bench firmware |
| C | Production circuit: sleep current, flap guard, leakage, cold, ESP-NOW link | the parts in `docs/generator-wiring.svg`, a µA-capable meter, the SNODE receiver | later |

## Part A. At the generator, today (no ESP needed)

Safety: measure only the external USB port and the battery terminals. Keep leads away from the muffler and moving parts. Nothing
on the generator is modified (repo rule).

| # | Do | Write down | Why |
|---|---|---|---|
| A1 | Meter the generator's **USB port** (red lead on the 5 V pad, black on GND), engine off, then engine running | volts both ways; also with the generator's own power switch or eco switch in each position | **decision 3**: is the port live only while the engine runs? Decides the whole wake design |
| A2 | Repeat A1 with a **load**: wire 220 kΩ in series with 330 kΩ across 5 V and GND (the node's divider) and meter the middle point | middle-point volts, port 5 V under that load | some ports switch on only when a device draws current; the middle should read about 3.0 V at 5.0 V in (design value) |
| A3 | Stop the engine and watch the USB meter | seconds until the voltage reaches 0 V; whether it drops smoothly or in steps | sets the debounce and how late the node sees the stop |
| A4 | Start the engine with the meter on the USB port | whether the voltage is clean at once or jumps while cranking | a flicker at start would trigger the flap guard |
| A5 | Highest USB voltage seen | volts | the divider must keep the pin below 3.3 V |
| A6 | **Starter battery:** where is the sense point (SAE connector or terminals)? Meter it engine off, cranking, and running | rest volts, lowest volts during crank, charging volts running; photo of the connector | sets the divider range and where the fuse goes (sense only, never a power source) |
| A7 | **Stopwatch a real run** | start and stop times, typical run length, runs per day | feeds the budget (8 wakes a day assumed) and the long-run alert (decision 8) |
| A8 | Pick the **box spot**: off the ground, away from the muffler; measure the distance to the trailer receiver and note walls | metres, line of sight | ESP-NOW range was proven only to about 20 m on the bench |
| A9 | **Does the USB port survive an AC trip?** Do not overload the generator on purpose. Use its AC breaker or output switch if it has one, otherwise write down the first natural trip: meter the USB 5 V (and the 12 V port) with the engine running and AC off | volts at the USB port and the 12 V port after the trip | decision 4: the node cannot see an engine-running-but-AC-tripped state if the USB stays on |

If A1 shows the USB port is **always** live, stop and report it: the wake design needs another signal (a vibration sensor or an AC-sense circuit, see decision 4).

## Part B. Bench: wake logic and sense inputs

Parts and wiring (drawing `docs/generator-bench.svg`):

| Item | Notes |
|---|---|
| Seeed XIAO ESP32C3 | powered from the PC by USB-C; this is what you flash and read |
| USB charger or phone power adapter | stands in for the generator's USB port; put a switch or a plug you pull in its 5 V line to make edges |
| 220 kΩ and 330 kΩ resistors | the 5 V divider to D1 / GPIO3 (never feed 5 V straight into a GPIO: the pin is 3.3 V logic). The XIAO and the charger share GND |
| 390 kΩ and 100 kΩ resistors, a 9-12 V source | optional, for the starter-battery ADC test: always-on divider to D2 / GPIO4, no N-FET yet |
| Multimeter | to compare volts with the ADC readings |

Not needed yet: P-FET, the N-FETs, fuse, TVS, the pack divider, the batteries. They matter only for the battery-life test (Part C).

Firmware: `esphome/unode-gen-c3-bench.yaml` with `esphome/unode_gen_bench.h` (no Wi-Fi, no secrets). On each wake it prints one
`REPORT` line (boot count, wake cause, pin level after the 2 s debounce, ADC pin volts and the starter volts), arms the opposite
level, and deep-sleeps. It also does the B2 re-check and the B5 flap guard. Build and flash:
`python -m esphome upload unode-gen-c3-bench.yaml --device COMx` from `esphome/` (the ESPHome venv). Bench timings: awake 8 s,
heartbeat 120 s, flap guard at 6 pin wakes in 600 s (substitutions at the top of the YAML).

Home Assistant variant (bench only, USB powered): `esphome/unode-gen-c3-bench-ha.yaml` does the same and also joins Wi-Fi on each
wake and publishes over MQTT (secrets from `esphome/secrets.yaml`). HA shows the device `unode-gen-bench` with "5V present",
"Starter battery", "Wake cause" and "Boot count". It has no availability topic (the node sleeps), so read "last updated" in HA.
The real node uses ESP-NOW, not Wi-Fi: Wi-Fi per wake costs too much energy for 3 AA cells. Checked: it connected, published, and
HA showed the values after a power-on wake and a timer wake (the pin was not wired, so 5V present = off).

Checked so far (UNVERIFIED for everything else): it compiles, flashes to the XIAO ESP32C3, wakes on the 120 s timer, keeps its
boot counter across deep sleep, and sleeps again. Not yet checked: any pin wake (nothing was wired). The USB serial port
disappears while the board sleeps, so use a reader that reconnects (the line is only printed while awake). With nothing on D2 the
starter reading is noise.

| # | Test | Pass when | Plan-ID |
|---|---|---|---|
| B1 | Wake on a 5 V rising and falling edge, 20 cycles by hand | every edge wakes the board, wake reason is GPIO, the level read after 2 s is right | G2 (short) |
| B2 | Edge during arming: toggle 5 V just before the board sleeps | the board loops once and does not sleep with the wrong level armed | G2 |
| B3 | Pin voltage with the charger at its real output (and 4.5-5.5 V if you have an adjustable supply) | D1 stays within 2.5-3.3 V | G5 |
| B4 | Starter ADC against the meter at 9, 12, 13, 14.5 V (bench source) | within about 50 mV after calibration | G4 (without the switch) |
| B5 | Flap test: toggle the 5 V line quickly, more than 5 times in 10 minutes | the guard engages, the board stops waking on the pin for 10 minutes | G3 |

## Part C. Production circuit and field

Build `docs/generator-wiring.svg` (P-FET, switched dividers, 3x L91). Then: G1 sleep current on 3 cells, G4 divider off-state
leakage below 1 µA, G6 ESP-NOW to the receiver (the UNODE receiver now exists, `docs/receiver.md`; first bench result below), G7 Home Assistant
mapping (the package is not written yet), G8 clock drift and a real run against the stopwatch, G9 cold test, G10 field walk test.
Definitions of all G tests: `docs/generator-node.md` section 13.

## Part D. Node firmware and receiver on the bench (done 2026-12-04, USB powered, nothing wired)

Two XIAO ESP32C3 boards on the desk: one runs the node firmware (`esphome/unode-gen-c3.yaml`), the other the receiver
(`esphome/unode-receiver.yaml`, `docs/receiver.md`). Picture: `docs/network.svg`.

Build and flash, bench timings (2 min heartbeat, 8 s awake, 2 min retry without a valid time), from `esphome/`:
`python -m esphome -s heartbeat_s 120 -s run_heartbeat_s 120 -s awake_min_s 8 -s no_time_retry_s 120 upload unode-gen-c3.yaml --device COMx`.
Set `receiver_mac` to the receiver's Wi-Fi MAC (shown in its log and as the HA entity "MAC address"). Without `-s` the defaults are the
production values (6 h, 30 min while running, 1 h).

| # | Result | Status |
|---|---|---|
| D1 | Node with no receiver: scans the saved channel three times, then channels 1-11, stores the report (backlog), sleeps. The first build also tried channel 12; fixed to 1-11 | VERIFIED (bench) |
| D2 | Node wakes on the heartbeat timer, keeps its report counter and backlog across deep sleep and a reflash | VERIFIED (bench) |
| D3 | Receiver on: the report is acknowledged (ESP-NOW), the receiver publishes it, replies `0x90`, the node sets its clock (valid time, flag bit 0 clear) | VERIFIED (bench) |
| D4 | HA: device "UNODE Generator 01" and its entities appear, update on each report, show unavailable before the first report | VERIFIED (bench) |
| D5 | 5 V pin wake, 2 s debounce, run counters, flap guard, starter and pack readings, backlog resend after the receiver returns, channel change after a router change | **not run** (needs the bench wiring) |

Next test to run with the wiring of `docs/generator-bench.svg`: a USB charger through 220 kΩ / 330 kΩ to D1; plug it in and out and watch
`binary_sensor.unode_gen_01_running` and `unode/gen_01/report` (flags, `run_s`, `runs`).

## Record for later

- Part A numbers (A1-A8), with a photo of the USB port and the battery connector.
- For every Part B test: the date, pass or fail, the board and the voltages.
- Update decision 3 in `docs/generator-node.md` from UNVERIFIED to VERIFIED after A1-A4.

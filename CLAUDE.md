# UNODE (Universal Node)
- Small self-powered monitoring nodes (ESP + sensors) for simple off-grid equipment (generator, solar well pump), reporting to Home Assistant on a Raspberry Pi 5 at a remote farm. Iteration 1 is a POC on existing ESP8266 devkits + SW-420; iteration 2 hardware is not chosen yet.

## Commands
- No CI exists. The firmware has no unit tests; the phone app in `android/` has its own Gradle build and unit tests (below).
- Dev box is the owner's Windows PC (ESPHome CLI via `python -m pip install esphome`, run from `esphome/`); HA is used only for MQTT/integration, not the ESPHome add-on. Setup guide: docs/poc-generator.md.
- Validate a node config: `esphome config esphome/unode-gen-poc.yaml` (unverified; needs `esphome/secrets.yaml`)
- Compile: `esphome compile esphome/unode-gen-poc.yaml` (unverified)
- Flash over USB / OTA: `esphome run esphome/unode-gen-poc.yaml --device COM3` or `--device <node IP>` (unverified). web.esphome.io in Chrome/Edge is the fallback for a USB flash.
- Logs: `esphome logs esphome/unode-gen-poc.yaml` (unverified)
- Bench sketch: `arduino-cli compile --fqbn esp8266:esp8266:nodemcuv2 examples/esp8266_check` (unverified); in Arduino IDE use board "NodeMCU 1.0 (ESP-12E Module)", 115200 baud.
- Watchdog node: `esphome config esphome/unode-wdog-esp8266.yaml` (also `-c3`; verified in a Claude cloud session, 2026-12-15); host test of its state machine: `tools/wdog-test/run.sh` (g++ only, verified). Design and bench checklist: docs/watchdog-node.md.
- Watchdog secrets: the C3 variant also needs `wdog_http_user` and `wdog_http_password` (in `secrets.yaml.example`); `esphome/secrets.yaml` must have them for `esphome config`.
- Offline check that every `!secret` used is in the example file (verified):
  `python3 -c "import re,yaml;u=set(re.findall(r'!secret (\w+)',open('esphome/unode-gen-poc.yaml').read()));print(u-set(yaml.safe_load(open('esphome/secrets.yaml.example'))) or 'ok')"`

## Architecture
- `esphome/` — one ESPHome YAML per node + `secrets.yaml.example`: `unode-gen-poc.yaml` = generator node iteration 1 (ESP8266); `unode-gen-c3.yaml` (+ `unode_gen_node.h`) = generator node iteration 2 (ESP32-C3, battery, ESP-NOW); `unode-receiver.yaml` (+ `unode_rx.h`) = the UNODE receiver (ESP32-C3); `unode-gen-c3-bench*.yaml` = Part B bench test firmware; `unode-wdog-c3.yaml` (production: ESP32-C3 + W5500 Ethernet, 4 outlets) / `unode-wdog-esp8266.yaml` (bench, Wi-Fi, DRY_RUN) (+ packages `unode-wdog-common.yaml`, `unode-wdog-wifi.yaml`, `unode-wdog-outlet.yaml`, custom component `components/unode_wdog`) = the network watchdog (always powered; each outlet pings a LAN target and power-cycles its Normally Closed relay; serves `/status` like the camper plus `/outlet/N/...`; UNVERIFIED until the bench tests). After editing a header in `esphome/`, run `compile` before `upload` (ESPHome keeps a build copy).
- `examples/` — standalone Arduino bench sketches; not node firmware.
- `android/` — UNODE Monitor, the native Android phone app (Kotlin, Compose): finds a node by mDNS/network scan, checks its `/status`, shows status and IP. Build: `cd android; gradlew.bat assembleRelease testDebugUnitTest` (JDK 17+, Android SDK 37.2; see android/README.md). The release APK is copied to `C:\shared\UNODEMonitor-release.apk`.
- `homeassistant/` — HA side, separate from the firmware and reusable on any HA: blueprints (generic alerts), packages (one per node type), mosquitto ACL example. See homeassistant/README.md.
- `docs/` — design and bench docs per node: `data-path.md` (the one proven path, read first), `boards.md` (which ESP board is used for what), `receiver.md` (the UNODE receiver: ESP-NOW to MQTT/HA), `network.svg` (picture of the verified path), `control-node.md` (ESP8266 universal node: temperature/humidity, gas, relays; design only), `camper-node.md` (camper design and status), `poc-camper.md` (camper bench guide), `pump-node.md` (pump node design: ESP32-CAM, solar, supercapacitor), `generator-node.md` (generator design, iteration 1 POC and iteration 2 battery node), `shed-tanks.md` (proposal: shed propane tanks on the generator node, packet 0x12), `watchdog-node.md` (network watchdog: design, wiring, pins, HTTP/HA, bench checklist), `poc-generator.md` (generator POC setup guide), `poc-generator-c3.md` (iteration 2 bench plan), `snode-compat.md`, `autonomy-integration.md`, `vision-addon.md`, `camper-wiring.svg`, `generator-wiring.svg`, `generator-bench.svg`.
- `tools/camper-build.py` — builds/flashes the camper node with secrets from one private .env (not secrets.yaml).
- Data flow: node → trailer Wi-Fi (2.4 GHz) → MQTT (Mosquitto add-on on the HA Pi) → HA entities via MQTT discovery. HA does all logging and alerting.
- Iteration 2 radio (owner): ESP-NOW to the receiver at the trailer (channel follow). Built 2026-12-04: the UNODE receiver (`docs/receiver.md`) forwards over MQTT (`unode/gen_01/report` + discovery); it is the one receiver for UNODE and SNODE packets (SNODE support added 2026-12-05) and the only path to HA: `docs/data-path.md`. The HA events `esphome.*_report` are not produced. LoRa/Meshtastic is deferred until the first SNODE/UNODE versions are field-tested.
- Generator node wake (owner: G1): ESP32-C3 deep sleep with GPIO level wake on the 5 V sense (firmware arms the opposite level before sleeping) + timer heartbeat that also reads the starter battery.
- ESP8266 pin map (keep consistent across nodes): SW-420 DO = D7/GPIO13; optional 5 V sense = D5/GPIO14 via 10k/20k divider; GPIO16→RST reserved for timed deep sleep; GPIO15 = optional relay (must be low at boot); GPIO2 = spare (was UART1 TX to LoRa, deferred). Watchdog bench node (separate firmware, own board): relays D1/D2/D5/D6 = GPIO5/4/14/12, status LED = onboard GPIO2.

## Conventions
- Monitoring only by default; control is optional and only via a relay module. Never modify the monitored equipment: generator uses external ports only; starter-battery SAE port is sense-only, never a power source.
- Power variants (shared terms with SNODE): pump node = solar only (panel + supercapacitor, daylight only); generator node = battery only (primary lithium AA, no charging; wakes on USB/AC 5 V change and on a timer that also reads the starter battery). Reuse SNODE designs where they fit: docs/snode-compat.md "Reused from SNODE". Iteration 1 POC runs on USB / power bank.
- Node IDs follow `unode_<purpose>_<nn>` (e.g. `unode_gen_01`, `unode_pump_01`).
- Stay compatible with SNODE (https://github.com/realsystem/snode): reserved ESP-NOW packet types 0x10-0x1F / 0x90-0x9F and MQTT topics `unode/<node>/...` (not HA events; `docs/data-path.md`). Contract: docs/snode-compat.md (reference copy in the SNODE repo); change both together.
- Autonomy (https://github.com/realsystem/autonomy): UNODE stays independent, a sensor behind the HA adapter; nodes never sign or act on their own. Readings are fresh or marked unavailable. Contract: docs/autonomy-integration.md (SNODE copy: `docs/12-autonomy-integration.md`).
- Use MQTT, not the ESPHome native API (nodes may sleep; broker LWT gives the offline alert). Exception: the camper node (docs/camper-node.md) is standalone, always on, powered from the camper 12 V, and serves its own phone interface; MQTT to HA is optional there.
- Keep HA-facing entity names stable (automations depend on them). As built: `binary_sensor.unode_gen_01_running` ("Generator running"), `binary_sensor.online_unode_gen_01`, `sensor.battery_unode_gen_01`, `binary_sensor.online_snode_f_01`; "Generator run hours" is still to build (list: `docs/data-path.md`).
- Persisted counters: `globals` with `restore_value` + `preferences: flash_write_interval: 10min` (flash wear).
- Tunables go in `substitutions` (e.g. `run_threshold`), set from field data.
- Android signing key (`android/unode-release.jks`) and `android/keystore.properties` are secrets: git-ignored, never commit, never print the passwords.
- Design/engineering claims in docs and PRs are marked VERIFIED (from owner or cited source) or UNVERIFIED (needs test).
- Work on a branch and open a PR; do not push to `main` directly.

## Gotchas
- `esphome/secrets.yaml` is required and git-ignored; create it from `esphome/secrets.yaml.example`. Never commit real values.
- ESP8266 cannot wake from deep sleep on a pin (ESPHome supports timer wake only, with GPIO16 wired to RST). Event alerts therefore need the node awake (iteration 1 uses Wi-Fi `power_save_mode`, no deep sleep).
- Devkits draw mA in sleep via the onboard AMS1117 + USB-serial chip; battery tests feed the 3V3 pin from an external regulator.
- GPIO0/2/15 are boot-strapping pins; don't put loads on them that change their boot level.
- SW-420 output polarity varies by module: check `inverted` on the bench.
- Windows flashing needs the Silicon Labs CP210x (or CH340) USB driver.
- No rechargeable cells in the node designs (gen = primary lithium, pump = supercapacitor). If a Li-ion/LiFePO4 cell is ever added, it must not charge below 0 °C (charger with cold cut-off).
- Site internet (Starlink) sleeps 9 PM–9 AM; nothing in the design may depend on internet.
- In Claude cloud sessions pip works (`pip install esphome` in a venv, VERIFIED 2026-12-15: ESPHome 2026.11.3), so `esphome config` and `esphome compile --only-generate` run there, but PlatformIO's registry is blocked, so a real `compile` cannot build; `arduino-cli` not tried; GitHub GraphQL (`gh pr create`) is blocked, use `gh api repos/realsystem/unode/pulls ...`.

## Definition of done
- Every changed node YAML passes `esphome config` (with secrets filled from the example) — run locally if the tool isn't available here, and say so.
- The `!secret` check above prints `ok`.
- No credentials, IPs with passwords or personal data in the diff.
- New hardware/behavior assumptions are labeled VERIFIED/UNVERIFIED.
- Change is on a branch with a PR to `main`.

## GitHub Free-plan limits
This repo is public, so GitHub Actions minutes are free here. The account is on the GitHub Free plan and these limits still apply.

- **Workflows:** keep jobs lean. Use `ubuntu-latest`, add `concurrency` with `cancel-in-progress: true` and `timeout-minutes` to new jobs, and set `retention-days` (3-7) on uploaded artifacts. The account-wide cap is 20 concurrent jobs (5 macOS); extra jobs queue.
- **Files:** never commit a file over 50 MiB (GitHub warns) or 100 MiB (the push is blocked). Keep datasets, video, model weights and build output out of git; use Git LFS only if truly needed.
- **GitHub API:** 5,000 requests/hour authenticated (60 unauthenticated), search 30/min, plus secondary limits. Scripts or agents that call the API must paginate, use conditional requests, and not fan out across repos in parallel.

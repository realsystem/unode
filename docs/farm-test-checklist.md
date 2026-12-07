# Farm test checklist (generator node, SNODE sender, receiver)

State when written (2026-12-07): bench-verified links generator -> receiver -> HA and SNODE bench sender -> receiver -> HA.
Bench timers are short (generator heartbeat 120 s, SNODE test interval 180 s via `snode_test_s`). Not yet verified: real probes, RTC, dividers, field range.

## 0. Before leaving
- [x] Merge PRs unode #35, snode #12, home_automation #10 (or flash from the branches).
- [x] Receiver: rebuild with `snode_test_s 0` (real schedule 05:00 / 17:00) or keep a short test value for day one; set `snode_tz` to the farm's time zone.
- [x] Generator node: flash with the field timers (not bench 120 s); note the heartbeat value.
- [x] SNODE sender: the real node firmware now compiles; the real board is not built, so the bench C3 (bare, no probes) stays the stand-in. Flash it with its own MAC check.
- [x] Set the real `receiver_mac` (AC:27:6E:FA:FB:00) in the senders and the real sender MACs in the receiver (`snode_mac`, generator MAC).
- [ ] Charge batteries, label boards, bring a USB cable and laptop, spare C3, multimeter.

## 1. Receiver (install first)
- [ ] Power it where Wi-Fi to the router is solid (check Wi-Fi signal in HA; bench was -59..-64 dBm).
- [ ] Appears in HA as Connected within about 1 min; Reports received counts up.
- [ ] Router channel: note it; confirm both senders follow it (Radio channel entity).
- [ ] Power-cycle it: it returns on its own, entities recover, no retained stale values.
- [ ] Unplug Wi-Fi/router briefly: receiver goes unavailable, push sent after 2 min, recovers.
- [ ] Watch for the unexplained stall seen once at 01:23 (bench): note any "unavailable" with no reset.
- [ ] Packets rejected stays 0 (unknown MAC / bad length is counted, not forwarded).

## 2. Generator node
- [ ] Range: walk from the receiver to the generator; read Link signal and Report number gaps at the real location.
- [ ] First report after power-up: Online on, Last wake shows the wake reason, Node clock set from the receiver reply.
- [ ] Heartbeat: reports arrive at the set interval, no seq gaps over several hours.
- [ ] 5 V pin wake: start/stop the generator (or apply/remove 5 V); Generator running flips within seconds, Runs counted +1, Run time total grows.
- [ ] Flap guard: toggle 5 V quickly several times; no run spam, state settles correctly.
- [ ] Generator battery and Starter battery: fit/verify dividers; compare HA value with a multimeter (expect within about 0.1 V); unavailable until dividers exist.
- [ ] Node sleeps and the USB port disappears between wakes (normal); average current / battery drain estimate after a day.
- [ ] Offline: remove power to the node, Online goes unavailable after 6.5 h (or shorten for the test) and a push is sent.
- [ ] Receiver down while the node reports: node retries/keeps sleeping, catches up after the receiver returns.

## 3. SNODE sender
- [ ] Hardware: real probe wiring, RTC, battery sense, soil temperature sensor connected; one probe at a time first.
- [ ] Range at the planned placement (soil/ground level antenna loss), Link signal and Radio channel.
- [ ] Report contents: Probes reporting = number of connected probes, Probe slots = 20, raw values in `unode/snode_f_01/report` plausible (-1 = missing).
- [ ] Soil temperature and Node battery appear and match a reference reading.
- [ ] Node clock: "set" with the RTC fitted; "not set" only when the RTC is missing/invalid.
- [ ] Wake schedule: with `snode_test_s 0`, reports at 05:00 and 17:00 local; Last wake = "scheduled". Check the time zone is correct.
- [ ] Install mode (button): press it, Last wake = "install mode (button)", install list (0x02) received (untested so far).
- [ ] Backlog resend: keep the receiver off for one wake, power it on, confirm the missed report arrives (untested so far).
- [ ] Unknown sender: a second SNODE with a different MAC must be rejected (Packets rejected +1), not shown.
- [ ] Online: goes unavailable after 13.5 h without a report; push test.
- [ ] Battery life check: current in sleep and per wake, projected days.

## 4. HA and dashboards
- [ ] UNODE screen renders: first line Online + Node battery, second line custom fields, stats list (Last wake, Node clock, Link signal, Radio channel, Report number...). Look at it on the phone/app, not only the JSON.
- [ ] Overview tiles (Receiver, Last report, Generator, SNODE F 01) tap through to the UNODE screen.
- [ ] Notifications: receiver offline, node offline, generator running (as configured) reach the phone.
- [ ] HA restart: entities come back (discovery re-sent, states return after the next report).
- [ ] MQTT broker restart: receiver reconnects and republishes discovery.

## 5. Record results
- [ ] Per node: location, distance to the receiver, RSSI min/avg/max, reports per hour, seq gaps, battery readings.
- [ ] Anything failing goes into `unode/docs/receiver.md` tests R1-R10 notes and a new PR.

## Not part of this trip (open work)
- HA package for run hours and per-tree soil mapping.
- Docs update for the generator Online entity, retired Soil frozen, parity fields, `snode_test_s`.
- Root cause of the receiver stall at 01:23.

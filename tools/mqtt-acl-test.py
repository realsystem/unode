"""Check what the camper node's MQTT user is allowed to do. Reads broker, user and password from the private .env
(same file and keys as tools/camper-build.py: mqtt_broker, mqtt_user, mqtt_password). Nothing secret is printed.

    python tools/mqtt-acl-test.py

Uses MQTT 5 so the broker can answer "not authorized". Expected with the ACL in homeassistant/mosquitto:
  allowed:  subscribe unode/camper_01/#, publish unode/camper_01/acl_test, publish homeassistant/sensor/unode-camper-01/x/config
  denied:   subscribe #, subscribe other topics, publish other topics
Without an ACL, the denied items show ALLOWED. The test publishes only to unode/camper_01/acl_test (empty, not retained).
"""
import os
import sys
import threading
from pathlib import Path

import paho.mqtt.client as mqtt
from paho.mqtt.packettypes import PacketTypes  # noqa: F401

REPO = Path(__file__).resolve().parent.parent
env_path = Path(os.environ.get("UNODE_ENV_FILE", REPO.parent / "home_automation" / ".env"))
d = {}
for raw in env_path.read_text(encoding="utf-8-sig").splitlines():
    line = raw.strip()
    if line and not line.startswith("#") and (":" in line or "=" in line):
        i = min(x for x in (line.find(":"), line.find("=")) if x > 0)
        d[line[:i].strip()] = line[i + 1:].strip().strip("\"'")
for k in ("mqtt_broker", "mqtt_user", "mqtt_password"):
    if not d.get(k):
        sys.exit(f"missing {k} in {env_path}")

c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv5)
c.username_pw_set(d["mqtt_user"], d["mqtt_password"])
connected = threading.Event()
results = {}
waiting = {}


def on_connect(cl, u, f, rc, props=None):
    results["connect"] = str(rc)
    connected.set()


def on_subscribe(cl, u, mid, rcs, props=None):
    results[waiting.pop(("s", mid))] = rcs[0].getName() if hasattr(rcs[0], "getName") else str(rcs[0])
    ev.set()


def on_publish(cl, u, mid, rc, props=None):
    results[waiting.pop(("p", mid))] = rc.getName() if hasattr(rc, "getName") else str(rc)
    ev.set()


c.on_connect, c.on_subscribe, c.on_publish = on_connect, on_subscribe, on_publish
ev = threading.Event()
c.connect(d["mqtt_broker"], 1883, 30)
c.loop_start()
if not connected.wait(10):
    sys.exit("could not connect")
print(f"connect: {results['connect']}")
if results["connect"] != "Success":
    sys.exit(1)

checks = [
    ("subscribe", "unode/camper_01/#", True),
    ("subscribe", "homeassistant/status", True),
    ("subscribe", "#", False),
    ("subscribe", "homeassistant/#", False),
    ("subscribe", "unode-gen-poc/#", False),
    ("publish", "unode/camper_01/acl_test", True),
    ("publish", "homeassistant/sensor/unode-camper-01/acl_test/config", True),
    ("publish", "unode-gen-poc/acl_test", False),
    ("publish", "homeassistant/sensor/other-node/acl_test/config", False),
]
bad = 0
for kind, topic, want in checks:
    ev.clear()
    if kind == "subscribe":
        _, mid = c.subscribe(topic, qos=1)
        waiting[("s", mid)] = (kind, topic)
    else:
        info = c.publish(topic, b"", qos=1, retain=False)
        waiting[("p", info.mid)] = (kind, topic)
    ev.wait(5)
    r = results.get((kind, topic), "no answer")
    ok = "Granted" in r or r in ("Success",) or r.startswith("Granted")
    ok = ok or r == "Success"
    state = "ALLOWED" if ok else "denied"
    flag = "ok " if (ok == want) else "BAD"
    bad += ok != want
    print(f"{flag} {kind:9} {topic:58} -> {state} ({r})")
c.loop_stop()
print("RESULT:", "as expected" if not bad else f"{bad} unexpected (ACL not active, or not the camper user)")
sys.exit(1 if bad else 0)

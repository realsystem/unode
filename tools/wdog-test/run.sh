#!/bin/sh
# Build and run the host test of the watchdog state machine, stagger gate and HTTP API (routes, JSON).
# Needs only g++ (no ESPHome, no hardware); python3, if present, also checks the JSON with a real parser.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/unode-wdog-test
json=${TMPDIR:-/tmp}/unode-wdog-test.json
g++ -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$here/../../esphome/components/unode_wdog" "$here/test_core.cpp" -o "$out"
rm -f "$json"
WDOG_JSON_DUMP="$json" "$out"
if command -v python3 >/dev/null 2>&1 && [ -f "$json" ]; then
  python3 - "$json" <<'PY'
import json, sys
lines = [l for l in open(sys.argv[1]).read().splitlines() if l]
docs = [json.loads(l) for l in lines]
st, rep = docs[0], docs[1]
assert st["status"] == "online" and st["device"] and isinstance(st["uptime"], int)
assert len(st["outlets"]) == 4 and st["outlets"][2]["name"] == 'Inverter "A"' and st["outlets"][3]["name"].endswith("\\x")
assert st["outlets"][2]["last_check"].startswith("192.168.1.10 ok\t")
assert st["outlets"][0]["target_ok"] is True and st["outlets"][1]["target_ok"] is False and st["outlets"][2]["target_ok"] is None
assert rep["ok"] is False and rep["action"] == "on" and rep["error"] == "not held"
print("JSON parses with python json: ok")
PY
fi

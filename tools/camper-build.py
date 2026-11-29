"""Build / flash the camper node with secrets taken from ONE private .env file.

ESPHome's own secrets.yaml is not used for this node: the YAML reads `!env_var <key>`, and this script puts exactly
the keys it needs into the environment of the esphome process (nothing else from the .env file, nothing is printed,
nothing is written to disk).

Usage (from the repo root, Windows):
    python tools/camper-build.py check              # list which keys were found (values are never shown)
    python tools/camper-build.py compile
    python tools/camper-build.py upload [host]      # over Wi-Fi, default 10.0.0.32 (OTA)
    python tools/camper-build.py run [host]         # compile + upload
    python tools/camper-build.py <any esphome subcommand and args>

Settings (environment variables, all optional):
    UNODE_ENV_FILE          path of the .env file   (default: ../home_automation/.env next to this repo)
    UNODE_ESPHOME_PYTHON    python with esphome     (default: C:\\ESPHome\\venv312\\Scripts\\python.exe)
    ESPHOME_ESP_IDF_PREFIX  short ESP-IDF path      (default: C:\\ESPHome\\idf; the default one is too long for Windows)

.env format: one `key: value` (or key=value) per line; `#` starts a comment. Keys used by the camper node:
    wifi_ssid wifi_password starlink_ca_ssid starlink_ca_password phone_ap_ssid phone_ap_password
    ap_password ota_password web_user web_password rover_mac mqtt_broker mqtt_user mqtt_password
(`phoen_ap_password` is accepted as an alias of `phone_ap_password`, because of an old typo.)
"""
import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
KEYS = ["wifi_ssid", "wifi_password", "starlink_ca_ssid", "starlink_ca_password", "phone_ap_ssid",
        "phone_ap_password", "ap_password", "ota_password", "web_user", "web_password", "rover_mac",
        "mqtt_broker", "mqtt_user", "mqtt_password"]
ALIASES = {"phone_ap_password": ["phoen_ap_password"]}
YAML = "unode-camper-poc.yaml"


def load_env(path: Path) -> dict:
    out = {}
    for raw in path.read_text(encoding="utf-8-sig").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        sep = min([i for i in (line.find(":"), line.find("=")) if i > 0], default=-1)
        if sep < 0:
            continue
        key, val = line[:sep].strip(), line[sep + 1:].strip()
        if len(val) >= 2 and val[0] == val[-1] and val[0] in "\"'":
            val = val[1:-1]
        out[key] = val
    return out


def main() -> int:
    args = sys.argv[1:] or ["check"]
    env_path = Path(os.environ.get("UNODE_ENV_FILE", REPO.parent / "home_automation" / ".env"))
    if not env_path.is_file():
        print(f"env file not found: {env_path} (set UNODE_ENV_FILE)")
        return 2
    data = load_env(env_path)
    found, missing = {}, []
    for k in KEYS:
        for name in [k] + ALIASES.get(k, []):
            if data.get(name):
                found[k] = data[name]
                break
        else:
            missing.append(k)
    if args[0] == "check":
        for k in KEYS:
            print(f"{k:22} {'set' if k in found else 'MISSING'}")
        return 1 if missing else 0
    if missing:
        print("missing in .env:", ", ".join(missing))
        return 2

    env = dict(os.environ)
    env.update(found)
    env.setdefault("ESPHOME_ESP_IDF_PREFIX", r"C:\ESPHome\idf")
    py = os.environ.get("UNODE_ESPHOME_PYTHON", r"C:\ESPHome\venv312\Scripts\python.exe")
    base = [py, "-m", "esphome"]
    cwd = REPO / "esphome"
    host = args[1] if len(args) > 1 else "10.0.0.32"
    if args[0] == "compile":
        cmds = [base + ["compile", YAML]]
    elif args[0] == "upload":
        cmds = [base + ["upload", YAML, "--device", host]]
    elif args[0] == "run":
        cmds = [base + ["compile", YAML], base + ["upload", YAML, "--device", host]]
    else:
        cmds = [base + args + ([YAML] if args[0] in ("config", "logs", "clean") else [])]
    for c in cmds:
        rc = subprocess.call(c, cwd=cwd, env=env)
        if rc:
            return rc
    return 0


if __name__ == "__main__":
    sys.exit(main())

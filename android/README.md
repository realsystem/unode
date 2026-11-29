# UNODE Monitor

Part of the unode repo (`android/`). Firmware side of the contract: `esphome/components/unode_status` (GET `/status`); HA side: `homeassistant/`.

A small native Android app (Kotlin, Jetpack Compose, Material 3) that finds a UNODE node on the local Wi-Fi network (typically
the phone's own hotspot), checks that it is alive over HTTP, and shows its connection status and current IP address.
No cloud, no account, no backend. Package `com.unode.monitor`, minSdk 29 (Android 10), compile/target SDK 37 (Android 17).

> Status of this build: it **compiles, and the 19 unit tests pass** (including the real HTTP client against a fake UNODE node).
> It has **not been run on a phone or emulator yet**: discovery on a real hotspot is UNVERIFIED until you run the
> checklist below.

## What it does

1. Finds the UNODE node by itself, in this order (all at once, first valid answer wins):
   - **mDNS / DNS-SD** with the platform `NsdManager`, service type `_http._tcp.` (no external mDNS library);
   - the well-known name **`unode-camper-01.local`** (works only where the phone's resolver supports mDNS names);
   - a **scan of the phone's own private /24 networks** (port 80, then `/status`), because many phones do not browse mDNS on
     their own hotspot interface. It starts after 5 s and repeats every 30 s while searching.
   A candidate only counts if `GET /status` answers with an *online* JSON body, so printers and TVs are ignored.
2. Checks `GET http://<ip>:80/status` every **5 s** (OkHttp, connect/read timeout 2 s, coroutines, never on the main thread).
   It is **connected** only for HTTP 2xx and a JSON body with `"status": "online"`.
3. Shows a big indicator: **CONNECTED** (green), **SEARCHING** (amber), **DISCONNECTED** (red), plus device name, IP, port,
   response time (ms), last response time, device uptime, and how the device was found.
4. After **2 failed checks** (about 10 s) it shows DISCONNECTED and looks for the device again in parallel (it may have a new IP)
   while still checking the old address, so it reconnects by itself on the same or a new address (UNODE node reboot, IP change,
   hotspot restart, Wi-Fi change).
5. **Open webpage** opens `http://<ip>:80/` in the browser. **Rediscover** forgets the address and searches again.
6. **Manual address** (optional): switch it on, type an IP (or `ip:port`, or a host name), **Test**, **Save**. Switch it off and
   Save to go back to automatic discovery. It is stored on the phone only.

It runs only while the screen is visible: monitoring, discovery and the clock stop in `onStop` and restart in `onStart`.
There is no background service.

## Build

Requirements: JDK 17 or newer, Android SDK platform **37.2** (`platforms;android-37.2`) and build-tools 37, Gradle 9.9
(the wrapper downloads it). This machine was set up like this (user-level, no admin):

```
C:\Android\jdk       Temurin JDK 21
C:\Android\Sdk       cmdline-tools, platform-tools, platforms;android-37.0 and 37.2, build-tools;37.0.0
```

```
set JAVA_HOME=C:\Android\jdk
set ANDROID_HOME=C:\Android\Sdk
gradlew.bat assembleDebug          # app\build\outputs\apk\debug\app-debug.apk (stays in the build folder)
gradlew.bat assembleRelease        # app\build\outputs\apk\release\app-release.apk -> also C:\shared\UNODEMonitor-release.apk
gradlew.bat testDebugUnitTest      # 19 unit tests
gradlew.bat lintDebug
```

`local.properties` (git-ignored) holds `sdk.dir`. Compose 1.13 needs API 37.1 or newer to compile, hence `release(37) { minorApiLevel = 2 }`
in `app/build.gradle.kts`; `targetSdk` is 37.

If a PC antivirus re-signs HTTPS (Avast "Web Shield"), Gradle's JVM rejects the certificate. A fix that worked here: in
`%USERPROFILE%\.gradle\gradle.properties` add `systemProp.javax.net.ssl.trustStoreType=Windows-ROOT` (and set the same as
`JAVA_TOOL_OPTIONS=-Djavax.net.ssl.trustStoreType=Windows-ROOT` for `sdkmanager`).

### Release signing

The release build is signed when `keystore.properties` (git-ignored) exists next to `settings.gradle.kts`:

```
storeFile=unode-release.jks
storePassword=...
keyAlias=unode
keyPassword=...
```

A **local test key** was generated here (`unode-release.jks`, git-ignored, valid 10000 days). It is fine for sideloading on your
own phone. **Make your own key before you share the app** (`keytool -genkeypair -v -keystore my.jks -alias unode -keyalg RSA
-keysize 2048 -validity 10000`) and keep it and its passwords out of git. Without `keystore.properties` the release APK is unsigned.

## Install

Debug or release APK on the phone (USB debugging on):

```
adb install -r app\build\outputs\apk\release\app-release.apk
```

or copy the APK to the phone and open it (allow "install unknown apps" for the file manager once).
Every `assembleRelease` also copies the APK to the shared folder **`C:\shared`** as `UNODEMonitor-release.apk` (set the `UNODE_APK_DIR`
environment variable to use another folder; the name is fixed in `app/build.gradle.kts`). The debug APK is not shared.

On Android 17 the first start asks for **local network access**. Allow it: without it the phone may not reach the UNODE node.
No location permission is requested.

## UNODE node firmware requirements

UNODE nodes are named `unode-<purpose>-<nn>` (for example `unode-camper-01`, `unode-gen-01`, `unode-pump-01`); the same name is the
mDNS host name. The app finds any node that follows this table, whatever its purpose.

| Item | Value |
|---|---|
| Wi-Fi | station on the phone's hotspot or any other network (2.4 GHz) |
| mDNS host name | the node name, for example `unode-camper-01` (`unode-camper-01.local`) |
| mDNS service | `_http._tcp`, port **80** |
| `GET /status` | HTTP 200, JSON: `{"device":"unode-camper-01","status":"online","uptime":12345}` (`uptime` = seconds since boot, optional), **no password** |
| `GET /` | the node's web page; the button opens it |
| Keep it simple | answer `/status` fast (well under 2 s) and close the connection after the reply |

**UNODE camper node (ESPHome): done.** The camper firmware serves `/status` through the local component
`esphome/components/unode_status` of the unode repo (PR 19); the rest of its web server stays behind the password. Checked from a PC:
200 JSON, 401 on other paths. The app-on-phone check is still open.

Other UNODE node types add the same two lines to their ESPHome YAML (`external_components` pointing at that folder, and
`unode_status:` with `device: ${name}`); UNODE node only. A plain Arduino-UNODE node node can do it like this:

```cpp
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>

const char *NODE = "unode-demo-01";
const char *WIFI_SSID = "YOUR_HOTSPOT";
const char *WIFI_PASS = "YOUR_PASSWORD";
WebServer server(80);

void handleStatus() {
  char body[112];
  snprintf(body, sizeof body, "{\"device\":\"%s\",\"status\":\"online\",\"uptime\":%lu}", NODE, millis() / 1000UL);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", body);
}

void setup() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(250);
  MDNS.begin(NODE);
  MDNS.addService("http", "tcp", 80);
  server.on("/status", handleStatus);
  server.on("/", [] { server.send(200, "text/html", "<h1>UNODE node</h1>"); });
  server.begin();
}

void loop() { server.handleClient(); }
```

## Project structure

```
app/src/main/java/com/unode/monitor/
  MainActivity.kt              single activity, lifecycle start/stop, Android 17 permission, "open in browser"
  model/DeviceStatus.kt        ConnectionState, CheckResult, MonitorUiState
  model/Endpoint.kt            host + port, URL building, parsing of what the user types
  network/UnodeClient.kt       GET /status with OkHttp (2 s timeouts) + StatusParser
  network/DeviceDiscovery.kt   NsdManager browse + resolve (one listener at a time, API 34+ callback and legacy resolve)
  network/SubnetScanner.kt     fallback scan of the phone's own /24 networks
  data/SettingsRepository.kt   DataStore: manual address on/off and the address
  ui/MonitorViewModel.kt       the one monitoring loop (find, check every 5 s, lose, rediscover)
  ui/MonitorScreen.kt          Compose screen; ui/Format.kt time and uptime text; ui/theme/Theme.kt
app/src/test/...               Endpoint parsing, StatusParser, UnodeClient against a fake UNODE node, formatting
```

Tunables are constants at the bottom of `MonitorViewModel.kt` (5 s interval, 2 failures to lose, 15 s rediscovery cooldown) and in
`UnodeClient.defaultClient()` (2 s timeouts).

## Testing checklist (on a real phone and UNODE node)

1. **Setup:** phone hotspot on (2.4 GHz); UNODE node flashed with the example above and joined to the hotspot; open UNODE Monitor.
2. **Automatic discovery:** the indicator goes amber (SEARCHING), then green within about 10 s. Note "Found by" (mDNS, network scan or
   unode-camper-01.local) so you know which method works on your phone.
3. **IP address:** it matches the UNODE node's serial output / the phone's hotspot client list.
4. **Health check:** response time shows (ms) and "Last response" ticks; uptime grows.
5. **UNODE node reboot:** reset the UNODE node -> after about 10 s red, then green again by itself; uptime restarts from 0.
6. **UNODE node Wi-Fi loss:** switch the hotspot off for the UNODE node (or power it off) -> red; back on -> green without touching the app.
7. **IP change:** restart the hotspot so the UNODE node gets another address -> red, then green with the new IP shown.
8. **Manual IP:** switch "Manual address" on, enter the IP, **Test** (OK + ms), **Save** -> "Found by: manual address"; switch off, Save ->
   back to automatic discovery. A wrong IP ends red; an invalid text cannot be saved.
9. **Background/foreground:** press Home for a minute, come back -> it re-checks at once; confirm no activity while the app is hidden
   (Android Studio profiler, or `adb shell dumpsys netstats` / battery stats).
10. **Hotspot restart:** turn the phone hotspot off and on -> amber/red, then green when the UNODE node rejoins.
11. **Android 17 only:** deny local network access -> the red card appears; tap Allow -> discovery starts.
12. **Open webpage:** the button opens `http://<ip>:80/` in the browser.

## Limitations

- **Hotspot client isolation:** some phones, tablets and routers isolate Wi-Fi clients (AP isolation / "client isolation"): the UNODE node
  and the phone then cannot talk to each other at all, and no discovery method can help. Usually the phone that *runs* the hotspot
  can reach its clients, but a *second* phone on the same hotspot may not.
- **mDNS on a hotspot:** when the phone is the hotspot (it has no Wi-Fi client connection), Android's mDNS browse often does not
  cover the hotspot interface, and the system resolver may not resolve `unode-camper-01.local`. That is why the network scan fallback and the
  manual address exist. UNVERIFIED on your phone model until you run the checklist.
- **Scan cost:** the scan opens at most 24 parallel short connections to port 80 on your own private /24 networks, only while
  searching, at most every 30 s. It never leaves the local network.
- **Cleartext HTTP:** the UNODE node serves plain HTTP, so the app allows cleartext traffic (`network_security_config.xml`). Anyone on the
  same hotspot could read the `/status` JSON; do not put secrets in it.
- **Android 17:** apps targeting API 37 need the `ACCESS_LOCAL_NETWORK` runtime permission; the app asks for it at start.
- **Foreground only:** no background monitoring or notifications by design.
- **Uptime unit:** `uptime` is read as seconds.

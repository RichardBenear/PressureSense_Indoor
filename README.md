# PressureSense Indoor Display

PressureSense Indoor is the dedicated indoor client for the PressureSense irrigation pressure-monitoring system. It runs on a Waveshare ESP32-S3-Touch-LCD-7 board, connects over WiFi to the PressureSense Master controller's WebSocket endpoint, and renders a live LVGL dashboard — pressure gauge, status stats, scrolling pressure-history chart, active-zone card — plus an interactive sprinkler zone map, both mirroring data already shown on the master's web UI.

## System overview

- **PressureSense Master (master, separate repo)** — the scheduler and LoRa master. Reads the pressure sensor, runs the zone schedule, commands the Yard/Field relay boards, and serves both a web UI and a `/ws` WebSocket feed of live sensor/config data.
- **PressureSense Indoor (this repo)** — a read-mostly WebSocket client. It never drives the irrigation system directly; it subscribes to the master's `sensorUpdate`/`configData`/`manualZoneStatus`/`ack` messages and renders them on its own touchscreen. The only command it initiates itself is `getConfig` on connect.
- **Cloudflare relay Worker (`PressureSense_App`, separate from this repo)** — a second, independent WebSocket link ([src/relay_client.h/.cpp](src/relay_client.h)) that fans out everything the master emits to remote browsers, and relays a narrow allowlist of commands back in (`getSchedule`, `saveSchedule`, `getSchedulesEnabled`, `setSchedulesEnabled`, `manualZone`, `manualProgram`, `getWeatherState`, `getWeatherLog`, `getWeatherCache`, `getCalibration`, `getWeatherSettings` — enforced by `relay_command_allowed()` in [src/message_handler.cpp](src/message_handler.cpp)). This is the only path by which the Indoor unit forwards a write command to the master.
- **Yard / Field remotes (PressureSense_ValveNode, separate firmware)** — dumb relay executors commanded by the master over LoRa; this Indoor Monitor never talks to them directly.
- **OTA update server ([src/ota_server.h/.cpp](src/ota_server.h))** — an [ElegantOTA](https://github.com/ayushsharma82/ElegantOTA) endpoint on a small `AsyncWebServer`, started right after WiFi comes up so firmware can be flashed at `http://<device-ip>/update` without USB. Password-gated (HTTP Basic Auth) via `OTA_USERNAME`/`OTA_PASSWORD` in `secrets.h`.

This README covers what lives in this repo, the wire protocol it speaks, and how to build/flash it.

## Hardware

| Component | Notes |
| --- | --- |
| MCU | ESP32-S3 (N8R8: 8MB QIO flash, 8MB Octal/OPI PSRAM), `esp32-s3-devkitc-1` board definition |
| Display/board | Waveshare ESP32-S3-Touch-LCD-7 — 7", 800×480, 16-bit RGB parallel panel |
| Touch | GT911 capacitive touch controller (I²C) |
| IO expander | CH422G — drives backlight and LCD/touch reset lines over I²C |
| UI framework | [LVGL](https://lvgl.io/) 8.3, rendered straight to the RGB panel (no separate GFX driver layer) |
| Connectivity | WiFi (station mode) + mDNS resolution of `pressure-sense.local` |

Pin assignments, panel geometry, and the CH422G/GT911 register constants are `#define`d at the top of [src/display_driver.h](src/display_driver.h).

### Display buffering

The RGB panel is configured with two full PSRAM frame buffers (`flags.double_fb`) plus a small internal-SRAM bounce buffer (`bounce_buffer_size_px`, 16 lines) that the driver's own DMA-EOF interrupt keeps refilled from PSRAM — this decouples the panel's real-time pixel clock from PSRAM bus contention with WiFi/TCP traffic, which otherwise causes visible tearing. LVGL renders directly into the two panel-owned buffers via `direct_mode` (true page-flip: `esp_lcd_rgb_panel_get_frame_buffer()` + `lv_disp_draw_buf_init()`), and `lvgl_flush_cb` only triggers the actual buffer flip on the *last* flush of a refresh pass (`lv_disp_flush_is_last()`) — flipping on an earlier, partial flush would let the panel start scanning out a buffer before a slower widget redraw elsewhere in the same pass has finished, showing stale content underneath.

A separate, intermittent (tens-of-minutes-scale) vertical-shift/pixel-artifact bug was chased at length here — it traces to the well-documented ESP32-S3 RGB LCD failure mode where the bounce-buffer refill can't keep up with the pixel clock under PSRAM bus contention (see [Espressif's RGB LCD guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/lcd/rgb_lcd.html)). `bounce_buffer_size_px` tuning alone didn't reliably fix it (40 lines was worse than 20, but so was 10); lowering `pclk_hz` from 16MHz to 12MHz (`lcd_panel_init()` in `display_driver.cpp`) is what actually confirmed clean on hardware (1hr+ shift-free at 12MHz vs. reliably reproducing within 15min at 16MHz). Don't raise `pclk_hz` back up, or retune the bounce buffer, without re-running that kind of soak test — the failure is intermittent enough that a few clean minutes doesn't mean much.

### Backlight

The CH422G-driven backlight (`display_driver.h/.cpp`) turns off after an idle timeout (`display_set_sleep_timeout()`, 10 minutes by default) and wakes on touch. It also stays on — and wakes immediately if already off — for as long as any zone is running, scheduled or manual (`display_set_zone_active()`, driven from `ui_manager.cpp`'s `sensorUpdate`/`manualZoneStatus` handlers). That "is a zone active" check is deliberately based on `zoneNumber`/`ManualRun` presence, not the `allOff` field — see the note on `allOff` below.

## UI

A shared header (logo + CHART/MAP nav buttons) sits above an `lv_tabview` with its built-in tab bar hidden, so navigation always goes through the header buttons in [src/ui/ui_manager.cpp](src/ui/ui_manager.cpp).

| Tab | Files | Purpose |
| --- | --- | --- |
| Dashboard | `src/ui/ui_dashboard.h/.cpp` | Live PSI gauge with color-coded arc, AVG PSI / STATUS / RUNTIME / REMAINING stat cards (RUNTIME shows a compact "xx% : x.xmm" Wx Adj/Deficit sub-line whenever weather auto-adjust is on for the active zone or manual program run), active-zone card (or an idle panel when no zone is active), a scrolling 480-point pressure history chart with out-of-range highlighting and dashed zone-change markers, and a footer (system/location/sample-rate/WiFi/uptime). A manual run overrides the zone card and contributes its own chart marker, same as a scheduled zone. |
| Map | `src/ui/ui_map.h/.cpp` + `ui_map_vectors.h` | Renders the sprinkler layout as triangulated LVGL polygons, highlights the active zone's coverage shape, and auto-zooms/pans to the yard's bounding box when a yard zone is running. A manual run highlights/zooms the same way, overriding whatever the schedule is currently reporting. |

A toast (bottom-of-screen banner) surfaces `ack` responses from write commands, success or failure.

| Dashboard tab | ![Dashboard tab showing live PSI gauge, stat cards, and pressure history chart](Images/IMG_4396.jpeg)  
| Map tab | ![Map tab showing the triangulated sprinkler layout with the active zone highlighted](Images/IMG_4394.jpeg) 

## WebSocket protocol (summary)

The display opens one outbound WebSocket to `ws://pressure-sense.local:80/ws` ([src/ws_client.cpp](src/ws_client.cpp), via `links2004/WebSockets`) and reconnects automatically on a 3 s interval if dropped, with a heartbeat (ping every 15 s, 3 s pong timeout, 2 misses ≈ 21 s) to detect a stale connection instead of relying solely on the library's TCP-level disconnect. A second, independent connection to the Cloudflare relay Worker ([src/relay_client.h/.cpp](src/relay_client.h)) mirrors every master frame out to remote browsers and relays a small allowlist of commands back in — see the system overview above; it reconnects on a 5 s interval with the same heartbeat pattern.

Both WebSocket clients' blocking I/O (connect, TLS handshake, heartbeat, send) runs entirely on a dedicated FreeRTOS task pinned to core 0 (`net_task` in `main.cpp`), never on the render loop — messages cross to/from the LVGL/render thread (core 1) through small FreeRTOS queues (`ws_poll()`/`relay_poll()`, called every `loop()` iteration), so a slow reconnect or handshake can never stall the display. [src/message_handler.cpp](src/message_handler.cpp) parses each JSON frame (`bblanchon/ArduinoJson`) into the typed structs in [include/data_types.h](include/data_types.h) and dispatches to `ui_manager` from that render-thread poll step.

| Direction | Message / command | Purpose |
| --- | --- | --- |
| Server → client | `sensorUpdate` | Live PSI, active zone, controller, schedule fields — pushed every sample cycle and once on connect |
| Server → client | `configData` | Requested via `getConfig`; the Indoor display only reads `sampleRateSec` off it today. Its `zones` payload is the master's nested site/weather/controllers schedule doc (not a flat per-zone list) and isn't consumed here — the active zone's own fields already arrive fully populated on `sensorUpdate` |
| Server → client | `manualZoneStatus` | Active manual/program runs (bypassing the schedule) — overrides the zone card with a "MANUAL RUN" view, the map highlight/zoom, and the chart's zone-change marker while any run is active; also keeps the backlight awake (see Backlight above) |
| Server → client | `ack` | Success/failure + message for a write command relayed through from a remote browser |
| Server → client | `schedule`, `schedulesEnabled` | Master's replies to `getSchedule`/`getSchedulesEnabled` (and the `setSchedulesEnabled` broadcast) round-tripping through Indoor's Master link on their way to/from the relay fan-out. Indoor has no schedule UI of its own — these are recognized in `msg_handle()` and silently ignored (not logged as unknown); the data only matters to the remote PressureSense-Relay web dashboard |
| Server → client | `weatherState`, `weatherLog`, `weatherCache`, `calibration`, `weatherSettings` | Master's replies to the matching `get*` commands, round-tripping the same way as `schedule`/`schedulesEnabled` above, for the remote Schedule page's Weather & Auto-Adjust panel. Also recognized in `msg_handle()` and silently ignored — no Indoor UI consumes these |
| Server → client | `fileList` | Sent by the master in response to `getFiles`; the Indoor display never sends that command and has no handler for this type, so it's logged as unknown and dropped |
| Client → server | `getConfig` | Sent once on every connect/reconnect to pull config (`sampleRateSec`, etc.) |
| Client → server (via relay only) | `getSchedule`, `saveSchedule`, `getSchedulesEnabled`, `setSchedulesEnabled`, `manualZone`, `manualProgram`, `getWeatherState`, `getWeatherLog`, `getWeatherCache`, `getCalibration`, `getWeatherSettings` | The only commands a remote browser can push through the relay to the master; everything else is dropped by `relay_command_allowed()` |

### `sensorUpdate` field reference

Every field the master's `buildSensorUpdateJson()` puts on the wire. Fields not present in [include/data_types.h](include/data_types.h)'s `SensorData` struct are received but currently ignored by the Indoor display (noted below) — they exist for the master's own web UI.

| Field | Type | Notes |
| --- | --- | --- |
| `psi` | float | Live, calibrated water pressure (1 decimal) — drives the gauge |
| `rawPsi` | float | Pressure before the calibration offset — *not stored by Indoor* |
| `sampleRateSec` | int | Master's current sample interval, seconds |
| `adcVoltage` | float | Raw ADC voltage behind the reading — *not stored by Indoor* |
| `zoneNumber` | string | Active zone ID; `"0"` means all zones off |
| `zoneName` | string | Active zone's human-readable name |
| `zoneAvgPsi` | float | Configured target PSI for the active zone |
| `status` | string | `"OK"` / `"WARN"` / `"HIGH"` / `"LOW"`, server-computed — prefer this over any client-side PSI/color calc when present |
| `controller` | string | `"Yard"` \| `"Field"` \| `"OFF"` |
| `days` | string | Active-days abbreviation string, e.g. `"Mo We Fr"`, or `"NONE"` when idle — pre-formatted by the master, not a digit code |
| `start` | string | Scheduled start `"HH:MM"`; `"00:00"` means no fixed start |
| `run` | string | Runtime in minutes |
| `remaining` | string | Minutes left in the active run, e.g. `"12m"`; `""` when not computable |
| `mapKey` | string | `lower(controller):zoneNumber`, e.g. `"yard:3"` — matches the map's zone-coverage keys |
| `allOff` | bool | `true` when pressure ≥ 59 PSI. Parsed and stored, but **not used by Indoor for any active-zone/idle logic** — see the note under Idle state below |
| `simMode` | bool | `true` when the master is injecting a synthetic PSI reading for testing — *not stored by Indoor* |
| `weatherAutoAdjustEnabled` | bool | `site.json`'s `weather.auto_adjust` setting. Gates the RUNTIME card's "Wx Adj / Deficit" sub-line (`set_runtime_wx()` in `ui_dashboard.cpp`) — only shown when true |
| `weatherAdjustPct` | float | Active zone's live weather adjustment percentage (100 = neutral) — shown in the RUNTIME sub-line alongside `deficitMm` |
| `deficitMm` | float | Active zone's current soil-water deficit (mm) — shown in the RUNTIME sub-line |
| `time` / `date` | string | Wall clock from the master; only `time` is stored (shown in the footer) |
| `location` | string | Site label shown in the footer |

### Domain logic mirrored from the master

**PSI status** (`status` field, server-computed by `buildPressureStatus()` — mirrors `updateStatStatus()` in the master's `data/index.js`). Takes precedence over any client-side PSI/color calculation when present:

| Condition | `status` |
| --- | --- |
| `zoneAvgPsi > 0` and `\|psi − zoneAvgPsi\| ≥ 4.0` | `HIGH` (psi above target) or `LOW` (psi below target) |
| `zoneAvgPsi > 0` and `\|psi − zoneAvgPsi\| ≥ 2.0` | `WARN` |
| `zoneAvgPsi > 0`, deviation < 2.0 | `OK` |
| No `zoneAvgPsi` target (e.g. all zones off) | `OK` if psi ≥ 35, `WARN` if psi ≥ 25, else `LOW` |

**PSI color thresholds** (`psiLevel()` in `data_types.h`) — client-side fallback, used only before `status` is available (e.g. before the first message arrives): `<25` LOW/red, `25–34` CAUTION/amber, `≥35` OK/green-blue.

**Zone deviation alert** (`zoneDeviationAlert()` in `data_types.h`) — flags a chart sample red when `zoneAvgPsi` is set (i.e. a zone is active) and live PSI is more than 5 below it. This is a simpler, purely client-side heuristic distinct from `status` above (it only flags low pressure, doesn't distinguish `WARN`/`HIGH`); its threshold has drifted slightly from the master's own equivalent chart-marking constant (`PRESSURE_ALERT_DEVIATION` = 4), so don't expect the two to highlight in perfect lockstep.

**Idle state** — the active-zone card, the map highlight, and this alert all key off `zoneNumber == "0"` (or, for the map/card, an empty `manualZoneStatus` runs list) — not `allOff`. `allOff` is a pressure-recovery heuristic on the master (`currentPressure >= ZONES_ALL_OFF_PSI`, 59 PSI): on this system's pressure-tank setup, a refill snaps straight to ~62 PSI and then decays over *hours* back down to the ~40 PSI low-pressure cutoff, so `allOff` reads "not idle" for a large fraction of every normal idle cycle — it was tried for this early on and produced a genuinely broken idle/backlight/highlight state (see git history), not just an imprecise one. Only the master's own PSI gauge color threshold still uses it, which is a legitimate use of a pressure value.

**Simulation mode** — the master sets `simMode: true` while injecting a synthetic PSI reading for testing; Indoor doesn't currently surface this anywhere.

**Wx Adj / Deficit sub-line** (`set_runtime_wx()` in `ui_dashboard.cpp`) — shown under the RUNTIME stat only when `weatherAutoAdjustEnabled` is true, and only for a scheduled zone or a manual **program** run (`ManualRun.isProgram`); hidden for a manual **zone** run, since starting a zone manually with an explicit minute count bypasses weather adjustment entirely on the master (`startManualZoneRun()`) — showing a percentage there would imply an adjustment that isn't actually happening. Compact "xx% : x.xmm" format, not the fuller "Wx Adj xx% : Deficit xx.x mm" text the web pages use — the RUNTIME card's ~83px width at the smallest compiled font (12px; `lv_conf.h` doesn't enable 10px) can't fit the longer text.

### Tracing a field back to the master

All master-side logic lives in a single `src/main.cpp` in the PressureSense_Master repo:

| Function | What it produces |
| --- | --- |
| `buildSensorUpdateJson()` | Exact field names/types for `sensorUpdate` |
| `buildPressureStatus()` | `status` thresholds (mirrors `updateStatStatus()` in `data/index.js`) |
| `getZoneRemainingMinutes()` | `remaining` field calculation |
| `isWeatherAutoAdjustEnabled()`, `lookupZoneWeatherAdjustPct()`, `lookupZoneDeficitMm()` | `weatherAutoAdjustEnabled`/`weatherAdjustPct`/`deficitMm` field values |
| `buildMapKey()` | `mapKey` field format |
| `formatDaysForDisplay()` | `days` field format |
| `buildConfigDataJson()` | Exact field names in the `configData` response |
| `onWsEvent()` | Every accepted `cmd` value and its server-side behavior |

## Project structure

```
src/main.cpp              Setup/loop: splash screen, WiFi connect, mDNS, wiring
                           message_handler callbacks into ui_manager, WS init,
                           starts the dedicated network task; loop() just
                           drains queues (ws_poll/relay_poll) + display_tick()
src/display_driver.h/.cpp Waveshare panel pin map, CH422G/GT911 init, LVGL tick,
                           RGB panel bounce buffer + true page-flip double
                           buffering (see "Display buffering" above), backlight
                           idle-timeout + zone-active override (see "Backlight")
src/ws_client.h/.cpp       WebSocket connect/reconnect/heartbeat/send (master link) —
                           all blocking I/O runs on the network task; ws_poll()
                           drains inbound messages onto the render thread
src/relay_client.h/.cpp    Secure WebSocket to the Cloudflare relay Worker (remote-browser
                           fan-out) — same network-task/queue pattern as ws_client
src/ota_server.h/.cpp      ElegantOTA on an AsyncWebServer for over-the-air flashing at
                           http://<device-ip>/update (password-gated); polled from net_task
src/message_handler.h/.cpp JSON frame parsing -> typed structs -> callbacks; relay command allowlist
src/ui/ui_manager.h/.cpp   Header nav, tabview, toast, sensor/config/ack routing
src/ui/ui_dashboard.h/.cpp Dashboard tab: gauge, stats, chart, zone/idle cards
src/ui/ui_map.h/.cpp       Map tab: zone coverage rendering, zoom/pan to zone,
                           scheduled + manual zone highlighting
src/ui/ui_map_vectors.h    Generated triangulated map geometry (see tools/)
src/ui/water_waves_bg.cpp  Generated LVGL image data for the dashboard background
include/data_types.h       SensorData/ConfigData/AckData/ManualStatusData structs,
                           PSI logic
include/lv_conf.h          LVGL build configuration
include/secrets.example.h  Template for include/secrets.h (WiFi creds, relay token,
                           OTA username/password, git-ignored)
data/sprinkler_mapVer6.svg Source sprinkler layout SVG (QCAD export)
data/zone_mappings.txt     Maps SVG qs:layer names to controller/zone numbers
tools/dxf_to_svg.py        Converts a QCAD/AutoCAD DXF sprinkler drawing to SVG
tools/generate_map_vectors.py    Regenerates ui_map_vectors.h from the SVG + zone_mappings.txt
tools/generate_water_waves_bg.ps1 Regenerates water_waves_bg.cpp from Images/water_waves.jpg
CAD/7-TFT-enclosure.FCStd  FreeCAD source for the 3D-printed display enclosure
Images/                    Reference photos (board dimensions, enclosure, background
                           source art, UI screenshots)
platformio.ini             Board/framework/library config (waveshare_7inch_lcd env)
```

## Getting started

1. **WiFi credentials + relay token + OTA password** — copy [include/secrets.example.h](include/secrets.example.h) to `include/secrets.h` (git-ignored) and fill in `ssid`, `password`, `RELAY_TOKEN` (the shared secret the device presents to the Cloudflare relay Worker), and `OTA_USERNAME`/`OTA_PASSWORD` (HTTP Basic Auth for the `/update` endpoint below).
2. **Server address** — the display always connects to `pressure-sense.local:80/ws` (`SERVER_HOST`/`SERVER_PORT`/`SERVER_PATH` in `main.cpp`) plus `relay.pressure-sense.app:443/device` (`RELAY_HOST`/`RELAY_PORT`/`RELAY_PATH`, also in `main.cpp`); the master must be reachable via mDNS on the same network for the first link, the relay link works over the open internet.
3. **Build & flash (USB)**:
   ```
   pio run -e waveshare_7inch_lcd --target upload
   ```
   (`upload_port` defaults to `COM12` in `platformio.ini` — adjust for your machine.)
4. **Flash over the air** (once the device has WiFi and is already running this firmware) — browse to `http://<device-ip>/update`, sign in with `OTA_USERNAME`/`OTA_PASSWORD`, and upload a new `firmware.bin` built via `pio run -e waveshare_7inch_lcd`.
5. **Monitor serial output**:
   ```
   pio device monitor
   ```

### Boot sequence (serial log markers)

```
[BOOT] PressureSense Indoor Display
[WiFi]  Connecting / Connected
[OTA]   Server started — flash at http://<device-ip>/update
[mDNS]  Resolving pressure-sense.local
[WS]    Connecting / Connected / Disconnected (auto-reconnect every 3s)
[RELAY] Connecting / Connected to Worker / Disconnected (auto-reconnect every 5s)
[BOOT]  Network task started on core 0
```

## Regenerating generated assets

Both of the following are committed to git like any other source file — they are **not** wired into the PlatformIO build, so re-run them manually and commit the result whenever their inputs change:

- **`tools/generate_map_vectors.py`** — run after editing `data/sprinkler_mapVer6.svg` or `data/zone_mappings.txt`. Stitches QCAD's tessellated path fragments back into closed loops and ear-clip triangulates them (LVGL's software renderer only draws convex polygons) into `src/ui/ui_map_vectors.h`.
- **`tools/generate_water_waves_bg.ps1`** — run after replacing the dashboard background art. Resizes/crops the source image to 800×426 and emits it as a raw RGB565 LVGL image array in `src/ui/water_waves_bg.cpp`.
- **`tools/dxf_to_svg.py`** — converts a QCAD/AutoCAD DXF export to the SVG consumed by `generate_map_vectors.py`, preserving layer names/colors. Run this first if the sprinkler layout itself changed in CAD.

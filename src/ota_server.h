#pragma once

// Wraps ElegantOTA on an AsyncWebServer so firmware can be flashed at
// http://<device-ip>/update instead of over USB. Async by design so it never
// blocks lv_timer_handler() on core 1 or the WebSocket loops on core 0.

// Starts the web server and ElegantOTA endpoint. Call once, after WiFi is up.
void ota_init();

// Lightweight housekeeping ElegantOTA needs every cycle (post-update reboot,
// etc). Call from the network task alongside ws_loop()/relay_loop().
void ota_loop();

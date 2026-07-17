#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "display_driver.h"
#include "ws_client.h"
#include "message_handler.h"
#include "ui/ui_manager.h"
#include "../include/secrets.h"
#include "relay_client.h"
#include "ota_server.h"

#define SERVER_HOST "pressure-sense.local"
#define SERVER_PORT  80
#define SERVER_PATH  "/ws"

// Cloudflare relay Worker. Keep the token in secrets.h alongside WiFi creds,
// not inline here.
#define RELAY_HOST  "relay.pressure-sense.app"
#define RELAY_PORT  443
#define RELAY_PATH  "/device"
// RELAY_TOKEN comes from secrets.h (git-ignored), same as ssid/password.

// ── WiFi connect with status feedback ────────────────────────────────────────
static void wifi_connect() {
    Serial.printf("[WiFi] Connecting to %s", ssid);
    WiFi.mode(WIFI_STA);
    // Credentials come from secrets.h and WiFi.begin() runs explicitly every
    // boot/reconnect below — nothing depends on the driver's own NVS-backed
    // storage. Flash and PSRAM share one SPI bus on the ESP32-S3, so every
    // NVS write briefly disables the flash cache and can stall the CPU long
    // enough to starve the RGB LCD's bounce-buffer refill (a documented
    // trigger for the screen-shift bug we're chasing in display_driver.cpp).
    WiFi.persistent(false);
    WiFi.setSleep(false);
    WiFi.begin(ssid, password);

    uint32_t t = millis();
    while (WiFi.status() != WL_CONNECTED) {
        delay(250);
        Serial.print('.');
        lv_timer_handler();  // keep display alive during connect
        if (millis() - t > 15000) {
            Serial.println("\n[WiFi] Timeout — retrying");
            WiFi.disconnect();
            WiFi.begin(ssid, password);
            t = millis();
        }
    }
    Serial.printf("\n[WiFi] Connected: %s\n", WiFi.localIP().toString().c_str());
}

// ── Network task ──────────────────────────────────────────────────────────────
// Owns both WebSocketsClient .loop() calls (and their blocking reconnects,
// heartbeat pings, and sends) on core 0, away from the render loop on core 1,
// so a slow/blocking network operation can never stall lv_timer_handler().
static void net_task(void*) {
    for (;;) {
        ws_loop();
        relay_loop();
        ota_loop();
        vTaskDelay(pdMS_TO_TICKS(10));  // yields core 0; required to avoid tripping the IDLE0 watchdog
    }
}

// ── mDNS resolve helper ───────────────────────────────────────────────────────
static bool mdns_start() {
    if (!MDNS.begin("indoor-display")) {
        Serial.println("[mDNS] Failed to start");
        return false;
    }
    // Advertise our own OTA/update endpoint so Bonjour-aware browsers/tools
    // can discover it without already knowing the "indoor-display" hostname.
    MDNS.addService("http", "tcp", 80);
    // Query the server; this pre-warms the mDNS cache so ws_client resolves fast
    int n = MDNS.queryService("http", "tcp");
    Serial.printf("[mDNS] Found %d HTTP service(s)\n", n);
    return true;
}

// ── setup ─────────────────────────────────────────────────────────────────────
void setup() {
    Serial.begin(115200);
    delay(100);
    Serial.println("[BOOT] PressureSense Indoor Display");

    // 1. Display + LVGL must come up before WiFi so the splash stays visible
    display_init();

    // Splash screen
    lv_obj_t* splash = lv_obj_create(lv_scr_act());
    lv_obj_set_size(splash, 800, 480);
    lv_obj_set_style_bg_color(splash, lv_color_hex(0x1A1A2E), 0);
    lv_obj_set_style_border_width(splash, 0, 0);
    lv_obj_t* s_title = lv_label_create(splash);
    lv_label_set_text(s_title, "PressureSense");
    lv_obj_set_style_text_font(s_title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_title, lv_color_hex(0x2979FF), 0);
    lv_obj_align(s_title, LV_ALIGN_CENTER, 0, -30);
    lv_obj_t* s_sub = lv_label_create(splash);
    lv_label_set_text(s_sub, "Connecting to network…");
    lv_obj_set_style_text_font(s_sub, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_sub, lv_color_hex(0x8899AA), 0);
    lv_obj_align(s_sub, LV_ALIGN_CENTER, 0, 20);
    lv_timer_handler();

    // 2. WiFi
    wifi_connect();

    // 2b. OTA update server — up as soon as WiFi is, so a flash can happen
    // even if the Master link never comes up.
    ota_init();

    // 3. mDNS
    lv_label_set_text(s_sub, "Resolving pressure-sense.local…");
    lv_timer_handler();
    mdns_start();

    // 4. Wire up message callbacks before connecting WebSocket
    msg_set_sensor_cb  ([](const SensorData&        d){ ui_manager_on_sensor(d);   });
    msg_set_config_cb  ([](const ConfigData&        d){ ui_manager_on_config(d);   });
    msg_set_ack_cb     ([](const AckData&           d){ ui_manager_on_ack(d);      });
    msg_set_manual_cb  ([](const ManualStatusData&  d){ ui_manager_on_manual(d);   });

    // 5. Build the main UI (replaces splash)
    lv_obj_del(splash);
    ui_manager_init();
    lv_timer_handler();

    // 6. WebSocket to Master — local display path, plus fan-out to the relay.
    ws_set_message_cb([](const String& raw){
        msg_handle(raw);        // drive the local display (unchanged)
        relay_send(raw);        // Option A: forward everything Master emits
                                // out to remote browsers (no-op if relay down)
    });
    ws_set_status_cb ([](bool ok){ ui_manager_set_connected(ok); });
    ws_init(SERVER_HOST, SERVER_PORT, SERVER_PATH);

    // 7. Relay socket to the Cloudflare Worker. Inbound frames from remote
    //    browsers are allowlist-checked before being forwarded to Master.
    relay_set_message_cb([](const String& raw){
        if (relay_command_allowed(raw))
            ws_send(raw);       // forward permitted command to Master's /ws
        // disallowed commands are dropped inside relay_command_allowed()
    });
    relay_set_status_cb([](bool ok){
        Serial.printf("[RELAY] Link %s\n", ok ? "up" : "down");
        // Optional: surface remote-link status on the display later.
    });
    relay_init(RELAY_HOST, RELAY_PORT, RELAY_PATH, RELAY_TOKEN);

    // 8. Start the network task now that both clients (and their queues) exist.
    xTaskCreatePinnedToCore(net_task, "net_task", 12288, nullptr, 1, nullptr, 0);
    Serial.println("[BOOT] Network task started on core 0");

    Serial.println("[BOOT] Setup complete");
}

// ── loop ──────────────────────────────────────────────────────────────────────
void loop() {
    ws_poll();         // drain Master link inbound queue, fire callbacks here
    relay_poll();      // drain relay link inbound queue, fire callbacks here
    display_tick();    // drive lv_timer_handler
}

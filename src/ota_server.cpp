#include "ota_server.h"

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ElegantOTA.h>

#include "../include/secrets.h"

static AsyncWebServer ota_web_server(80);

void ota_init() {
    ota_web_server.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->send(200, "text/plain", "PressureSense Indoor — firmware update: /update");
    });

    ElegantOTA.begin(&ota_web_server, OTA_USERNAME, OTA_PASSWORD);

    ElegantOTA.onStart([]() {
        Serial.println("[OTA] Update starting");
    });
    ElegantOTA.onProgress([](size_t current, size_t final) {
        static uint32_t last_log = 0;
        if (millis() - last_log > 1000) {
            last_log = millis();
            Serial.printf("[OTA] %u / %u bytes\n", (unsigned)current, (unsigned)final);
        }
    });
    ElegantOTA.onEnd([](bool success) {
        Serial.printf("[OTA] Update %s\n", success ? "complete — rebooting" : "failed");
    });

    ota_web_server.begin();
    Serial.println("[OTA] Server started — flash at http://<device-ip>/update");
}

void ota_loop() {
    ElegantOTA.loop();
}

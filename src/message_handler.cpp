#include "message_handler.h"
#include <ArduinoJson.h>

static SensorCallback         _sensorCb;
static ConfigCallback         _configCb;
static AckCallback            _ackCb;
static ManualStatusCallback   _manualCb;

void msg_set_sensor_cb  (SensorCallback cb)         { _sensorCb   = cb; }
void msg_set_config_cb  (ConfigCallback cb)         { _configCb   = cb; }
void msg_set_ack_cb     (AckCallback cb)            { _ackCb      = cb; }
void msg_set_manual_cb  (ManualStatusCallback cb)   { _manualCb   = cb; }

void msg_handle(const String& raw) {
    // Stack-allocate a small doc for type sniff, then dispatch
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, raw);
    if (err) {
        Serial.printf("[MSG] JSON parse error: %s\n", err.c_str());
        return;
    }

    const char* type = doc["type"] | "";

    // ── sensorUpdate ─────────────────────────────────────────────────────────
    if (strcmp(type, "sensorUpdate") == 0 && _sensorCb) {
        SensorData s;
        float rawPsi = doc["rawPsi"] | (doc["psi"] | 0.0f);
        s.psi          = doc["psi"]          | rawPsi;
        s.sampleRateSec = doc["sampleRateSec"] | 0;
        s.zoneNumber   = (const char*)(doc["zoneNumber"] | "0");
        s.zoneName     = (const char*)(doc["zoneName"]   | "");
        s.zoneAvgPsi   = doc["zoneAvgPsi"] | 0.0f;
        s.status       = (const char*)(doc["status"]     | "");
        s.controller   = (const char*)(doc["controller"] | "");
        s.days       = (const char*)(doc["days"]       | "");
        s.start      = (const char*)(doc["start"]      | "");
        s.run        = (const char*)(doc["run"]        | "");
        s.remaining  = (const char*)(doc["remaining"]  | "");
        s.mapKey     = (const char*)(doc["mapKey"]     | "");
        if (doc["allOff"].is<bool>()) {
            s.allOff = doc["allOff"].as<bool>();
        } else {
            s.allOff = (s.zoneNumber == "0");
        }
        s.weatherAutoAdjustEnabled = doc["weatherAutoAdjustEnabled"] | false;
        s.weatherAdjustPct = doc["weatherAdjustPct"] | 100.0f;
        s.deficitMm        = doc["deficitMm"]        | 0.0f;
        s.time       = (const char*)(doc["time"]       | "");
        s.location   = (const char*)(doc["location"]   | "");
        s.valid      = true;
        _sensorCb(s);
        return;
    }

    // ── configData ────────────────────────────────────────────────────────────
    if (strcmp(type, "configData") == 0 && _configCb) {
        ConfigData c;
        c.sampleRateSec = doc["sampleRateSec"] | 30;
        c.valid = true;
        _configCb(c);
        return;
    }

    // ── ack ───────────────────────────────────────────────────────────────────
    if (strcmp(type, "ack") == 0 && _ackCb) {
        AckData a;
        a.cmd     = (const char*)(doc["cmd"]     | "");
        a.success = doc["success"] | false;
        a.message = (const char*)(doc["message"] | "");
        _ackCb(a);
        return;
    }

    // ── manualZoneStatus ──────────────────────────────────────────────────────
    if (strcmp(type, "manualZoneStatus") == 0 && _manualCb) {
        ManualStatusData m;
        m.weatherAutoAdjustEnabled = doc["weatherAutoAdjustEnabled"] | false;
        JsonArray runs = doc["runs"].as<JsonArray>();
        for (JsonObject r : runs) {
            ManualRun run;
            run.controller      = (const char*)(r["controller"]      | "");
            run.relay           = r["relay"]           | 0;
            run.remainingSec    = r["remainingSec"]    | 0;
            run.totalRunMinutes = r["totalRunMinutes"] | 0;
            run.isProgram       = r["program"]         | false;
            run.programLetter   = (const char*)(r["programLetter"]   | "");
            run.weatherAdjustPct = r["weatherAdjustPct"] | 100.0f;
            run.deficitMm        = r["deficitMm"]        | 0.0f;
            m.runs.push_back(run);
        }
        m.valid = true;
        _manualCb(m);
        return;
    }

    // ── schedule / schedulesEnabled ───────────────────────────────────────────
    // Consumed only by the remote relay path's web dashboard (browsers) via
    // relay_send() in main.cpp — Indoor's own screen has no schedule UI.
    // Recognized here so it isn't logged as an unknown type.
    if (strcmp(type, "schedule") == 0 || strcmp(type, "schedulesEnabled") == 0) {
        return;
    }

    // ── weather (remote-only display, no Indoor UI) ───────────────────────────
    // Same reasoning as schedule/schedulesEnabled above -- these only exist
    // for PressureSense_App's remote Schedule page (Weather & Auto-Adjust
    // panel), relayed blindly via relay_send() in main.cpp.
    if (strcmp(type, "weatherState") == 0 || strcmp(type, "weatherLog") == 0 ||
        strcmp(type, "weatherCache") == 0 || strcmp(type, "calibration") == 0 ||
        strcmp(type, "weatherSettings") == 0) {
        return;
    }

    Serial.printf("[MSG] Unknown type: %s\n", type);
}

bool relay_command_allowed(const String& raw) {
    JsonDocument doc;
    if (deserializeJson(doc, raw)) return false;   // unparseable -> drop
    const char* cmd = doc["cmd"] | "";

    static const char* ALLOWED[] = {
        "getSchedule", "saveSchedule",
        "getSchedulesEnabled", "setSchedulesEnabled",
        "manualZone", "manualProgram",
        "getWeatherState", "getWeatherLog", "getWeatherCache",
        "getCalibration", "getWeatherSettings"
    };
    for (const char* a : ALLOWED)
        if (strcmp(cmd, a) == 0) return true;

    Serial.printf("[RELAY] Blocked disallowed command: %s\n", cmd);
    return false;
}

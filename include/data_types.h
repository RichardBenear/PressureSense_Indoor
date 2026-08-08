#pragma once
#include <Arduino.h>
#include <vector>
#include <functional>

// ── sensorUpdate message ─────────────────────────────────────────────────────
struct SensorData {
    float   psi         = 0.0f;
    int     sampleRateSec = 0;      // 0 means not provided by this message
    String  zoneNumber  = "0";
    String  zoneName;
    float   zoneAvgPsi  = 0.0f;
    String  status;                 // "OK" | "WARN" | "HIGH" | "LOW" — from master's buildPressureStatus()
    String  controller;
    String  days;
    String  start;
    String  run;
    String  remaining;
    String  mapKey;
    bool    allOff      = true;
    // Runtime panel's "Wx Adj / Deficit" sub-line -- weatherAdjustPct/
    // deficitMm describe the same active zone `run` does, only meaningful
    // when weatherAutoAdjustEnabled is true (see Master's
    // buildSensorUpdateJson()/findActiveZoneForDayAndMinutes()).
    bool    weatherAutoAdjustEnabled = false;
    float   weatherAdjustPct   = 100.0f;
    float   deficitMm          = 0.0f;
    String  time;
    String  location;
    bool    valid       = false;    // false until first message received
};

// ── configData message ───────────────────────────────────────────────────────
// Master's "zones" payload is now the nested site/weather/controllers
// schedule doc (see PressureSense_Master's buildCombinedZoneDocJson()), not
// a flat per-zone list -- the Indoor display gets everything it needs about
// the active zone straight from sensorUpdate, so configData is only used
// for the sample rate.
struct ConfigData {
    int  sampleRateSec = 30;
    bool valid         = false;
};

// ── ack message ──────────────────────────────────────────────────────────────
struct AckData {
    String cmd;
    bool   success = false;
    String message;
};

// ── manualZoneStatus message ─────────────────────────────────────────────────
struct ManualRun {
    String controller;         // "yard" / "field" (matches Master's controller id)
    int    relay           = 0;
    int    remainingSec    = 0;
    int    totalRunMinutes = 0;
    bool   isProgram       = false;
    String programLetter;      // set when isProgram is true
    // Only meaningful when isProgram is true -- manual ZONE runs use exactly
    // the minutes picked, bypassing weather adjustment entirely (see
    // Master's startManualZoneRun()), so these are neutral/0 for those.
    float  weatherAdjustPct = 100.0f;
    float  deficitMm        = 0.0f;
};

struct ManualStatusData {
    std::vector<ManualRun> runs;   // empty = no manual run currently active
    bool                   weatherAutoAdjustEnabled = false;
    bool                   valid = false;
};

// ── PSI color thresholds (matches web UI) ────────────────────────────────────
// Names intentionally prefixed — Arduino's esp32-hal-gpio.h defines LOW/HIGH as macros
enum class PsiLevel { PSI_LOW, PSI_CAUTION, PSI_OK };

inline PsiLevel psiLevel(float psi) {
    if (psi < 25.0f)  return PsiLevel::PSI_LOW;
    if (psi < 35.0f)  return PsiLevel::PSI_CAUTION;
    return PsiLevel::PSI_OK;
}

// ── Zone deviation alert ─────────────────────────────────────────────────────
// zoneAvgPsi alone gates this to an active zone -- it's schedule-derived on
// the Master (only populated for the currently active zone), same as
// zoneNumber. allOff is a pressure-recovery heuristic instead and was
// dropped from here: it could suppress a legitimate deviation right as a
// zone starts, before pressure has had time to fall from a recent refill.
inline bool zoneDeviationAlert(const SensorData& s) {
    return s.zoneAvgPsi > 0.0f && s.psi < (s.zoneAvgPsi - 5.0f);
}

// ── Callback signatures ───────────────────────────────────────────────────────
using SensorCallback         = std::function<void(const SensorData&)>;
using ConfigCallback         = std::function<void(const ConfigData&)>;
using AckCallback            = std::function<void(const AckData&)>;
using ManualStatusCallback   = std::function<void(const ManualStatusData&)>;

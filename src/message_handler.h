#pragma once
#include "data_types.h"

// Register callbacks before calling msg_handle()
void msg_set_sensor_cb  (SensorCallback cb);
void msg_set_config_cb  (ConfigCallback cb);
void msg_set_ack_cb     (AckCallback cb);
void msg_set_manual_cb  (ManualStatusCallback cb);

// Parse one raw JSON frame from the server and fire the appropriate callback.
void msg_handle(const String& raw);

// Returns true only for the six commands permitted to reach the Master from a
// remote browser via the relay. Everything else (getConfig, getFiles,
// deleteFile, reset, saveZones) is local-only and dropped if seen from the
// relay. This is THE enforcement point -- Master itself does not distinguish
// local vs relay clients.
bool relay_command_allowed(const String& raw);
#pragma once

// Copy this file to include/secrets.h and fill in your private values.
// include/secrets.h is intentionally ignored by git.

static const char *ssid = "YOUR_WIFI_SSID";
static const char *password = "YOUR_WIFI_PASSWORD";

// Shared secret the Indoor unit presents to the Cloudflare relay Worker's
// /device endpoint. Must match the token the Worker checks against. Generate
// a long random value (e.g. `openssl rand -hex 32`) and keep the real one in
// secrets.h, never here.
#define RELAY_TOKEN "your-relay-device-token-here"

// HTTP Basic Auth gate for the /update OTA endpoint (ElegantOTA). Anyone who
// can reach this device on the LAN and knows these creds can flash new
// firmware, so pick a real password and keep it in secrets.h, never here.
#define OTA_USERNAME "admin"
#define OTA_PASSWORD "your-ota-password-here"

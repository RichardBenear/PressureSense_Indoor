#pragma once
#include <Arduino.h>
#include <functional>

// Outbound secure WebSocket to the Cloudflare relay Worker. Mirrors the
// ws_client interface, but connects with wss:// and carries a device auth
// token. Pure transport -- no JSON parsing lives here; frames are handed
// raw to the message callback, exactly like ws_client.
using RelayMessageCallback = std::function<void(const String&)>;
using RelayStatusCallback  = std::function<void(bool connected)>;

// host = your Worker hostname (e.g. "relay.pressure-sense.app"), port 443,
// path = the device endpoint (e.g. "/device"), token = shared device secret.
void relay_init(const char* host, uint16_t port, const char* path, const char* token);
void relay_loop();                          // call only from the network task
void relay_poll();                          // call every render loop() iteration
void relay_send(const String& json);        // push a frame out to the Worker (non-blocking)
bool relay_connected();
void relay_set_message_cb(RelayMessageCallback cb);
void relay_set_status_cb(RelayStatusCallback cb);
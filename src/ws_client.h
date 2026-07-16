#pragma once
#include <Arduino.h>
#include <functional>

using RawMessageCallback = std::function<void(const String&)>;
using WsStatusCallback   = std::function<void(bool connected)>;

void ws_init(const char* host, uint16_t port, const char* path);
void ws_loop();                         // call only from the network task
void ws_poll();                         // call every render loop() iteration
void ws_send(const String& json);       // send a JSON command string (non-blocking)
bool ws_connected();
void ws_set_message_cb(RawMessageCallback cb);
void ws_set_status_cb(WsStatusCallback cb);

#include "ws_client.h"
#include <WebSocketsClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <cstring>

namespace {
constexpr size_t WS_MSG_SANITY_MAX_LEN = 16384;  // safety net against a malformed/runaway frame
constexpr UBaseType_t WS_QUEUE_DEPTH   = 6;      // arrival cadence ~20s vs ~10ms drain — ample

enum class WsEventKind : uint8_t { Message, Connected, Disconnected };

struct WsInboundItem {
    WsEventKind kind;
    char*       data;  // heap_caps_malloc'd, nul-terminated; nullptr for Connected/Disconnected
    size_t      len;
};

struct WsOutboundItem {
    char*  data;  // heap_caps_malloc'd, nul-terminated
    size_t len;
};

char* ws_dup_payload(const uint8_t* payload, size_t len) {
    char* buf = (char*)heap_caps_malloc(len + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) return nullptr;
    memcpy(buf, payload, len);
    buf[len] = '\0';
    return buf;
}
}  // namespace

static WebSocketsClient   _ws;
static std::atomic<bool>  _connected{false};
static RawMessageCallback _msgCb;
static WsStatusCallback   _statusCb;
static QueueHandle_t      _inboundQ  = nullptr;
static QueueHandle_t      _outboundQ = nullptr;

static void ws_event(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED: {
            _connected = true;
            Serial.println("[WS] Connected");
            WsInboundItem item{WsEventKind::Connected, nullptr, 0};
            if (!_inboundQ || xQueueSend(_inboundQ, &item, 0) != pdTRUE)
                Serial.println("[WS] inbound queue full, dropping Connected event");
            break;
        }
        case WStype_DISCONNECTED: {
            _connected = false;
            Serial.println("[WS] Disconnected — will reconnect in 3 s");
            WsInboundItem item{WsEventKind::Disconnected, nullptr, 0};
            if (!_inboundQ || xQueueSend(_inboundQ, &item, 0) != pdTRUE)
                Serial.println("[WS] inbound queue full, dropping Disconnected event");
            break;
        }
        case WStype_TEXT: {
            if (length == 0) break;
            if (length >= WS_MSG_SANITY_MAX_LEN) {
                Serial.printf("[WS] inbound message too large (%u), dropping\n", (unsigned)length);
                break;
            }
            char* buf = ws_dup_payload(payload, length);
            if (!buf) {
                Serial.println("[WS] inbound message alloc failed, dropping");
                break;
            }
            WsInboundItem item{WsEventKind::Message, buf, length};
            if (!_inboundQ || xQueueSend(_inboundQ, &item, 0) != pdTRUE) {
                Serial.println("[WS] inbound queue full, dropping message");
                heap_caps_free(buf);
            }
            break;
        }
        default:
            break;
    }
}

void ws_init(const char* host, uint16_t port, const char* path) {
    _inboundQ  = xQueueCreate(WS_QUEUE_DEPTH, sizeof(WsInboundItem));
    _outboundQ = xQueueCreate(WS_QUEUE_DEPTH, sizeof(WsOutboundItem));

    Serial.printf("[WS] Connecting to ws://%s:%u%s\n", host, port, path);
    _ws.onEvent(ws_event);
    _ws.begin(host, port, path);
    _ws.setReconnectInterval(3000);

    // Heartbeat: ping every 15s, expect a pong within 3s, treat 2 misses as a
    // dropped link. Detects a stale connection deliberately instead of relying
    // on the library's blunt handshake timeout.
    _ws.enableHeartbeat(15000, 3000, 2);
}

// Call only from the dedicated network task.
void ws_loop() {
    _ws.loop();

    WsOutboundItem out;
    while (_outboundQ && xQueueReceive(_outboundQ, &out, 0) == pdTRUE) {
        if (_connected) {
            _ws.sendTXT(out.data, out.len);
        } else {
            Serial.println("[WS] dropped outbound message: link down");
        }
        heap_caps_free(out.data);
    }
}

// Call every render loop() iteration.
void ws_poll() {
    WsInboundItem item;
    while (_inboundQ && xQueueReceive(_inboundQ, &item, 0) == pdTRUE) {
        switch (item.kind) {
            case WsEventKind::Connected:
                if (_statusCb) _statusCb(true);
                break;
            case WsEventKind::Disconnected:
                if (_statusCb) _statusCb(false);
                break;
            case WsEventKind::Message:
                if (_msgCb) _msgCb(String(item.data));
                break;
        }
        if (item.data) heap_caps_free(item.data);
    }
}

bool ws_connected() { return _connected.load(); }

void ws_send(const String& json) {
    size_t len = json.length();
    if (len >= WS_MSG_SANITY_MAX_LEN) {
        Serial.printf("[WS] outbound message too large (%u), dropping\n", (unsigned)len);
        return;
    }
    char* buf = ws_dup_payload((const uint8_t*)json.c_str(), len);
    if (!buf) {
        Serial.println("[WS] outbound message alloc failed, dropping");
        return;
    }
    WsOutboundItem item{buf, len};
    if (!_outboundQ || xQueueSend(_outboundQ, &item, 0) != pdTRUE) {
        Serial.println("[WS] outbound queue full, dropping message");
        heap_caps_free(buf);
    }
}

void ws_set_message_cb(RawMessageCallback cb) { _msgCb = cb; }
void ws_set_status_cb (WsStatusCallback   cb) { _statusCb = cb; }

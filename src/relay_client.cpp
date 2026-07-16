#include "relay_client.h"
#include <WebSocketsClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <cstring>

namespace {
constexpr size_t RELAY_MSG_SANITY_MAX_LEN = 16384;  // safety net against a malformed/runaway frame
constexpr UBaseType_t RELAY_QUEUE_DEPTH   = 6;      // arrival cadence ~20s vs ~10ms drain — ample

enum class RelayEventKind : uint8_t { Message, Connected, Disconnected };

struct RelayInboundItem {
    RelayEventKind kind;
    char*          data;  // heap_caps_malloc'd, nul-terminated; nullptr for Connected/Disconnected
    size_t         len;
};

struct RelayOutboundItem {
    char*  data;  // heap_caps_malloc'd, nul-terminated
    size_t len;
};

char* relay_dup_payload(const uint8_t* payload, size_t len) {
    char* buf = (char*)heap_caps_malloc(len + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) return nullptr;
    memcpy(buf, payload, len);
    buf[len] = '\0';
    return buf;
}
}  // namespace

static WebSocketsClient     _relay;
static std::atomic<bool>    _connected{false};
static RelayMessageCallback _msgCb;
static RelayStatusCallback  _statusCb;
static QueueHandle_t        _inboundQ  = nullptr;
static QueueHandle_t        _outboundQ = nullptr;

static void relay_event(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED: {
            _connected = true;
            Serial.println("[RELAY] Connected to Worker");
            RelayInboundItem item{RelayEventKind::Connected, nullptr, 0};
            if (!_inboundQ || xQueueSend(_inboundQ, &item, 0) != pdTRUE)
                Serial.println("[RELAY] inbound queue full, dropping Connected event");
            break;
        }
        case WStype_DISCONNECTED: {
            _connected = false;
            Serial.println("[RELAY] Disconnected — will reconnect in 5 s");
            RelayInboundItem item{RelayEventKind::Disconnected, nullptr, 0};
            if (!_inboundQ || xQueueSend(_inboundQ, &item, 0) != pdTRUE)
                Serial.println("[RELAY] inbound queue full, dropping Disconnected event");
            break;
        }
        case WStype_TEXT: {
            if (length == 0) break;
            if (length >= RELAY_MSG_SANITY_MAX_LEN) {
                Serial.printf("[RELAY] inbound message too large (%u), dropping\n", (unsigned)length);
                break;
            }
            char* buf = relay_dup_payload(payload, length);
            if (!buf) {
                Serial.println("[RELAY] inbound message alloc failed, dropping");
                break;
            }
            RelayInboundItem item{RelayEventKind::Message, buf, length};
            if (!_inboundQ || xQueueSend(_inboundQ, &item, 0) != pdTRUE) {
                Serial.println("[RELAY] inbound queue full, dropping message");
                heap_caps_free(buf);
            }
            break;
        }
        case WStype_ERROR:
            Serial.println("[RELAY] Socket error");
            break;
        default:
            break;
    }
}

void relay_init(const char* host, uint16_t port, const char* path, const char* token) {
    _inboundQ  = xQueueCreate(RELAY_QUEUE_DEPTH, sizeof(RelayInboundItem));
    _outboundQ = xQueueCreate(RELAY_QUEUE_DEPTH, sizeof(RelayOutboundItem));

    Serial.printf("[RELAY] Connecting to wss://%s:%u%s\n", host, port, path);

    // Present the device secret as an auth header at the WebSocket handshake,
    // so the Worker can reject anything that isn't this device before it ever
    // joins the relay. (The Worker checks this on the /device endpoint.)
    String authHeader = "Authorization: Bearer " + String(token);
    _relay.setExtraHeaders(authHeader.c_str());

    // beginSSL performs a TLS handshake. The ESP32 core's bundled CA store
    // validates Cloudflare's cert; no cert pinning here (Cloudflare rotates
    // certs), which is the normal trade-off for this pattern.
    _relay.beginSSL(host, port, path);
    _relay.onEvent(relay_event);
    _relay.setReconnectInterval(5000);

    // Heartbeat: ping every 15s, expect a pong within 3s, treat 2 misses as a
    // dropped link. Keeps NAT/idle timeouts from silently killing the tunnel.
    _relay.enableHeartbeat(15000, 3000, 2);
}

// Call only from the dedicated network task.
void relay_loop() {
    _relay.loop();

    RelayOutboundItem out;
    while (_outboundQ && xQueueReceive(_outboundQ, &out, 0) == pdTRUE) {
        if (_connected) {
            _relay.sendTXT(out.data, out.len);
        } else {
            Serial.println("[RELAY] dropped outbound message: link down");
        }
        heap_caps_free(out.data);
    }
}

// Call every render loop() iteration.
void relay_poll() {
    RelayInboundItem item;
    while (_inboundQ && xQueueReceive(_inboundQ, &item, 0) == pdTRUE) {
        switch (item.kind) {
            case RelayEventKind::Connected:
                if (_statusCb) _statusCb(true);
                break;
            case RelayEventKind::Disconnected:
                if (_statusCb) _statusCb(false);
                break;
            case RelayEventKind::Message:
                if (_msgCb) _msgCb(String(item.data));
                break;
        }
        if (item.data) heap_caps_free(item.data);
    }
}

bool relay_connected() { return _connected.load(); }

void relay_send(const String& json) {
    size_t len = json.length();
    if (len >= RELAY_MSG_SANITY_MAX_LEN) {
        Serial.printf("[RELAY] outbound message too large (%u), dropping\n", (unsigned)len);
        return;
    }
    char* buf = relay_dup_payload((const uint8_t*)json.c_str(), len);
    if (!buf) {
        Serial.println("[RELAY] outbound message alloc failed, dropping");
        return;
    }
    RelayOutboundItem item{buf, len};
    if (!_outboundQ || xQueueSend(_outboundQ, &item, 0) != pdTRUE) {
        Serial.println("[RELAY] outbound queue full, dropping message");
        heap_caps_free(buf);
    }
    // If not connected, the item is still queued but relay_loop() will drop it
    // at drain time — the local display path stays entirely independent of the
    // relay, so a down internet link never affects it.
}

void relay_set_message_cb(RelayMessageCallback cb) { _msgCb = cb; }
void relay_set_status_cb (RelayStatusCallback  cb) { _statusCb = cb; }

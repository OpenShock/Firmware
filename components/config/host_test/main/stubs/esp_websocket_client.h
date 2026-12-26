#pragma once

// Host-test stand-in: only the types core's GatewayClient.h names. The client itself is faked (test_gateway_backend.cpp).
typedef struct esp_websocket_client* esp_websocket_client_handle_t;
typedef struct esp_websocket_event_data_t esp_websocket_event_data_t;
typedef enum ws_transport_opcodes {
  WS_TRANSPORT_OPCODES_NONE = 0x00,
} ws_transport_opcodes_t;

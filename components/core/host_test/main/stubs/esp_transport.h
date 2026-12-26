#pragma once

// Just the types GatewayClient.h names; GatewayClient itself is faked.
typedef struct esp_transport_item_t* esp_transport_handle_t;
typedef enum {
  WS_TRANSPORT_OPCODES_TEXT   = 0x01,
  WS_TRANSPORT_OPCODES_BINARY = 0x02,
} ws_transport_opcodes_t;

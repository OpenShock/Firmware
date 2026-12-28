# OpenShock application core.
#
# The heart of the firmware: wifi, the gateway link and the websocket message handlers,
# plus the JSON/flatbuffer codecs they share. The gateway uses wifi one way; wifi reaches
# up only through AppHooks and the portal messages it builds.
#
# The captive portal and the OTA update manager were split out into captive_portal and
# ota, which sit above core. core calls back into them only through AppHooks.h.
FILE(GLOB_RECURSE core_sources
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.S)

if(NOT CONFIG_ETH_USE_ESP32_EMAC)
  list(REMOVE_ITEM core_sources "${CMAKE_CURRENT_SOURCE_DIR}/src/ethernet/EthernetManager.cpp")
endif()

idf_component_register(
  SRCS ${core_sources}
  INCLUDE_DIRS      "include"
  PRIV_INCLUDE_DIRS "src"          # internal headers (GatewayClient.h, message_handlers/impl/*, ...)
  REQUIRES common temporal logging http chipset led_drivers protocols osjson events esp_driver_rmt esp_driver_gpio esp_netif esp_event esp_wifi esp_timer nvs_flash mbedtls flatbuffers serialization config
  # Internal-only now that GatewayClient.h is private:
  PRIV_REQUIRES espressif__esp_websocket_client
                tcp_transport    # GatewayClient owns its TLS/websocket transports to resume TLS sessions
                device_control   # estop/CommandHandler/visual used only in core .cpp
)

if(CONFIG_ETH_USE_ESP32_EMAC)
  idf_component_optional_requires(PRIVATE esp_eth)
endif()

# IDF compiles application components with -Werror. The legacy PlatformIO build
# applied -Wno-error to our own sources (build_src_flags), so partial designated
# initializers and similar intentional patterns don't fail the build. Match that
# here; can be tightened later by fixing the individual warnings.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

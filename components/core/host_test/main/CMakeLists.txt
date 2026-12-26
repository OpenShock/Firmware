# core's WiFi, network, gateway and message code, compiled directly and run together against the
# simulated ESP-IDF in host_fakes.cpp. Faked besides that: the config store (an in-memory credential
# list and token), the backend requests, the gateway websocket (GatewayClient) and CommandHandler.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "host_fakes.cpp"
               "test_wifi_manager.cpp"
               "test_network_manager.cpp"
               "test_gateway_connection.cpp"
               "test_messages.cpp"                         # JSON and FlatBuffers in and out
               "test_wired_grace.cpp"                      # captive_portal's Ethernet startup rule
               "../../src/GatewayConnectionManager.cpp"
               "../../src/message_handlers/ShockerCommandList.cpp"
               "../../src/network/NetworkManager.cpp"
               "../../src/serialization/JsonAPI.cpp"
               "../../src/serialization/WSLocal.cpp"
               "../../src/wifi/WiFiCredentials.cpp"
               "../../src/wifi/WiFiManager.cpp"
               "../../src/wifi/WiFiNetwork.cpp"
               "../../src/wifi/WiFiScanManager.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
               "${_components}/config/src/Parse.cpp"
               "${_components}/events/src/Events.cpp"
               "${_components}/osjson/src/Json.cpp"
  INCLUDE_DIRS "."
               "stubs"                                     # esp_eth.h, esp_transport.h, esp_websocket_client.h: no linux port
               "../../include"
               "../../src"                                 # GatewayClient.h, message_handlers/ShockerCommandList.h
               "${_components}/captive_portal/include"     # captiveportal/WiredGrace.h
               "${_components}/chipset/include"
               "${_components}/common/include"
               "${_components}/config/include"
               "${_components}/device_control/include"
               "${_components}/events/include"
               "${_components}/flatbuffers/flatbuffers/include"
               "${_components}/http/include"
               "${_components}/osjson/include"
               "${_components}/serialization/include"
               "${_components}/temporal/include"
  REQUIRES     unity
               host_support                                # Logging.h, openshock_board.h, ESP32 GPIO caps (test/host_support)
               freertos                                    # tools/mocks/freertos
               esp_event                                   # tools/mocks/esp_event
               esp_timer                                   # tools/mocks/esp_timer
               esp_netif                                   # tools/mocks/esp_netif
               esp_wifi                                    # tools/mocks/esp_wifi
               esp_hal_gpio                                # hal/gpio_types.h
               nvs_flash                                   # nvs.h, for the config section headers
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

# Same as the core component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

# Compile core's LanServer directly against real sockets and TLS, with the hub around it (route, key, E-stop, radio,
# gateway) faked in host_fakes.cpp.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "host_fakes.cpp"
               "lan_client.cpp"
               "test_lan_server.cpp"
               "${_components}/core/src/LanServer.cpp"
               "${_components}/core/src/serialization/JsonSerial.cpp"
               "${_components}/osjson/src/Json.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                                 # LanConfig.h, esp_netif.h, lwip/sockets.h (shadow the real ones)
               "${_components}/core/include"           # LanServer.h, GatewayConnectionManager.h, serialization/JsonSerial.h
               "${_components}/device_control/include" # CommandHandler.h, estop/EStopManager.h
               "${_components}/common/include"         # enums/*, util/*
               "${_components}/osjson/include"         # json/Json.h
  REQUIRES     unity
               host_support                            # Logging.h, openshock_board.h (test/host_support)
               freertos                                # real POSIX port
               esp-tls
               mbedtls
               esp_hal_gpio                            # hal/gpio_types.h
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

# Same as the core component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

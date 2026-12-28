set(_components ../../..)
idf_component_register(
  SRCS "test_main.cpp"
       "host_fakes.cpp"
       "test_network_manager.cpp"
       "test_wired_grace.cpp"
       "../../src/network/NetworkManager.cpp"
       "${_components}/common/src/SimpleMutex.cpp"
       "${_components}/events/src/Events.cpp"
  INCLUDE_DIRS "." "stubs" "../../include"
               "${_components}/captive_portal/include"
               "${_components}/common/include"
               "${_components}/events/include"
               "${_components}/temporal/include"
  REQUIRES unity host_support freertos esp_event esp_timer esp_netif esp_wifi
  WHOLE_ARCHIVE
)

# Linux has no EMAC. Exercise the wired path using stubs/esp_eth.h.
target_compile_definitions(${COMPONENT_LIB} PRIVATE CONFIG_ETH_USE_ESP32_EMAC=1)

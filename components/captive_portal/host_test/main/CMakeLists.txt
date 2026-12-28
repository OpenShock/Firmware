# The portal's WebSocket endpoint, request helpers and manager decisions, compiled directly against a fake
# esp_http_server (stubs/esp_http_server.h, fake_httpd.cpp): requests, frames and httpd's work queue are stepped by the
# test. What the endpoint calls in core, rfc8908 and device_control is stubbed.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "fake_httpd.cpp"
               "test_manager_policy.cpp"
               "test_origin.cpp"
               "test_portal_close.cpp"
               "test_websocket.cpp"
               "${_components}/captive_portal/src/captiveportal/HttpUtils.cpp"
               "${_components}/captive_portal/src/captiveportal/PortalCloseHandler.cpp"
               "${_components}/captive_portal/src/captiveportal/WebSocketEndpoint.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"  # Before the real headers they stand in for
               "${_components}/captive_portal/src"
               "${_components}/captive_portal/include"
               "${_components}/http/include"
               "${_components}/common/include"
  REQUIRES     unity
               host_support
               freertos
               esp_hal_gpio  # Convert.h -> hal/gpio_types.h
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE "CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT=1")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

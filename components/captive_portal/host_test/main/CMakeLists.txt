# The parts of captive_portal (and rfc8908's Host check) that don't touch httpd, WiFi or tasks, compiled directly.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "test_http_params.cpp"
               "test_request_policy.cpp"
               "test_portal_policy.cpp"
               "test_ws_outbox.cpp"
               "../../src/captiveportal/HttpParams.cpp"
               "../../src/captiveportal/WsOutbox.cpp"
               "${_components}/common/src/Convert.cpp"        # parseBool
               "${_components}/common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "../../src"                        # captiveportal/*.h (private to the component)
               "${_components}/rfc8908/include"   # rfc8908/HostPolicy.h
               "${_components}/common/include"
  REQUIRES     unity
               host_support                       # Logging.h, openshock_board.h (test/host_support)
               esp_hal_gpio                       # Convert.h -> hal/gpio_types.h
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

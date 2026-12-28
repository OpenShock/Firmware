# HTTPRequestManager.cpp against a scripted esp_http_client (stubs/, fake_http_client.cpp) and a clock the script moves,
# so what happens on dead sockets, stalls and slow links runs in no time.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "test_client.cpp"
               "fake_http_client.cpp"
               "../../src/HTTPRequestManager.cpp"
               "${_components}/common/src/Convert.cpp"
               "${_components}/common/src/RateLimiter.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/StringHelpers.cpp"
               "${_components}/osjson/src/Json.cpp"
  INCLUDE_DIRS "."
               "stubs"                          # esp_http_client.h, esp_crt_bundle.h, esp_timer.h
               "../../include"
               "${_components}/common/include"
               "${_components}/osjson/include"
               "${_components}/temporal/include"
  REQUIRES     unity
               host_support                     # Logging.h, openshock_board.h (test/host_support)
               freertos
               esp_hal_gpio                     # hal/gpio_types.h, for Convert.h
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

# Same as the firmware component's consumers: format-string width warnings are not errors.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

# The real MonoLedDriver and RgbLedDriver over a simulated LEDC and RMT (stubs/, fake_hardware.cpp): what the LED ends
# up showing. A suite of its own because components/led_drivers/host_test replaces both drivers with fakes.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "fake_hardware.cpp"
               "test_mono_led.cpp"
               "test_rgb_led.cpp"
               "${_components}/led_drivers/src/MonoLedDriver.cpp"
               "${_components}/led_drivers/src/RgbLedDriver.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/TaskUtils.cpp"
  INCLUDE_DIRS "."
               "stubs"  # driver/ledc.h, driver/rmt_*.h, hal/rmt_ll.h
               "${_components}/led_drivers/include"
               "${_components}/chipset/include"
               "${_components}/common/include"
  REQUIRES     unity
               host_support
               freertos
               esp_hal_gpio  # hal/gpio_types.h
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

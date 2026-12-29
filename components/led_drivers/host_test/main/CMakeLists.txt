# PatternPlayer on real tasks, and device_control's VisualStateManager over fake LED drivers. VisualStateManager is
# tested here rather than in device_control's own suite because that one replaces FreeRTOS with mocks, and this needs
# neither mocks nor the radio. Its ESP-IDF events and timer are stubbed (stubs/), and a test steps them.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "test_pattern_player.cpp"
               "test_visual_state.cpp"
               "test_visual_preemption.cpp"
               "test_visual_board_rgb.cpp"  # VisualStateManager again, on boards with one LED or none
               "test_visual_board_mono.cpp"
               "test_visual_board_none.cpp"
               "visual_fakes.cpp"
               "${_components}/device_control/src/visual/VisualStateManager.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
               "${_components}/common/src/TaskUtils.cpp"
  INCLUDE_DIRS "."
               "stubs"  # Before the real headers they stand in for
               "fakes"  # The LED drivers, shared with core/host_test_led
               "${_components}/led_drivers/include"
               "${_components}/device_control/include"
               "${_components}/device_control/src/visual"
               "${_components}/common/include"
               "${_components}/events/include"
  REQUIRES     unity
               host_support
               freertos
               esp_hal_gpio  # hal/gpio_types.h
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

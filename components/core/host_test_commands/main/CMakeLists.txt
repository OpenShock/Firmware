# core's shocker command path from the raw websocket message on, for the gateway and the
# local (captive portal) socket, and the gateway's update requests up to the hook the ota
# component registers. CommandHandler and the gateway's other message handlers
# are faked in test_command_list.cpp.
set(_handlers "../../src/message_handlers")
idf_component_register(
  SRCS         "test_main.cpp"
               "test_command_list.cpp"
               "test_ota_update_request.cpp"
               "${_handlers}/ShockerCommandList.cpp"
               "${_handlers}/websocket/Gateway.cpp"
               "${_handlers}/websocket/gateway/OtaUpdateRequest.cpp"
               "${_handlers}/websocket/gateway/ShockerCommandList.cpp"
               "${_handlers}/websocket/gateway/_InvalidMessage.cpp"
               "${_handlers}/websocket/Local.cpp"
               "${_handlers}/websocket/local/Common_ShockerCommandList.cpp"
               "${_handlers}/websocket/local/_InvalidMessage.cpp"
               "../../src/AppHooks.cpp"
               "../../../common/src/Convert.cpp"
               "../../../common/src/SemVer.cpp"
               "../../../common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "../../src"                                      # message_handlers/impl/*
               "../../include"                                  # message_handlers/WebSocket.h
               "../../../common/include"                        # enums/*
               "../../../device_control/include"                # CommandHandler.h
               "../../../serialization/include"                 # VerifiedRoot.h, _fbs/*
               "../../../flatbuffers/flatbuffers/include"
  REQUIRES     unity
               host_support   # Logging.h, CONFIG_OPENSHOCK_* (test/host_support)
               esp_hal_gpio   # hal/gpio_types.h
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

# Same as the core component itself.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

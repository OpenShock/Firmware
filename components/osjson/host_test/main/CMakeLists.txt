# Compile osjson's Json.cpp (and the common sources it uses for strict string->int
# conversion) directly, rather than linking the osjson component: osjson -> common ->
# logging -> app_update, which has no linux port. jsmn / json_generator come from
# idf_component.yml, the same versions osjson declares.
idf_component_register(
  SRCS         "test_json.cpp"       # main() entry + smoke tests
               "test_parse.cpp"      # JsonDocument::parse + root()
               "test_getters.cpp"    # tryGetStr/Bool/I64/Double + predicates
               "test_navigation.cpp" # operator[], at(), count(), raw(), skip()
               "test_generate.cpp"   # StringWriter / json_generator output
               "test_stress.cpp"     # scale, token-cap, deep nesting
               "test_api_log_redaction.cpp"  # core's JsonAPI.cpp never logs response contents
               "../../src/Json.cpp"
               "../../../core/src/serialization/JsonAPI.cpp"
               "../../../common/src/Convert.cpp"
               "../../../common/src/StringHelpers.cpp"
  INCLUDE_DIRS "."
               "stubs"                    # Logging.h that records what is logged; shadows host_support's
               "../../include"            # json/Json.h
               "../../../common/include"  # Convert.h, StringHelpers.h, enums/ShockerModelType.h
               "../../../core/include"    # serialization/JsonAPI.h
  REQUIRES     unity
               host_support               # Logging.h, openshock_board.h (test/host_support)
               esp_hal_gpio               # Convert.h -> hal/gpio_types.h
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

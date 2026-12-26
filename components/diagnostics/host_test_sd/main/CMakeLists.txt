# Exercise the storage task with deterministic FreeRTOS fakes isolated from the upload suite.
idf_component_register(
  SRCS         "test_main.cpp"
               "test_sdstorage.cpp"         # includes src/sdcard/SdStorage.cpp
               "fake_idf.cpp"
               "../../src/sdcard/SdLayout.cpp"
               "../../../common/src/SimpleMutex.cpp"
  INCLUDE_DIRS "."
               "../../host_test/main"       # sd_test_support.h
               "stubs"                      # shadows FreeRTOS, ESP-IDF and sdcard/SdHostCard.h
               "../../src"                  # RetainedRing.h, sdcard/*
               "../../include"              # diagnostics/SdCard.h
               "../../../common/include"    # Checksum.h, SimpleMutex.h, util/*
               "../../../temporal/include"  # Temporal.h
  REQUIRES     unity
               host_support                 # Logging.h, openshock_board.h (test/host_support)
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

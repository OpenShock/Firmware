# The www half of the storage migration and the staging it shares with the OTA task, against ESP-IDF's real NVS and
# emulated flash, with the power cut at every erase and write along the way. Compiled directly, not via their
# components, which need app_update and the network. Faked in the test: the HTTP client, the live partition table
# (partition_layout/LiveTable.h), esp_restart and the inactive OTA slot.
set(_components ../../..)
idf_component_register(
  SRCS         "test_main.cpp"
               "test_www_migration.cpp"
               "test_table_attempts.cpp"
               "../../src/TableAttempts.cpp"
               "${_components}/www/src/Migration.cpp"
               "${_components}/www/src/Staging.cpp"
               "${_components}/www/src/WwwImage.cpp"
               "${_components}/www/src/WwwPartition.cpp"
               "${_components}/hwutil/src/PartitionUtils.cpp"
               "${_components}/partition_layout/src/PartitionTable.cpp"
               "${_components}/config/src/Nvs.cpp"
               "${_components}/common/src/SimpleMutex.cpp"
  INCLUDE_DIRS "."
               "stubs"                                    # esp_ota_ops.h
               "../../src"                                # TableAttempts.h
               "${_components}/www/include"
               "${_components}/hwutil/include"
               "${_components}/partition_layout/include"
               "${_components}/config/include"
               "${_components}/http/include"
               "${_components}/osjson/include"
               "${_components}/crypto/include"            # Hashing.h
               "${_components}/temporal/include"
               "${_components}/common/include"
  REQUIRES     unity
               host_support                               # Logging.h, openshock_board.h (test/host_support)
               freertos                                   # SimpleMutex (real POSIX port)
               esp_partition
               nvs_flash
               esp_timer                                  # Temporal.h
               mbedtls                                    # Hashing.h -> mbedtls/md.h
               espressif__jsmn
               espressif__json_generator
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)

# The images, packed by the real packer (scripts/utils/wwwimage.py) at configure time: portal.www is larger than one
# erase step (64 KiB), other.www a different release's.
set(_fixture_dir ${CMAKE_BINARY_DIR}/fixtures)
file(REMOVE_RECURSE ${_fixture_dir})
string(RANDOM LENGTH 68000 RANDOM_SEED 1 _filler)
file(WRITE ${_fixture_dir}/portal/index.html "<!doctype html><title>OpenShock</title>")
file(WRITE ${_fixture_dir}/portal/_app/immutable/chunk.js "${_filler}")
file(WRITE ${_fixture_dir}/other/index.html "<!doctype html><title>Another release</title>")
if(DEFINED PYTHON)
  set(_python ${PYTHON})
else()
  find_program(_python NAMES python3 python REQUIRED)
endif()
foreach(_name portal other)
  execute_process(
    COMMAND ${_python} -m utils.wwwimage ${_fixture_dir}/${_name} ${_fixture_dir}/${_name}.www
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/../../../../scripts
    RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "packing the ${_name} www fixture failed (rc=${_rc})")
  endif()
endforeach()
target_compile_definitions(${COMPONENT_LIB} PRIVATE "WWW_FIXTURE_DIR=\"${_fixture_dir}\"")

# See components/crypto/host_test/main/CMakeLists.txt: esp_mem.o is otherwise not pulled in by the link order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")

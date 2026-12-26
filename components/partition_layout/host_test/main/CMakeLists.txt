# Runs the parser and the in-place retype against the 1.x table every fielded hub carries (built in the test from
# its entries, and from the CSVs in partitions/) and against deliberately broken copies of it, and the replacement
# sequence against a flash that fails.
idf_component_register(
  SRCS         "test_main.cpp"
               "test_partition_table.cpp"
               "test_replace.cpp"
               "../../src/PartitionTable.cpp"
               "../../src/Replace.cpp"
  INCLUDE_DIRS "."
               "../../include"             # partition_layout/PartitionTable.h
               "../../../crypto/include"   # Hashing.h
               "../../../common/include"   # OpenShock.h
  REQUIRES     unity
               host_support                # openshock_board.h (test/host_support)
               mbedtls                     # Hashing.h -> mbedtls/md.h
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

get_filename_component(_partitions "${CMAKE_CURRENT_LIST_DIR}/../../../../partitions" ABSOLUTE)
target_compile_definitions(${COMPONENT_LIB} PRIVATE "PARTITIONS_DIR=\"${_partitions}\"")

# See components/crypto/host_test/main/CMakeLists.txt: esp_mem.o is otherwise not pulled in by the link order.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")

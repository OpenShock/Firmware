# Runs the vendored littlefs core over a RAM block device with the exact geometry and
# mount parameters LfsPartition uses, to check how the small config partition behaves, and LfsPartition itself over
# a fake esp_partition (stubs/) with every flash access and allocation failing in turn.
idf_component_register(
  SRCS         "test_main.cpp"
               "test_config_partition.cpp"
               "test_lfs_partition.cpp"
               "../../src/LfsPartition.cpp"
               "../../../littlefs/src/lfs.c"
               "../../../littlefs/src/lfs_util.c"
  INCLUDE_DIRS "."
               "stubs"                     # esp_partition.h (in RAM), lfs_test_alloc.h
               "../../include"             # fs/LfsPartition.h
               "../../../common/include"   # OpenShock.h, util/FunctionRef.h
               "../../../littlefs/include"
  REQUIRES     unity
               host_support                # Logging.h, openshock_board.h (test/host_support)
  WHOLE_ARCHIVE  # keep the auto-registered TEST_CASEs from being stripped
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE LFS_DEFINES=lfs_test_alloc.h LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR LFS_NO_ASSERT)

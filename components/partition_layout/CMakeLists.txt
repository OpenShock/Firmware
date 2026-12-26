# (Named partition_layout: ESP-IDF owns the component name partition_table.)
# The ESP-IDF partition table as data: parse the binary table and retype one entry in place, re-sealing its MD5,
# for the in-place table migrations (docs/STORAGE.md). PartitionTable.cpp is pure C++ over bytes plus OpenShock::MD5
# (Hashing.h), and Replace.cpp, the guarded sequence that replaces the table on flash, works through an interface, so
# the host tests run both unchanged. LiveTable.cpp is the device side: the flash access itself.
idf_component_register(
  SRCS          "src/PartitionTable.cpp"
                "src/Replace.cpp"
                "src/LiveTable.cpp"
  INCLUDE_DIRS  "include"
  PRIV_REQUIRES crypto logging freertos spi_flash bootloader_support esp_partition app_update   # MD5, OS_LOG*, vTaskDelay, esp_flash_read, the table offset, the external partition, esp_ota_*
)

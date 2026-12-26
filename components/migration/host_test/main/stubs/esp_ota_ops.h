#pragma once

// app_update has no linux port. The hub "runs" from app0, so the inactive slot is app1 (test_www_migration.cpp).

#include <esp_partition.h>

const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t* start_from);

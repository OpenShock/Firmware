#pragma once

// The real header, with esp_restart() turned into an exception the tests catch (test_www_migration.cpp).

#include_next <esp_system.h>

[[noreturn]] void TestRestart();
#define esp_restart TestRestart

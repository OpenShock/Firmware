#include <freertos/FreeRTOS.h>

const char* const TAG = "main";

#include "BoardDescriptor.h"
#include "captiveportal/Manager.h"
#include "Chipset.h"
#include "CommandHandler.h"
#include "config/Nvs.h"
#include "config/Store.h"
#include "estop/EStopManager.h"
#include "events/Events.h"
#include "GatewayConnectionManager.h"
#include "Logging.h"
#include "OtaUpdateManager.h"
#include "serial/Serial.h"
#include "serial_console/SerialInputHandler.h"
#include "visual/VisualStateManager.h"
#include "wifi/WiFiManager.h"
#include "www/WwwPartition.h"

#include <esp_err.h>
#include <nvs_flash.h>

// Internal setup function, returns true if setup succeeded, false otherwise.
static bool trySetup()
{
  if (!OpenShock::VisualStateManager::Init()) {
    OS_LOGE(TAG, "Unable to initialize VisualStateManager");
    return false;
  }

  if (!OpenShock::EStopManager::Init()) {
    OS_LOGE(TAG, "Unable to initialize EStopManager");
    return false;
  }

  if (!OpenShock::SerialInputHandler::Init()) {
    OS_LOGE(TAG, "Unable to initialize SerialInputHandler");
    return false;
  }

  if (!OpenShock::CommandHandler::Init()) {
    OS_LOGE(TAG, "Unable to initialize CommandHandler");
    return false;
  }

  // Subscribes to WiFi state events, so it goes before WiFiManager starts producing them
  if (!OpenShock::GatewayConnectionManager::Init()) {
    OS_LOGE(TAG, "Unable to initialize GatewayConnectionManager");
    return false;
  }

  if (!OpenShock::WiFiManager::Init()) {
    OS_LOGE(TAG, "Unable to initialize WiFiManager");
    return false;
  }

  if (!OpenShock::CaptivePortal::Init()) {
    OS_LOGE(TAG, "Unable to initialize CaptivePortal");
    return false;
  }

  return true;
}

// Whether the flash has the partitions this firmware lives on. Without them it still starts, on default settings in RAM
// and without a portal, which would pass for a working hub that has lost its WiFi and its account.
static bool hasRequiredStorage()
{
  bool ok = true;
  if (!OpenShock::Config::HasUsableStore()) {
    OS_LOGE(TAG, "The config store is not usable");
    ok = false;
  }
  if (OpenShock::Www::FindPartition() == nullptr) {
    OS_LOGE(TAG, "There is no www partition");
    ok = false;
  }
  return ok;
}

// OTA setup is the same as normal setup, but we invalidate the currently running app, and roll back if it fails.
static void otaSetup()
{
  OS_LOGI(TAG, "Validating OTA app");

  if (!OpenShock::OtaUpdateManager::IsPendingImageForThisBoard()) {
    OS_LOGE(TAG, "This image was not built for this board, rolling back");
    OpenShock::OtaUpdateManager::InvalidateAndRollback();
  }

  if (!hasRequiredStorage()) {
    OS_LOGE(TAG, "This firmware does not fit the partition layout, rolling back");
    OpenShock::OtaUpdateManager::InvalidateAndRollback();
  }

  if (!trySetup()) {
    OS_LOGE(TAG, "Unable to validate OTA app, rolling back");
    OpenShock::VisualStateManager::SetCriticalError();
    OpenShock::OtaUpdateManager::InvalidateAndRollback();
  }

  OS_LOGI(TAG, "Marking OTA app as valid");

  if (!OpenShock::OtaUpdateManager::ValidateApp()) {
    OS_PANIC(TAG, "Failed to validate the pending OTA image");
  }

  OS_LOGI(TAG, "Done validating OTA app");
}

// App setup is the same as normal setup, but we restart if it fails.
static void appSetup()
{
  if (!trySetup()) {
    OpenShock::VisualStateManager::SetCriticalError();  // Shown for the 5 s until the restart
    OS_LOGI(TAG, "Restarting in 5 seconds...");
    vTaskDelay(pdMS_TO_TICKS(5000));
    esp_restart();
  }
}

// ESP-IDF application entry point. Runs the one-time setup, then stays in the
// update loop below for the lifetime of the firmware (it never returns).
extern "C" void app_main()
{
  // First, while this is the only OpenShock task: installing the console driver switches stdout's VFS over to it,
  // which isn't safe while another task is printing. SerialInputHandler::Init calls it again (a no-op) and fails
  // setup if it still isn't up; until then output takes the pre-driver path.
  if (!OpenShock::Serial::Init()) {
    OS_LOGE(TAG, "Failed to initialize the serial console driver");
  }

  // A trial image must not erase the previous firmware's settings before it can roll back.
  const bool sharedNvsReady = OpenShock::Config::Nvs::InitPartition(NVS_DEFAULT_PART_NAME, false);

  // Who we are. The descriptor is stamped into the image per board (BoardDescriptor.h); everything that needs a
  // pin or the board name reads it from there, so it is read and validated once here, before any other task
  // exists and before Config::Init seeds defaults. Every later access is a plain load.
  {
    OpenShock::Board::Init();
    const OpenShock::BoardDescriptor& board = OpenShock::Board::Get();
    OS_LOGI(TAG, "Board: %s (%s)%s", board.board, board.chip, OpenShock::Board::IsStamped() ? "" : " - no valid descriptor in image, running with no pins");
    // An unstamped image already said so in Init(); this line is for a stamped descriptor with bad pins.
    if (!OpenShock::ValidateBoardDescriptor() && OpenShock::Board::IsStamped()) {
      OS_LOGE(TAG, "Board descriptor has problems (see above); affected features will stay disabled");
    }
  }

  OpenShock::Config::Init();

  if (!OpenShock::Events::Init()) {
    OS_PANIC(TAG, "Unable to initialize Events");
  }

  if (!OpenShock::OtaUpdateManager::Init()) {
    OS_PANIC(TAG, "Unable to initialize OTA Update Manager");
  }

  if (OpenShock::OtaUpdateManager::IsValidatingApp()) {
    if (!sharedNvsReady) {
      OS_LOGE(TAG, "Shared NVS unavailable during trial boot, rolling back");
      OpenShock::OtaUpdateManager::InvalidateAndRollback();
      return;
    }
    otaSetup();
  } else {
    if (!sharedNvsReady && !OpenShock::Config::Nvs::InitPartition(NVS_DEFAULT_PART_NAME, true)) {
      OS_PANIC(TAG, "Failed to initialize NVS");
    }
    appSetup();
  }

  while (true) {
    OpenShock::GatewayConnectionManager::Update();

    vTaskDelay(5);  // 5 ticks update interval
  }
}

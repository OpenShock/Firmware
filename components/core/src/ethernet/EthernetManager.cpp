#include "ethernet/EthernetManager.h"

const char* const TAG = "EthernetManager";

#include "BoardDescriptor.h"
#include "Logging.h"
#include "wifi/WiFiConfig.h"

#include <driver/gpio.h>
#include <esp_eth.h>
#include <esp_eth_mac_esp.h>
#include <esp_netif.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <string>

using namespace OpenShock;

// The LAN8720 on an Olimex ESP32-PoE-style layout has no oscillator of its own; the ESP32 generates the
// 50 MHz RMII clock on GPIO17. Make this per-board when more Ethernet variants land.
static constexpr int kRmiiClockOutGpio = 17;

static std::atomic<bool> s_started = false;

static bool powerOnPhy(int8_t powerGpio)
{
  if (powerGpio < 0) {
    return true;
  }

  gpio_num_t pin = static_cast<gpio_num_t>(powerGpio);

  esp_err_t err = gpio_reset_pin(pin);
  if (err == ESP_OK) err = gpio_set_direction(pin, GPIO_MODE_OUTPUT);
  if (err == ESP_OK) err = gpio_set_level(pin, 1);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to power on PHY (GPIO %d): %s", powerGpio, esp_err_to_name(err));
    return false;
  }

  vTaskDelay(pdMS_TO_TICKS(10));  // Let the PHY settle before talking SMI
  return true;
}

bool EthernetManager::Init()
{
  if (IsStarted()) {
    return true;
  }

  const BoardDescriptor& board = Board::Get();
  if (board.ethPhy == OPENSHOCK_BOARD_ETH_PHY_NONE) {
    return true;  // No Ethernet on this board
  }
  if (board.ethPhy != OPENSHOCK_BOARD_ETH_PHY_LAN8720) {
    OS_LOGE(TAG, "Unsupported Ethernet PHY type %u in the board descriptor", board.ethPhy);
    return false;
  }
  if (board.ethMdcGpio < 0 || board.ethMdioGpio < 0) {
    OS_LOGE(TAG, "The board descriptor has no MDC/MDIO pins for its Ethernet PHY");
    return false;
  }

  OS_LOGI(TAG, "Initializing Ethernet: addr=%d mdc=%d mdio=%d power=%d clk_out=%d", board.ethPhyAddr, board.ethMdcGpio, board.ethMdioGpio, board.ethPowerGpio, kRmiiClockOutGpio);

  if (!powerOnPhy(board.ethPowerGpio)) {
    return false;
  }

  eth_mac_config_t macConfig              = ETH_MAC_DEFAULT_CONFIG();
  eth_esp32_emac_config_t emacConfig      = ETH_ESP32_EMAC_DEFAULT_CONFIG();
  emacConfig.smi_gpio.mdc_num             = board.ethMdcGpio;
  emacConfig.smi_gpio.mdio_num            = board.ethMdioGpio;
  emacConfig.clock_config.rmii.clock_mode = EMAC_CLK_OUT;
  emacConfig.clock_config.rmii.clock_gpio = kRmiiClockOutGpio;

  // IDF no longer ships a LAN87xx-specific driver; the LAN8720 is IEEE 802.3 compliant, so the generic PHY drives it.
  eth_phy_config_t phyConfig = ETH_PHY_DEFAULT_CONFIG();
  phyConfig.phy_addr         = board.ethPhyAddr;
  phyConfig.reset_gpio_num   = -1;  // No dedicated reset line; the PHY is reset by its power-enable pin

  esp_eth_mac_t* mac = esp_eth_mac_new_esp32(&emacConfig, &macConfig);
  esp_eth_phy_t* phy = esp_eth_phy_new_generic(&phyConfig);
  if (mac == nullptr || phy == nullptr) {
    OS_LOGE(TAG, "Failed to create Ethernet MAC/PHY");
    if (mac != nullptr) mac->del(mac);
    if (phy != nullptr) phy->del(phy);
    return false;
  }

  esp_eth_config_t ethConfig = ETH_DEFAULT_CONFIG(mac, phy);
  esp_eth_handle_t driver    = nullptr;
  esp_err_t err              = esp_eth_driver_install(&ethConfig, &driver);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_eth_driver_install failed: %s", esp_err_to_name(err));
    mac->del(mac);
    phy->del(phy);
    return false;
  }

  esp_netif_config_t netifConfig   = ESP_NETIF_DEFAULT_ETH();
  esp_netif_t* netif               = esp_netif_new(&netifConfig);
  esp_eth_netif_glue_handle_t glue = nullptr;
  auto cleanup                     = [&]() {
    if (glue != nullptr) esp_eth_del_netif_glue(glue);
    if (netif != nullptr) esp_netif_destroy(netif);
    if (esp_eth_driver_uninstall(driver) == ESP_OK) {
      mac->del(mac);
      phy->del(phy);
    } else {
      OS_LOGE(TAG, "Could not uninstall Ethernet driver");
    }
    return false;
  };

  if (netif == nullptr) {
    OS_LOGE(TAG, "Failed to create Ethernet netif");
    return cleanup();
  }

  // The hub answers to one name on either interface.
  const std::string hostname = Config::GetWiFiHostname();
  esp_netif_set_hostname(netif, hostname.c_str());

  glue = esp_eth_new_netif_glue(driver);
  if (glue == nullptr) {
    OS_LOGE(TAG, "Failed to create Ethernet netif glue");
    return cleanup();
  }
  err = esp_netif_attach(netif, glue);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "Failed to attach Ethernet netif: %s", esp_err_to_name(err));
    return cleanup();
  }

  err = esp_eth_start(driver);
  if (err != ESP_OK) {
    OS_LOGE(TAG, "esp_eth_start failed: %s", esp_err_to_name(err));
    // IDF sets the driver state to started before negotiating with the PHY.
    esp_eth_stop(driver);
    return cleanup();
  }

  s_started.store(true, std::memory_order_relaxed);
  OS_LOGI(TAG, "Ethernet started; waiting for link and DHCP");
  return true;
}

bool EthernetManager::IsStarted()
{
  return s_started.load(std::memory_order_relaxed);
}

#include <freertos/FreeRTOS.h>

#include "fakes.h"

#include "AppHooks.h"
#include "BoardDescriptor.h"
#include "captiveportal/Manager.h"
#include "config/Store.h"
#include "GatewayConnectionManager.h"
#include "GzipInflater.h"
#include "Hashing.h"
#include "http/HTTPRequestManager.h"
#include "OpenShock.h"
#include "OtaUpdateManager.h"
#include "serialization/WSGateway.h"
#include "util/HexUtils.h"
#include "util/TaskUtils.h"
#include "wifi/WiFiManager.h"
#include "www/WwwImage.h"

#include "unity.h"

#include <esp_image_format.h>
#include <esp_netif.h>
#include <esp_partition.h>
#include <esp_wifi.h>
#include <nvs_flash.h>
#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <ranges>

using namespace OpenShock;

Fake::State Fake::state;

const char* const Fake::kLatestUrl = "https://" CONFIG_OPENSHOCK_FW_CDN_DOMAIN "/2/firmware/latest/stable/HostTest?version=host";

namespace {
  constexpr uint8_t kSlot0 = ESP_PARTITION_SUBTYPE_APP_OTA_0;
  constexpr uint8_t kSlot1 = ESP_PARTITION_SUBTYPE_APP_OTA_1;

  uint8_t other(uint8_t slot)
  {
    return slot == kSlot0 ? kSlot1 : kSlot0;
  }

  const esp_partition_t* slotPartition(uint8_t slot)
  {
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, static_cast<esp_partition_subtype_t>(slot), nullptr);
  }

  const esp_partition_t* byLabel(const char* label)
  {
    const esp_partition_t* partition = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, label);
    TEST_ASSERT_NOT_NULL_MESSAGE(partition, label);
    return partition;
  }

  void put32(Fake::Bytes& bytes, std::size_t offset, uint32_t value)
  {
    for (int i = 0; i < 4; ++i) {
      bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
  }

  // An app image of one segment: its data starts here, and the length of that is the word before
  constexpr std::size_t kSegmentData = 32;

  std::string sha256Hex(const Fake::Bytes& bytes)
  {
    SHA256::Digest digest;
    TEST_ASSERT_TRUE(SHA256::compute(bytes.data(), bytes.size(), digest));
    return HexUtils::ToHex<32>(digest).data();
  }

  Fake::Bytes toBytes(const std::string& text)
  {
    return Fake::Bytes(text.begin(), text.end());
  }

  void writePartition(const char* label, const Fake::Bytes& bytes)
  {
    const esp_partition_t* partition = byLabel(label);
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(partition, 0, partition->size));
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(partition, 0, bytes.data(), bytes.size()));
  }
}  // namespace

// ---- Test control ----------------------------------------------------------

std::string Fake::AppUrl(const char* version)
{
  return std::string("https://cdn.test/") + version + "/app.bin";
}
std::string Fake::GzipAppUrl(const char* version)
{
  return AppUrl(version) + ".gz";
}
std::string Fake::WwwUrl(const char* version)
{
  return std::string("https://cdn.test/") + version + "/www.bin";
}
std::string Fake::ReleaseUrl(const char* version)
{
  return std::string("https://" CONFIG_OPENSHOCK_FW_CDN_DOMAIN "/2/firmware/versions/") + version + "/HostTest";
}

std::size_t Fake::CountRequests(const std::string& url)
{
  return static_cast<std::size_t>(std::ranges::count(state.requests, url));
}

void Fake::Reset()
{
  state                    = {};
  state.bootloaderRollback = true;
  state.running            = kSlot0;
  state.selected           = kSlot0;
  state.otadata[kSlot0]    = ESP_OTA_IMG_VALID;
  state.versions[kSlot0]   = SemVer(2, 0, 0);
  state.gatewayUp          = true;
  state.storeUsable        = true;

  nvs_flash_deinit_partition("cfg");
  TEST_ASSERT_EQUAL(ESP_OK, nvs_flash_erase_partition("cfg"));

  const Bytes app = MakeApp();
  const Bytes www = MakeWww(0);
  writePartition("app0", app);
  writePartition("app1", app);
  writePartition("www", www);
  Publish("2.0.0", app, www);
  Boot();
}

void Fake::Boot()
{
  state.now          = 0;
  state.portalClosed = false;

  // bootloader_support: an image on trial that comes back unvalidated is aborted, and an unusable one is skipped
  esp_ota_img_states_t& picked = state.otadata[state.selected];
  if (state.bootloaderRollback && picked == ESP_OTA_IMG_PENDING_VERIFY) {
    picked = ESP_OTA_IMG_ABORTED;
  }
  if (picked == ESP_OTA_IMG_ABORTED || picked == ESP_OTA_IMG_INVALID) {
    state.selected = other(state.selected);
  } else if (state.bootloaderRollback && picked == ESP_OTA_IMG_NEW) {
    picked = ESP_OTA_IMG_PENDING_VERIFY;
  }
  state.running = state.selected;

  nvs_flash_deinit_partition("cfg");
  Config::Init();
  TEST_ASSERT_TRUE(OtaUpdateManager::Init());
}

void Fake::BootAndSetUp(bool setupOk)
{
  Boot();
  if (!OtaUpdateManager::IsValidatingApp()) {
    return;
  }
  if (setupOk) {
    TEST_ASSERT_TRUE(OtaUpdateManager::ValidateApp());
    return;
  }
  try {
    OtaUpdateManager::InvalidateAndRollback();
    TEST_FAIL_MESSAGE("the rollback did not restart the hub");
  }
  catch (const Restart&) {
  }
}

Fake::Bytes Fake::MakeApp(const char* board)
{
  Bytes app(40'000);
  for (std::size_t i = 0; i < app.size(); ++i) {
    app[i] = static_cast<uint8_t>(i * 7 + i / 256);
  }
  app[0] = 0xE9;

  BoardDescriptor desc = Board::Get();
  std::memset(desc.board, 0, sizeof(desc.board));
  std::strncpy(desc.board, board, sizeof(desc.board) - 1);
  desc = Board::Seal(desc);
  std::memcpy(app.data() + OPENSHOCK_BOARD_DESCRIPTOR_IMAGE_OFFSET, &desc, sizeof(desc));

  put32(app, kSegmentData - 4, static_cast<uint32_t>(app.size() - kSegmentData));
  SHA256::Digest digest;
  TEST_ASSERT_TRUE(SHA256::compute(app.data(), app.size(), digest));
  app.insert(app.end(), digest.begin(), digest.end());
  return app;
}

Fake::Bytes Fake::Gzip(const Bytes& data)
{
  z_stream stream = {};
  TEST_ASSERT_EQUAL(Z_OK, deflateInit2(&stream, 9, Z_DEFLATED, 16 + GzipInflater::kWindowBits, 8, Z_DEFAULT_STRATEGY));
  Bytes out(deflateBound(&stream, data.size()) + 64);
  stream.next_in   = const_cast<Bytef*>(data.data());
  stream.avail_in  = data.size();
  stream.next_out  = out.data();
  stream.avail_out = out.size();
  TEST_ASSERT_EQUAL(Z_STREAM_END, deflate(&stream, Z_FINISH));
  out.resize(stream.total_out);
  deflateEnd(&stream);
  return out;
}

Fake::Bytes Fake::MakeWww(uint8_t seed)
{
  // One root directory with a single file "a", its body `seed` repeated
  constexpr std::size_t kNodes    = 2;
  constexpr std::size_t kDirLen   = kNodes * Www::kNodeSize + 4;
  constexpr std::size_t kBody     = Www::kHeaderSize + kDirLen;
  constexpr std::size_t kBodySize = 6'000;

  Bytes image(kBody + kBodySize);
  put32(image, 0, Www::kMagic);
  put32(image, 4, Www::kVersion | (kNodes << 16));
  put32(image, 8, kDirLen);
  put32(image, Www::kImageLenOffset, static_cast<uint32_t>(image.size()));
  put32(image, Www::kHeaderSize, Www::kFlagDirectory << 16);  // the root: name "" at 0
  put32(image, Www::kHeaderSize + 4, 1);
  put32(image, Www::kHeaderSize + 8, 1);
  put32(image, Www::kHeaderSize + 16, 1);  // the file: name at 1
  put32(image, Www::kHeaderSize + 20, kBody);
  put32(image, Www::kHeaderSize + 24, kBodySize);
  image[Www::kHeaderSize + kNodes * Www::kNodeSize + 1] = 'a';
  std::fill(image.begin() + kBody, image.end(), seed);

  SHA256::Digest digest;
  TEST_ASSERT_TRUE(SHA256::compute(image.data(), image.size(), digest));
  std::copy(digest.begin(), digest.end(), image.begin() + Www::kHashOffset);
  return image;
}

void Fake::Publish(const char* version, const Bytes& app, const Bytes& www)
{
  state.replies[kLatestUrl].body      = toBytes(std::string(R"({"version":")") + version + "\"}");
  state.replies[AppUrl(version)].body = app;
  state.replies[WwwUrl(version)].body = www;
  state.replies[ReleaseUrl(version)].body
    = toBytes(R"({"artifacts":[{"type":"app","url":")" + AppUrl(version) + R"(","sha256Hash":")" + sha256Hex(app) + R"("},{"type":"staticfs","url":")" + WwwUrl(version) + R"(","sha256Hash":")" + sha256Hex(www) + R"("}]})");
  // The app of a release reports its version once it runs from the slot it is written to
  auto parsed = TryParseSemVer(version);
  TEST_ASSERT_TRUE(parsed.has_value());
  if (*parsed != state.versions[state.running]) {
    state.versions[other(state.running)] = *parsed;
  }
}

Fake::Bytes Fake::ReadPartition(const char* label, std::size_t size)
{
  Bytes bytes(size);
  TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(byLabel(label), 0, bytes.data(), size));
  return bytes;
}

bool Fake::WwwIs(const Bytes& www)
{
  return ReadPartition("www", www.size()) == www;
}

// ---- ESP-IDF ---------------------------------------------------------------

ESP_EVENT_DEFINE_BASE(IP_EVENT);
ESP_EVENT_DEFINE_BASE(WIFI_EVENT);

extern "C" int64_t esp_timer_get_time(void)
{
  return Fake::state.now * 1000;
}

extern "C" const esp_partition_t* esp_ota_get_running_partition(void)
{
  return slotPartition(Fake::state.running);
}
extern "C" const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*)
{
  return slotPartition(other(Fake::state.running));
}
extern "C" esp_err_t esp_ota_get_state_partition(const esp_partition_t* partition, esp_ota_img_states_t* ota_state)
{
  if (Fake::state.failValidation) return ESP_FAIL;
  auto it = Fake::state.otadata.find(static_cast<uint8_t>(partition->subtype));
  if (it == Fake::state.otadata.end()) {
    return ESP_ERR_NOT_FOUND;
  }
  *ota_state = it->second;
  return ESP_OK;
}
extern "C" esp_err_t esp_image_verify(esp_image_load_mode_t, const esp_partition_pos_t* part, esp_image_metadata_t* data)
{
  if (Fake::state.imageReadError != ESP_OK) {
    return Fake::state.imageReadError;
  }
  const esp_partition_t* partition = slotPartition(kSlot0)->address == part->offset ? slotPartition(kSlot0) : slotPartition(kSlot1);
  TEST_ASSERT_EQUAL(part->offset, partition->address);

  Fake::Bytes image(part->size);
  TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(partition, 0, image.data(), image.size()));
  uint32_t length = 0;
  std::memcpy(&length, image.data() + kSegmentData - 4, sizeof(length));
  SHA256::Digest digest;
  if (image[0] != 0xE9 || length > image.size() - kSegmentData - digest.size() || !SHA256::compute(image.data(), kSegmentData + length, digest) || !std::equal(digest.begin(), digest.end(), image.begin() + kSegmentData + length)) {
    return ESP_ERR_IMAGE_INVALID;
  }
  data->image_len = kSegmentData + length + digest.size();
  return ESP_OK;
}
extern "C" esp_err_t esp_ota_set_boot_partition(const esp_partition_t* partition)
{
  if (Fake::state.onSetBoot) {
    if (esp_err_t err = Fake::state.onSetBoot(); err != ESP_OK) {
      return err;
    }
  }
  // As the real one: an image the bootloader would refuse is never selected
  const esp_partition_pos_t position = {.offset = partition->address, .size = partition->size};
  esp_image_metadata_t metadata;
  if (esp_image_verify(ESP_IMAGE_VERIFY, &position, &metadata) != ESP_OK) {
    return ESP_ERR_OTA_VALIDATE_FAILED;
  }
  const auto slot           = static_cast<uint8_t>(partition->subtype);
  Fake::state.otadata[slot] = ESP_OTA_IMG_NEW;
  Fake::state.selected      = slot;
  return ESP_OK;
}
extern "C" esp_err_t esp_ota_invalidate_inactive_ota_data_slot(void)
{
  return Fake::state.otadata.erase(other(Fake::state.running)) != 0 ? ESP_OK : ESP_FAIL;
}
extern "C" esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
  if (Fake::state.failValidation) return ESP_FAIL;
  Fake::state.otadata[Fake::state.running] = ESP_OTA_IMG_VALID;
  return ESP_OK;
}
extern "C" esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void)
{
  Fake::state.otadata[Fake::state.running] = ESP_OTA_IMG_INVALID;
  throw Fake::Restart();
}

// ---- OpenShock -------------------------------------------------------------

const char* const Constants::FW_VERSION = "host";
const SemVer& Constants::FirmwareVersion()
{
  return Fake::state.versions[Fake::state.running];
}

// Linked with --wrap, so a test can take the store away (see CMakeLists.txt)
extern "C" bool __wrap__ZN9OpenShock6Config14HasUsableStoreEv()
{
  return Fake::state.storeUsable;
}

void AppHooks::RegisterOtaUpdateManager(GetFirmwareBootTypeFn, TryStartFirmwareUpdateFn, RequestUpdateCheckFn)
{
}

BaseType_t TaskUtils::TaskCreateExpensive(TaskFunction_t, const char* const, const uint32_t, void* const, UBaseType_t, TaskHandle_t* const handle)
{
  *handle = xTaskGetCurrentTaskHandle();  // Notifications go to the test task, which drives Task::Run itself
  return pdPASS;
}

WiFiManager::RadioHold::RadioHold()
  : m_acquired(!Fake::state.radioStopping)
{
}

WiFiManager::RadioHold::~RadioHold() = default;

bool WiFiManager::IsConnected()
{
  return true;
}

bool GatewayConnectionManager::SendMessageBIN(std::span<const uint8_t>)
{
  return Fake::state.gatewayUp;
}

bool CaptivePortal::ForceClose(uint32_t)
{
  Fake::state.portalClosed = true;
  return true;
}
void CaptivePortal::ReleaseForceClose()
{
  Fake::state.portalClosed = false;
}

bool Serialization::Gateway::SerializeOtaUpdateStartedMessage(int32_t, const SemVer&, Common::SerializationCallbackFn callback)
{
  return callback({});
}
bool Serialization::Gateway::SerializeOtaUpdateProgressMessage(int32_t, Types::OtaUpdateProgressTask, float, Common::SerializationCallbackFn callback)
{
  return callback({});
}
bool Serialization::Gateway::SerializeOtaUpdateFailedMessage(int32_t, std::string_view message, bool, Common::SerializationCallbackFn callback)
{
  Fake::state.failures.emplace_back(message);
  return callback({});
}

HTTP::Client::Client() noexcept
  : m_handle(nullptr)
  , m_connectionClose(false)
{
}
HTTP::Client::~Client()
{
}

HTTP::Response<std::size_t> HTTP::Client::Download(const char* url, std::initializer_list<Header>, GotContentLengthCallback gotLength, DownloadCallback write, std::span<const uint16_t> acceptedCodes, uint32_t, uint32_t)
{
  Fake::state.requests.emplace_back(url);
  if (Fake::state.serverDown) {
    return {RequestResult::RequestFailed, 0, 0};
  }
  auto it = Fake::state.replies.find(url);
  if (it == Fake::state.replies.end()) {
    return {RequestResult::CodeRejected, 404, 0};
  }
  const Fake::Reply& reply = it->second;
  if (!std::ranges::contains(acceptedCodes, reply.code)) {
    return {RequestResult::CodeRejected, reply.code, 0};
  }
  if (!gotLength(static_cast<int>(reply.body.size()))) {
    return {RequestResult::Cancelled, reply.code, 0};
  }
  const std::size_t end = reply.cutAfter.value_or(reply.body.size());
  for (std::size_t offset = 0; offset < end;) {
    const std::size_t length = std::min(reply.chunk, end - offset);
    if (!write(offset, reply.body.data() + offset, length)) {
      return {RequestResult::Cancelled, reply.code, offset};
    }
    offset += length;
  }
  if (reply.cutAfter && reply.powerCut) {
    throw Fake::PowerCut();
  }
  if (reply.cutAfter) {
    return {RequestResult::RequestFailed, reply.code, end};
  }
  return {RequestResult::Success, reply.code, end};
}

HTTP::Response<std::string> HTTP::Client::GetString(const char* url, std::initializer_list<Header> headers, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs)
{
  std::string body;
  auto response = Download(url, headers, [](int) { return true; }, [&body](std::size_t, const uint8_t* data, std::size_t length) {
    body.append(reinterpret_cast<const char*>(data), length);
    return true;
  }, acceptedCodes, timeoutMs);
  return {response.result, response.code, std::move(body)};
}

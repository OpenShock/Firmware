#include <freertos/FreeRTOS.h>

#include "wifi/WiFiConfig.h"

const char* const TAG = "Config::WiFiConfig";

#include "config/Nvs.h"
#include "config/Parse.h"
#include "Convert.h"
#include "Logging.h"
#include "StringHelpers.h"
#include "util/HostnameUtils.h"
#include "wifi/AccessPoint.h"

#include "json/Json.h"

#include <algorithm>
#include <bitset>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace OpenShock::Config;

static_assert(OpenShock::HostnameUtils::IsValid(CONFIG_OPENSHOCK_FW_HOSTNAME), "CONFIG_OPENSHOCK_FW_HOSTNAME must be 1-32 letters, digits or hyphens, not starting or ending with a hyphen");
static_assert(OpenShock::AccessPoint::IsValidSSID(CONFIG_OPENSHOCK_FW_AP_PREFIX), "CONFIG_OPENSHOCK_FW_AP_PREFIX must be 1-32 characters without '|' or control characters");
static_assert(OpenShock::AccessPoint::IsValidPassword(CONFIG_OPENSHOCK_FW_AP_PASSWORD), "CONFIG_OPENSHOCK_FW_AP_PASSWORD must be empty or 8-63 printable ASCII characters");

static constexpr const char* kNamespaceCfg   = "wifi.cfg";
static constexpr const char* kNamespaceCreds = "wifi";
static constexpr const char* kKeyApSsid      = "ap_ssid";
static constexpr const char* kKeyApPassword  = "ap_pass";
static constexpr const char* kKeyHostname    = "hostname";

// Beside the credentials, which are keyed by id: the new value of the one being replaced. NVS (ESP-IDF 6.1) can lose
// both the old and the new value of a blob when the power goes while it is replaced. The migration firmware uses the
// same key, so a store it hands over may hold one.
static constexpr const char* kKeySpare = "spare";

static constexpr const char* kNamespaces[] = {kNamespaceCfg, kNamespaceCreds};
static Section<WiFiConfig> s_section({.name = "wifi", .order = 1, .namespaces = kNamespaces});

WiFiConfig::WiFiConfig()
  : accessPointSSID(CONFIG_OPENSHOCK_FW_AP_PREFIX)
  , accessPointPassword(CONFIG_OPENSHOCK_FW_AP_PASSWORD)
  , hostname(CONFIG_OPENSHOCK_FW_HOSTNAME)
  , credentialsList()
{
}

WiFiConfig::WiFiConfig(std::string_view accessPointSSID, std::string_view hostname, const std::vector<WiFiCredentials>& credentialsList)
  : WiFiConfig(accessPointSSID, CONFIG_OPENSHOCK_FW_AP_PASSWORD, hostname, credentialsList)
{
}

WiFiConfig::WiFiConfig(std::string_view accessPointSSID, std::string_view accessPointPassword, std::string_view hostname, const std::vector<WiFiCredentials>& credentialsList)
  : accessPointSSID(accessPointSSID)
  , accessPointPassword(accessPointPassword)
  , hostname(hostname)
  , credentialsList(credentialsList)
{
}

// 802.11 SSIDs are 1-32 bytes; WPA passphrases are up to 63 characters, or 64 for a raw hex PSK.
static bool isValidWiFiCredentials(std::string_view ssid, std::string_view password)
{
  if (ssid.empty() || ssid.size() > OpenShock::WiFiConstants::kSsidMaxLength) {
    OS_LOGE(TAG, "Invalid SSID length %zu", ssid.size());
    return false;
  }
  if (password.size() > OpenShock::WiFiConstants::kPskHexLength) {
    OS_LOGE(TAG, "Invalid password length %zu", password.size());
    return false;
  }
  return true;
}

bool WiFiConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  if (!Parse::JsonStr(accessPointSSID, json, "accessPointSSID", CONFIG_OPENSHOCK_FW_AP_PREFIX, TAG) || !Parse::JsonStr(accessPointPassword, json, "accessPointPassword", CONFIG_OPENSHOCK_FW_AP_PASSWORD, TAG)
      || !Parse::JsonStr(hostname, json, "hostname", CONFIG_OPENSHOCK_FW_HOSTNAME, TAG))
  {
    return false;
  }
  // Refused here, not left to Normalize(), which would save the build default in place of a password the import meant to set.
  if (!AccessPoint::IsValidPassword(accessPointPassword)) {
    OS_LOGE(TAG, "accessPointPassword is not empty or 8-63 printable ASCII characters");
    return false;
  }

  JSON::JsonView credentialsListJson = json["credentials"];
  if (!credentialsListJson.valid()) {
    OS_LOGE(TAG, "credentials is null");
    return false;
  }

  if (!credentialsListJson.isArray()) {
    OS_LOGE(TAG, "credentials is not an array");
    return false;
  }

  // One bad entry refuses the document: storing the rest would delete the saved network it stood for
  if (!Parse::JsonArray(credentialsList, credentialsListJson)) {
    OS_LOGE(TAG, "credentials has an invalid entry");
    return false;
  }
  return std::ranges::all_of(credentialsList, [](const WiFiCredentials& creds) { return isValidWiFiCredentials(creds.ssid, creds.password); });
}

void WiFiConfig::ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const
{
  JSON::objBegin(gen, name);
  JSON::objSetString(gen, "accessPointSSID", accessPointSSID);
  if (withSensitiveData) {
    JSON::objSetString(gen, "accessPointPassword", accessPointPassword);
  }
  JSON::objSetString(gen, "hostname", hostname);

  json_gen_push_array(gen, "credentials");
  for (auto& credentials : credentialsList) {
    credentials.ToJSON(gen, nullptr, withSensitiveData);
  }
  json_gen_pop_array(gen);
  JSON::objEnd(gen, name);
}

namespace {
  // The NVS key of a credential: its id in decimal ("1".."255")
  void credentialKey(uint8_t id, char (&key)[4])
  {
    snprintf(key, sizeof(key), "%u", id);
  }

  // The one credential with `id` / `ssid`, const or mutable with the list; null when there is none
  template<typename List>
  auto findById(List& list, uint8_t id) -> decltype(list.data())
  {
    auto it = std::ranges::find(list, id, &WiFiCredentials::id);
    return it != list.end() ? &*it : nullptr;
  }

  template<typename List>
  auto findBySsid(List& list, std::string_view ssid) -> decltype(list.data())
  {
    auto it = std::ranges::find(list, ssid, &WiFiCredentials::ssid);
    return it != list.end() ? &*it : nullptr;
  }

  // The lowest id in 1..255 no credential in `list` holds; 0 when every id is taken
  uint8_t lowestFreeId(const std::vector<WiFiCredentials>& list)
  {
    std::bitset<256> used;
    for (const auto& creds : list) {
      used[creds.id] = true;
    }
    for (std::size_t id = 1; id < used.size(); ++id) {
      if (!used[id]) return static_cast<uint8_t>(id);
    }
    return 0;
  }
}  // namespace

void WiFiConfig::Normalize()
{
  if (!AccessPoint::IsValidSSID(accessPointSSID)) {
    OS_LOGW(TAG, "Access point SSID is not 1-32 characters without '|' or control characters, using the default");
    accessPointSSID = CONFIG_OPENSHOCK_FW_AP_PREFIX;
  }
  if (!AccessPoint::IsValidPassword(accessPointPassword)) {
    OS_LOGW(TAG, "Access point password is not 8-63 printable ASCII characters, using the default");
    accessPointPassword = CONFIG_OPENSHOCK_FW_AP_PASSWORD;
  }

  if (!HostnameUtils::IsValid(hostname)) {
    OS_LOGW(TAG, "Hostname \"%s\" is not valid, using the default", hostname.c_str());
    hostname = CONFIG_OPENSHOCK_FW_HOSTNAME;
  }

  // Each credential is stored under its id, so 0 (what a missing id parses to, and what a new network comes in with)
  // and a repeated id would be lost on flash. Those get the lowest free id instead; one that finds none is dropped.
  std::bitset<256> seenIds;
  for (auto it = credentialsList.begin(); it != credentialsList.end();) {
    if (it->id != 0 && !seenIds[it->id]) {
      seenIds[it->id] = true;
      ++it;
      continue;
    }
    const uint8_t freeId = lowestFreeId(credentialsList);
    if (freeId == 0) {
      OS_LOGW(TAG, "Dropping credential %u: no free id left", it->id);
      it = credentialsList.erase(it);
      continue;
    }
    OS_LOGW(TAG, "Credential %u renumbered to %u", it->id, freeId);
    it->id          = freeId;
    seenIds[freeId] = true;
    ++it;
  }
}

static Nvs::Result readSpare(const Nvs::Handle& handle, std::vector<uint8_t>& blob)
{
  // NVS reports a blob it finds incomplete as an error once, and drops it
  const Nvs::Result result = handle.GetBlob(kKeySpare, blob);
  return result == Nvs::Result::Error ? handle.GetBlob(kKeySpare, blob) : result;
}

// Stores the credential that only the spare still had, and drops the spare. `credentials` is what is being saved: a
// network that is not in it was removed, and must not come back.
static bool settleSpare(Nvs::Handle& handle, const std::vector<WiFiCredentials>& credentials)
{
  std::vector<uint8_t> blob;
  switch (readSpare(handle, blob)) {
    case Nvs::Result::Error:
      return false;
    case Nvs::Result::Missing:
      return true;
    case Nvs::Result::Found:
      break;
  }
  WiFiCredentials spare;
  const WiFiCredentials* wanted = spare.FromBlob(blob) ? findById(credentials, spare.id) : nullptr;
  if (wanted != nullptr) {
    char key[4];
    credentialKey(spare.id, key);
    WiFiCredentials stored;
    const bool intact = handle.GetBlob(key, blob) == Nvs::Result::Found && stored.FromBlob(blob) && stored.id == spare.id;
    if (!intact && (!handle.SetBlob(key, wanted->ToBlob()) || !handle.Commit())) {
      return false;
    }
  }
  return handle.Erase(kKeySpare) && handle.Commit();
}

// Stores a credential under `key`, through the spare when there is an old value to lose.
static bool storeCredential(Nvs::Handle& handle, const char* key, const std::vector<uint8_t>& blob)
{
  std::vector<uint8_t> stored;
  const Nvs::Result found = handle.GetBlob(key, stored);
  if (found == Nvs::Result::Missing) {
    return handle.SetBlob(key, blob) && handle.Commit();
  }
  if (found == Nvs::Result::Found && stored == blob) {
    return true;
  }
  if (handle.SetBlob(kKeySpare, blob) && handle.Commit() && handle.SetBlob(key, blob) && handle.Commit()) {
    return handle.Erase(kKeySpare) && handle.Commit();
  }
  // An almost full partition may have room for the new value but not for the spare as well. After any other failure the
  // spare has to stay: it can be the only value left.
  return handle.OutOfSpace() && handle.Erase(kKeySpare) && handle.SetBlob(key, blob) && handle.Commit();
}

bool WiFiConfig::LoadNvs(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespaceCfg);
  if (!handle || !Nvs::Load(*handle, kKeyApSsid, accessPointSSID, CONFIG_OPENSHOCK_FW_AP_PREFIX) || !Nvs::Load(*handle, kKeyHostname, hostname, CONFIG_OPENSHOCK_FW_HOSTNAME)) {
    return false;
  }

  // An unreadable AP password falls back to the default instead of failing the load.
  // A failed load runs the section on an empty credentials list, and its next save would sweep every stored network.
  if (!Nvs::Load(*handle, kKeyApPassword, accessPointPassword, CONFIG_OPENSHOCK_FW_AP_PASSWORD)) {
    OS_LOGW(TAG, "Access point password is unreadable, using the default");
    accessPointPassword = CONFIG_OPENSHOCK_FW_AP_PASSWORD;
  }

  credentialsList.clear();
  handle = Nvs::Handle::OpenForLoad(partition, kNamespaceCreds);
  if (!handle) {
    return false;
  }

  // Enumerated, never counted: the keys are the ids. Collected first, since reading while iterating is not allowed.
  std::vector<std::string> keys;
  if (!handle->ForEachKey(NVS_TYPE_BLOB, [&](const char* key) { keys.emplace_back(key); })) {
    OS_LOGE(TAG, "Failed to enumerate credentials");
    return false;
  }
  // After an interrupted NVS repair the iterator can report the same blob key twice.
  // Reading it twice would make Normalize assign a new id to the duplicate network.
  std::ranges::sort(keys);
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  bool hasSpare = false;
  for (const auto& key : keys) {
    if (key == kKeySpare) {
      hasSpare = true;
      continue;
    }
    auto id = Convert::ToUint8(key);
    if (!id || *id == 0) {
      OS_LOGW(TAG, "Ignoring credential under key %s", key.c_str());
      continue;
    }
    // One credential that does not read is dropped, not the section: a failed load runs the section on an empty list,
    // and its next save then sweeps every stored credential that is not in that list
    std::vector<uint8_t> blob;
    WiFiCredentials creds;
    if (handle->GetBlob(key.c_str(), blob) != Nvs::Result::Found || !creds.FromBlob(blob) || creds.id != *id) {
      OS_LOGW(TAG, "Dropping unreadable credential %s", key.c_str());
      continue;
    }
    credentialsList.push_back(std::move(creds));
  }
  if (hasSpare) {
    std::vector<uint8_t> blob;
    const Nvs::Result found = readSpare(*handle, blob);
    if (found == Nvs::Result::Error) {
      return false;  // It may be the only copy of a network, which the next save would then drop
    }
    // Only for a network whose own key was lost while it was replaced; the next save puts it back there. One that has
    // since been added again, under another id, is the newer one.
    WiFiCredentials spare;
    if (found == Nvs::Result::Found && spare.FromBlob(blob) && findById(credentialsList, spare.id) == nullptr && findBySsid(credentialsList, spare.ssid) == nullptr) {
      OS_LOGW(TAG, "Credential %u was lost while it was changed, using its spare copy", spare.id);
      credentialsList.push_back(std::move(spare));
    }
  }
  std::ranges::sort(credentialsList, {}, &WiFiCredentials::id);
  return true;
}

bool WiFiConfig::SaveNvs(const char* partition, const WiFiConfig* previous) const
{
  {
    auto handle = Nvs::Handle::OpenForWrite(partition, kNamespaceCfg);
    if (!handle) {
      return false;
    }
    if (!Nvs::Saver(*handle, *this, previous).Set(kKeyApSsid, &WiFiConfig::accessPointSSID).Set(kKeyApPassword, &WiFiConfig::accessPointPassword).Set(kKeyHostname, &WiFiConfig::hostname).Commit()) {
      return false;
    }
  }

  auto handle = Nvs::Handle::OpenForWrite(partition, kNamespaceCreds);
  // The spare before anything is removed: it must not outlive the network it is a copy of
  if (!handle || !settleSpare(*handle, credentialsList)) {
    return false;
  }

  // Credentials that are gone: the previous list's, or - with no previous list to go by - whatever is stored.
  char key[4];
  if (previous != nullptr) {
    for (const auto& old : previous->credentialsList) {
      if (findById(credentialsList, old.id) == nullptr) {
        credentialKey(old.id, key);
        if (!handle->Erase(key)) return false;
      }
    }
  } else {
    std::vector<std::string> stale;
    if (!handle->ForEachKey(
          NVS_TYPE_ANY,
          [&](const char* stored) {
      auto id = Convert::ToUint8(stored);
      if (!id || findById(credentialsList, *id) == nullptr) stale.emplace_back(stored);
    }
        ))
    {
      return false;
    }
    for (const auto& stored : stale) {
      if (!handle->Erase(stored.c_str())) return false;
    }
  }

  for (const auto& creds : credentialsList) {
    const WiFiCredentials* old = previous != nullptr ? findById(previous->credentialsList, creds.id) : nullptr;
    if (old != nullptr && *old == creds) {
      continue;
    }
    credentialKey(creds.id, key);
    if (!storeCredential(*handle, key, creds.ToBlob())) {
      return false;
    }
  }
  return handle->Commit();
}

WiFiConfig OpenShock::Config::GetWiFiConfig()
{
  return s_section.Get();
}

bool OpenShock::Config::SetWiFiConfig(const WiFiConfig& config)
{
  return s_section.Set(config);
}

std::vector<WiFiCredentials> OpenShock::Config::GetWiFiCredentials()
{
  return s_section.Read([](const WiFiConfig& wifi) { return wifi.credentialsList; });
}

void OpenShock::Config::ForEachWiFiSsid(Util::FunctionRef<void(std::string_view ssid)> visit)
{
  s_section.Read([&](const WiFiConfig& wifi) {
    for (const WiFiCredentials& creds : wifi.credentialsList) {
      visit(creds.ssid);
    }
  });
}

void OpenShock::Config::GetWiFiCredentials(json_gen_str_t* gen, bool withSensitiveData)
{
  s_section.Read([&](const WiFiConfig& wifi) {
    for (const auto& creds : wifi.credentialsList) {
      creds.ToJSON(gen, nullptr, withSensitiveData);
    }
  });
}

bool OpenShock::Config::HasWiFiCredentials()
{
  return s_section.Read([](const WiFiConfig& wifi) { return !wifi.credentialsList.empty(); });
}

bool OpenShock::Config::SetWiFiCredentials(const std::vector<WiFiCredentials>& credentials)
{
  // An id of 0 means "pick one" and Normalize hands it the lowest free id; a repeated id is two networks under one key
  std::bitset<256> seenIds;
  for (const auto& creds : credentials) {
    if (creds.id != 0 && seenIds[creds.id]) {
      OS_LOGE(TAG, "Cannot set WiFi credentials: duplicate credential ID %u", creds.id);
      return false;
    }
    seenIds[creds.id] = true;

    if (!isValidWiFiCredentials(creds.ssid, creds.password)) {
      return false;
    }
  }

  return s_section.Update([&](WiFiConfig& wifi) {
    wifi.credentialsList = credentials;
    return true;
  });
}

uint8_t OpenShock::Config::AddWiFiCredentials(std::string_view ssid, std::string_view password, wifi_auth_mode_t authMode)
{
  if (!isValidWiFiCredentials(ssid, password)) {
    return 0;
  }

  uint8_t id  = 0;
  bool stored = s_section.Update([&](WiFiConfig& wifi) {
    auto& list = wifi.credentialsList;

    if (WiFiCredentials* existing = findBySsid(list, ssid)) {
      existing->password = password;
      if (authMode != WIFI_AUTH_MAX) {
        existing->authMode = authMode;
      }
      id = existing->id;
      return true;
    }

    id = lowestFreeId(list);
    if (id == 0) {
      OS_LOGE(TAG, "Failed to add WiFi credentials: no available IDs");
      return false;
    }

    list.emplace_back(id, ssid, password, authMode);
    return true;
  });

  // Only credentials that made it to flash count. The partition is the cap: once NVS has no room for another blob
  // the save fails and the list stays as it was.
  if (!stored) {
    OS_LOGE(TAG, "Failed to persist WiFi credentials for SSID %.*s", static_cast<int>(ssid.size()), ssid.data());
    return 0;
  }
  return id;
}

std::optional<WiFiCredentials> OpenShock::Config::TryGetWiFiCredentialsByID(uint8_t id)
{
  return s_section.Read([&](const WiFiConfig& wifi) -> std::optional<WiFiCredentials> {
    const WiFiCredentials* creds = findById(wifi.credentialsList, id);
    return creds != nullptr ? std::optional(*creds) : std::nullopt;
  });
}

uint8_t OpenShock::Config::GetWiFiCredentialsIDbySSID(std::string_view ssid)
{
  return s_section.Read([&](const WiFiConfig& wifi) -> uint8_t {
    const WiFiCredentials* creds = findBySsid(wifi.credentialsList, ssid);
    return creds != nullptr ? creds->id : 0;
  });
}

bool OpenShock::Config::PinWiFiCredentialsBSSID(uint8_t id, const uint8_t (&bssid)[6])
{
  bool found = false;
  bool saved = s_section.Update([&](WiFiConfig& wifi) {
    WiFiCredentials* creds = findById(wifi.credentialsList, id);
    if (creds == nullptr) {
      return false;
    }
    memcpy(creds->bssid.data(), bssid, 6);
    found = true;
    return true;
  });
  return found && saved;
}

bool OpenShock::Config::RemoveWiFiCredentials(uint8_t id)
{
  bool found = false;
  bool saved = s_section.Update([&](WiFiConfig& wifi) {
    auto& list                   = wifi.credentialsList;
    const WiFiCredentials* creds = findById(list, id);
    if (creds == nullptr) {
      return false;
    }
    list.erase(list.begin() + (creds - list.data()));
    found = true;
    return true;
  });
  return found && saved;
}

bool OpenShock::Config::ClearWiFiCredentials()
{
  return s_section.Update([](WiFiConfig& wifi) {
    wifi.credentialsList.clear();
    return true;
  });
}

std::string OpenShock::Config::GetWiFiAccessPointSSID()
{
  return s_section.Read([](const WiFiConfig& wifi) { return wifi.accessPointSSID; });
}

bool OpenShock::Config::SetWiFiAccessPointSSID(std::string ssid)
{
  if (!AccessPoint::IsValidSSID(ssid)) {
    OS_LOGE(TAG, "Invalid access point SSID length %zu", ssid.size());
    return false;
  }

  return s_section.Update([&](WiFiConfig& wifi) {
    wifi.accessPointSSID = std::move(ssid);
    return true;
  });
}

bool OpenShock::Config::ResetWiFiAccessPointSSID()
{
  return s_section.Update([](WiFiConfig& wifi) {
    wifi.accessPointSSID = CONFIG_OPENSHOCK_FW_AP_PREFIX;
    return true;
  });
}

std::string OpenShock::Config::GetWiFiAccessPointPassword()
{
  return s_section.Read([](const WiFiConfig& wifi) { return wifi.accessPointPassword; });
}

bool OpenShock::Config::SetWiFiAccessPointPassword(std::string password)
{
  if (!AccessPoint::IsValidPassword(password)) {
    OS_LOGE(TAG, "Invalid access point password length %zu", password.size());
    return false;
  }

  return s_section.Update([&](WiFiConfig& wifi) {
    wifi.accessPointPassword = std::move(password);
    return true;
  });
}

bool OpenShock::Config::ResetWiFiAccessPointPassword()
{
  return s_section.Update([](WiFiConfig& wifi) {
    wifi.accessPointPassword = CONFIG_OPENSHOCK_FW_AP_PASSWORD;
    return true;
  });
}

bool OpenShock::Config::SetWiFiAccessPoint(std::optional<std::string> ssid, std::optional<std::string> password)
{
  if ((ssid && !AccessPoint::IsValidSSID(*ssid)) || (password && !AccessPoint::IsValidPassword(*password))) {
    OS_LOGE(TAG, "Invalid access point settings");
    return false;
  }

  bool saved = s_section.Update([&](WiFiConfig& wifi) {
    if (ssid) {
      wifi.accessPointSSID = std::move(*ssid);
    }
    if (password) {
      wifi.accessPointPassword = std::move(*password);
    }
    return ssid.has_value() || password.has_value();
  });
  if (!saved) {
    // NVS is written key by key, so the new name can be on flash without the new password. Put back what the hub still
    // runs with (a failed save makes the next one write every key), or the next boot would take the half that landed.
    if (!s_section.Update([](WiFiConfig&) { return true; })) {
      OS_LOGE(TAG, "Failed to restore the saved access point settings");
    }
  }
  return saved;
}

std::string OpenShock::Config::GetWiFiHostname()
{
  return s_section.Read([](const WiFiConfig& wifi) { return wifi.hostname; });
}

bool OpenShock::Config::SetWiFiHostname(std::string hostname)
{
  return s_section.Update([&](WiFiConfig& wifi) {
    wifi.hostname = std::move(hostname);
    return true;
  });
}

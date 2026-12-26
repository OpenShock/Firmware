#include <freertos/FreeRTOS.h>

#include "BackendConfig.h"

const char* const TAG = "Config::BackendConfig";

#include "config/Nvs.h"
#include "config/Parse.h"
#include "Logging.h"

#include "json/Json.h"

using namespace OpenShock::Config;

static constexpr const char* kNamespace = "backend";
static constexpr const char* kKeyDomain = "domain";
static constexpr const char* kKeyToken  = "token";

static constexpr const char* kNamespaces[] = {kNamespace};
static Section<BackendConfig> s_section({.name = "backend", .order = 3, .namespaces = kNamespaces});

BackendConfig::BackendConfig()
  : domain(CONFIG_OPENSHOCK_API_DOMAIN)
  , authToken()
{
}

BackendConfig::BackendConfig(std::string_view domain, std::string_view authToken)
  : domain(domain)
  , authToken(authToken)
{
}

bool BackendConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  return Parse::JsonStr(domain, json, "domain", CONFIG_OPENSHOCK_API_DOMAIN, TAG) && Parse::JsonStr(authToken, json, "authToken", "", TAG);
}

void BackendConfig::ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const
{
  JSON::objBegin(gen, name);
  JSON::objSetString(gen, "domain", domain);

  if (withSensitiveData) {
    JSON::objSetString(gen, "authToken", authToken);
  }
  JSON::objEnd(gen, name);
}

bool BackendConfig::LoadNvs(const char* partition)
{
  auto handle = Nvs::Handle::OpenForLoad(partition, kNamespace);
  if (!handle) {
    return false;
  }
  return Nvs::Load(*handle, kKeyDomain, domain, CONFIG_OPENSHOCK_API_DOMAIN) && Nvs::Load(*handle, kKeyToken, authToken, "");
}

// Whether the stored domain is known to be `domain`. One that does not read counts as another.
static bool storedDomainIs(const Nvs::Handle& handle, const std::string& domain)
{
  std::string stored;
  return Nvs::Load(handle, kKeyDomain, stored, CONFIG_OPENSHOCK_API_DOMAIN) && stored == domain;
}

bool BackendConfig::SaveNvs(const char* partition, const BackendConfig* previous) const
{
  auto handle = Nvs::Handle::OpenForWrite(partition, kNamespace);
  if (!handle) {
    return false;
  }

  const bool sameDomain = previous != nullptr ? previous->domain == domain : storedDomainIs(*handle, domain);
  if (!sameDomain) {
    // The keys land one by one, and the save can stop after any of them (a failed write, a power cut). A token must
    // never be stored next to a domain it is not for: the old one goes first, the new one comes last.
    if (!handle->Erase(kKeyToken) || !handle->Commit() || !handle->SetStr(kKeyDomain, domain) || !handle->Commit()) {
      return false;
    }
    return authToken.empty() || (handle->SetStr(kKeyToken, authToken) && handle->Commit());
  }
  return Nvs::Saver(*handle, *this, previous).Set(kKeyDomain, &BackendConfig::domain).Set(kKeyToken, &BackendConfig::authToken).Commit();
}

BackendConfig OpenShock::Config::GetBackendConfig()
{
  return s_section.Get();
}

bool OpenShock::Config::SetBackendConfig(const BackendConfig& config)
{
  return s_section.Set(config);
}

std::string OpenShock::Config::GetBackendDomain()
{
  return s_section.Read([](const BackendConfig& backend) { return backend.domain; });
}

bool OpenShock::Config::SetBackendDomain(std::string domain)
{
  return s_section.Update([&](BackendConfig& backend) {
    if (backend.domain != domain) {
      backend.authToken.clear();  // It belongs to the old domain, and the new one must never be sent it
    }
    backend.domain = std::move(domain);
    return true;
  });
}

bool OpenShock::Config::HasBackendAuthToken()
{
  return s_section.Read([](const BackendConfig& backend) { return !backend.authToken.empty(); });
}

std::string OpenShock::Config::GetBackendAuthToken()
{
  return s_section.Read([](const BackendConfig& backend) { return backend.authToken; });
}

bool OpenShock::Config::SetBackendAuthToken(std::string token)
{
  return s_section.Update([&](BackendConfig& backend) {
    backend.authToken = std::move(token);
    return true;
  });
}

bool OpenShock::Config::ClearBackendAuthToken()
{
  return s_section.Update([](BackendConfig& backend) {
    backend.authToken.clear();
    return true;
  });
}

bool OpenShock::Config::IsCurrentBackendConfig(const BackendConfig& backend)
{
  return s_section.Read([&](const BackendConfig& current) { return current == backend; });
}

BackendTokenUpdate OpenShock::Config::CompareExchangeBackendAuthToken(const BackendConfig& expected, std::string token)
{
  // Writers are serialized by the write lock, so the value can't change between this check and the save
  bool superseded = false;
  bool saved      = s_section.Update([&](BackendConfig& backend) {
    if (backend != expected) {
      superseded = true;
      return false;
    }
    backend.authToken = std::move(token);
    return true;
  });
  if (superseded) {
    return BackendTokenUpdate::Superseded;
  }
  return saved ? BackendTokenUpdate::Saved : BackendTokenUpdate::SaveFailed;
}

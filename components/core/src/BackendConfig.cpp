#include <freertos/FreeRTOS.h>

#include "BackendConfig.h"

const char* const TAG = "Config::BackendConfig";

#include "config/Nvs.h"
#include "config/Parse.h"
#include "Logging.h"

#include "json/Json.h"

using namespace OpenShock::Config;
namespace Fbs = OpenShock::Serialization::Configuration;

static constexpr const char* kNamespace = "backend";
static constexpr const char* kKeyDomain = "domain";
static constexpr const char* kKeyToken  = "token";

static constexpr const char* kNamespaces[] = {kNamespace};
static Section<BackendConfig> s_section({.name = "backend", .order = 3, .hubConfigField = Fbs::HubConfig::VT_BACKEND, .namespaces = kNamespaces});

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

flatbuffers::Offset<OpenShock::Serialization::Configuration::BackendConfig> BackendConfig::ToFlatbuffers(flatbuffers::FlatBufferBuilder& builder, bool withSensitiveData) const
{
  auto domainOffset = builder.CreateString(domain);

  flatbuffers::Offset<flatbuffers::String> authTokenOffset;
  if (withSensitiveData) {
    authTokenOffset = builder.CreateString(authToken);
  } else {
    authTokenOffset = 0;
  }

  return Serialization::Configuration::CreateBackendConfig(builder, domainOffset, authTokenOffset);
}

bool BackendConfig::FromJSON(JSON::JsonView json)
{
  if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) {
    return *done;
  }

  return Parse::JsonString(domain, json, "domain", CONFIG_OPENSHOCK_API_DOMAIN, TAG) && Parse::JsonString(authToken, json, "authToken", "", TAG);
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
  std::string stored;
  const Nvs::Result found = handle->GetStr(kKeyDomain, stored);
  if (found == Nvs::Result::Error || !Nvs::Load(*handle, kKeyToken, authToken, "")) {
    return false;
  }
  domain = found == Nvs::Result::Found ? std::move(stored) : CONFIG_OPENSHOCK_API_DOMAIN;
  if (found == Nvs::Result::Missing && !authToken.empty()) {
    // SaveNvs always stores the domain with the token: without it, nothing says who issued the token, and the hub must
    // not send it to the default domain on a guess
    OS_LOGE(TAG, "The stored auth token has no backend domain; ignoring it, the hub has to be linked again");
    authToken.clear();
  }
  return true;
}

bool BackendConfig::SaveNvs(const char* partition, const BackendConfig* previous) const
{
  auto handle = Nvs::Handle::Open(partition, kNamespace, true);
  if (!handle) {
    return false;
  }
  // Keys land one by one, and a token must never be on flash next to a domain it was not issued by (the hub would send
  // it there after a power cut): with a new domain the old token goes first, and the new one comes last
  std::string storedDomain;
  if (previous == nullptr || previous->domain != domain || handle->GetStr(kKeyDomain, storedDomain) != Nvs::Result::Found || storedDomain != domain) {
    return handle->Erase(kKeyToken) && handle->Commit() && handle->SetStr(kKeyDomain, domain) && handle->SetStr(kKeyToken, authToken) && handle->Commit();
  }
  return Nvs::Saver(*handle, *this, previous).Set(kKeyToken, &BackendConfig::authToken).Commit();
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

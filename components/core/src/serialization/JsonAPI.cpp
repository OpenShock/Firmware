#include "serialization/JsonAPI.h"

const char* const TAG = "JsonAPI";

#include "Logging.h"

#include <optional>
#include <string>
#include <utility>

// Logs what is wrong with a response, and only the type and length of the offending value: never its text. Responses
// carry auth tokens, hub and shocker IDs and RF IDs, and error lines can end up in uploaded or stored diagnostics.
#define LOG_INVALID_JSON(err, view) OS_LOGE(TAG, "Invalid JSON response (" err "): got %s, %zu bytes", jsonTypeName(view), (view).raw().size())

using namespace OpenShock::Serialization;

static const char* jsonTypeName(const OpenShock::JSON::JsonView& view)
{
  if (!view.valid()) return "nothing";
  if (view.isObject()) return "object";
  if (view.isArray()) return "array";
  if (view.isString()) return "string";
  if (view.isNull()) return "null";
  if (view.isNumber()) return "number";
  return "boolean";
}

std::optional<JsonAPI::BackendVersionResponse> JsonAPI::ParseBackendVersionJsonResponse(int code, JSON::JsonView root)
{
  (void)code;

  if (!root.isObject()) {
    LOG_INVALID_JSON("not an object", root);
    return std::nullopt;
  }

  JSON::JsonView data = root["data"];
  if (!data.isObject()) {
    LOG_INVALID_JSON("value at 'data' is not an object", root["data"]);
    return std::nullopt;
  }

  auto version = data["version"].tryGetStr();
  if (!version) {
    LOG_INVALID_JSON("value at 'data.version' is not a string", data["version"]);
    return std::nullopt;
  }

  auto commit = data["commit"].tryGetStr();
  if (!commit) {
    LOG_INVALID_JSON("value at 'data.commit' is not a string", data["commit"]);
    return std::nullopt;
  }

  auto currentTime = data["currentTime"].tryGetStr();
  if (!currentTime) {
    LOG_INVALID_JSON("value at 'data.currentTime' is not a string", data["currentTime"]);
    return std::nullopt;
  }

  return BackendVersionResponse {
    .version     = std::move(*version),
    .commit      = std::move(*commit),
    .currentTime = std::move(*currentTime),
  };
}

std::optional<JsonAPI::AccountLinkResponse> JsonAPI::ParseAccountLinkJsonResponse(int code, JSON::JsonView root)
{
  (void)code;

  if (!root.isObject()) {
    LOG_INVALID_JSON("not an object", root);
    return std::nullopt;
  }

  auto data = root["data"].tryGetStr();
  if (!data) {
    LOG_INVALID_JSON("value at 'data' is not a string", root["data"]);
    return std::nullopt;
  }

  return AccountLinkResponse {.authToken = std::move(*data)};
}
std::optional<JsonAPI::HubInfoResponse> JsonAPI::ParseHubInfoJsonResponse(int code, JSON::JsonView root)
{
  (void)code;

  if (!root.isObject()) {
    LOG_INVALID_JSON("not an object", root);
    return std::nullopt;
  }

  JSON::JsonView data = root["data"];
  if (!data.isObject()) {
    LOG_INVALID_JSON("value at 'data' is not an object", root["data"]);
    return std::nullopt;
  }

  auto hubId = data["id"].tryGetStr();
  if (!hubId) {
    LOG_INVALID_JSON("value at 'data.id' is not a string", data["id"]);
    return std::nullopt;
  }

  auto hubName = data["name"].tryGetStr();
  if (!hubName) {
    LOG_INVALID_JSON("value at 'data.name' is not a string", data["name"]);
    return std::nullopt;
  }

  JSON::JsonView hubShockers = data["shockers"];
  if (!hubShockers.isArray()) {
    LOG_INVALID_JSON("value at 'data.shockers' is not an array", data["shockers"]);
    return std::nullopt;
  }

  if (hubId->empty() || hubName->empty()) {
    LOG_INVALID_JSON("value at 'data.id' or 'data.name' is empty", data);
    return std::nullopt;
  }

  HubInfoResponse out {
    .hubId    = std::move(*hubId),
    .hubName  = std::move(*hubName),
    .shockers = {},
  };

  const int shockerCount = hubShockers.count();
  for (int i = 0; i < shockerCount; ++i) {
    JSON::JsonView shocker = hubShockers.at(i);

    auto shockerId = shocker["id"].tryGetStr();
    if (!shockerId) {
      LOG_INVALID_JSON("value at 'shocker.id' is not a string", shocker["id"]);
      return std::nullopt;
    }
    if (shockerId->empty()) {
      LOG_INVALID_JSON("value at 'shocker.id' is empty", shocker["id"]);
      return std::nullopt;
    }

    auto shockerRfId = shocker["rfId"].tryGetI64();
    if (!shockerRfId) {
      LOG_INVALID_JSON("value at 'shocker.rfId' is not a number", shocker["rfId"]);
      return std::nullopt;
    }
    if (*shockerRfId < 0 || *shockerRfId > UINT16_MAX) {
      LOG_INVALID_JSON("value at 'shocker.rfId' is not a valid uint16_t", shocker["rfId"]);
      return std::nullopt;
    }
    uint16_t shockerRfIdU16 = static_cast<uint16_t>(*shockerRfId);

    char modelScratch[32];
    auto shockerModel = shocker["model"].tryGetStrView(modelScratch);
    if (!shockerModel) {
      LOG_INVALID_JSON("value at 'shocker.model' is not a string", shocker["model"]);
      return std::nullopt;
    }
    if (shockerModel->empty()) {
      LOG_INVALID_JSON("value at 'shocker.model' is empty", shocker["model"]);
      return std::nullopt;
    }

    auto shockerModelType = OpenShock::TryParseShockerModelType(*shockerModel, true);  // PetTrainer is a typo in the API, we pass true to allow it
    if (!shockerModelType) {
      LOG_INVALID_JSON("value at 'shocker.model' is not a valid shocker model", shocker["model"]);
      return std::nullopt;
    }

    out.shockers.push_back({.id = std::move(*shockerId), .rfId = shockerRfIdU16, .model = *shockerModelType});
  }

  return out;
}
std::optional<JsonAPI::AssignLcgResponse> JsonAPI::ParseAssignLcgJsonResponse(int code, JSON::JsonView root)
{
  (void)code;

  if (!root.isObject()) {
    LOG_INVALID_JSON("not an object", root);
    return std::nullopt;
  }

  auto host    = root["host"].tryGetStr();
  auto path    = root["path"].tryGetStr();
  auto country = root["country"].tryGetStr();
  if (!host) {
    LOG_INVALID_JSON("value at 'host' is not a string", root["host"]);
    return std::nullopt;
  }
  if (!path) {
    LOG_INVALID_JSON("value at 'path' is not a string", root["path"]);
    return std::nullopt;
  }
  if (!country) {
    LOG_INVALID_JSON("value at 'country' is not a string", root["country"]);
    return std::nullopt;
  }

  auto port = root["port"].tryGetI64();
  if (!port) {
    LOG_INVALID_JSON("value at 'port' is not a number", root["port"]);
    return std::nullopt;
  }
  if (*port < 0 || *port > UINT16_MAX) {
    LOG_INVALID_JSON("value at 'port' is outside UINT16 bounds", root["port"]);
    return std::nullopt;
  }

  return AssignLcgResponse {
    .host    = std::move(*host),
    .port    = static_cast<uint16_t>(*port),
    .path    = std::move(*path),
    .country = std::move(*country),
  };
}

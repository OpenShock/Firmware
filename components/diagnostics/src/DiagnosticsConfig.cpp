#include <freertos/FreeRTOS.h>

#include "config/Nvs.h"
#include "config/Parse.h"
#include "diagnostics/DiagnosticsConfig.h"
#include "json/Json.h"

namespace OpenShock::Config {
  static constexpr const char* kNamespaces[] = {"diagnostics"};
  static constexpr const char* kKeyClaimed   = "claimed";  // u8: see DiagnosticsCaptureOwner. Not part of the section.
  static Section<DiagnosticsConfig> s_section({.name = "diagnostics", .order = 9, .namespaces = kNamespaces});
  bool DiagnosticsConfig::FromJSON(JSON::JsonView json)
  {
    constexpr const char* tag = "DiagnosticsConfig";
    if (auto done = Parse::ObjectOrDefault(*this, json, tag)) return *done;
    if (!Parse::JsonBool(coredumpUpload, json, "coredumpUpload", false, tag)) return false;
    auto field = json["logUploadLevel"];
    auto level = TryParseDiagnosticsLogLevel(field.valid() ? field.tryGetStr().value_or("") : "none");
    if (!level) return false;
    logUploadLevel = *level;
    return true;
  }
  void DiagnosticsConfig::ToJSON(json_gen_str_t* gen, const char* name, bool) const
  {
    JSON::objBegin(gen, name);
    json_gen_obj_set_bool(gen, "coredumpUpload", coredumpUpload);
    JSON::objSetString(gen, "logUploadLevel", DiagnosticsLogLevelName(logUploadLevel));
    JSON::objEnd(gen, name);
  }
  bool DiagnosticsConfig::LoadNvs(const char* partition)
  {
    auto h        = Nvs::Handle::OpenForLoad(partition, kNamespaces[0]);
    uint8_t level = 0;
    if (!h || !Nvs::Load(*h, "dump", coredumpUpload, false) || !Nvs::Load(*h, "level", level, 0) || level > static_cast<uint8_t>(DiagnosticsLogLevel::Verbose)) return false;
    logUploadLevel = static_cast<DiagnosticsLogLevel>(level);
    return true;
  }
  bool DiagnosticsConfig::SaveNvs(const char* partition, const DiagnosticsConfig* previous) const
  {
    auto h = Nvs::Handle::OpenForWrite(partition, kNamespaces[0]);
    return h && Nvs::Saver(*h, *this, previous).Set("dump", &DiagnosticsConfig::coredumpUpload).Set<uint8_t>("level", &DiagnosticsConfig::logUploadLevel).Commit();
  }
  DiagnosticsConfig GetDiagnosticsConfig()
  {
    return s_section.Get();
  }
  bool SetDiagnosticsCoredumpUpload(bool enabled)
  {
    return s_section.Update([&](DiagnosticsConfig& cfg) {
      cfg.coredumpUpload = enabled;
      return true;
    });
  }
  bool SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel level)
  {
    return s_section.Update([&](DiagnosticsConfig& cfg) {
      cfg.logUploadLevel = level;
      return true;
    });
  }
  DiagnosticsCaptureOwner GetDiagnosticsCaptureOwner()
  {
    const char* partition = StorageLabel();
    if (partition == nullptr) return DiagnosticsCaptureOwner::Unknown;
    auto h        = Nvs::Handle::OpenForLoad(partition, kNamespaces[0]);
    uint8_t value = 0;
    if (!h || !Nvs::Load(*h, kKeyClaimed, value, 0)) return DiagnosticsCaptureOwner::Unknown;
    return value != 0 ? DiagnosticsCaptureOwner::Current : DiagnosticsCaptureOwner::Previous;
  }
  bool ClaimDiagnosticsCapture()
  {
    const char* partition = StorageLabel();
    if (partition == nullptr) return false;
    auto h = Nvs::Handle::OpenForWrite(partition, kNamespaces[0]);
    return h && h->SetU8(kKeyClaimed, 1) && h->Commit();
  }
}  // namespace OpenShock::Config

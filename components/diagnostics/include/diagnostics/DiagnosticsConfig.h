#pragma once
#include "config/Section.h"
#include "enums/DiagnosticsLogLevel.h"
namespace OpenShock::Config {
  struct DiagnosticsConfig {
    bool coredumpUpload                = false;
    DiagnosticsLogLevel logUploadLevel = DiagnosticsLogLevel::None;
    void Normalize() { }
    bool LoadNvs(const char* partition);
    bool SaveNvs(const char* partition, const DiagnosticsConfig* previous) const;
    bool FromJSON(JSON::JsonView json);
    void ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const;
  };
  DiagnosticsConfig GetDiagnosticsConfig();
  bool SetDiagnosticsCoredumpUpload(bool enabled);
  bool SetDiagnosticsLogUploadLevel(DiagnosticsLogLevel level);
}  // namespace OpenShock::Config

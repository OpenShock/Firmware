#pragma once
#include "config/Section.h"
#include "enums/DiagnosticsLogLevel.h"

#include <cstdint>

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

  /// @brief Whose diagnostics the hub holds. A marker next to the opt-ins, which a factory reset erases with them, says
  ///        that what was captured so far (crash dump, retained log lines) belongs to the config the hub runs now.
  enum class DiagnosticsCaptureOwner : uint8_t {
    Current,
    Previous,  // No marker: a factory reset, or a hub that never ran this. Nothing captured before may be uploaded.
    Unknown,   // The config store can't be read
  };
  DiagnosticsCaptureOwner GetDiagnosticsCaptureOwner();
  /// @brief Writes the marker. Call once everything captured before is gone.
  bool ClaimDiagnosticsCapture();
}  // namespace OpenShock::Config

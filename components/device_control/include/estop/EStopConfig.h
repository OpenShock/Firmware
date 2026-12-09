#pragma once

// The `estop` config section: whether the E-Stop input is used and on which pin. Owned by device_control and kept in
// NVS through the config framework (config/Section.h); NVS namespace "estop", keys enabled (u8), gpio (i8) and
// latching (u8).
//
// The same namespace holds the E-Stop latch, `latched` (u8): whether the E-Stop was active when it was last saved, so
// a reboot or power cut does not release it. It is state, not config: not part of the section's value, never in
// jsonconfig. A factory reset (which erases the section's namespaces) clears it.

#include "config/Section.h"

#include <hal/gpio_types.h>

#include <cstdint>
#include <optional>

namespace OpenShock::JSON {
  class JsonView;
}

namespace OpenShock::Config {
  struct EStopConfig {
    EStopConfig();                                  // The defaults: the one place they are defined
    EStopConfig(bool enabled, gpio_num_t gpioPin);  // The switch type is the board's default
    EStopConfig(bool enabled, gpio_num_t gpioPin, bool latching);

    bool enabled;
    gpio_num_t gpioPin;
    // A latching switch (stays engaged, e.g. twist-to-release) clears the E-Stop when disengaged; a momentary button
    // (false) clears it when held. Defaults to the board's OPENSHOCK_ESTOP_LATCHING.
    bool latching;

    /// @brief Disables the E-Stop when its pin can't be used as an input. The section runs it on every value it takes in.
    void Normalize();

    bool LoadNvs(const char* partition);
    bool SaveNvs(const char* partition, const EStopConfig* previous) const;

    bool FromJSON(JSON::JsonView json);
    void ToJSON(json_gen_str_t* gen, const char* name, bool withSensitiveData) const;
  };

  [[nodiscard]] EStopConfig GetEStopConfig();
  bool SetEStopConfig(const EStopConfig& config);
  [[nodiscard]] bool GetEStopEnabled();
  bool SetEStopEnabled(bool enabled);
  [[nodiscard]] gpio_num_t GetEStopGpioPin();
  bool SetEStopGpioPin(gpio_num_t gpioPin);
  [[nodiscard]] bool GetEStopLatching();
  bool SetEStopLatching(bool latching);

  enum class LatchLoad : uint8_t {
    Released,    // not latched; also a missing key, or a hub whose config only lives in RAM (a fresh hub must start usable)
    Latched,     // latched
    Unreadable,  // the store could not be read; treat it as latched, but what is on flash is not known
  };

  /// @brief Reads the stored E-Stop latch.
  [[nodiscard]] LatchLoad LoadEStopLatched();

  enum class LatchSave : uint8_t {
    Saved,   // on flash (or nothing to keep: the config only lives in RAM)
    Busy,    // another config writer holds the write lock; nothing was written, try again later
    Failed,  // the write failed
  };

  /// @brief Stores the E-Stop latch. Never waits for another config writer, so the E-Stop task can call it between
  ///        samples. Never call it from an ISR.
  [[nodiscard]] LatchSave SaveEStopLatched(bool latched);
}  // namespace OpenShock::Config

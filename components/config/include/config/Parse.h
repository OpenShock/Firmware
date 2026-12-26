#pragma once

// Field parsing helpers shared by every module's config section (its FromJSON): GPIO numbers, enum strings and
// arrays, each falling back to the default the way the rest of a section does.

#include "util/FunctionRef.h"
#include "json/Json.h"

#include <hal/gpio_types.h>

#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace OpenShock::Config::Parse {
  namespace Internal {
    std::optional<bool> CheckObject(JSON::JsonView json, const char* tag);
  }

  /// @brief The start of every section's FromJSON. A null view means the section was given no value: `self` becomes
  ///        the defaults and the result is true. Anything but an object is refused: false. An object is nullopt, and
  ///        the fields are parsed. `if (auto done = Parse::ObjectOrDefault(*this, json, TAG)) return *done;`
  template<typename T>
  [[nodiscard]] std::optional<bool> ObjectOrDefault(T& self, JSON::JsonView json, const char* tag)
  {
    std::optional<bool> done = Internal::CheckObject(json, tag);
    if (done == true) {
      self = T();
    }
    return done;
  }

  /// @brief A boolean field. Absent: `out` is `defaultVal` and the result is true. Present but not a boolean: false,
  ///        the document is refused, since taking the default for it would store that over what the hub has.
  bool JsonBool(bool& out, JSON::JsonView json, std::string_view name, bool defaultVal, const char* tag);

  /// @brief A string field, with the same rules as JsonBool: absent is `defaultVal`, anything but a well-formed string
  ///        (null and a malformed escape included) refuses the document.
  [[nodiscard]] bool JsonStr(std::string& out, JSON::JsonView json, std::string_view name, std::string_view defaultVal, const char* tag);

  // Accepts GPIO_NUM_NC (-1, "no pin") or any GPIO number valid on this chip; used for every stored/imported pin.
  [[nodiscard]] std::optional<gpio_num_t> GpioNum(int32_t intVal);

  [[nodiscard]] std::optional<gpio_num_t> JsonGpioNum(JSON::JsonView json, std::string_view name);

  template<typename T>
  bool JsonStrParsed(T& val, JSON::JsonView json, std::string_view name, std::type_identity_t<Util::FunctionRef<std::optional<T>(std::string_view)>> StringParser, T defaultVal)
  {
    JSON::JsonView jsonVal = json[name];
    if (!jsonVal.valid()) {
      val = defaultVal;
      return true;
    }

    // Wrong type or unknown value: fall back to the default like every other field, rather than keeping
    // whatever value `val` held before (the current running config when importing JSON).
    char scratch[64];  // only for a value with escapes: anything longer is not a valid value of any parsed field
    auto str = jsonVal.tryGetStrView(scratch);
    if (!str) {
      val = defaultVal;
      return false;
    }

    auto parsed = StringParser(*str);
    if (!parsed) {
      val = defaultVal;
      return false;
    }

    val = *parsed;
    return true;
  }

  /// @brief Fills `vec` with every element of `jsonArray` whose T::FromJSON accepts it. False when any was dropped, so
  ///        the caller can refuse the document instead of storing a list with entries missing.
  template<typename T>
  bool JsonArray(std::vector<T>& vec, JSON::JsonView jsonArray)
  {
    vec.clear();
    if (!jsonArray.isArray()) {
      return true;
    }

    bool ok         = true;
    const int count = jsonArray.count();
    for (int i = 0; i < count; ++i) {
      T item;
      if (item.FromJSON(jsonArray.at(i))) {
        vec.push_back(std::move(item));
      } else {
        ok = false;
      }
    }

    return ok;
  }
}  // namespace OpenShock::Config::Parse

#pragma once

namespace OpenShock {
  [[nodiscard]] constexpr bool IsValidRfSkewUs(int skewUs)
  {
    return skewUs >= -100 && skewUs <= 100;
  }
}  // namespace OpenShock

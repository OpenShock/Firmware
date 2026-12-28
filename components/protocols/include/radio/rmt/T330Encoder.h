#pragma once

#include "enums/ShockerCommandType.h"

#include "radio/rmt/PulseTiming.h"

#include <cstdint>

namespace OpenShock::Rmt::WellturnT330Encoder {
  inline constexpr PulseTiming kTiming {
    {220, 1, 980, 0},
    {220, 1, 580, 0}
  };

  size_t GetBufferSize();
  bool FillBuffer(rmt_symbol_word_t* data, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, const PulseTiming& timing = kTiming);
}  // namespace OpenShock::Rmt::WellturnT330Encoder

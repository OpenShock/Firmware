#pragma once

#include "enums/ShockerCommandType.h"

#include "radio/rmt/PulseTiming.h"

#include <cstdint>

namespace OpenShock::Rmt::D80Encoder {
  inline constexpr PulseTiming kTiming {
    {900, 1, 300, 0},
    {300, 1, 900, 0}
  };

  size_t GetBufferSize();
  bool FillBuffer(rmt_symbol_word_t* data, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, const PulseTiming& timing = kTiming);
}  // namespace OpenShock::Rmt::D80Encoder

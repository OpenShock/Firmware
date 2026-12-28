#pragma once

#include "enums/ShockerCommandType.h"

#include "radio/rmt/PulseTiming.h"

#include <cstdint>

namespace OpenShock::Rmt::PetrainerEncoder {
  inline constexpr PulseTiming kTiming {
    {200, 1, 1500, 0},
    {200, 1,  750, 0}
  };

  size_t GetBufferSize();
  bool FillBuffer(rmt_symbol_word_t* data, uint16_t shockerId, ShockerCommandType type, uint8_t intensity, const PulseTiming& timing = kTiming);
}  // namespace OpenShock::Rmt::PetrainerEncoder

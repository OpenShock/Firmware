#pragma once

#include "enums/ShockerCommandType.h"

#include "radio/rmt/PulseTiming.h"

#include <cstdint>

namespace OpenShock::Rmt::CaiXianlinEncoder {
  inline constexpr PulseTiming kTiming {
    {750, 1, 250, 0},
    {250, 1, 750, 0}
  };

  size_t GetBufferSize();
  bool FillBuffer(rmt_symbol_word_t* data, uint16_t shockerId, uint8_t channelId, ShockerCommandType type, uint8_t intensity, const PulseTiming& timing = kTiming);
}  // namespace OpenShock::Rmt::CaiXianlinEncoder

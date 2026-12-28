#include "radio/rmt/CaiXianlinEncoder.h"

#include "radio/rmt/internal/Shared.h"

#include "Checksum.h"

#include <algorithm>

// This is the encoder for the CaiXianlin shocker.
//
// It is based on the following documentation:
// https://wiki.openshock.org/hardware/shockers/caixianlin/#rf-specification

using namespace OpenShock;

size_t Rmt::CaiXianlinEncoder::GetBufferSize()
{
  return 44;
}

bool Rmt::CaiXianlinEncoder::FillBuffer(rmt_symbol_word_t* sequence, uint16_t shockerId, uint8_t channelId, ShockerCommandType type, uint8_t intensity, const PulseTiming& timing)
{
  // Intensity must be between 0 and 99
  intensity = std::min(intensity, static_cast<uint8_t>(99));

  uint8_t typeVal = 0;
  switch (type) {
    case ShockerCommandType::Shock:
      typeVal = 0x01;
      break;
    case ShockerCommandType::Vibrate:
      typeVal = 0x02;
      break;
    case ShockerCommandType::Sound:
      typeVal   = 0x03;
      intensity = 0;  // Sound intensity must be 0 for some shockers, otherwise it wont work, or they soft lock until restarted
      break;
    case ShockerCommandType::Light:
      typeVal = 0x04;
      break;
    default:
      return false;  // Invalid type
  }

  // Payload layout: [shockerId:16][channelId:4][type:4][intensity:8]
  uint32_t payload = (static_cast<uint32_t>(shockerId) << 16) | (static_cast<uint32_t>(channelId & 0xF) << 12) | (static_cast<uint32_t>(typeVal & 0xF) << 8) | static_cast<uint32_t>(intensity);

  // Calculate the checksum of the payload
  uint8_t checksum = Checksum::Sum8(payload);

  // Add the checksum to the payload
  uint64_t data = (static_cast<uint64_t>(payload) << 8) | static_cast<uint64_t>(checksum);

  // Shift the data left by 3 bits to add the postamble (3 bits of 0)
  data <<= 3;

  // Generate the sequence
  sequence[0] = {1400, 1, timing.zero.duration1, 0};  // Sync low follows the long data pulse.
  Rmt::Internal::EncodeBits<43>(sequence + 1, data, timing.one, timing.zero);

  return true;
}

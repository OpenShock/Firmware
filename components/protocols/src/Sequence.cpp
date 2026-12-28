#include "radio/rmt/Sequence.h"

const char* const TAG = "Sequence";

#include "Logging.h"
#include "radio/rmt/CaiXianlinEncoder.h"
#include "radio/rmt/D80Encoder.h"
#include "radio/rmt/Petrainer998DREncoder.h"
#include "radio/rmt/PetrainerEncoder.h"
#include "radio/rmt/T330Encoder.h"
#include "RfSkew.h"

#include <mutex>
#include <utility>

using namespace OpenShock;

namespace {
  std::mutex s_timingMutex;
  int s_skewUs = 0;

  struct EncoderInfo {
    ShockerModelType model;
    size_t (*bufferSize)();
    bool (*fill)(rmt_symbol_word_t*, uint16_t, ShockerCommandType, uint8_t, const Rmt::PulseTiming&);
    Rmt::PulseTiming nominal;
    Rmt::PulseTiming active = nominal;
  };

  bool fillCaiXianlin(rmt_symbol_word_t* data, uint16_t id, ShockerCommandType type, uint8_t intensity, const Rmt::PulseTiming& timing)
  {
    return Rmt::CaiXianlinEncoder::FillBuffer(data, id, 0, type, intensity, timing);
  }

  EncoderInfo s_encoders[] = {
    {    ShockerModelType::CaiXianlin,     Rmt::CaiXianlinEncoder::GetBufferSize,                         fillCaiXianlin,     Rmt::CaiXianlinEncoder::kTiming},
    {     ShockerModelType::Petrainer,      Rmt::PetrainerEncoder::GetBufferSize,      Rmt::PetrainerEncoder::FillBuffer,      Rmt::PetrainerEncoder::kTiming},
    {ShockerModelType::Petrainer998DR, Rmt::Petrainer998DREncoder::GetBufferSize, Rmt::Petrainer998DREncoder::FillBuffer, Rmt::Petrainer998DREncoder::kTiming},
    {  ShockerModelType::WellturnT330,   Rmt::WellturnT330Encoder::GetBufferSize,   Rmt::WellturnT330Encoder::FillBuffer,   Rmt::WellturnT330Encoder::kTiming},
    {           ShockerModelType::D80,            Rmt::D80Encoder::GetBufferSize,            Rmt::D80Encoder::FillBuffer,            Rmt::D80Encoder::kTiming},
  };

  const EncoderInfo* findEncoder(ShockerModelType modelType)
  {
    for (const auto& encoder : s_encoders) {
      if (encoder.model == modelType) return &encoder;
    }

    // The model arrives from the network/config and may hold any value; never assume it is in range.
    OS_LOGE(TAG, "Unknown shocker model: %u", std::to_underlying(modelType));
    return nullptr;
  }
}  // namespace

int Rmt::GetSkewUs()
{
  std::lock_guard lock(s_timingMutex);
  return s_skewUs;
}

bool Rmt::SetSkewUs(int skewUs)
{
  if (!IsValidRfSkewUs(skewUs)) return false;

  std::lock_guard lock(s_timingMutex);
  if (s_skewUs == skewUs) return true;

  // Always derive from the nominal symbols so repeated changes never accumulate.
  for (auto& encoder : s_encoders) {
    encoder.active = encoder.nominal;
    encoder.active.one.duration0 += skewUs;
    encoder.active.one.duration1 += skewUs;
    encoder.active.zero.duration0 += skewUs;
    encoder.active.zero.duration1 += skewUs;
  }
  s_skewUs = skewUs;
  return true;
}

Rmt::Sequence::Sequence(ShockerModelType shockerModel, uint16_t shockerId, int64_t transmitEnd)
  : m_data(nullptr)
  , m_size(0)
  , m_transmitEnd(transmitEnd)
  , m_shockerId(shockerId)
  , m_shockerModel(shockerModel)
  , m_terminatorSent(false)
{
  const EncoderInfo* encoder = findEncoder(shockerModel);
  if (encoder == nullptr) return;

  m_size = encoder->bufferSize();
  if (m_size == 0) return;

  m_data = static_cast<rmt_symbol_word_t*>(malloc(m_size * 2 * sizeof(rmt_symbol_word_t)));
  if (m_data == nullptr) {
    m_size = 0;
    return;
  }

  // Use the same symbols for the cached terminator and every subsequent payload.
  {
    std::lock_guard lock(s_timingMutex);
    m_timing = encoder->active;
  }

  if (!encoder->fill(terminator(), m_shockerId, ShockerCommandType::Vibrate, 0, m_timing)) {
    free(m_data);
    m_data = nullptr;
    m_size = 0;
    return;
  }
}

bool Rmt::Sequence::fill(ShockerCommandType commandType, uint8_t intensity)
{
  m_terminatorSent = false;  // A new payload needs its own terminator again

  const EncoderInfo* encoder = findEncoder(m_shockerModel);
  return encoder != nullptr && m_data != nullptr && encoder->fill(payload(), m_shockerId, commandType, intensity, m_timing);
}

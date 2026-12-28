#pragma once

#include "sdcard/BlockDevice.h"

// Shadows the real SdHostCard. A card has to be initialised in the slot before it answers, as on the bus: after a swap,
// every command fails until the next Init().
namespace OpenShock::Diagnostics::SdCard {
  class SdHostCard final : public BlockDevice {
  public:
    static inline BlockDevice* s_slot = nullptr;  // The card in the slot

    static bool PinsConfigured() { return true; }

    bool Init()
    {
      Deinit();
      if (s_slot == nullptr) {
        return false;
      }
      m_card    = s_slot;
      m_id      = m_card->Id();
      m_sectors = m_card->SectorCount();
      return true;
    }
    void Deinit()
    {
      m_card    = nullptr;
      m_id      = {};
      m_sectors = 0;
    }
    bool Ready() const { return m_card != nullptr; }

    CardId Id() const override { return m_id; }
    uint32_t SectorCount() const override { return m_sectors; }
    bool ReadSector(uint32_t lba, uint8_t* out) override { return ReadSectors(lba, out, 1); }
    bool WriteSector(uint32_t lba, const uint8_t* data) override { return WriteSectors(lba, data, 1); }
    bool ReadSectors(uint32_t lba, uint8_t* out, uint32_t count) override { return answers() && m_card->ReadSectors(lba, out, count); }
    bool WriteSectors(uint32_t lba, const uint8_t* data, uint32_t count) override { return answers() && m_card->WriteSectors(lba, data, count); }

  private:
    bool answers() const { return Ready() && m_card == s_slot; }

    BlockDevice* m_card = nullptr;  // Only touched while it is in the slot
    CardId m_id {};
    uint32_t m_sectors = 0;
  };
}  // namespace OpenShock::Diagnostics::SdCard

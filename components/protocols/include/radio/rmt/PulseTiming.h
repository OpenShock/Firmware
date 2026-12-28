#pragma once

#include <driver/rmt_types.h>

namespace OpenShock::Rmt {
  struct PulseTiming {
    rmt_symbol_word_t one;
    rmt_symbol_word_t zero;
  };

  // Shared by all protocols. Existing sequences retain their snapshot until they finish.
  int GetSkewUs();
  bool SetSkewUs(int skewUs);
}  // namespace OpenShock::Rmt

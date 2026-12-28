#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// The built-in LED on its LEDC channel
struct FakeLedc {
  uint32_t duty   = 0;  // What the output runs at, 0-255; 0 while stopped or with its timer paused
  bool paused     = false;
  int updates     = 0;
  int failUpdates = 0;  // This many ledc_update_duty calls fail
  int failStops   = 0;  // ...and ledc_stop calls
  int failResumes = 0;  // ...and ledc_timer_resume calls
};
extern FakeLedc Ledc;

// One WS2812B on the RMT channel's line. It takes the first 24 bits after a latch (the line low for 280 us) and passes
// the rest on, and shows them from the next latch. The simulated line sends transmissions back to back, the worst
// case; 2 ms without one is a latch as well.
class FakeWs2812b {
public:
  int failTransmits      = 0;  // This many rmt_transmit calls fail
  int failEnables        = 0;
  int failDisables       = 0;
  bool bufferChanged     = false;
  const void* activeData = nullptr;
  std::vector<uint8_t> snapshot;
  int failWaits          = 0;     // ...and rmt_tx_wait_all_done calls, leaving the frame cut off half way
  size_t maxBlockSymbols = 1024;  // A channel asking for more RMT memory is refused

  // The color in quarters of the LED's 8-bit levels (0-1020), averaged over a loop's frames
  struct Shown {
    uint32_t first, second, third;  // In wire order, GRB for most LEDs
    bool operator==(const Shown&) const = default;
  };
  Shown shown();

  bool exists   = false;
  bool enabled  = false;
  bool looping  = false;
  int transmits = 0;

  void send(const uint32_t* symbols, size_t count, bool loop);
  void cutOff();
  void idle();

private:
  void feed(const uint32_t* symbols, size_t count);
  void latch();

  std::vector<bool> m_bits;  // Since the last latch
  uint32_t m_color[3] = {};
  uint32_t m_sum[3]   = {};  // Of the frames latched during feed()
  uint32_t m_frames   = 0;
  uint32_t m_lastTick = 0;
  std::vector<uint32_t> m_loop;
};
extern FakeWs2812b Ws2812b;

// Sequence is the model-dispatch layer over the per-protocol encoders: it sizes
// and allocates the RMT buffer for a shocker model and fills command frames. These
// tests exercise the dispatch for every supported model (a missing case would
// return a zero-size, invalid sequence).
#include "unity.h"

#include "radio/rmt/Sequence.h"

#include <cstdint>
#include <utility>

using namespace OpenShock;

TEST_CASE("Sequence builds and fills a CaiXianlin buffer", "[protocols][sequence]")
{
  Rmt::Sequence seq(ShockerModelType::CaiXianlin, 0x4321, 0);

  TEST_ASSERT_TRUE(seq.is_valid());
  TEST_ASSERT_EQUAL(44, seq.size());
  TEST_ASSERT_EQUAL_INT(std::to_underlying(ShockerModelType::CaiXianlin), std::to_underlying(seq.shockerModel()));
  TEST_ASSERT_EQUAL_UINT16(0x4321, seq.shockerId());
  TEST_ASSERT_TRUE(seq.fill(ShockerCommandType::Vibrate, 30));
}

TEST_CASE("Sequence dispatches every supported model", "[protocols][sequence]")
{
  const ShockerModelType models[] = {
    ShockerModelType::CaiXianlin,
    ShockerModelType::Petrainer,
    ShockerModelType::Petrainer998DR,
    ShockerModelType::WellturnT330,
    ShockerModelType::D80,
  };

  for (ShockerModelType model : models) {
    Rmt::Sequence seq(model, 1, 0);
    TEST_ASSERT_TRUE(seq.is_valid());
    TEST_ASSERT_GREATER_THAN(0, seq.size());
    TEST_ASSERT_TRUE(seq.fill(ShockerCommandType::Shock, 50));
  }
}

TEST_CASE("Default-constructed Sequence is invalid", "[protocols][sequence]")
{
  Rmt::Sequence seq;
  TEST_ASSERT_FALSE(seq.is_valid());
  TEST_ASSERT_EQUAL(0, seq.size());
}

TEST_CASE("RF skew stays with each sequence and its terminator", "[protocols][sequence]")
{
  TEST_ASSERT_EQUAL_INT(0, Rmt::GetSkewUs());
  for (auto model : {ShockerModelType::CaiXianlin, ShockerModelType::Petrainer, ShockerModelType::Petrainer998DR, ShockerModelType::WellturnT330, ShockerModelType::D80}) {
    Rmt::Sequence baseline(model, 0x8000, 0);
    TEST_ASSERT_TRUE(baseline.fill(ShockerCommandType::Sound, 0));

    for (int skew : {-100, 50, 100}) {
      TEST_ASSERT_TRUE(Rmt::SetSkewUs(25));
      TEST_ASSERT_TRUE(Rmt::SetSkewUs(skew));
      TEST_ASSERT_TRUE(Rmt::SetSkewUs(skew));
      TEST_ASSERT_FALSE(Rmt::SetSkewUs(101));
      TEST_ASSERT_FALSE(Rmt::SetSkewUs(-101));
      TEST_ASSERT_EQUAL_INT(skew, Rmt::GetSkewUs());
      Rmt::Sequence original(model, 0x8000, 0);
      TEST_ASSERT_TRUE(Rmt::SetSkewUs(0));

      Rmt::Sequence moved(std::move(original));
      Rmt::Sequence seq;
      seq = std::move(moved);
      TEST_ASSERT_TRUE(seq.fill(ShockerCommandType::Vibrate, 10));
      TEST_ASSERT_TRUE(seq.fill(ShockerCommandType::Sound, 0));
      for (size_t i = 0; i < seq.size(); ++i) {
        const bool cxl       = model == ShockerModelType::CaiXianlin;
        const bool data      = i > 0 && (cxl || i + 1 < seq.size());
        const int highOffset = data ? skew : 0;
        const int lowOffset  = (data || cxl) ? skew : 0;
        TEST_ASSERT_EQUAL_INT(baseline.payload()[i].duration0 + highOffset, seq.payload()[i].duration0);
        TEST_ASSERT_EQUAL_INT(baseline.payload()[i].duration1 + lowOffset, seq.payload()[i].duration1);
        TEST_ASSERT_EQUAL_INT(baseline.terminator()[i].duration0 + highOffset, seq.terminator()[i].duration0);
        TEST_ASSERT_EQUAL_INT(baseline.terminator()[i].duration1 + lowOffset, seq.terminator()[i].duration1);
      }
    }
  }
}

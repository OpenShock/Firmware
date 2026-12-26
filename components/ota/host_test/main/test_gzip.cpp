#include "unity.h"

#include "GzipInflater.h"

#include <zlib.h>

#include <algorithm>
#include <span>
#include <vector>

using OpenShock::GzipInflater;
using Bytes  = std::vector<uint8_t>;
using Result = GzipInflater::Result;

namespace {
  Bytes Sample(std::size_t size)
  {
    Bytes data(size);
    uint32_t x = 1;
    for (std::size_t i = 0; i < size; ++i) {
      x       = x * 1103515245 + 12345;
      data[i] = i < 6000 ? static_cast<uint8_t>(x >> 16) : data[i - 6000];  // repeats only beyond a 4 KB window
    }
    return data;
  }

  Bytes Gzip(const Bytes& data, int windowBits = GzipInflater::kWindowBits)
  {
    z_stream stream = {};
    TEST_ASSERT_EQUAL(Z_OK, deflateInit2(&stream, 9, Z_DEFLATED, 16 + windowBits, 8, Z_DEFAULT_STRATEGY));
    Bytes out(deflateBound(&stream, data.size()) + 64);
    stream.next_in   = const_cast<Bytef*>(data.data());
    stream.avail_in  = data.size();
    stream.next_out  = out.data();
    stream.avail_out = out.size();
    TEST_ASSERT_EQUAL(Z_STREAM_END, deflate(&stream, Z_FINISH));
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
  }

  Result Inflate(GzipInflater& inflater, const Bytes& input, Bytes& output, std::size_t step)
  {
    TEST_ASSERT_TRUE(inflater.reset());
    output.clear();
    Result result = Result::NeedMoreInput;
    for (std::size_t i = 0; i < input.size(); i += step) {
      result = inflater.feed(std::span<const uint8_t>(input).subspan(i, std::min(step, input.size() - i)), [&output](std::span<const uint8_t> piece) {
        output.insert(output.end(), piece.begin(), piece.end());
        return true;
      });
      if (result == Result::Error) break;
    }
    return result;
  }
}  // namespace

TEST_CASE("A gzip stream decodes however it is split up, and the decoder can be reused", "[ota][gzip]")
{
  GzipInflater inflater;
  TEST_ASSERT_TRUE(inflater.valid());
  const Bytes data   = Sample(20'000);
  const Bytes packed = Gzip(data);
  Bytes output;
  for (std::size_t step : {std::size_t(1), std::size_t(7), std::size_t(4096), packed.size()}) {
    TEST_ASSERT_TRUE(Inflate(inflater, packed, output, step) == Result::Done);
    TEST_ASSERT_TRUE(inflater.finished());
    TEST_ASSERT_TRUE(output == data);
  }
}

TEST_CASE("Damaged gzip streams are refused", "[ota][gzip]")
{
  GzipInflater inflater;
  const Bytes data   = Sample(20'000);
  const Bytes packed = Gzip(data);
  Bytes output;

  Bytes truncated(packed.begin(), packed.end() - 1);
  TEST_ASSERT_TRUE(Inflate(inflater, truncated, output, 512) == Result::NeedMoreInput);
  TEST_ASSERT_FALSE(inflater.finished());

  Bytes trailing = packed;
  trailing.push_back(0);
  TEST_ASSERT_TRUE(Inflate(inflater, trailing, output, trailing.size()) == Result::Error);
  TEST_ASSERT_TRUE(Inflate(inflater, trailing, output, 1) == Result::Error);

  Bytes badCrc = packed;
  badCrc[badCrc.size() - 8] ^= 1;
  TEST_ASSERT_TRUE(Inflate(inflater, badCrc, output, 512) == Result::Error);

  TEST_ASSERT_TRUE(Inflate(inflater, Gzip(data, 15), output, 512) == Result::Error);  // refers back more than 4 KB
}

TEST_CASE("A sink that refuses ends the gzip stream", "[ota][gzip]")
{
  GzipInflater inflater;
  const Bytes packed = Gzip(Sample(20'000));
  auto refuse        = [](std::span<const uint8_t>) {
    return false;
  };
  TEST_ASSERT_TRUE(inflater.reset());
  TEST_ASSERT_TRUE(inflater.feed(packed, refuse) == Result::Error);
  TEST_ASSERT_TRUE(inflater.feed(packed, refuse) == Result::Error);
}

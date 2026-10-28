#include "libchiaking/party_types.hpp"
#include "libchiaking/play_types.hpp"
#include "tests/support/enum_printing.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace play_test {
namespace {

using libchiaking::media::AudioDecoder;
using libchiaking::media::AudioFormat;
using libchiaking::media::VoiceEncoder;

TEST(VoiceEncoder, EncodesSpeechADecoderReadsBack) {
  auto encoder = VoiceEncoder::create();
  ASSERT_TRUE(encoder);
  auto decoder = AudioDecoder::create(
      AudioFormat{.channels = 1, .bits = 16, .rate = 48000, .frame_size = 960});
  ASSERT_TRUE(decoder);
  std::array<std::int16_t, VoiceEncoder::samples_per_frame> pcm{};
  std::size_t total = 0;
  for (int block = 0; block < 50; ++block) {
    for (std::size_t sample = 0; sample < pcm.size(); ++sample) {
      const auto t =
          static_cast<double>(block * 960 + static_cast<int>(sample)) / 48000.0;
      pcm[sample] = static_cast<std::int16_t>(
          8000.0 * std::sin(2.0 * std::numbers::pi * 440.0 * t));
    }
    const auto frame = encoder->encode(pcm);
    ASSERT_TRUE(frame) << block;
    ASSERT_FALSE(frame->empty()) << block;
    EXPECT_LE(frame->size(), VoiceEncoder::most_frame_bytes) << block;
    total += frame->size();
    const auto decoded = decoder->decode(*frame);
    ASSERT_TRUE(decoded) << block;
    EXPECT_EQ(decoded->size(), VoiceEncoder::samples_per_frame) << block;
  }
  const auto average_bits_per_second = total * 8 / 1;
  EXPECT_GT(average_bits_per_second, 20000U);
  EXPECT_LT(average_bits_per_second, 60000U);
}

}  // namespace
}  // namespace play_test

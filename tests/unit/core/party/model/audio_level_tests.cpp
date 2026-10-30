#include "src/core/party/model/audio_level.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace party_test {
namespace {

using libchiaking::party::AudioLevel;

auto square(std::int16_t amplitude) -> std::array<std::int16_t, 960> {
  std::array<std::int16_t, 960> block{};
  for (std::size_t sample = 0; sample < block.size(); ++sample)
    block[sample] =
        static_cast<std::int16_t>(sample % 64 < 32 ? amplitude : -amplitude);
  return block;
}

TEST(AudioLevel, CallsSilenceLevel127WithoutTheVoiceBit) {
  const std::array<std::int16_t, 960> silent{};
  const auto level = AudioLevel::of(silent);
  EXPECT_EQ(level.dbov(), 127);
  EXPECT_FALSE(level.talking());
  EXPECT_EQ(level.extension_byte(), 0x7F);
  EXPECT_EQ(AudioLevel::of({}).extension_byte(), 0x7F);
}

TEST(AudioLevel, GivesSpeechItsRmsInMinusDbovWithTheVoiceBit) {
  EXPECT_EQ(AudioLevel::of(square(9000)).dbov(), 11);
  EXPECT_EQ(AudioLevel::of(square(9000)).extension_byte(), 0x80 | 11);
  EXPECT_EQ(AudioLevel::of(square(32767)).extension_byte(), 0x80);
  EXPECT_EQ(AudioLevel::of(square(-32768)).extension_byte(), 0x80);
}

TEST(AudioLevel, CountsOnlyABlockLouderThanTheTalkingPeakAsSpeech) {
  EXPECT_EQ(AudioLevel::of(square(1000)).extension_byte(), 30);
  EXPECT_FALSE(AudioLevel::of(square(1500)).talking());
  EXPECT_TRUE(AudioLevel::of(square(1501)).talking());
  EXPECT_FALSE(AudioLevel::speech(1500));
  EXPECT_TRUE(AudioLevel::speech(1501));
  std::array<std::int16_t, 960> click{};
  click[0] = 1;
  EXPECT_EQ(AudioLevel::of(click).extension_byte(), 120);
}

}  // namespace
}  // namespace party_test

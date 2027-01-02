#include "src/core/net/protocol/remote_play/stream/cauchy_fec8.hpp"
#include "tests/support/enum_printing.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

namespace remote_play_test {
namespace {

namespace remote_play = libchiaking::net::protocol::remote_play;

class CauchyFec8Recovery : public ::testing::Test {
 protected:
  using Slots = std::vector<std::optional<std::vector<std::byte>>>;
  using Recovered = decltype(remote_play::CauchyFec8Decoder{}.recover(
      Slots{}, std::size_t{}, std::size_t{}));

  static auto bytes(std::initializer_list<int> values)
      -> std::vector<std::byte> {
    std::vector<std::byte> out;
    for (const auto value : values)
      out.push_back(static_cast<std::byte>(value));
    return out;
  }

  static auto error_of(const Recovered& recovered)
      -> std::optional<remote_play::CauchyFec8Error> {
    if (recovered) return std::nullopt;
    return recovered.error();
  }

  auto two_sources(const Recovered& recovered) const
      -> testing::AssertionResult {
    if (!recovered) return testing::AssertionFailure() << "recovery failed";
    if (recovered.value().size() != 2)
      return testing::AssertionFailure()
             << recovered.value().size() << " sources, not 2";
    if (recovered.value()[0] != source0)
      return testing::AssertionFailure() << "source 0 differs";
    if (recovered.value()[1] != source1)
      return testing::AssertionFailure() << "source 1 differs";
    return testing::AssertionSuccess();
  }

  const std::vector<std::byte> source0 = bytes({1, 2, 3, 4});
  const std::vector<std::byte> source1 = bytes({5, 6, 7, 8});
  const std::vector<std::byte> parity1 = bytes({0x8d, 0x01, 0x8e, 0x00});
  const std::vector<std::byte> parity2a = bytes({0x8d, 0x03, 0x79, 0xf1});
  const std::vector<std::byte> parity2b = bytes({0x78, 0xf6, 0x8c, 0xf3});
};

TEST_F(CauchyFec8Recovery, RecoversOneMissingUnitFromOneParity) {
  EXPECT_TRUE(two_sources(remote_play::CauchyFec8Decoder{}.recover(
      Slots{std::nullopt, source1, parity1}, 2, 1)));
  EXPECT_TRUE(two_sources(remote_play::CauchyFec8Decoder{}.recover(
      Slots{source0, std::nullopt, parity1}, 2, 1)));
  EXPECT_TRUE(two_sources(remote_play::CauchyFec8Decoder{}.recover(
      Slots{source0, source1, std::nullopt}, 2, 1)));
}

TEST_F(CauchyFec8Recovery, RecoversTwoMissingUnitsFromTwoParities) {
  EXPECT_TRUE(two_sources(remote_play::CauchyFec8Decoder{}.recover(
      Slots{std::nullopt, source1, parity2a, std::nullopt}, 2, 2)));
  EXPECT_TRUE(two_sources(remote_play::CauchyFec8Decoder{}.recover(
      Slots{source0, std::nullopt, std::nullopt, parity2b}, 2, 2)));
  EXPECT_TRUE(two_sources(remote_play::CauchyFec8Decoder{}.recover(
      Slots{std::nullopt, std::nullopt, parity2a, parity2b}, 2, 2)));
}

TEST_F(CauchyFec8Recovery, RecoversUnitsAcrossRegionBoundaries) {
  remote_play::CauchyFec8Decoder decoder;
  for (const std::size_t size : {1U, 7U, 8U, 15U, 16U, 17U, 31U, 33U}) {
    const std::vector<std::byte> first(size, source0.front());
    const std::vector<std::byte> second(size, source1.front());
    const std::vector<std::byte> parity(size, parity1.front());
    const auto recovered =
        decoder.recover(Slots{first, std::nullopt, parity}, 2, 1);
    ASSERT_TRUE(recovered) << size;
    ASSERT_EQ(recovered->size(), 2U);
    EXPECT_EQ((*recovered)[0], first) << size;
    EXPECT_EQ((*recovered)[1], second) << size;
  }
}

TEST_F(CauchyFec8Recovery, NeedsAsManyUnitsAsSources) {
  EXPECT_EQ(
      error_of(remote_play::CauchyFec8Decoder{}.recover(
          Slots{std::nullopt, std::nullopt, parity2a, std::nullopt}, 2, 2)),
      remote_play::CauchyFec8Error::insufficient_units);
}

TEST_F(CauchyFec8Recovery, RefusesInvalidCounts) {
  EXPECT_EQ(error_of(remote_play::CauchyFec8Decoder{}.recover(Slots{}, 0, 1)),
            remote_play::CauchyFec8Error::invalid_counts);
  EXPECT_EQ(
      error_of(remote_play::CauchyFec8Decoder{}.recover(Slots{}, 400, 200)),
      remote_play::CauchyFec8Error::invalid_counts);
}

TEST_F(CauchyFec8Recovery, RefusesUnitsOfTheWrongSize) {
  EXPECT_EQ(error_of(remote_play::CauchyFec8Decoder{}.recover(
                Slots{source0, source1}, 2, 1)),
            remote_play::CauchyFec8Error::invalid_size);
  EXPECT_EQ(error_of(remote_play::CauchyFec8Decoder{}.recover(
                Slots{source0, bytes({5, 6}), parity1}, 2, 1)),
            remote_play::CauchyFec8Error::invalid_size);
  EXPECT_EQ(error_of(remote_play::CauchyFec8Decoder{}.recover(
                Slots{source0, source1, bytes({})}, 2, 1)),
            remote_play::CauchyFec8Error::invalid_size);
}

class CauchyFec8LargeRecovery : public ::testing::Test {
 protected:
  using Slots = std::vector<std::optional<std::vector<std::byte>>>;
  static constexpr std::size_t unit_size = 1001;

  static auto multiply(std::uint8_t a, std::uint8_t b) -> std::uint8_t {
    std::uint8_t product = 0;
    while (b != 0) {
      if ((b & 1U) != 0) product ^= a;
      const bool overflow = (a & 0x80U) != 0;
      a = static_cast<std::uint8_t>(a << 1U);
      if (overflow) a ^= 0x1dU;
      b = static_cast<std::uint8_t>(b >> 1U);
    }
    return product;
  }

  static auto inverse(std::uint8_t value) -> std::uint8_t {
    std::uint8_t result = 1;
    for (unsigned exponent = 254; exponent != 0; exponent >>= 1U) {
      if ((exponent & 1U) != 0) result = multiply(result, value);
      value = multiply(value, value);
    }
    return result;
  }

  static auto pattern(std::size_t size, std::size_t seed)
      -> std::vector<std::byte> {
    std::vector<std::byte> out(size);
    auto state = static_cast<std::uint32_t>(seed) * 2654435761U + 1U;
    for (auto& value : out) {
      state = state * 1664525U + 1013904223U;
      value = static_cast<std::byte>(state >> 24U);
    }
    return out;
  }

  /// The coefficient a parity row gives a source, worked out independently
  /// of the decoder: 1 / (row XOR ((m + source) mod 256)), or 255 at 0.
  static auto factor_of(std::size_t row, std::size_t source, std::size_t m)
      -> std::uint8_t {
    const auto denominator =
        static_cast<std::uint8_t>(row ^ ((m + source) % 256U));
    return denominator == 0 ? std::uint8_t{255} : inverse(denominator);
  }

  void encode(std::size_t sources_count, std::size_t parity_count) {
    k = sources_count;
    m = parity_count;
    sources.clear();
    for (std::size_t source = 0; source < k; ++source)
      sources.push_back(pattern(unit_size, source));
    slots.assign(sources.begin(), sources.end());
    for (std::size_t row = 0; row < m; ++row) {
      std::vector<std::byte> parity(unit_size);
      for (std::size_t source = 0; source < k; ++source) {
        const auto factor = factor_of(row, source, m);
        for (std::size_t offset = 0; offset < unit_size; ++offset)
          parity[offset] ^= static_cast<std::byte>(multiply(
              factor, std::to_integer<std::uint8_t>(sources[source][offset])));
      }
      slots.emplace_back(std::move(parity));
    }
  }

  void SetUp() override { encode(150, 8); }

  auto recovers_without(std::initializer_list<std::size_t> lost)
      -> testing::AssertionResult {
    auto damaged = slots;
    for (const auto index : lost) damaged[index].reset();
    const auto result = decoder.recover(std::move(damaged), k, m);
    if (!result) return testing::AssertionFailure() << "recovery failed";
    if (result.value() != sources)
      return testing::AssertionFailure() << "the recovered sources differ";
    return testing::AssertionSuccess();
  }

  std::size_t k{};
  std::size_t m{};
  std::vector<std::vector<std::byte>> sources;
  Slots slots;
  remote_play::CauchyFec8Decoder decoder;
};

TEST_F(CauchyFec8LargeRecovery, RecoversAnyCombinationOfUpToEightLostUnits) {
  EXPECT_TRUE(recovers_without({}));
  EXPECT_TRUE(recovers_without({0}));
  EXPECT_TRUE(recovers_without({3, 77, 149}));
  EXPECT_TRUE(recovers_without({1, 2, 3, 4, 5, k + 1, k + 6}));
  EXPECT_TRUE(recovers_without({10, 20, 30, 40, 50, 60, 70, 80}));
  EXPECT_TRUE(recovers_without({k, k + 2, 9, 99}));
}

TEST_F(CauchyFec8LargeRecovery, RefusesNineLostUnits) {
  auto too_many = slots;
  for (std::size_t index = 0; index < m + 1; ++index) too_many[index].reset();
  const auto result = decoder.recover(std::move(too_many), k, m);
  ASSERT_FALSE(result);
  EXPECT_EQ(result.error(), remote_play::CauchyFec8Error::insufficient_units);
}

TEST_F(CauchyFec8LargeRecovery, RefusesARecoveryASpareParityUnitDisagreesWith) {
  // One lost source uses parity row 0; row 1 is left over and checks the
  // frame over 256 units, so a damaged row 1 is caught
  encode(300, 8);
  auto damaged = slots;
  damaged[3].reset();
  (*damaged[k + 1])[5] ^= std::byte{1};
  const auto result = decoder.recover(std::move(damaged), k, m);
  ASSERT_FALSE(result);
  EXPECT_EQ(result.error(), remote_play::CauchyFec8Error::inconsistent);
}

TEST_F(CauchyFec8LargeRecovery, LeavesFramesUpTo256UnitsUnchecked) {
  // As before the check, a damaged unused parity unit does not fail a frame
  // of 256 units or fewer, such as a cloud audio generation
  auto damaged = slots;
  damaged[3].reset();
  (*damaged[k + 1])[5] ^= std::byte{1};
  EXPECT_TRUE(decoder.recover(std::move(damaged), k, m));
}

TEST_F(CauchyFec8LargeRecovery, SaysWhetherLostSourcesCanBeSolved) {
  encode(313, 32);
  std::vector<std::size_t> rows(m);
  for (std::size_t row = 0; row < m; ++row) rows[row] = row;
  EXPECT_TRUE(decoder.solvable({}, {}, m));
  EXPECT_TRUE(decoder.solvable({10, 11}, rows, m));
  EXPECT_FALSE(decoder.solvable({10, 266}, rows, m));
  EXPECT_FALSE(decoder.solvable({1, 2, 3}, {0, 1}, m));
}

TEST_F(CauchyFec8LargeRecovery, GivesTheCoefficientsSeenInRealFrames) {
  // Values read from frames of 304, 313 and 316 sources
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(0, 0, 3), 244U);
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(2, 0, 3), 1U);
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(0, 255, 1), 255U);
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(0, 256, 1), 1U);
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(0, 224, 32), 255U);
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(31, 224, 32), 42U);
  EXPECT_EQ(remote_play::CauchyFec8Decoder::coefficient(31, 255, 32), 255U);
  for (std::size_t row = 0; row < 32; ++row)
    for (std::size_t source = 0; source < 480; ++source)
      ASSERT_EQ(remote_play::CauchyFec8Decoder::coefficient(row, source, 32),
                factor_of(row, source, 32))
          << row << " " << source;
}

TEST_F(CauchyFec8LargeRecovery, RecoversFramesOverTwoHundredFiftySixUnits) {
  encode(313, 32);
  EXPECT_TRUE(recovers_without({0}));
  EXPECT_TRUE(recovers_without({223, 224, 225, 255, 256, 312}));
  EXPECT_TRUE(recovers_without({k, k + 31, 5, 300}));
  std::vector<std::size_t> many;
  for (std::size_t source = 0; source < k; source += 10) many.push_back(source);
  auto damaged = slots;
  for (const auto index : many) damaged[index].reset();
  const auto result = decoder.recover(std::move(damaged), k, m);
  ASSERT_TRUE(result);
  EXPECT_EQ(result.value(), sources);
}

TEST_F(CauchyFec8LargeRecovery, RecoversAFrameWithOneParityUnit) {
  encode(316, 1);
  EXPECT_TRUE(recovers_without({255}));
  EXPECT_TRUE(recovers_without({315}));
}

TEST_F(CauchyFec8LargeRecovery, RecoversTheLargestFrame) {
  encode(480, 32);
  // No two of these are 256 apart
  EXPECT_TRUE(recovers_without({0, 100, 257, 300, 479, k + 31}));
}

TEST_F(CauchyFec8LargeRecovery, CannotTellApartSourcesTwoHundredFiftySixApart) {
  encode(313, 32);
  auto damaged = slots;
  damaged[10].reset();
  damaged[266].reset();
  const auto result = decoder.recover(std::move(damaged), k, m);
  ASSERT_FALSE(result);
  EXPECT_EQ(result.error(), remote_play::CauchyFec8Error::singular);
}

TEST_F(CauchyFec8LargeRecovery, SkipsAParityRowThatAddsNothing) {
  // With sources 10 and 266 alike in every row, two lost sources need two
  // rows that differ over them: any two rows do, so recovery picks the first
  encode(313, 32);
  EXPECT_TRUE(recovers_without({10, 11}));
}

}  // namespace
}  // namespace remote_play_test

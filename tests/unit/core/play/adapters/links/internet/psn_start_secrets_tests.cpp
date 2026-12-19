#include "libchiaking/platform/default_factory.hpp"
#include "src/core/play/adapters/links/internet/internet_start.hpp"
#include "src/core/utils/diagnostics/trace.hpp"
#include "tests/support/enum_printing.hpp"
#include "tests/support/random.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace play_test {
namespace {

namespace platform = libchiaking::platform;
using libchiaking::play::InternetStart;
using libchiaking::play::PortMapping;

class PsnStartSecrets : public ::testing::Test {
 protected:
  class ScriptedRandom final : public platform::SecureRandomProvider {
   public:
    ScriptedRandom() = default;
    explicit ScriptedRandom(std::size_t fail_at) noexcept : fail_at_(fail_at) {}

    auto fill_bytes(std::span<std::byte> bytes)
        -> libchiaking::Expected<void, platform::PlatformError> override {
      lengths_.push_back(bytes.size());
      if (lengths_.size() == fail_at_) {
        std::ranges::fill(bytes, std::byte{0x7f});
        return libchiaking::unexpected(platform::PlatformError::io_failure);
      }
      const auto base = static_cast<std::uint8_t>(lengths_.size() * 0x10U);
      for (std::size_t index = 0; index < bytes.size(); ++index)
        bytes[index] = std::byte{static_cast<std::uint8_t>(base + index)};
      return {};
    }

    auto lengths() const -> const std::vector<std::size_t>& { return lengths_; }

   private:
    std::vector<std::size_t> lengths_;
    std::size_t fail_at_{};
  };
};

TEST_F(PsnStartSecrets, DrawsTheSidHashedIdAndBothDataBlobsInOrder) {
  ScriptedRandom random;
  auto material = InternetStart::generate_secrets(random);
  ASSERT_TRUE(material);
  EXPECT_EQ(random.lengths(), (std::vector<std::size_t>{4, 20, 16, 16}));
  EXPECT_EQ(material.value().local_sid, 0x1110U);
  EXPECT_EQ(material.value().local_hashed_id[0], std::byte{0x20});
  EXPECT_EQ(material.value().local_hashed_id[19], std::byte{0x33});
  EXPECT_EQ(material.value().data1[0], std::byte{0x30});
  EXPECT_EQ(material.value().data2[15], std::byte{0x4f});
}

TEST_F(PsnStartSecrets, FailsAtWhicheverDrawTheRandomProviderRefuses) {
  for (std::size_t failure = 1; failure <= 4; ++failure) {
    SCOPED_TRACE(failure);
    ScriptedRandom random{failure};
    auto material = InternetStart::generate_secrets(random);
    ASSERT_FALSE(material);
    EXPECT_EQ(material.error(), InternetStart::SecretsError::random_failure);
    EXPECT_EQ(random.lengths().size(), failure);
  }
}

TEST_F(PsnStartSecrets, AcceptsAZeroSid) {
  test_support::FixedRandom zero_random{std::byte{}};
  auto zero_sid = InternetStart::generate_secrets(zero_random);
  ASSERT_TRUE(zero_sid);
  EXPECT_EQ(zero_sid.value().local_sid, 0);
}

class CountingGateway final : public platform::GatewayProvider {
 public:
  auto discover(const platform::StopToken&, std::chrono::milliseconds)
      -> libchiaking::Expected<std::unique_ptr<platform::GatewaySession>,
                               platform::GatewayError> override {
    ++discoveries;
    return libchiaking::unexpected(platform::GatewayError::unavailable);
  }

  unsigned discoveries{};
};

class InternetStartGateway : public ::testing::Test {
 protected:
  auto find_gateway(PortMapping mapping) -> bool {
    InternetStart::Reach reach;
    reach.port_mapping = mapping;
    InternetStart start{
        factory, libchiaking::psn::rest::ConsoleFamily::ps5, reach, {}, trace};
    return start.find_gateway();
  }

  CountingGateway gateway;
  platform::DefaultPlatformFactory factory{
      platform::PlatformProviders{.gateway = &gateway}};
  const libchiaking::diagnostics::Trace trace{
      nullptr, factory.clock(),
      libchiaking::diagnostics::Component::control_route};
};

TEST_F(InternetStartGateway, SkipsDiscoveryWhenPortMappingIsOff) {
  EXPECT_FALSE(find_gateway(PortMapping::off));
  EXPECT_EQ(gateway.discoveries, 0U);
}

TEST_F(InternetStartGateway, DiscoversTheGatewayWhenPortMappingIsOn) {
  EXPECT_TRUE(find_gateway(PortMapping::gateway));
  EXPECT_EQ(gateway.discoveries, 1U);
}

TEST_F(InternetStartGateway, DiscoversTheGatewayByDefault) {
  InternetStart start{factory, libchiaking::psn::rest::ConsoleFamily::ps5,
                      InternetStart::Reach{}, {}, trace};
  EXPECT_TRUE(start.find_gateway());
  EXPECT_EQ(gateway.discoveries, 1U);
}

TEST_F(InternetStartGateway, SkipsDiscoveryWithoutAGatewayProvider) {
  platform::DefaultPlatformFactory bare;
  InternetStart::Reach reach;
  reach.port_mapping = PortMapping::gateway;
  InternetStart start{
      bare, libchiaking::psn::rest::ConsoleFamily::ps5, reach, {}, trace};
  EXPECT_FALSE(start.find_gateway());
  EXPECT_EQ(gateway.discoveries, 0U);
}

}  // namespace
}  // namespace play_test

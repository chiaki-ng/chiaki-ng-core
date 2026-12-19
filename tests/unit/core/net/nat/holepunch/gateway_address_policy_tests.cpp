#include "src/core/net/nat/holepunch/gateway_address_policy.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace nat_test {
namespace {

using libchiaking::net::nat::holepunch::GatewayAddressPolicy;
using libchiaking::platform::IpAddress;

class GatewayAddresses : public ::testing::Test {
 protected:
  static auto reachable(std::array<std::uint8_t, 4> octets) -> bool {
    return GatewayAddressPolicy::reachable(IpAddress::ipv4(octets));
  }
};

TEST_F(GatewayAddresses, AcceptsPublicAddresses) {
  EXPECT_TRUE(reachable({203, 0, 113, 20}));
  EXPECT_TRUE(reachable({8, 8, 8, 8}));
  EXPECT_TRUE(reachable({11, 0, 0, 1}));
  EXPECT_TRUE(reachable({172, 15, 255, 255}));
  EXPECT_TRUE(reachable({172, 32, 0, 0}));
  EXPECT_TRUE(reachable({192, 169, 0, 1}));
  EXPECT_TRUE(reachable({100, 63, 255, 255}));
  EXPECT_TRUE(reachable({100, 128, 0, 0}));
  EXPECT_TRUE(reachable({223, 255, 255, 254}));
}

TEST_F(GatewayAddresses, RefusesPrivateAddresses) {
  EXPECT_FALSE(reachable({10, 0, 0, 1}));
  EXPECT_FALSE(reachable({10, 255, 255, 255}));
  EXPECT_FALSE(reachable({172, 16, 0, 1}));
  EXPECT_FALSE(reachable({172, 31, 255, 255}));
  EXPECT_FALSE(reachable({192, 168, 0, 1}));
  EXPECT_FALSE(reachable({192, 168, 255, 255}));
}

TEST_F(GatewayAddresses, RefusesCarrierGradeNatAddresses) {
  EXPECT_FALSE(reachable({100, 64, 0, 0}));
  EXPECT_FALSE(reachable({100, 100, 7, 3}));
  EXPECT_FALSE(reachable({100, 127, 255, 255}));
}

TEST_F(GatewayAddresses, RefusesAddressesThatAreNotUnicastOnTheInternet) {
  EXPECT_FALSE(reachable({0, 0, 0, 0}));
  EXPECT_FALSE(reachable({0, 1, 2, 3}));
  EXPECT_FALSE(reachable({127, 0, 0, 1}));
  EXPECT_FALSE(reachable({169, 254, 1, 1}));
  EXPECT_FALSE(reachable({224, 0, 0, 1}));
  EXPECT_FALSE(reachable({255, 255, 255, 255}));
}

TEST_F(GatewayAddresses, RefusesIpv6) {
  EXPECT_FALSE(GatewayAddressPolicy::reachable(IpAddress::ipv6(
      {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1})));
  EXPECT_FALSE(GatewayAddressPolicy::reachable(
      IpAddress::ipv6({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 8, 8, 8, 8})));
}

}  // namespace
}  // namespace nat_test

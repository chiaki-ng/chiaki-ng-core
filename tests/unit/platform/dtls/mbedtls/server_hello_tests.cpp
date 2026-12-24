#include "src/platform/dtls/mbedtls/server_hello.hpp"
#include "tests/unit/core/net/kakusan/datagram_security_rig.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace net_kakusan_test {
namespace {

using libchiaking::platform::mbedtls::ServerHello;

class ServerHelloTest : public DatagramSecurityRig {
 protected:
  static constexpr std::uint64_t begin = 5 * sec;

  static auto server_flight() -> Batch {
    auto pair = make_pair();
    start(pair, begin);
    deliver(*pair.server, drain(*pair.client), begin);
    return drain(*pair.server);
  }
};

TEST_F(ServerHelloTest, IsFoundInTheServersFirstFlight) {
  const auto flight = server_flight();
  ASSERT_FALSE(flight.empty());
  const auto hello = ServerHello::find(flight.front());
  ASSERT_TRUE(hello);
  EXPECT_TRUE(hello->extended_master_secret());
}

TEST_F(ServerHelloTest, IsNotSeenInAClientHello) {
  auto pair = make_pair();
  start(pair, begin);
  const auto flight = drain(*pair.client);
  ASSERT_FALSE(flight.empty());
  EXPECT_FALSE(ServerHello::find(flight.front()));
}

TEST_F(ServerHelloTest, ReadsNothingPastATruncatedDatagram) {
  const auto flight = server_flight();
  ASSERT_FALSE(flight.empty());
  const std::span<const std::byte> whole{flight.front()};
  constexpr std::size_t smallest_hello = 13 + 12 + 38;
  for (std::size_t size = 0; size < smallest_hello; ++size) {
    const Datagram cut(whole.begin(),
                       whole.begin() + static_cast<std::ptrdiff_t>(size));
    EXPECT_FALSE(ServerHello::find(cut)) << "size " << size;
  }
}

}  // namespace
}  // namespace net_kakusan_test

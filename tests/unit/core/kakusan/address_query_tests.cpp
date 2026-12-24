#include "libchiaking/detail/kakusan/address_query.hpp"

#include "src/core/net/nat/stun/message.hpp"
#include "tests/support/crypto/software_crypto.hpp"
#include "tests/support/random.hpp"

#include <gtest/gtest.h>

#include <libchiaking/platform/runtime/random_provider.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace kakusan_test {
namespace {

namespace platform = libchiaking::platform;
namespace stun = libchiaking::net::nat::stun;
using libchiaking::kakusan::AddressQuery;

class KakusanAddressQuery : public ::testing::Test {
 protected:
  auto query() -> AddressQuery {
    return AddressQuery::create(crypto, random).value();
  }

  auto reply(const AddressQuery& asked, stun::MessageClass kind)
      -> std::vector<std::byte> {
    stun::Message message;
    message.kind = kind;
    message.transaction =
        stun::ReceivedMessage::decode(asked.request()).value().message.transaction;
    if (kind == stun::MessageClass::success)
      message.xor_mapped = seen;
    if (kind == stun::MessageClass::error)
      message.error = stun::ErrorResponse{400, "Bad Request"};
    return message.encode(crypto, {}, stun::Fingerprint::absent).value();
  }

  test_support::SoftwareCrypto crypto;
  platform::SystemSecureRandom random;
  platform::SocketEndpoint seen{
      platform::IpAddress::ipv4({203, 0, 113, 7}), 40123};
};

TEST_F(KakusanAddressQuery, ReadsTheAddressTheServerSaw) {
  const auto asked = query();
  EXPECT_EQ(asked.request().size(), stun::header_size);
  EXPECT_EQ(asked.answer(reply(asked, stun::MessageClass::success)), seen);
}

TEST_F(KakusanAddressQuery, ReadsAnUnmaskedAddressFromAnOldServer) {
  const auto asked = query();
  auto old = reply(asked, stun::MessageClass::success);
  constexpr std::array plain{
      std::byte{0x00}, std::byte{0x01}, std::byte{0x00}, std::byte{0x08},
      std::byte{0x00}, std::byte{0x01}, std::byte{0x9c}, std::byte{0xbb},
      std::byte{203},  std::byte{0},    std::byte{113},  std::byte{7}};
  ASSERT_EQ(old.size(), stun::header_size + plain.size());
  std::ranges::copy(plain, old.begin() + stun::header_size);
  EXPECT_EQ(asked.answer(old), seen);
}

TEST_F(KakusanAddressQuery, IgnoresAPrivateAddress) {
  const auto asked = query();
  for (const auto& address : {platform::IpAddress::ipv4({192, 168, 1, 10}),
                              platform::IpAddress::ipv4({100, 64, 0, 1}),
                              platform::IpAddress::ipv4({127, 0, 0, 1})}) {
    seen.address = address;
    EXPECT_FALSE(asked.answer(reply(asked, stun::MessageClass::success)));
  }
}

TEST_F(KakusanAddressQuery, IgnoresEverythingElse) {
  const auto asked = query();
  EXPECT_FALSE(asked.answer({}));
  EXPECT_FALSE(asked.answer(asked.request()));
  EXPECT_FALSE(asked.answer(reply(asked, stun::MessageClass::error)));
  EXPECT_FALSE(
      asked.answer(reply(query(), stun::MessageClass::success)));
  auto cut = reply(asked, stun::MessageClass::success);
  cut.resize(cut.size() - 1);
  EXPECT_FALSE(asked.answer(cut));
}

}  // namespace
}  // namespace kakusan_test

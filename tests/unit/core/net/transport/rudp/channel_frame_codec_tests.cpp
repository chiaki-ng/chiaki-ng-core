#include "src/core/net/transport/rudp/channel_frame_codec.hpp"
#include "src/core/utils/text/hex.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rudp_test {
namespace {

using libchiaking::net::transport::rudp::ChannelFrameCodec;
using libchiaking::net::transport::rudp::ChannelFrameType;
using libchiaking::net::transport::rudp::ChannelHandshakeId;

auto hex(std::span<const std::byte> bytes) -> std::string {
  std::string text;
  libchiaking::text::append_hex(text, bytes);
  return text;
}

auto bytes(std::string_view text) -> std::vector<std::byte> {
  std::vector<std::byte> decoded(text.size() / 2);
  EXPECT_TRUE(libchiaking::text::decode_hex(text, decoded));
  return decoded;
}

constexpr ChannelHandshakeId id{std::byte{0x46}, std::byte{0x1c},
                                std::byte{0xce}, std::byte{0x91}};

TEST(ChannelFrameCodec, WritesEachFrameAsMembersSendIt) {
  EXPECT_EQ(hex(ChannelFrameCodec::init(0x51b1, id)),
            "0100140080140007807051b1030101000100461cce910582");
  EXPECT_EQ(hex(ChannelFrameCodec::init_reply(0x51b1, 0xd664, id)),
            "0100160080160007a07051b1d664030101000100461cce910582");
  EXPECT_EQ(hex(ChannelFrameCodec::ack(0x121d, 0x2da3)),
            "01000a00800a00072070121d2da3");
  EXPECT_EQ(hex(ChannelFrameCodec::keepalive(0x52e6)),
            "0100080080080007407052e6");
  EXPECT_EQ(hex(ChannelFrameCodec::keepalive_ack(0x52e6, 0xd88d)),
            "01000a00800a0007607052e6d88d");
}

TEST(ChannelFrameCodec, ReadsWhatMembersSend) {
  const auto init = ChannelFrameCodec::decode(
      bytes("010014008014000780705eab03010100010036db7ba80582"));
  ASSERT_TRUE(init);
  EXPECT_EQ(init->type, std::to_underlying(ChannelFrameType::init));
  EXPECT_EQ(init->counter, 0x5eab);
  EXPECT_EQ(hex(init->payload), "5eab03010100010036db7ba80582");

  const auto reply = ChannelFrameCodec::decode(
      bytes("0100160080160007a0705eabb5a203010100010036db7ba80582"));
  ASSERT_TRUE(reply);
  EXPECT_EQ(reply->type, std::to_underlying(ChannelFrameType::init_reply));
  EXPECT_EQ(reply->counter, 0x5eab);

  const auto keepalive =
      ChannelFrameCodec::decode(bytes("0100080080080007407054c6"));
  ASSERT_TRUE(keepalive);
  EXPECT_EQ(keepalive->type, std::to_underlying(ChannelFrameType::keepalive));
  EXPECT_EQ(keepalive->counter, 0x54c6);

  const auto unknown =
      ChannelFrameCodec::decode(bytes("01000e00800e0007c00000000003ad7e43f0"));
  ASSERT_TRUE(unknown);
  EXPECT_EQ(unknown->type, 0xc000);
  EXPECT_EQ(unknown->payload.size(), 8U);
}

TEST(ChannelFrameCodec, ReadsLenientlyButNeedsTheHeaderAndACounter) {
  EXPECT_FALSE(ChannelFrameCodec::decode(bytes("0100080080080007407054")));
  EXPECT_FALSE(ChannelFrameCodec::decode(bytes("0200080080080007407054c6")));
  EXPECT_FALSE(ChannelFrameCodec::decode(std::vector<std::byte>{}));
  const auto short_length =
      ChannelFrameCodec::decode(bytes("0100000080000007407054c6aaaa"));
  ASSERT_TRUE(short_length);
  EXPECT_EQ(hex(short_length->payload), "54c6");
  const auto long_length =
      ChannelFrameCodec::decode(bytes("010000008fff0007407054c6aaaa"));
  ASSERT_TRUE(long_length);
  EXPECT_EQ(hex(long_length->payload), "54c6aaaa");
}

TEST(ChannelFrameCodec, ReadsBackWhatItWrites) {
  const auto written = ChannelFrameCodec::init_reply(0xabab, 0x5f75, id);
  const auto read = ChannelFrameCodec::decode(written);
  ASSERT_TRUE(read);
  EXPECT_EQ(read->type, std::to_underlying(ChannelFrameType::init_reply));
  EXPECT_EQ(read->counter, 0xabab);
  EXPECT_EQ(read->payload.size(), 4U + ChannelFrameCodec::handshake_bytes);
}

}  // namespace
}  // namespace rudp_test

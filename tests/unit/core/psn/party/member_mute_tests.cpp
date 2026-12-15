#include "src/core/net/transport/rudp/channel_frame_codec.hpp"
#include "src/core/psn/party/member_mute.hpp"
#include "src/core/utils/text/hex.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psn_test {
namespace {

using libchiaking::net::transport::rudp::ChannelFrameCodec;
using libchiaking::psn::party::MemberMute;
using libchiaking::psn::party::MemberMuteRefusal;
using libchiaking::psn::party::PartyMember;

constexpr std::string_view their_mute =
    "01001c01811c000700708df901000000020000002a00000000000000a18601000000"
    "00000000000000000000010000000000000001000000000000001581e97df4102211"
    "a1860100000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000006800000030653566336331612d376434322d346238652d39"
    "6136312d6332643437663862336539300000000004000000010000002a0000000000"
    "0000a18601000000000000000000000000001581e97df4102211a186010000000000"
    "00000000000000000101000000000000";

constexpr std::string_view their_unmute =
    "01001c01811c000700708dfa01000000020000002a00000000000000a18601000000"
    "00000000000000000000010000000000000002000000000000001581e97df4102211"
    "a1860100000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000006800000030653566336331612d376434322d346238652d39"
    "6136312d6332643437663862336539300000000004000000010000002a0000000000"
    "0000a18601000000000000000000000000001581e97df4102211a186010000000000"
    "00000000000000000001000000000000";

constexpr std::string_view our_mute =
    "01001c01811c000700704c4701000000020000001581e97df4102211a18601000000"
    "00000000000000000000010000000000000005000000000000002a00000000000000"
    "a1860100000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000006800000030653566336331612d376434322d346238652d39"
    "6136312d6332643437663862336539300000000004000000000040001581e97df410"
    "2211a18601000000000000000000000000002a00000000000000a186010000000000"
    "00000000000000000101adeb00000000";

constexpr std::string_view our_unmute =
    "01001c01811c000700704c4801000000020000001581e97df4102211a18601000000"
    "00000000000000000000010000000000000006000000000000002a00000000000000"
    "a1860100000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000006800000030653566336331612d376434322d346238652d39"
    "6136312d6332643437663862336539300000000004000000000040001581e97df410"
    "2211a18601000000000000000000000000002a00000000000000a186010000000000"
    "00000000000000000001adeb00000000";
constexpr PartyMember them{.account_id = 42, .platform = 100001};
constexpr PartyMember user{.account_id = 1234567890123456789ULL,
                           .platform = 100001};
constexpr std::string_view party = "0e5f3c1a-7d42-4b8e-9a61-c2d47f8b3e90";

auto bytes(std::string_view text) -> std::vector<std::byte> {
  std::vector<std::byte> decoded(text.size() / 2);
  EXPECT_TRUE(libchiaking::text::decode_hex(text, decoded));
  return decoded;
}

auto hex(std::span<const std::byte> data) -> std::string {
  std::string text;
  libchiaking::text::append_hex(text, data);
  return text;
}

auto message_of(std::string_view packet) -> std::vector<std::byte> {
  const auto frame = ChannelFrameCodec::decode(bytes(packet));
  EXPECT_TRUE(frame);
  if (!frame) return {};
  return {frame->payload.begin() + 2, frame->payload.end()};
}

TEST(MemberMute, ReadsWhoMutedWhomInWhichPartyAndWhetherMuted) {
  const auto mute = MemberMute::read(message_of(their_mute));
  ASSERT_TRUE(mute);
  EXPECT_EQ(mute->muter(), them);
  EXPECT_EQ(mute->member(), user);
  EXPECT_EQ(mute->party_id(), party);
  EXPECT_EQ(mute->sequence(), 1U);
  EXPECT_TRUE(mute->muted());

  const auto unmute = MemberMute::read(message_of(their_unmute));
  ASSERT_TRUE(unmute);
  EXPECT_EQ(unmute->sequence(), 2U);
  EXPECT_FALSE(unmute->muted());
}

TEST(MemberMute, ReadsMessagesWhoseUnconfirmedFieldsDiffer) {
  const auto mute = MemberMute::read(message_of(our_mute));
  ASSERT_TRUE(mute);
  EXPECT_EQ(mute->muter(), user);
  EXPECT_EQ(mute->member(), them);
  EXPECT_EQ(mute->sequence(), 5U);
  EXPECT_TRUE(mute->muted());
  const auto unmute = MemberMute::read(message_of(our_unmute));
  ASSERT_TRUE(unmute);
  EXPECT_EQ(unmute->sequence(), 6U);
  EXPECT_FALSE(unmute->muted());
}

TEST(MemberMute, WritesTheMessageAsAMemberSendsIt) {
  const auto mute = MemberMute::create(them, user, 1, party, true);
  ASSERT_TRUE(mute);
  EXPECT_EQ(mute->bytes().size(), MemberMute::message_bytes);
  EXPECT_EQ(hex(ChannelFrameCodec::data(0x8df9, mute->bytes())), their_mute);
  const auto unmute = MemberMute::create(them, user, 2, party, false);
  ASSERT_TRUE(unmute);
  EXPECT_EQ(hex(ChannelFrameCodec::data(0x8dfa, unmute->bytes())),
            their_unmute);
}

TEST(MemberMute, RefusesWhatIsNotAMuteMessage) {
  auto message = message_of(their_mute);
  EXPECT_EQ(
      MemberMute::read(std::span{message}.first(message.size() - 1)).error(),
      MemberMuteRefusal::truncated);
  auto other = message;
  other[4] = std::byte{0x01};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::data_type);
  other = message;
  other[0] = std::byte{0x02};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::channel_type);
  other = message;
  other[0xA8] = std::byte{0x69};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::data_size);
  other = message;
  other[0xAC] = std::byte{0x00};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::party_id);
  EXPECT_EQ(MemberMute::create(them, user, 1, "", true).error(),
            MemberMuteRefusal::party_id);
  EXPECT_EQ(
      MemberMute::create(them, user, 1, std::string(40, 'a'), true).error(),
      MemberMuteRefusal::party_id);
  EXPECT_EQ(MemberMute::create(them, PartyMember{}, 1, party, true).error(),
            MemberMuteRefusal::member);
}

TEST(MemberMute, RefusesAMessageWhoseHeaderNamesSomeoneElse) {
  const auto message = message_of(their_mute);
  auto other = message;
  other[0x08] = std::byte{0x2b};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::addressing);
  other = message;
  other[0x30] = std::byte{0x2b};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::addressing);
  other = message;
  other[0x20] = std::byte{0x02};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::addressing);
  other = message;
  other[0xDC] = std::byte{0x2b};
  EXPECT_EQ(MemberMute::read(other).error(), MemberMuteRefusal::addressing);
}

}  // namespace
}  // namespace psn_test

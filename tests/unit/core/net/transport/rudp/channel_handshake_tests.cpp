#include "src/core/net/transport/rudp/channel_handshake.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <deque>
#include <variant>
#include <vector>

namespace rudp_test {
namespace {

namespace handshake = libchiaking::net::transport::rudp::channel_handshake;
using handshake::ChannelHandshake;
using handshake::Pace;
using handshake::Stage;

constexpr std::uint16_t ours = 0xabab;

auto inits(const std::deque<handshake::Effect>& effects) -> int {
  int count = 0;
  for (const auto& effect : effects)
    if (const auto* init = std::get_if<handshake::SendInit>(&effect)) {
      EXPECT_EQ(init->counter, ours);
      ++count;
    }
  return count;
}

auto replies_to(const std::deque<handshake::Effect>& effects,
                std::uint16_t acknowledged) -> int {
  int count = 0;
  for (const auto& effect : effects)
    if (const auto* reply = std::get_if<handshake::SendInitReply>(&effect)) {
      EXPECT_EQ(reply->counter, ours);
      EXPECT_EQ(reply->acknowledged, acknowledged);
      ++count;
    }
  return count;
}

auto acks_of(const std::deque<handshake::Effect>& effects,
             std::uint16_t acknowledged) -> int {
  int count = 0;
  for (const auto& effect : effects)
    if (const auto* ack = std::get_if<handshake::SendAck>(&effect)) {
      EXPECT_EQ(ack->counter, ours + 1);
      EXPECT_EQ(ack->acknowledged, acknowledged);
      ++count;
    }
  return count;
}

TEST(ChannelHandshake, HoldsAnEarlyInitUntilThisSideMayAnswerIt) {
  ChannelHandshake channel{ours, Pace::when_ready};
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x5eab}));
  EXPECT_EQ(channel.stage(), Stage::held);
  EXPECT_TRUE(channel.take_effects().empty());
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x5eab}));
  EXPECT_TRUE(channel.take_effects().empty());

  EXPECT_TRUE(channel.process(handshake::Ready{}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(inits(effects), 1);
  EXPECT_EQ(channel.stage(), Stage::crossed);
  EXPECT_TRUE(channel.process(handshake::Greet{}));
  EXPECT_TRUE(channel.take_effects().empty());

  EXPECT_TRUE(channel.process(handshake::TheirReply{.counter = 0x5eab}));
  effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(acks_of(effects, 0x5eac), 1);
  EXPECT_EQ(channel.stage(), Stage::established);
}

TEST(ChannelHandshake, AnswersAnInitWithItsOwnAloneOnceReady) {
  ChannelHandshake channel{ours, Pace::when_ready};
  EXPECT_TRUE(
      channel.process(handshake::TheirInit{.counter = 0x1000, .ready = true}));
  const auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(inits(effects), 1);
  EXPECT_EQ(channel.stage(), Stage::crossed);
}

TEST(ChannelHandshake, GreetsFirstAndRepliesToTheInitThatFollows) {
  ChannelHandshake channel{ours, Pace::when_ready};
  EXPECT_TRUE(channel.process(handshake::Ready{}));
  EXPECT_EQ(channel.stage(), Stage::idle);
  EXPECT_TRUE(channel.take_effects().empty());
  EXPECT_TRUE(channel.process(handshake::Greet{}));
  EXPECT_EQ(inits(channel.take_effects()), 1);
  EXPECT_EQ(channel.stage(), Stage::offered);
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x2000}));
  const auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(replies_to(effects, 0x2001), 1);
  EXPECT_EQ(channel.stage(), Stage::replied);
}

TEST(ChannelHandshake, AnswersBothWaysWhenTheInitsCross) {
  ChannelHandshake channel{ours, Pace::at_once};
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x5f74}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 2U);
  EXPECT_TRUE(std::holds_alternative<handshake::SendInit>(effects[0]));
  EXPECT_EQ(replies_to(effects, 0x5f75), 1);
  EXPECT_EQ(channel.stage(), Stage::replied);

  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x5f74}));
  effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(replies_to(effects, 0x5f75), 1);

  EXPECT_TRUE(channel.process(handshake::TheirReply{.counter = 0x5f74}));
  EXPECT_EQ(acks_of(channel.take_effects(), 0x5f75), 1);
  EXPECT_EQ(channel.stage(), Stage::established);

  EXPECT_TRUE(channel.process(handshake::TheirAck{}));
  EXPECT_TRUE(channel.take_effects().empty());
  EXPECT_TRUE(channel.process(handshake::TheirReply{.counter = 0x5f74}));
  EXPECT_EQ(acks_of(channel.take_effects(), 0x5f75), 1);
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x5f74}));
  EXPECT_EQ(replies_to(channel.take_effects(), 0x5f75), 1);
  EXPECT_EQ(channel.stage(), Stage::established);
}

TEST(ChannelHandshake, IsEstablishedByAnAcknowledgementToo) {
  ChannelHandshake channel{ours, Pace::at_once};
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x0001}));
  static_cast<void>(channel.take_effects());
  EXPECT_TRUE(channel.process(handshake::TheirAck{}));
  EXPECT_EQ(channel.stage(), Stage::established);
  EXPECT_TRUE(channel.take_effects().empty());
}

TEST(ChannelHandshake, AnswersEveryKeepaliveAndAStrayReply) {
  ChannelHandshake channel{ours, Pace::when_ready};
  EXPECT_TRUE(channel.process(handshake::TheirKeepalive{.counter = 0x54c6}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 2U);
  EXPECT_EQ(std::get<handshake::SendKeepalive>(effects[0]).counter, ours + 1);
  const auto& ack = std::get<handshake::SendKeepaliveAck>(effects[1]);
  EXPECT_EQ(ack.counter, ours + 1);
  EXPECT_EQ(ack.acknowledged, 0x54c6);

  EXPECT_TRUE(channel.process(handshake::TheirReply{.counter = 0xffff}));
  EXPECT_EQ(acks_of(channel.take_effects(), 0x0000), 1);
  EXPECT_EQ(channel.stage(), Stage::idle);
  EXPECT_FALSE(channel.process(handshake::TheirAck{}));
  EXPECT_EQ(channel.context().unexpected_events, 1U);
}

TEST(ChannelHandshake, SendsDataOnlyOnceEstablishedAndCountsItInLaterFrames) {
  constexpr std::uint16_t counter = 0x4c46;
  ChannelHandshake channel{counter, Pace::at_once};
  const std::vector<std::byte> message{std::byte{0x01}, std::byte{0x02}};
  EXPECT_FALSE(channel.process(handshake::OwnData{message}));
  EXPECT_EQ(channel.context().unexpected_events, 1U);
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x8df8}));
  static_cast<void>(channel.take_effects());
  EXPECT_TRUE(channel.process(handshake::TheirAck{}));
  ASSERT_EQ(channel.stage(), Stage::established);

  EXPECT_TRUE(channel.process(handshake::OwnData{message}));
  EXPECT_TRUE(channel.process(handshake::OwnData{message}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 2U);
  EXPECT_EQ(std::get<handshake::SendData>(effects[0]).counter, 0x4c47);
  EXPECT_EQ(std::get<handshake::SendData>(effects[0]).message, message);
  EXPECT_EQ(std::get<handshake::SendData>(effects[1]).counter, 0x4c48);

  EXPECT_TRUE(channel.process(handshake::TheirKeepalive{.counter = 0x8df9}));
  effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 3U);
  EXPECT_EQ(std::get<handshake::SendData>(effects[2]).counter, 0x4c48);
  EXPECT_EQ(std::get<handshake::SendKeepalive>(effects[0]).counter, 0x4c49);
  EXPECT_EQ(std::get<handshake::SendKeepaliveAck>(effects[1]).counter, 0x4c49);
  EXPECT_EQ(std::get<handshake::SendKeepaliveAck>(effects[1]).acknowledged,
            0x8df9);
}

TEST(ChannelHandshake, SendsItsDataAgainWithEachKeepaliveUntilAcknowledged) {
  ChannelHandshake channel{0x4c46, Pace::at_once};
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x8df8}));
  EXPECT_TRUE(channel.process(handshake::TheirAck{}));
  static_cast<void>(channel.take_effects());
  const std::vector<std::byte> message{std::byte{0x07}};
  EXPECT_TRUE(channel.process(handshake::OwnData{message}));
  static_cast<void>(channel.take_effects());
  EXPECT_TRUE(channel.process(handshake::TheirKeepalive{.counter = 0x8df9}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 3U);
  EXPECT_EQ(std::get<handshake::SendData>(effects[2]).counter, 0x4c47);
  EXPECT_EQ(std::get<handshake::SendData>(effects[2]).message, message);
  EXPECT_TRUE(channel.process(handshake::TheirDataAck{.acknowledged = 0x4c47}));
  EXPECT_TRUE(channel.context().unacked);
  EXPECT_TRUE(channel.process(handshake::TheirDataAck{.acknowledged = 0x4c48}));
  EXPECT_FALSE(channel.context().unacked);
  EXPECT_TRUE(channel.process(handshake::TheirKeepalive{.counter = 0x8df9}));
  EXPECT_EQ(channel.take_effects().size(), 2U);
}

TEST(ChannelHandshake, AnInitOnceEstablishedIsRepliedWithTheNextCounter) {
  ChannelHandshake channel{0x4c46, Pace::at_once};
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x8df8}));
  EXPECT_TRUE(channel.process(handshake::TheirAck{}));
  EXPECT_TRUE(channel.process(handshake::OwnData{{std::byte{0x07}}}));
  static_cast<void>(channel.take_effects());
  EXPECT_TRUE(channel.process(handshake::TheirInit{.counter = 0x1000}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  const auto& reply = std::get<handshake::SendInitReply>(effects[0]);
  EXPECT_EQ(reply.counter, 0x4c48);
  EXPECT_EQ(reply.acknowledged, 0x1001);
  EXPECT_FALSE(channel.context().unacked);
  EXPECT_TRUE(channel.process(handshake::TheirReply{.counter = 0x1000}));
  effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(std::get<handshake::SendAck>(effects[0]).counter, 0x4c48);
}

TEST(ChannelHandshake, AcknowledgesEveryDataFrameInEveryState) {
  ChannelHandshake channel{0x4c48, Pace::when_ready};
  EXPECT_TRUE(channel.process(handshake::TheirData{.counter = 0x8df9}));
  auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  const auto& first = std::get<handshake::SendDataAck>(effects[0]);
  EXPECT_EQ(first.counter, 0x4c49);
  EXPECT_EQ(first.acknowledged, 0x8dfa);
  EXPECT_EQ(channel.stage(), Stage::idle);

  EXPECT_TRUE(channel.process(handshake::Greet{}));
  static_cast<void>(channel.take_effects());
  EXPECT_TRUE(channel.process(handshake::TheirReply{.counter = 0x8df8}));
  static_cast<void>(channel.take_effects());
  EXPECT_TRUE(channel.process(handshake::TheirData{.counter = 0xffff}));
  effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_EQ(std::get<handshake::SendDataAck>(effects[0]).acknowledged, 0x0000);
}

}  // namespace
}  // namespace rudp_test

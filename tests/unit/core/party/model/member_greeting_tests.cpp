#include "src/core/party/model/member_greeting.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <variant>

namespace party_test {
namespace {

namespace greeting = libchiaking::party::member_greeting;
using greeting::MemberGreeting;
using greeting::Opener;
using std::chrono::milliseconds;

auto hellos(const std::deque<greeting::Effect>& effects) -> int {
  int count = 0;
  for (const auto& effect : effects)
    if (std::holds_alternative<greeting::SayHello>(effect)) ++count;
  return count;
}

auto tables(const std::deque<greeting::Effect>& effects) -> int {
  int count = 0;
  for (const auto& effect : effects)
    if (std::holds_alternative<greeting::SendTable>(effect)) ++count;
  return count;
}

TEST(MemberGreeting, GreetsOnAChannelItOpenedOnceItOpens) {
  MemberGreeting channel{Opener::user};
  EXPECT_EQ(channel.stage(), greeting::Stage::answering);
  EXPECT_TRUE(channel.process(greeting::Tick{milliseconds{0}}));
  EXPECT_TRUE(channel.take_effects().empty());
  EXPECT_TRUE(channel.process(greeting::Opened{}));
  const auto effects = channel.take_effects();
  ASSERT_EQ(effects.size(), 2U);
  EXPECT_TRUE(std::holds_alternative<greeting::SayHello>(effects[0]));
  EXPECT_TRUE(std::holds_alternative<greeting::SendTable>(effects[1]));
  EXPECT_EQ(channel.stage(), greeting::Stage::greeted);
  EXPECT_TRUE(channel.process(greeting::Arrived{.hello = true}));
  EXPECT_TRUE(channel.take_effects().empty());
}

TEST(MemberGreeting, AnswersTheMembersFirstMessageBeforeItsChannelOpens) {
  MemberGreeting hello{Opener::user};
  EXPECT_TRUE(hello.process(greeting::Arrived{.hello = true}));
  auto effects = hello.take_effects();
  EXPECT_EQ(hellos(effects), 1);
  EXPECT_EQ(tables(effects), 1);

  MemberGreeting table{Opener::user};
  EXPECT_TRUE(table.process(greeting::Arrived{.hello = false}));
  effects = table.take_effects();
  EXPECT_EQ(hellos(effects), 0);
  EXPECT_EQ(tables(effects), 1);
  EXPECT_TRUE(table.process(greeting::Opened{}));
  EXPECT_TRUE(table.take_effects().empty());
}

TEST(MemberGreeting, CallsOnTheMembersChannelUntilTheyAnswer) {
  MemberGreeting channel{Opener::member};
  EXPECT_EQ(channel.stage(), greeting::Stage::calling);
  EXPECT_TRUE(channel.process(greeting::Tick{milliseconds{100}}));
  EXPECT_EQ(hellos(channel.take_effects()), 1);
  EXPECT_TRUE(channel.process(greeting::Tick{milliseconds{3099}}));
  EXPECT_TRUE(channel.take_effects().empty());
  EXPECT_TRUE(channel.process(greeting::Tick{milliseconds{3100}}));
  EXPECT_EQ(hellos(channel.take_effects()), 1);
  EXPECT_TRUE(channel.process(greeting::Arrived{.hello = true}));
  const auto effects = channel.take_effects();
  EXPECT_EQ(hellos(effects), 0);
  EXPECT_EQ(tables(effects), 1);
  EXPECT_EQ(channel.stage(), greeting::Stage::greeted);
  EXPECT_TRUE(channel.process(greeting::Tick{milliseconds{9000}}));
  EXPECT_TRUE(channel.take_effects().empty());
}

}  // namespace
}  // namespace party_test

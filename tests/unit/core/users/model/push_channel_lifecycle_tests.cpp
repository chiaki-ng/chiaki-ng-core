#include "src/core/users/model/push_channel_lifecycle.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <variant>
#include <vector>

namespace users_test {
namespace {

namespace channel = libchiaking::users::push_channel;
using channel::News;
using channel::PushChannelLifecycle;
using channel::Stage;
using libchiaking::users::Unanswered;
using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr channel::Timings timings{.first_pause = milliseconds{3000},
                                   .longest_pause = milliseconds{20000},
                                   .steady_after = milliseconds{60000}};

auto connects(const std::deque<channel::Effect>& effects) -> int {
  int count = 0;
  for (const auto& effect : effects)
    if (std::holds_alternative<channel::Connect>(effect)) ++count;
  return count;
}

auto rest_of(const std::deque<channel::Effect>& effects)
    -> std::optional<channel::Rest> {
  for (const auto& effect : effects)
    if (const auto* rest = std::get_if<channel::Rest>(&effect)) return *rest;
  return std::nullopt;
}

auto news_of(const std::deque<channel::Effect>& effects)
    -> std::optional<channel::Announce> {
  for (const auto& effect : effects)
    if (const auto* told = std::get_if<channel::Announce>(&effect))
      return *told;
  return std::nullopt;
}

auto failed(PushChannelLifecycle& machine) -> std::deque<channel::Effect> {
  static_cast<void>(machine.process(
      channel::OpenFailed{machine.context().attempt,
                          Unanswered{Unanswered::Reason::unavailable, 503}}));
  return machine.take_effects();
}

TEST(PushChannelLifecycle, ConnectsOnceAndTellsTheListenersItIsOpen) {
  PushChannelLifecycle machine{timings};
  EXPECT_EQ(machine.stage(), Stage::connecting);
  auto effects = machine.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  ASSERT_TRUE(std::holds_alternative<channel::Connect>(effects[0]));
  EXPECT_EQ(std::get<channel::Connect>(effects[0]).attempt, 1U);

  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_TRUE(machine.take_effects().empty());
  EXPECT_TRUE(machine.process(channel::Opened{1}));
  EXPECT_EQ(machine.stage(), Stage::open);
  effects = machine.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  ASSERT_TRUE(news_of(effects));
  EXPECT_EQ(news_of(effects)->news, News::opened);

  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_TRUE(machine.take_effects().empty());
  EXPECT_EQ(machine.stage(), Stage::open);
}

TEST(PushChannelLifecycle, RestsLongerAfterEachFailedAttemptInARow) {
  PushChannelLifecycle machine{timings};
  static_cast<void>(machine.take_effects());
  std::vector<milliseconds> pauses;
  for (int attempt = 1; attempt <= 5; ++attempt) {
    const auto effects = failed(machine);
    EXPECT_EQ(machine.stage(), Stage::resting);
    ASSERT_TRUE(news_of(effects));
    EXPECT_EQ(news_of(effects)->news, News::open_failed);
    ASSERT_TRUE(news_of(effects)->why);
    EXPECT_EQ(news_of(effects)->why->http_status, 503);
    ASSERT_TRUE(rest_of(effects));
    pauses.push_back(rest_of(effects)->pause);
    EXPECT_TRUE(machine.process(channel::RestOver{rest_of(effects)->attempt}));
    EXPECT_EQ(connects(machine.take_effects()), 1);
  }
  EXPECT_EQ(pauses,
            (std::vector<milliseconds>{seconds{3}, seconds{6}, seconds{12},
                                       seconds{20}, seconds{20}}));
  EXPECT_EQ(machine.context().attempt, 6U);
}

TEST(PushChannelLifecycle, RestsTheFirstPauseAfterASteadyConnectionDrops) {
  PushChannelLifecycle machine{timings};
  static_cast<void>(machine.take_effects());
  static_cast<void>(failed(machine));
  EXPECT_TRUE(machine.process(channel::RestOver{1}));
  static_cast<void>(machine.take_effects());
  EXPECT_TRUE(machine.process(channel::Opened{2}));
  static_cast<void>(machine.take_effects());

  EXPECT_TRUE(machine.process(channel::Dropped{2, seconds{60}}));
  auto effects = machine.take_effects();
  EXPECT_EQ(machine.stage(), Stage::resting);
  ASSERT_TRUE(news_of(effects));
  EXPECT_EQ(news_of(effects)->news, News::dropped);
  ASSERT_TRUE(rest_of(effects));
  EXPECT_EQ(rest_of(effects)->pause, seconds{3});

  EXPECT_TRUE(machine.process(channel::RestOver{2}));
  effects = machine.take_effects();
  EXPECT_EQ(connects(effects), 1);
  EXPECT_TRUE(machine.process(channel::Opened{3}));
  EXPECT_EQ(news_of(machine.take_effects())->news, News::opened);
}

TEST(PushChannelLifecycle, BacksOffWhenConnectionsKeepDroppingSoon) {
  PushChannelLifecycle machine{timings};
  static_cast<void>(machine.take_effects());
  std::vector<milliseconds> pauses;
  for (std::uint64_t attempt = 1; attempt <= 4; ++attempt) {
    EXPECT_TRUE(machine.process(channel::Opened{attempt}));
    static_cast<void>(machine.take_effects());
    EXPECT_TRUE(machine.process(channel::Dropped{attempt, seconds{5}}));
    const auto effects = machine.take_effects();
    ASSERT_TRUE(rest_of(effects));
    pauses.push_back(rest_of(effects)->pause);
    EXPECT_TRUE(machine.process(channel::RestOver{attempt}));
    static_cast<void>(machine.take_effects());
  }
  EXPECT_EQ(pauses, (std::vector<milliseconds>{seconds{3}, seconds{6},
                                               seconds{12}, seconds{20}}));
  EXPECT_TRUE(machine.process(channel::Opened{5}));
  EXPECT_TRUE(machine.process(channel::Dropped{5, seconds{61}}));
  EXPECT_EQ(rest_of(machine.take_effects())->pause, seconds{3});
}

TEST(PushChannelLifecycle, ANewListenerCutsARestShortOnlyOncePerOutage) {
  PushChannelLifecycle machine{timings};
  static_cast<void>(machine.take_effects());
  static_cast<void>(failed(machine));
  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_EQ(machine.stage(), Stage::connecting);
  const auto effects = machine.take_effects();
  ASSERT_EQ(connects(effects), 1);
  EXPECT_EQ(std::get<channel::Connect>(effects[0]).attempt, 2U);
  EXPECT_FALSE(machine.process(channel::RestOver{1}));
  EXPECT_EQ(machine.context().stale_events, 1U);
  EXPECT_EQ(machine.stage(), Stage::connecting);

  static_cast<void>(failed(machine));
  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_EQ(machine.stage(), Stage::resting);
  EXPECT_TRUE(machine.take_effects().empty());
  EXPECT_TRUE(machine.process(channel::RestOver{2}));
  static_cast<void>(machine.take_effects());
  EXPECT_TRUE(machine.process(channel::Opened{3}));
  static_cast<void>(machine.take_effects());
  EXPECT_TRUE(machine.process(channel::Dropped{3, seconds{1}}));
  static_cast<void>(machine.take_effects());
  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_EQ(machine.stage(), Stage::connecting);
}

TEST(PushChannelLifecycle, CountsResultsOfEarlierAttemptsAsStale) {
  PushChannelLifecycle machine{timings};
  static_cast<void>(machine.take_effects());
  static_cast<void>(failed(machine));
  EXPECT_TRUE(machine.process(channel::RestOver{1}));
  static_cast<void>(machine.take_effects());
  EXPECT_FALSE(machine.process(channel::Opened{1}));
  EXPECT_FALSE(machine.process(channel::OpenFailed{1, Unanswered{}}));
  EXPECT_EQ(machine.context().stale_events, 2U);
  EXPECT_EQ(machine.stage(), Stage::connecting);
  EXPECT_TRUE(machine.take_effects().empty());
  EXPECT_FALSE(machine.process(channel::Dropped{2}));
  EXPECT_EQ(machine.context().unexpected_events, 1U);
}

TEST(PushChannelLifecycle, ClosesAnOpenConnectionWhenNobodyListens) {
  PushChannelLifecycle machine{timings};
  static_cast<void>(machine.take_effects());
  EXPECT_TRUE(machine.process(channel::Opened{1}));
  static_cast<void>(machine.take_effects());
  EXPECT_TRUE(machine.process(channel::Unwanted{}));
  EXPECT_EQ(machine.stage(), Stage::closing);
  const auto effects = machine.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  ASSERT_TRUE(std::holds_alternative<channel::Close>(effects[0]));
  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_TRUE(machine.process(channel::Closed{1}));
  EXPECT_EQ(machine.stage(), Stage::closed);
  EXPECT_TRUE(machine.process(channel::Wanted{}));
  EXPECT_TRUE(machine.take_effects().empty());
}

TEST(PushChannelLifecycle,
     EndsWithoutClosingWhileRestingAndClosesWhileConnecting) {
  PushChannelLifecycle resting{timings};
  static_cast<void>(resting.take_effects());
  static_cast<void>(failed(resting));
  EXPECT_TRUE(resting.process(channel::Unwanted{}));
  EXPECT_EQ(resting.stage(), Stage::closed);
  EXPECT_TRUE(resting.take_effects().empty());

  PushChannelLifecycle connecting{timings};
  static_cast<void>(connecting.take_effects());
  EXPECT_TRUE(connecting.process(channel::Unwanted{}));
  EXPECT_EQ(connecting.stage(), Stage::closing);
  const auto effects = connecting.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_TRUE(std::holds_alternative<channel::Close>(effects[0]));
  EXPECT_FALSE(connecting.process(channel::Opened{1}));
  EXPECT_EQ(connecting.context().unexpected_events, 1U);
}

}  // namespace
}  // namespace users_test

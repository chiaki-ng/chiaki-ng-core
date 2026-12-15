#include "src/core/party/model/direct_link.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <variant>

namespace party_test {
namespace {

namespace dl = libchiaking::party::direct_link;
using dl::DirectLink;
using dl::FallbackReason;
using dl::Stage;
using std::chrono::seconds;
using Time = std::chrono::microseconds;

auto at(int second) -> Time { return seconds{second}; }

template <class Effect>
auto count(const std::deque<dl::Effect>& effects) -> int {
  int found = 0;
  for (const auto& effect : effects)
    if (std::holds_alternative<Effect>(effect)) ++found;
  return found;
}

auto fallback_of(const std::deque<dl::Effect>& effects)
    -> std::optional<dl::SendFallback> {
  for (const auto& effect : effects)
    if (const auto* sent = std::get_if<dl::SendFallback>(&effect)) return *sent;
  return std::nullopt;
}

struct Path {
  DirectLink path{dl::Timings{}, at(0)};

  auto offer_at(int second) -> std::uint64_t {
    EXPECT_TRUE(path.process(dl::Tick{.now = at(second), .may_offer = true}));
    const auto effects = path.take_effects();
    EXPECT_EQ(effects.size(), 1U);
    const auto* opened = std::get_if<dl::OpenOffer>(&effects.front());
    EXPECT_NE(opened, nullptr);
    return opened == nullptr ? 0 : opened->attempt_id;
  }

  auto answered_at(int second) -> std::uint64_t {
    const auto attempt = offer_at(second);
    EXPECT_TRUE(path.process(dl::AnswerArrived{.sdp = "answer"}));
    static_cast<void>(path.take_effects());
    return attempt;
  }

  auto connected_at(int second) -> std::uint64_t {
    const auto attempt = answered_at(second);
    EXPECT_TRUE(path.process(dl::Connected{attempt}));
    static_cast<void>(path.take_effects());
    return attempt;
  }

  auto heard_at(int second) -> std::uint64_t {
    const auto attempt = connected_at(second);
    EXPECT_TRUE(path.process(dl::Heard{attempt, true}));
    static_cast<void>(path.take_effects());
    EXPECT_EQ(path.stage(), Stage::heard);
    return attempt;
  }

  auto interrupted_at(int second, bool heard) -> std::uint64_t {
    const auto attempt = heard ? heard_at(second) : connected_at(second);
    EXPECT_TRUE(path.process(dl::Disconnected{attempt, at(second + 10)}));
    static_cast<void>(path.take_effects());
    EXPECT_EQ(path.stage(), Stage::interrupted);
    return attempt;
  }
};

TEST(DirectLink, OffersOnceTheMemberHasWaitedLongEnoughAndMayBeOffered) {
  Path direct;
  EXPECT_EQ(direct.path.stage(), Stage::untried);
  EXPECT_TRUE(direct.path.process(dl::Tick{.now = at(5), .may_offer = true}));
  EXPECT_TRUE(direct.path.process(dl::Tick{.now = at(9), .may_offer = false}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.stage(), Stage::untried);
  const auto attempt = direct.offer_at(6);
  EXPECT_EQ(attempt, 1U);
  EXPECT_EQ(direct.path.stage(), Stage::connecting);
  EXPECT_EQ(direct.path.context().role, dl::Role::offering);
  EXPECT_EQ(direct.path.context().retry_count, 0);
}

TEST(DirectLink, TakesOneAnswerPerAttempt) {
  Path direct;
  const auto attempt = direct.offer_at(6);
  EXPECT_TRUE(direct.path.process(dl::AnswerArrived{.sdp = "answer"}));
  const auto effects = direct.path.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  const auto& accepted = std::get<dl::AcceptAnswer>(effects.front());
  EXPECT_EQ(accepted.attempt_id, attempt);
  EXPECT_EQ(accepted.sdp, "answer");

  EXPECT_TRUE(direct.path.process(dl::AnswerArrived{.sdp = "again"}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_TRUE(direct.path.process(dl::Connected{attempt}));
  static_cast<void>(direct.path.take_effects());
  EXPECT_TRUE(direct.path.process(dl::AnswerArrived{.sdp = "late"}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.context().stale_events, 2U);
  EXPECT_EQ(direct.path.stage(), Stage::connected);
}

TEST(DirectLink, RefusesAnAnswerItNeverAskedFor) {
  DirectLink answering{dl::Timings{}, at(0)};
  EXPECT_TRUE(
      answering.process(dl::OfferArrived{.now = at(1), .sdp = "their offer"}));
  const auto opened = answering.take_effects();
  ASSERT_EQ(opened.size(), 1U);
  EXPECT_EQ(std::get<dl::OpenAnswer>(opened.front()).sdp, "their offer");
  EXPECT_FALSE(answering.process(dl::AnswerArrived{.sdp = "stray"}));
  EXPECT_TRUE(answering.take_effects().empty());
  EXPECT_EQ(answering.context().unexpected_events, 1U);

  DirectLink untried{dl::Timings{}, at(0)};
  EXPECT_FALSE(untried.process(dl::AnswerArrived{.sdp = "stray"}));
  EXPECT_EQ(untried.context().unexpected_events, 1U);
}

TEST(DirectLink, KeepsItsOwnOfferWhenOffersCrossAndItsIdIsHigher) {
  Path direct;
  const auto attempt = direct.offer_at(6);
  EXPECT_TRUE(direct.path.process(
      dl::OfferArrived{.now = at(7), .sdp = "theirs", .keep_ours = true}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.context().role, dl::Role::offering);
  EXPECT_EQ(direct.path.context().attempt_id, attempt);
  EXPECT_TRUE(direct.path.process(dl::AnswerArrived{.sdp = "answer"}));
  EXPECT_EQ(count<dl::AcceptAnswer>(direct.path.take_effects()), 1);
}

TEST(DirectLink, AnswersTheMembersOfferWhenOffersCrossAndItsIdIsLower) {
  Path direct;
  const auto attempt = direct.offer_at(6);
  EXPECT_TRUE(direct.path.process(
      dl::OfferArrived{.now = at(7), .sdp = "theirs", .keep_ours = false}));
  const auto effects = direct.path.take_effects();
  ASSERT_EQ(effects.size(), 3U);
  EXPECT_TRUE(std::holds_alternative<dl::Close>(effects[0]));
  EXPECT_FALSE(fallback_of(effects));
  const auto& opened = std::get<dl::OpenAnswer>(effects[2]);
  EXPECT_GT(opened.attempt_id, attempt);
  EXPECT_EQ(opened.sdp, "theirs");
  EXPECT_EQ(direct.path.context().role, dl::Role::answering);
}

TEST(DirectLink, AnswersAnOfferOutsideACrossingWhateverTheIds) {
  Path direct;
  direct.connected_at(6);
  EXPECT_TRUE(direct.path.process(
      dl::OfferArrived{.now = at(8), .sdp = "theirs", .keep_ours = true}));
  EXPECT_EQ(count<dl::OpenAnswer>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.context().role, dl::Role::answering);
}

TEST(DirectLink, IsHeardDirectlyOnlyOnceAudioArrivesOnAConnectionWithALine) {
  Path direct;
  const auto attempt = direct.answered_at(6);
  EXPECT_TRUE(direct.path.process(dl::Connected{attempt}));
  EXPECT_EQ(count<dl::ResendExchange>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.stage(), Stage::connected);
  EXPECT_TRUE(direct.path.sends());
  EXPECT_FALSE(direct.path.carries());

  EXPECT_TRUE(direct.path.process(dl::Heard{attempt, false}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.stage(), Stage::connected);

  EXPECT_TRUE(direct.path.process(dl::Heard{attempt, true}));
  EXPECT_EQ(count<dl::ResendExchange>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.stage(), Stage::heard);
  EXPECT_TRUE(direct.path.carries());
  EXPECT_TRUE(direct.path.process(dl::Heard{attempt, true}));
  EXPECT_TRUE(direct.path.take_effects().empty());
}

TEST(DirectLink, RemembersAudioThatArrivedBeforeTheConnectionReportedIn) {
  Path direct;
  const auto attempt = direct.answered_at(6);
  EXPECT_TRUE(direct.path.process(dl::Heard{attempt, true}));
  EXPECT_EQ(direct.path.stage(), Stage::connecting);
  EXPECT_TRUE(direct.path.process(dl::Connected{attempt}));
  EXPECT_EQ(count<dl::ResendExchange>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.stage(), Stage::heard);
}

TEST(DirectLink, RecoversFromAnInterruptionWithinTheWait) {
  Path direct;
  const auto attempt = direct.heard_at(6);
  EXPECT_TRUE(direct.path.process(dl::Disconnected{attempt, at(20)}));
  EXPECT_EQ(count<dl::ResendExchange>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.stage(), Stage::interrupted);
  EXPECT_FALSE(direct.path.sends());
  EXPECT_FALSE(direct.path.carries());
  EXPECT_TRUE(direct.path.process(dl::Tick{.now = at(25)}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_TRUE(direct.path.process(dl::Connected{attempt}));
  EXPECT_EQ(count<dl::ResendExchange>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.stage(), Stage::heard);
}

TEST(DirectLink, FallsBackWhenAnInterruptionOutlastsTheWait) {
  Path direct;
  const auto attempt = direct.heard_at(6);
  EXPECT_TRUE(direct.path.process(dl::Disconnected{attempt, at(20)}));
  static_cast<void>(direct.path.take_effects());
  EXPECT_TRUE(direct.path.process(dl::Tick{.now = at(26)}));
  const auto effects = direct.path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  EXPECT_EQ(count<dl::RefreshSenders>(effects), 1);
  const auto fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::using_bridge);
  EXPECT_EQ(fallback->retry_count, 0);
  EXPECT_EQ(direct.path.context().retry_count, 1);
  EXPECT_EQ(direct.path.stage(), Stage::bridged);
}

TEST(DirectLink, HearsAudioWhileInterruptedAndIsHeardOnceItRecovers) {
  Path direct;
  const auto attempt = direct.interrupted_at(6, false);
  EXPECT_TRUE(direct.path.process(dl::Heard{attempt, true}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.stage(), Stage::interrupted);
  EXPECT_TRUE(direct.path.process(dl::Connected{attempt}));
  EXPECT_EQ(count<dl::ResendExchange>(direct.path.take_effects()), 1);
  EXPECT_EQ(direct.path.stage(), Stage::heard);
}

TEST(DirectLink, FallsBackAsUsingTheBridgeWhenLostWhileInterrupted) {
  for (const bool heard : {false, true}) {
    Path direct;
    const auto attempt = direct.interrupted_at(6, heard);
    EXPECT_TRUE(direct.path.process(dl::Lost{attempt}));
    const auto effects = direct.path.take_effects();
    EXPECT_EQ(count<dl::Close>(effects), 1);
    EXPECT_EQ(count<dl::RefreshSenders>(effects), 1);
    const auto fallback = fallback_of(effects);
    ASSERT_TRUE(fallback);
    EXPECT_EQ(fallback->reason, FallbackReason::using_bridge);
    EXPECT_EQ(direct.path.stage(), Stage::bridged);
  }
}

TEST(DirectLink, OffersAgainWhenANewerReconnectArrivesWhileInterrupted) {
  Path direct;
  const auto attempt = direct.interrupted_at(6, true);
  EXPECT_TRUE(
      direct.path.process(dl::ReconnectAsked{.now = at(20), .retry_count = 0}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_TRUE(
      direct.path.process(dl::ReconnectAsked{.now = at(21), .retry_count = 1}));
  const auto effects = direct.path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  ASSERT_EQ(count<dl::OpenOffer>(effects), 1);
  EXPECT_FALSE(fallback_of(effects));
  EXPECT_GT(direct.path.context().attempt_id, attempt);
  EXPECT_EQ(direct.path.context().retry_count, 1);
}

TEST(DirectLink, FallsBackAsNotConnectedWhenTheAttemptNeverConnects) {
  Path timed_out;
  timed_out.offer_at(6);
  EXPECT_TRUE(timed_out.path.process(dl::Tick{.now = at(24)}));
  EXPECT_TRUE(timed_out.path.take_effects().empty());
  EXPECT_TRUE(timed_out.path.process(dl::Tick{.now = at(25)}));
  auto fallback = fallback_of(timed_out.path.take_effects());
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::not_connected);
  EXPECT_EQ(timed_out.path.stage(), Stage::bridged);

  Path failed;
  const auto attempt = failed.answered_at(6);
  EXPECT_TRUE(failed.path.process(dl::Disconnected{attempt, at(7)}));
  EXPECT_TRUE(failed.path.take_effects().empty());
  EXPECT_TRUE(failed.path.process(dl::Lost{attempt}));
  const auto effects = failed.path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::not_connected);

  Path refused;
  const auto refused_attempt = refused.answered_at(6);
  EXPECT_TRUE(refused.path.process(dl::AnswerRefused{refused_attempt}));
  fallback = fallback_of(refused.path.take_effects());
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::not_connected);
}

TEST(DirectLink, DoesNotReportARefusalAfterConnecting) {
  Path direct;
  const auto attempt = direct.connected_at(6);
  EXPECT_FALSE(direct.path.process(dl::AnswerRefused{attempt}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.stage(), Stage::connected);
}

TEST(DirectLink, FallsBackWhenItCannotAnswerTheMembersOffer) {
  DirectLink path{dl::Timings{}, at(0)};
  EXPECT_TRUE(path.process(dl::OfferArrived{.now = at(1), .sdp = "theirs"}));
  const auto attempt =
      std::get<dl::OpenAnswer>(path.take_effects().front()).attempt_id;
  EXPECT_TRUE(path.process(dl::OpenFailed{attempt}));
  const auto effects = path.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  const auto fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::not_connected);
  EXPECT_EQ(fallback->retry_count, 0);
  EXPECT_EQ(path.context().retry_count, 1);
  EXPECT_EQ(path.stage(), Stage::bridged);
}

TEST(DirectLink, DropsWithoutAFallbackWhenItsOfferCannotBeSentOrOpened) {
  Path unsent;
  const auto attempt = unsent.offer_at(6);
  EXPECT_TRUE(unsent.path.process(dl::Unsent{attempt}));
  const auto effects = unsent.path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  EXPECT_FALSE(fallback_of(effects));
  EXPECT_EQ(unsent.path.stage(), Stage::bridged);

  Path unopened;
  const auto unopened_attempt = unopened.offer_at(6);
  EXPECT_TRUE(unopened.path.process(dl::OpenFailed{unopened_attempt}));
  EXPECT_TRUE(unopened.path.take_effects().empty());
  EXPECT_EQ(unopened.path.stage(), Stage::bridged);
  EXPECT_FALSE(unopened.path.process(dl::Connected{unopened_attempt}));
  EXPECT_EQ(unopened.path.context().stale_events, 1U);
}

TEST(DirectLink, IgnoresStaleTopologyMessagesAndAdoptsNewerCounts) {
  DirectLink path{dl::Timings{}, at(0)};
  EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = 0}));
  auto fallback = fallback_of(path.take_effects());
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->retry_count, 0);
  EXPECT_EQ(fallback->reason, FallbackReason::using_bridge);
  EXPECT_EQ(path.stage(), Stage::bridged);
  EXPECT_EQ(path.context().retry_count, 1);

  EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = 0}));
  EXPECT_TRUE(path.process(dl::ReconnectAsked{.now = at(1), .retry_count = 0}));
  EXPECT_TRUE(path.take_effects().empty());
  EXPECT_EQ(path.context().stale_events, 2U);

  EXPECT_TRUE(path.process(dl::ReconnectAsked{.now = at(2), .retry_count = 3}));
  auto effects = path.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  const auto attempt = std::get<dl::OpenOffer>(effects.front()).attempt_id;
  EXPECT_EQ(path.context().retry_count, 3);

  EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = 3}));
  effects = path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->retry_count, 3);
  EXPECT_EQ(path.context().retry_count, 4);

  EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = 2}));
  EXPECT_TRUE(path.take_effects().empty());
  EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = 6}));
  fallback = fallback_of(path.take_effects());
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->retry_count, 6);
  EXPECT_EQ(path.context().retry_count, 7);
  const auto stale = path.context().stale_events;
  EXPECT_FALSE(path.process(dl::Connected{attempt}));
  EXPECT_EQ(path.context().stale_events, stale + 1);
}

TEST(DirectLink, IgnoresARepeatedReconnectWhileAnAttemptRuns) {
  DirectLink path{dl::Timings{}, at(0)};
  EXPECT_TRUE(path.process(dl::ReconnectAsked{.now = at(1), .retry_count = 2}));
  const auto attempt =
      std::get<dl::OpenOffer>(path.take_effects().front()).attempt_id;
  EXPECT_TRUE(path.process(dl::ReconnectAsked{.now = at(2), .retry_count = 2}));
  EXPECT_TRUE(path.take_effects().empty());
  EXPECT_EQ(path.context().attempt_id, attempt);
  EXPECT_TRUE(path.process(dl::AnswerArrived{.sdp = "answer"}));
  EXPECT_TRUE(path.process(dl::Connected{attempt}));
  static_cast<void>(path.take_effects());
  EXPECT_TRUE(path.process(dl::ReconnectAsked{.now = at(3), .retry_count = 2}));
  EXPECT_TRUE(path.take_effects().empty());
  EXPECT_EQ(path.stage(), Stage::connected);
  EXPECT_EQ(path.context().stale_events, 2U);
}

TEST(DirectLink, FollowsTheFallbackAndReconnectLoop) {
  DirectLink path{dl::Timings{}, at(0)};
  for (std::int32_t round = 0; round < 3; ++round) {
    EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = round}));
    const auto fallback = fallback_of(path.take_effects());
    ASSERT_TRUE(fallback);
    EXPECT_EQ(fallback->retry_count, round);
    EXPECT_EQ(path.stage(), Stage::bridged);
    EXPECT_TRUE(path.process(
        dl::ReconnectAsked{.now = at(round + 1), .retry_count = round + 1}));
    EXPECT_EQ(count<dl::OpenOffer>(path.take_effects()), 1);
    EXPECT_EQ(path.stage(), Stage::connecting);
  }
  EXPECT_EQ(path.context().stale_events, 0U);
}

TEST(DirectLink, ReplacesAConnectionWithANewOfferOrTheMembersOffer) {
  Path direct;
  const auto first = direct.heard_at(6);
  EXPECT_TRUE(
      direct.path.process(dl::ReconnectAsked{.now = at(30), .retry_count = 1}));
  auto effects = direct.path.take_effects();
  ASSERT_EQ(effects.size(), 3U);
  EXPECT_TRUE(std::holds_alternative<dl::Close>(effects[0]));
  EXPECT_TRUE(std::holds_alternative<dl::ResendExchange>(effects[1]));
  const auto second = std::get<dl::OpenOffer>(effects[2]).attempt_id;
  EXPECT_GT(second, first);
  EXPECT_FALSE(fallback_of(effects));

  EXPECT_FALSE(direct.path.process(dl::Connected{first}));
  EXPECT_EQ(direct.path.context().stale_events, 1U);

  EXPECT_TRUE(direct.path.process(
      dl::OfferArrived{.now = at(31), .sdp = "their offer"}));
  effects = direct.path.take_effects();
  ASSERT_EQ(effects.size(), 3U);
  EXPECT_TRUE(std::holds_alternative<dl::RefreshSenders>(effects[1]));
  EXPECT_GT(std::get<dl::OpenAnswer>(effects[2]).attempt_id, second);
  EXPECT_EQ(direct.path.context().role, dl::Role::answering);
  EXPECT_EQ(direct.path.context().retry_count, 1);
}

TEST(DirectLink, ReadsThePartyWhenAChannelClosesAndClosesOnceTheMemberLeft) {
  Path direct;
  const auto attempt = direct.heard_at(6);
  EXPECT_TRUE(direct.path.process(dl::ChannelClosed{attempt}));
  auto effects = direct.path.take_effects();
  ASSERT_EQ(effects.size(), 1U);
  EXPECT_TRUE(std::holds_alternative<dl::ReadParty>(effects.front()));
  EXPECT_EQ(direct.path.stage(), Stage::heard);

  EXPECT_TRUE(direct.path.process(dl::Departed{}));
  effects = direct.path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  EXPECT_EQ(count<dl::ResendExchange>(effects), 1);
  EXPECT_FALSE(fallback_of(effects));
  EXPECT_EQ(direct.path.stage(), Stage::bridged);
  EXPECT_FALSE(direct.path.process(dl::Lost{attempt}));
  EXPECT_TRUE(direct.path.take_effects().empty());
}

TEST(DirectLink, ClosesWhatItHoldsWhenTheUserLeaves) {
  Path direct;
  direct.connected_at(6);
  EXPECT_TRUE(direct.path.process(dl::Leave{}));
  const auto effects = direct.path.take_effects();
  EXPECT_EQ(count<dl::Close>(effects), 1);
  EXPECT_FALSE(fallback_of(effects));
  EXPECT_TRUE(direct.path.process(dl::Leave{}));
  EXPECT_TRUE(direct.path.take_effects().empty());
}

TEST(DirectLink, DoesNotOfferAgainOnItsOwnOnceBridged) {
  Path direct;
  const auto attempt = direct.offer_at(6);
  EXPECT_TRUE(direct.path.process(dl::Lost{attempt}));
  static_cast<void>(direct.path.take_effects());
  EXPECT_TRUE(direct.path.process(dl::Tick{.now = at(100), .may_offer = true}));
  EXPECT_TRUE(direct.path.take_effects().empty());
  EXPECT_EQ(direct.path.stage(), Stage::bridged);
}

TEST(DirectLink, KeepingToTheBridgeNeverOffersAndRefusesEveryAttempt) {
  DirectLink path{dl::Timings{}, at(0), dl::Reach::bridge_only};
  EXPECT_TRUE(path.process(dl::Tick{.now = at(60), .may_offer = true}));
  EXPECT_TRUE(path.take_effects().empty());
  EXPECT_EQ(path.stage(), Stage::untried);

  EXPECT_TRUE(path.process(dl::OfferArrived{.now = at(61), .sdp = "offer"}));
  auto effects = path.take_effects();
  EXPECT_EQ(count<dl::OpenAnswer>(effects), 0);
  auto fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::bridge_only);
  EXPECT_EQ(fallback->retry_count, 0);
  EXPECT_EQ(path.stage(), Stage::bridged);

  EXPECT_TRUE(
      path.process(dl::ReconnectAsked{.now = at(62), .retry_count = 1}));
  effects = path.take_effects();
  EXPECT_EQ(count<dl::OpenOffer>(effects), 0);
  fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::bridge_only);
  EXPECT_EQ(fallback->retry_count, 1);
  EXPECT_EQ(path.context().retry_count, 2);

  EXPECT_TRUE(
      path.process(dl::ReconnectAsked{.now = at(63), .retry_count = 1}));
  EXPECT_TRUE(path.take_effects().empty());
  EXPECT_EQ(path.context().stale_events, 1U);

  EXPECT_TRUE(
      path.process(dl::ReconnectAsked{.now = at(64), .retry_count = 5}));
  fallback = fallback_of(path.take_effects());
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->retry_count, 5);
  EXPECT_EQ(path.context().retry_count, 6);

  EXPECT_TRUE(path.process(dl::FallbackAsked{.retry_count = 6}));
  fallback = fallback_of(path.take_effects());
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::using_bridge);
  EXPECT_EQ(path.stage(), Stage::bridged);
  EXPECT_TRUE(path.process(dl::Tick{.now = at(600), .may_offer = true}));
  EXPECT_TRUE(path.take_effects().empty());
}

TEST(DirectLink, KeepingToTheBridgeRefusesAFirstReconnectRequest) {
  DirectLink path{dl::Timings{}, at(0), dl::Reach::bridge_only};
  EXPECT_TRUE(path.process(dl::ReconnectAsked{.now = at(1), .retry_count = 0}));
  const auto effects = path.take_effects();
  EXPECT_EQ(count<dl::OpenOffer>(effects), 0);
  const auto fallback = fallback_of(effects);
  ASSERT_TRUE(fallback);
  EXPECT_EQ(fallback->reason, FallbackReason::bridge_only);
  EXPECT_EQ(fallback->retry_count, 0);
  EXPECT_EQ(path.context().retry_count, 1);
  EXPECT_EQ(path.stage(), Stage::bridged);
}

}  // namespace
}  // namespace party_test

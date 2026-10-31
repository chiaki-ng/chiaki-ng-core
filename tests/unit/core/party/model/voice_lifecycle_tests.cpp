#include "src/core/party/model/voice_lifecycle.hpp"
#include "tests/support/enum_printing.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <variant>

namespace party_test {
namespace {

using namespace libchiaking::party::voice_lifecycle;

class VoiceLifecycle : public ::testing::Test {
 protected:
  static constexpr std::uint64_t visit = 7;
  static constexpr std::uint64_t old_visit = 6;

  template <class Effect>
  static auto take(LifecycleContext& context) -> Effect {
    if (context.effects.empty()) {
      ADD_FAILURE() << "no effect is left";
      return {};
    }
    auto* effect = std::get_if<Effect>(&context.effects.front());
    if (effect == nullptr) {
      ADD_FAILURE() << "the next effect has another type";
      return {};
    }
    auto taken = *effect;
    context.effects.pop_front();
    return taken;
  }

  static void seated_live(Lifecycle& machine, LifecycleContext& context) {
    ASSERT_TRUE(machine.process(Start{visit}));
    EXPECT_EQ(take<JoinParty>(context).attempt_id, visit);
    ASSERT_TRUE(machine.process(Joined{visit}));
    static_cast<void>(take<ReadParty>(context));
    ASSERT_TRUE(machine.process(PartyRead{visit, true}));
    ASSERT_EQ(machine.state(), Step::seating);
    static_cast<void>(take<TakeSeat>(context));
    ASSERT_TRUE(machine.process(SeatOffered{visit}));
    static_cast<void>(take<AnswerOffer>(context));
    ASSERT_TRUE(machine.process(Answered{visit}));
    ASSERT_EQ(machine.state(), Step::connecting);
    ASSERT_TRUE(context.effects.empty());
    ASSERT_TRUE(machine.process(ControlOpened{visit}));
    static_cast<void>(take<Configure>(context));
    ASSERT_TRUE(machine.process(Configured{visit}));
    static_cast<void>(take<StartAudio>(context));
    static_cast<void>(take<SyncMembers>(context));
    ASSERT_EQ(machine.state(), Step::live);
  }

  LifecycleContext context;
  Lifecycle machine{context};
};

TEST_F(VoiceLifecycle, JoinsAnExistingBridgeAndLeaves) {
  ASSERT_NO_FATAL_FAILURE(seated_live(machine, context));
  EXPECT_TRUE(machine.process(MembersChanged{visit}));
  static_cast<void>(take<SyncMembers>(context));
  EXPECT_TRUE(machine.process(Leave{visit}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_EQ(machine.state(), Step::leaving);
  EXPECT_TRUE(machine.process(Leave{visit}));
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishLeft>(context).attempt_id, visit);
  EXPECT_EQ(machine.state(), Step::left);
  EXPECT_FALSE(context.active_attempt_id);
  EXPECT_FALSE(machine.process(Start{visit + 1}));
}

TEST_F(VoiceLifecycle, CreatesABridgeWhenThePartyHasNone) {
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  ASSERT_TRUE(machine.process(Joined{visit}));
  static_cast<void>(take<ReadParty>(context));
  ASSERT_TRUE(machine.process(PartyRead{visit, false}));
  static_cast<void>(take<CreateBridge>(context));
  EXPECT_EQ(machine.state(), Step::creating_bridge);
  ASSERT_TRUE(machine.process(BridgeCreated{visit}));
  static_cast<void>(take<PublishBridge>(context));
  ASSERT_TRUE(machine.process(BridgeTaken{visit}));
  static_cast<void>(take<ReadParty>(context));
  EXPECT_EQ(machine.state(), Step::reading);
  ASSERT_TRUE(machine.process(PartyRead{visit, true}));
  static_cast<void>(take<TakeSeat>(context));
  EXPECT_EQ(machine.state(), Step::seating);
}

TEST_F(VoiceLifecycle, ReplacesAListedBridgeThatIsGoneOnce) {
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  ASSERT_TRUE(machine.process(Joined{visit}));
  static_cast<void>(take<ReadParty>(context));
  ASSERT_TRUE(machine.process(PartyRead{visit, true}));
  static_cast<void>(take<TakeSeat>(context));
  ASSERT_TRUE(machine.process(SeatGone{visit}));
  EXPECT_EQ(take<RemoveBridge>(context).attempt_id, visit);
  EXPECT_EQ(machine.state(), Step::creating_bridge);
  EXPECT_TRUE(machine.process(MembersChanged{visit}));
  EXPECT_TRUE(context.effects.empty());
  ASSERT_TRUE(machine.process(BridgeRemoved{visit}));
  static_cast<void>(take<CreateBridge>(context));
  ASSERT_TRUE(machine.process(BridgeCreated{visit}));
  static_cast<void>(take<PublishBridge>(context));
  ASSERT_TRUE(machine.process(BridgePublished{visit}));
  static_cast<void>(take<TakeSeat>(context));
  EXPECT_EQ(machine.state(), Step::seating);
  ASSERT_TRUE(machine.process(SeatOffered{visit}));
  static_cast<void>(take<AnswerOffer>(context));
  EXPECT_EQ(machine.state(), Step::answering);
}

TEST_F(VoiceLifecycle, ASecondBridgeThatIsGoneFails) {
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  ASSERT_TRUE(machine.process(Joined{visit}));
  static_cast<void>(take<ReadParty>(context));
  ASSERT_TRUE(machine.process(PartyRead{visit, true}));
  static_cast<void>(take<TakeSeat>(context));
  ASSERT_TRUE(machine.process(SeatGone{visit}));
  static_cast<void>(take<RemoveBridge>(context));
  ASSERT_TRUE(machine.process(BridgeRemoved{visit}));
  static_cast<void>(take<CreateBridge>(context));
  ASSERT_TRUE(machine.process(BridgeCreated{visit}));
  static_cast<void>(take<PublishBridge>(context));
  ASSERT_TRUE(machine.process(BridgeTaken{visit}));
  static_cast<void>(take<ReadParty>(context));
  ASSERT_TRUE(machine.process(PartyRead{visit, true}));
  static_cast<void>(take<TakeSeat>(context));
  ASSERT_TRUE(machine.process(SeatGone{visit}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_EQ(machine.state(), Step::leaving);
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishFailed>(context).error, Error::bridge_refused);
  EXPECT_EQ(machine.state(), Step::failed);
}

TEST_F(VoiceLifecycle, LeavingWhileTakingAGoneBridgeOffCleansUp) {
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  ASSERT_TRUE(machine.process(Joined{visit}));
  static_cast<void>(take<ReadParty>(context));
  ASSERT_TRUE(machine.process(PartyRead{visit, true}));
  static_cast<void>(take<TakeSeat>(context));
  ASSERT_TRUE(machine.process(SeatGone{visit}));
  static_cast<void>(take<RemoveBridge>(context));
  EXPECT_FALSE(machine.process(SeatGone{visit}));
  EXPECT_TRUE(machine.process(Leave{visit}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_FALSE(machine.process(BridgeRemoved{visit}));
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishLeft>(context).attempt_id, visit);
}

TEST_F(VoiceLifecycle, FailureCleansUpAndFails) {
  ASSERT_NO_FATAL_FAILURE(seated_live(machine, context));
  EXPECT_TRUE(machine.process(Failed{visit, Error::connection_lost}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_TRUE(machine.process(Failed{visit, Error::cleanup_failure}));
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishFailed>(context).error, Error::connection_lost);
  EXPECT_EQ(machine.state(), Step::failed);
}

TEST_F(VoiceLifecycle, AFailedReleaseEndsFailed) {
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  EXPECT_TRUE(machine.process(Leave{visit}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_TRUE(machine.process(Closed{visit, false}));
  EXPECT_EQ(take<PublishFailed>(context).error, Error::cleanup_failure);
  EXPECT_EQ(machine.state(), Step::failed);
}

TEST_F(VoiceLifecycle, StartsANewPartyThenReadsItWithoutJoining) {
  ASSERT_TRUE(machine.process(Create{visit}));
  EXPECT_EQ(take<CreateParty>(context).attempt_id, visit);
  EXPECT_EQ(machine.state(), Step::creating_party);
  EXPECT_TRUE(context.effects.empty());
  EXPECT_FALSE(machine.process(Joined{visit}));
  EXPECT_FALSE(machine.process(Create{visit + 1}));
  EXPECT_FALSE(machine.process(Start{visit + 1}));
  EXPECT_FALSE(machine.process(PartyCreated{old_visit}));
  EXPECT_EQ(context.stale_events, 1U);
  EXPECT_TRUE(machine.process(MembersChanged{visit}));
  EXPECT_TRUE(context.effects.empty());
  ASSERT_TRUE(machine.process(PartyCreated{visit}));
  static_cast<void>(take<ReadParty>(context));
  EXPECT_EQ(machine.state(), Step::reading);
  ASSERT_TRUE(machine.process(PartyRead{visit, false}));
  static_cast<void>(take<CreateBridge>(context));
  EXPECT_EQ(machine.state(), Step::creating_bridge);
  EXPECT_TRUE(machine.process(Leave{visit}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishLeft>(context).attempt_id, visit);
  EXPECT_EQ(machine.state(), Step::left);
}

TEST_F(VoiceLifecycle, ARefusedNewPartyCleansUpAndFails) {
  EXPECT_FALSE(machine.process(Create{0}));
  ASSERT_TRUE(machine.process(Create{visit}));
  static_cast<void>(take<CreateParty>(context));
  EXPECT_TRUE(machine.process(Failed{visit, Error::create_refused}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_EQ(machine.state(), Step::leaving);
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishFailed>(context).error, Error::create_refused);
  EXPECT_EQ(machine.state(), Step::failed);
}

TEST_F(VoiceLifecycle, RefusesStaleAndUnexpectedEvents) {
  EXPECT_FALSE(machine.process(Start{0}));
  EXPECT_EQ(context.unexpected_events, 1U);
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  EXPECT_FALSE(machine.process(Start{visit + 1}));
  EXPECT_FALSE(machine.process(Joined{old_visit}));
  EXPECT_EQ(context.stale_events, 1U);
  EXPECT_FALSE(machine.process(SeatOffered{visit}));
  EXPECT_FALSE(machine.process(Configured{visit}));
  EXPECT_EQ(context.unexpected_events, 4U);
  EXPECT_EQ(machine.state(), Step::joining);
  EXPECT_TRUE(context.effects.empty());
  EXPECT_TRUE(machine.process(MembersChanged{visit}));
  EXPECT_TRUE(context.effects.empty());
}

TEST_F(VoiceLifecycle, JoinsAgainWhenRemovedAndKeepsItsSeat) {
  ASSERT_NO_FATAL_FAILURE(seated_live(machine, context));
  EXPECT_TRUE(machine.process(Removed{visit}));
  EXPECT_EQ(machine.state(), Step::rejoining);
  EXPECT_EQ(take<Rejoin>(context).attempt_id, visit);
  EXPECT_TRUE(machine.process(MembersChanged{visit}));
  EXPECT_TRUE(machine.process(Removed{visit}));
  EXPECT_TRUE(context.effects.empty());
  EXPECT_TRUE(machine.process(Rejoined{visit, true}));
  EXPECT_EQ(machine.state(), Step::live);
  static_cast<void>(take<SyncMembers>(context));
  EXPECT_TRUE(context.effects.empty());
}

TEST_F(VoiceLifecycle, ReadsThePartyForANewSeatWhenTheOldOneIsGone) {
  ASSERT_NO_FATAL_FAILURE(seated_live(machine, context));
  EXPECT_TRUE(machine.process(Removed{visit}));
  static_cast<void>(take<Rejoin>(context));
  EXPECT_TRUE(machine.process(Rejoined{visit, false}));
  EXPECT_EQ(machine.state(), Step::reading);
  static_cast<void>(take<ReadParty>(context));
  EXPECT_TRUE(machine.process(PartyRead{visit, true}));
  EXPECT_EQ(machine.state(), Step::seating);
  static_cast<void>(take<TakeSeat>(context));
}

TEST_F(VoiceLifecycle, ARefusedRejoinFailsAsRemoved) {
  ASSERT_NO_FATAL_FAILURE(seated_live(machine, context));
  EXPECT_TRUE(machine.process(Removed{visit}));
  static_cast<void>(take<Rejoin>(context));
  EXPECT_TRUE(machine.process(Failed{visit, Error::removed}));
  static_cast<void>(take<Cleanup>(context));
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishFailed>(context).error, Error::removed);
  EXPECT_EQ(machine.state(), Step::failed);
}

TEST_F(VoiceLifecycle, StopsJoiningAgainAfterTheLastRejoin) {
  ASSERT_NO_FATAL_FAILURE(seated_live(machine, context));
  for (std::size_t round = 0; round < LifecycleContext::most_rejoins; ++round) {
    ASSERT_TRUE(machine.process(Removed{visit}));
    static_cast<void>(take<Rejoin>(context));
    ASSERT_TRUE(machine.process(Rejoined{visit, true}));
    static_cast<void>(take<SyncMembers>(context));
  }
  EXPECT_TRUE(machine.process(Removed{visit}));
  EXPECT_EQ(machine.state(), Step::leaving);
  static_cast<void>(take<Cleanup>(context));
  EXPECT_TRUE(machine.process(Closed{visit, true}));
  EXPECT_EQ(take<PublishFailed>(context).error, Error::removed);
}

TEST_F(VoiceLifecycle, ARemovalBeforeLiveIsRefused) {
  ASSERT_TRUE(machine.process(Start{visit}));
  static_cast<void>(take<JoinParty>(context));
  EXPECT_FALSE(machine.process(Removed{visit}));
  EXPECT_EQ(context.unexpected_events, 1U);
  EXPECT_EQ(machine.state(), Step::joining);
}

}  // namespace
}  // namespace party_test

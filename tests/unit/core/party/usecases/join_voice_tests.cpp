#include "src/core/party/usecases/join_voice.hpp"
#include "tests/unit/core/party/voice_rig.hpp"

#include <gtest/gtest.h>

#include <string>

namespace party_test {
namespace {

using libchiaking::party::VoiceJoinRefusal;
using libchiaking::party::usecases::JoinVoice;

TEST(JoinVoice, RefusesAPartyIdItCannotSend) {
  Rig rig;
  auto empty = JoinVoice::open(rig.ports(), "", rig.recorder);
  ASSERT_FALSE(empty.has_value());
  EXPECT_EQ(empty.error(), VoiceJoinRefusal::invalid_party);
  const std::string too_long(JoinVoice::longest_party_id + 1, 'p');
  auto long_id = JoinVoice::open(rig.ports(), too_long, rig.recorder);
  ASSERT_FALSE(long_id.has_value());
  EXPECT_EQ(long_id.error(), VoiceJoinRefusal::invalid_party);
  EXPECT_EQ(rig.http.count("/members"), 0);
  EXPECT_EQ(rig.peers.connection, nullptr);
}

TEST(JoinVoice, StartsAVisitThatGoesLive) {
  Rig rig;
  auto visit = JoinVoice::open(rig.ports(), "party-1", rig.recorder);
  ASSERT_TRUE(visit.has_value());
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
}

}  // namespace
}  // namespace party_test

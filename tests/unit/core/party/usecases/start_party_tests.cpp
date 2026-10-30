#include "src/core/party/usecases/start_party.hpp"
#include "tests/unit/core/party/voice_rig.hpp"

#include <gtest/gtest.h>

#include <string>

namespace party_test {
namespace {

using libchiaking::party::usecases::StartParty;

TEST(StartParty, StartsAVisitThatCreatesThePartyAndGoesLive) {
  Rig rig;
  rig.accept_new_party();
  auto visit = StartParty::open(rig.ports(), rig.recorder);
  ASSERT_TRUE(visit.has_value());
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.recorder.last().party_id, "party-1");
  EXPECT_EQ(rig.http.requests_to(std::string{sessions}), 1);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} + "/party-1/members"),
            0);
}

}  // namespace
}  // namespace party_test

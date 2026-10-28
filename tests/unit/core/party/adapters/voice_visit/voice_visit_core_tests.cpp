#include "tests/unit/core/party/voice_rig.hpp"

#include <gtest/gtest.h>

#include <string>

namespace party_test {
namespace {

TEST(PartyVoiceVisit, JoinsThroughTheBridgeTalksAndLeaves) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  auto* connection = rig.peers.connection;
  ASSERT_NE(connection, nullptr);
  EXPECT_EQ(connection->offers.front(), "offer-sdp");
  EXPECT_EQ(connection->labels.front(), "bridge");
  EXPECT_EQ(rig.http.count("/peers/p-me/answer"), 1);
  const auto joined = rig.http.body_of("POST", "/party-1/members");
  EXPECT_NE(joined.find(R"("voiceChatActivated":true)"), std::string::npos);
  const auto patched = rig.http.body_of("PATCH", "/party-1/members/me");
  const auto expected_seat =
      member_data(R"(["","","1","1","6.2.0","0","0","0","b-1\np-me",""])");
  EXPECT_EQ(patched, R"({"customData4":")" + expected_seat + R"("})");
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.http.count("/party-1/customMessage") >= 1;
  }));
  const auto message = rig.http.body_of("POST", "/party-1/customMessage");
  EXPECT_NE(message.find(R"("to":[{"accountId":"42","platform":"PS5"}])"),
            std::string::npos);

  const auto status = rig.recorder.last();
  ASSERT_EQ(status.members.size(), 2U);
  EXPECT_TRUE(status.members[0].you);
  EXPECT_EQ(status.members[0].account_id, account);
  EXPECT_EQ(status.members[1].online_id, "host");
  EXPECT_TRUE(status.members[1].heard);

  auto encoder = libchiaking::media::VoiceEncoder::create();
  ASSERT_TRUE(encoder);
  std::array<std::int16_t, VoiceChat::samples_per_frame> tone{};
  for (std::size_t sample = 0; sample < tone.size(); ++sample)
    tone[sample] = static_cast<std::int16_t>(sample % 64 < 32 ? 9000 : -9000);
  for (std::uint16_t sequence = 0; sequence < 8; ++sequence) {
    auto frame = encoder->encode(tone);
    ASSERT_TRUE(frame);
    connection->push(pf::PeerMediaPacket{.mid = "1",
                                         .ssrc = 7,
                                         .payload_type = 111,
                                         .sequence = sequence,
                                         .timestamp = sequence * 960u,
                                         .payload = std::move(*frame)});
  }
  EXPECT_TRUE(rig.recorder.wait_for_playback());

  for (int block = 0; block < 4; ++block) visit->send_microphone(tone);
  visit->set_microphone_muted(true);
  EXPECT_FALSE(visit->send_microphone(tone));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_GE(rig.http.count("/v1/bridges/b-1/peers/p-me"), 2);
  EXPECT_EQ(rig.http.count("/party-1/members/1234567890123456789"), 1);
}

TEST(PartyVoiceVisit, ARefusedJoinFailsAndLeavesNothingBehind) {
  Rig rig;
  rig.fake.rules.erase(rig.fake.rules.begin());
  rig.fake.on("POST", std::string{sessions} + "/party-1/members",
              {Reply{403, R"({"error":{"code":2281}})"}});
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::failed));
  EXPECT_EQ(rig.recorder.last().problem,
            libchiaking::party::VoiceChatProblem::join_refused);
  EXPECT_EQ(rig.http.count("/party-1/members/1234567890123456789"), 0);
  EXPECT_EQ(rig.peers.connection, nullptr);
}

}  // namespace
}  // namespace party_test

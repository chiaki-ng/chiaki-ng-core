#include "tests/unit/core/party/voice_rig.hpp"

#include "src/core/net/transport/rudp/channel_frame_codec.hpp"
#include "src/core/psn/party/member_mute.hpp"
#include "src/core/utils/text/hex.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>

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
  const auto patched = rig.http.bodies_of("PATCH", "/party-1/members/me");
  ASSERT_GE(patched.size(), 2U);
  EXPECT_EQ(patched[0], R"({"customData3":")" +
                            member_data("party-1\n001234567890123456789\n") +
                            R"("})");
  const auto expected_seat =
      member_data(R"(["","","1","0","6.2.0","0","0","0","b-1\np-me",""])");
  EXPECT_EQ(patched[1], R"({"customData4":")" + expected_seat + R"("})");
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
  EXPECT_EQ(rig.http.count("/party-1/bridges/b-1"), 0);
}

TEST(PartyVoiceVisit, ReplacesAListedBridgeThatIsGoneAndTakesItsOwnOffOnLeaving) {
  Rig rig;
  const auto ps5_data =
      member_data(R"(["","","1","0","6.2.0","0","0","0","",""])");
  rig.answer(
      "GET", std::string{sessions} + "?view=v3",
      {Reply{200,
             R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
             R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
             R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
                 ps5_data +
                 R"("}],"bridges":[{"bridgeId":"b-old","bridgeToken":"old"}]}]})"}});
  rig.fake.on("POST",
              std::string{bridge_base} +
                  "/v1/bridges/b-old/peers?allow_duid_duplication=true&g=2",
              {Reply{404, R"({"error":{"code":2277389}})"}});
  rig.fake.on("DELETE", std::string{sessions} + "/party-1/bridges/b-old",
              {Reply{204, ""}});
  rig.fake.on("POST", std::string{bridge_base} + "/v1/bridges",
              {Reply{200, R"({"bridge":{"bridgeId":"b-1","bridgeToken":"tok"}})"}});
  rig.fake.on("POST", std::string{sessions} + "/party-1/bridges",
              {Reply{201, "{}"}});
  rig.fake.on("DELETE", std::string{sessions} + "/party-1/bridges/b-1",
              {Reply{204, ""}});
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/bridges/b-old"),
            1);
  EXPECT_EQ(rig.http.body_of("POST", "/party-1/bridges"),
            R"({"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]})");
  EXPECT_EQ(rig.http.count("/peers/p-me/answer"), 1);
  rig.answer(
      "GET", std::string{sessions} + "?view=v3",
      {Reply{200,
             R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
             R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
             R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
                 ps5_data +
                 R"("}],"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})"}});
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  std::vector<std::string> order;
  rig.http.locked([&](test_support::psn::FakeHttp& inner) {
    for (const auto& seen : inner.seen)
      if (seen.method == "DELETE") order.push_back(seen.url);
  });
  EXPECT_EQ(order, (std::vector<std::string>{
                       std::string{sessions} + "/party-1/bridges/b-old",
                       std::string{bridge_base} + "/v1/bridges/b-1/peers/p-me",
                       std::string{sessions} + "/party-1/bridges/b-1",
                       std::string{sessions} +
                           "/party-1/members/1234567890123456789"}));
}

auto bridge_text(std::string_view text) -> pf::PeerEvent {
  return pf::PeerChannelMessage{.stream = FakeConnection::bridge_stream,
                                .data = FakeConnection::bytes(text)};
}

auto party_read(std::string_view ps5_slots) -> std::string {
  return R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
         R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
         R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
         member_data(ps5_slots) +
         R"("}],"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})";
}

constexpr std::string_view unseated_ps5 =
    R"(["","","1","0","6.2.0","0","0","0","",""])";
constexpr std::string_view seated_ps5 =
    R"(["","","1","0","6.2.0","0","0","0","b-1\np-ps5",""])";

auto requests_after_seat_leave(Rig& rig) -> std::vector<std::string> {
  std::vector<std::string> after;
  rig.http.locked([&](test_support::psn::FakeHttp& inner) {
    bool left_seat = false;
    for (const auto& seen : inner.seen) {
      if (seen.method == "DELETE" &&
          seen.url == std::string{bridge_base} + "/v1/bridges/b-1/peers/p-me")
        left_seat = true;
      if (left_seat) after.push_back(seen.method + " " + seen.url);
    }
  });
  return after;
}

auto live_with_an_unseated_ps5(Rig& rig) -> std::unique_ptr<VoiceChat::Core> {
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {Reply{200, party_read(unseated_ps5)}});
  auto visit = rig.visit();
  EXPECT_TRUE(visit->start());
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  return visit;
}

TEST(PartyVoiceVisit,
     ReadsThePartyAgainOnLeavingAndStillLeavesWhenTheBridgeStaysOn) {
  Rig rig;
  rig.fake.on("DELETE", std::string{sessions} + "/party-1/bridges/b-1",
              {Reply{500, "{}"}});
  auto visit = live_with_an_unseated_ps5(rig);
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(requests_after_seat_leave(rig),
            (std::vector<std::string>{
                "DELETE " + std::string{bridge_base} +
                    "/v1/bridges/b-1/peers/p-me",
                "GET " + std::string{sessions} + "?view=v3",
                "DELETE " + std::string{sessions} + "/party-1/bridges/b-1",
                "DELETE " + std::string{sessions} +
                    "/party-1/members/1234567890123456789"}));
}

TEST(PartyVoiceVisit, LeavesTheBridgeOnWhenTheFreshReadShowsSomeoneOnIt) {
  Rig rig;
  auto visit = live_with_an_unseated_ps5(rig);
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {Reply{200, party_read(seated_ps5)}});
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.count("/party-1/bridges/b-1"), 0);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
}

TEST(PartyVoiceVisit, LeavesTheBridgeOnWhenThePartyCannotBeReadOnLeaving) {
  Rig rig;
  auto visit = live_with_an_unseated_ps5(rig);
  rig.answer("GET", std::string{sessions} + "?view=v3", {Reply{500, "{}"}});
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.count("/party-1/bridges/b-1"), 0);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
}

TEST(PartyVoiceVisit, LeavesTheBridgeOnWhileTheBridgeHasAnotherPeer) {
  Rig rig;
  auto visit = live_with_an_unseated_ps5(rig);
  auto& bridge = *rig.peers.at(0);
  const auto reads = rig.http.count("?view=v3");
  bridge.push(bridge_text(R"({"category":"event","type":"peerCreated",)"
                          R"("payload":{"peer":{"peerId":"p-new"}}})"));
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.count("/party-1/bridges/b-1"), 0);
  EXPECT_EQ(requests_after_seat_leave(rig).size(), 2U);
}

auto push_and_reread(Rig& rig, FakeConnection& bridge, std::string_view text)
    -> bool {
  const auto reads = rig.http.count("?view=v3");
  bridge.push(bridge_text(text));
  return eventually(rig.signed_in.threading, rig.signed_in.steady,
                    [&] { return rig.http.count("?view=v3") > reads; });
}

TEST(PartyVoiceVisit, TakesTheBridgeOffOnceItsOtherPeerHasGone) {
  Rig rig;
  auto visit = live_with_an_unseated_ps5(rig);
  auto& bridge = *rig.peers.at(0);
  ASSERT_TRUE(push_and_reread(rig, bridge,
                              R"({"category":"event","type":"peerCreated",)"
                              R"("payload":{"peer":{"peerId":"p-new"}}})"));
  ASSERT_TRUE(push_and_reread(rig, bridge,
                              R"({"category":"event","type":"peerDeleted",)"
                              R"("payload":{"peer":{"peerId":"p-new"}}})"));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/bridges/b-1"),
            1);
}

TEST(PartyVoiceVisit, LeavesTheBridgeOnForAPeerThatOpenedAChannelToTheUser) {
  Rig rig;
  auto visit = live_with_an_unseated_ps5(rig);
  auto& bridge = *rig.peers.at(0);
  ASSERT_TRUE(push_and_reread(
      rig, bridge,
      R"({"category":"event","type":"dataChannelCreated","payload":{"peer":)"
      R"({"peerId":"p-new","dataChannel":{"sid":9,"label":"p-me_0",)"
      R"("channelType":1,"reliabilityParameter":0}}}})"));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.count("/party-1/bridges/b-1"), 0);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
}

TEST(PartyVoiceVisit, LeavesTheBridgeOnWhenAMembersDataCannotBeRead) {
  Rig rig;
  auto visit = live_with_an_unseated_ps5(rig);
  rig.answer(
      "GET", std::string{sessions} + "?view=v3",
      {Reply{200,
             R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
             R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
             R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":"not base64!"}],)"
             R"("bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})"}});
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.count("/party-1/bridges/b-1"), 0);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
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

TEST(PartyVoiceVisit, ARefusedJoinLeavesTheAppTokenForTheNextJoin) {
  Rig rig;
  rig.fake.rules.erase(rig.fake.rules.begin());
  rig.fake.on("POST", std::string{sessions} + "/party-1/members",
              {Reply{403, R"({"error":{"code":2281}})"}});
  auto first = rig.visit();
  ASSERT_TRUE(first->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::failed));
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} + "/party-1/members"),
            1);
  first.reset();
  auto second = rig.visit();
  ASSERT_TRUE(second->start());
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.http.requests_to(std::string{sessions} + "/party-1/members") ==
           2;
  }));
}

TEST(PartyVoiceVisit, StartsANewPartyAndTalksAsItsFirstMember) {
  Rig rig;
  rig.accept_new_party();
  auto visit = rig.new_party();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.recorder.last().party_id, "party-1");
  const auto created = rig.http.request_to("POST", sessions);
  ASSERT_TRUE(created);
  EXPECT_EQ(created->header(
                "X-PSN-SESSION-MANAGER-SET-PROFANITY-FILTER-LANGUAGE-CODE"),
            "en-US");
  const auto joined_data =
      member_data(R"(["","","1","0","6.2.0","0","0","0","",""])");
  EXPECT_NE(created->body.find(R"("customData4":")" + joined_data + R"(")"),
            std::string::npos);
  EXPECT_NE(created->body.find(R"("joinableUserType":"INVITE_ONLY")"),
            std::string::npos);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} + "/party-1/members"),
            0);
  EXPECT_GE(rig.http.count("?view=v3"), 1);
  EXPECT_EQ(rig.http.count("/peers/p-me/answer"), 1);
  const auto patched = rig.http.bodies_of("PATCH", "/party-1/members/me");
  const auto patches = [&](std::string_view field) {
    return std::ranges::any_of(patched, [field](const std::string& body) {
      return body.starts_with(R"({")" + std::string{field} + R"(":")");
    });
  };
  EXPECT_TRUE(patches("customData3"));
  EXPECT_TRUE(patches("customData4"));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.count("/party-1/members/1234567890123456789"), 1);
}

TEST(PartyVoiceVisit, StartsANewPartyKeepingToTheBridgeWhenAsked) {
  Rig rig;
  rig.options.bridge_only = true;
  rig.accept_new_party();
  auto visit = rig.new_party();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  const auto created = rig.http.request_to("POST", sessions);
  ASSERT_TRUE(created);
  EXPECT_NE(
      created->body.find(
          R"("customData4":")" +
          member_data(R"(["","","1","1","6.2.0","0","0","0","",""])") + R"(")"),
      std::string::npos);
  const auto patched = rig.http.bodies_of("PATCH", "/party-1/members/me");
  EXPECT_TRUE(std::ranges::any_of(patched, [](const std::string& body) {
    return body ==
           R"({"customData4":")" +
               member_data(
                   R"(["","","1","1","6.2.0","0","0","0","b-1\np-me",""])") +
               R"("})";
  }));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
}

TEST(PartyVoiceVisit, ARefusedNewPartyFailsWithoutJoiningOrLeaving) {
  Rig rig;
  rig.fake.on("POST", std::string{sessions},
              {Reply{403, R"({"error":{"code":2281}})"}});
  auto visit = rig.new_party();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::failed));
  const auto status = rig.recorder.last();
  EXPECT_EQ(status.problem,
            libchiaking::party::VoiceChatProblem::start_refused);
  EXPECT_TRUE(status.party_id.empty());
  EXPECT_EQ(rig.http.count("/party-1"), 0);
  EXPECT_TRUE(rig.http.bodies_of("DELETE", "").empty());
  EXPECT_EQ(rig.peers.connection, nullptr);
}

TEST(PartyVoiceVisit, LeavesANewPartyItCannotReadAndFails) {
  Rig rig;
  rig.accept_new_party();
  rig.answer("GET", std::string{sessions} + "?view=v3", {Reply{500, "{}"}});
  auto visit = rig.new_party();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::failed));
  EXPECT_EQ(rig.recorder.last().problem,
            libchiaking::party::VoiceChatProblem::party_unreadable);
  EXPECT_EQ(rig.http.bodies_of("DELETE", "").size(), 1U);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
  EXPECT_EQ(rig.peers.connection, nullptr);
}

TEST(PartyVoiceVisit, HearsPartyPushesOnlyOnceTheNewPartyHasItsId) {
  Rig rig;
  rig.enable_push();
  rig.accept_new_party([&] {
    rig.inbox.push(
        party_event("psn:sessionManager:sys:v2:partySession:deleted"));
    pf::Sleeper sleeper{rig.signed_in.threading, rig.signed_in.steady};
    static_cast<void>(sleeper.sleep_for(std::chrono::milliseconds{200}));
  });
  auto visit = rig.new_party();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  const auto reads = rig.http.count("?view=v3");
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:created"));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:partySession:deleted"));
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::failed));
  EXPECT_EQ(rig.recorder.last().problem,
            libchiaking::party::VoiceChatProblem::party_ended);
}

TEST(PartyVoiceVisit, ALeaveBeforeTheStartSendsNothing) {
  Rig rig;
  rig.accept_new_party();
  VoiceChat::Core* started = nullptr;
  rig.enable_push_with([&] { started->leave(); });
  auto visit = rig.new_party();
  started = visit.get();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.requests_to(std::string{sessions}), 0);
  EXPECT_TRUE(rig.http.bodies_of("DELETE", "").empty());
  EXPECT_EQ(rig.peers.connection, nullptr);
}

TEST(PartyVoiceVisit, ALeaveDuringTheStartLeavesTheNewParty) {
  Rig rig;
  VoiceChat::Core* started = nullptr;
  rig.accept_new_party([&] { started->leave(); });
  auto visit = rig.new_party();
  started = visit.get();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  EXPECT_EQ(rig.http.requests_to(std::string{sessions}), 1);
  EXPECT_EQ(rig.http.count("?view=v3"), 0);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
  EXPECT_EQ(rig.peers.connection, nullptr);
}

TEST(PartyVoiceVisit, AStopDuringTheStartStillLeavesTheNewParty) {
  Rig rig;
  std::atomic<bool> creating{false};
  rig.accept_new_party([&] {
    creating = true;
    pf::Sleeper sleeper{rig.signed_in.threading, rig.signed_in.steady};
    static_cast<void>(sleeper.sleep_for(VoiceChat::Core::leave_wait +
                                        std::chrono::milliseconds{500}));
  });
  auto visit = rig.new_party();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return creating.load(); }));
  visit.reset();
  EXPECT_EQ(rig.http.requests_to(std::string{sessions}), 1);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            1);
  EXPECT_EQ(rig.http.count("?view=v3"), 0);
}

TEST(PartyVoiceVisit, AStopWhileJoinedStillLeavesTheSeatAndTheParty) {
  Rig rig;
  std::atomic<bool> answering{false};
  Reply answered{204, ""};
  answered.during = [&] {
    answering = true;
    pf::Sleeper sleeper{rig.signed_in.threading, rig.signed_in.steady};
    static_cast<void>(sleeper.sleep_for(VoiceChat::Core::leave_wait +
                                        std::chrono::milliseconds{500}));
  };
  rig.answer("POST",
             std::string{bridge_base} + "/v1/bridges/b-1/peers/p-me/answer",
             {std::move(answered)});
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return answering.load(); }));
  visit.reset();
  EXPECT_TRUE(rig.http.request_to(
      "DELETE", std::string{bridge_base} + "/v1/bridges/b-1/peers/p-me"));
  EXPECT_TRUE(rig.http.request_to(
      "DELETE",
      std::string{sessions} + "/party-1/members/1234567890123456789"));
}

auto exchanges(FakeConnection& bridge) -> std::vector<std::string> {
  std::vector<std::string> found;
  for (auto& text : bridge.sent_copy())
    if (text.find("setMediaPubSubPeers") != std::string::npos)
      found.push_back(std::move(text));
  return found;
}

auto count_containing(const std::vector<std::string>& texts,
                      std::string_view fragment) -> std::size_t {
  return static_cast<std::size_t>(
      std::ranges::count_if(texts, [fragment](const std::string& text) {
        return text.find(fragment) != std::string::npos;
      }));
}

auto tone_frames(std::uint16_t first, std::uint32_t ssrc, std::string mid,
                 std::int16_t amplitude, std::uint16_t count = 8)
    -> std::vector<pf::PeerMediaPacket> {
  auto encoder = libchiaking::media::VoiceEncoder::create();
  EXPECT_TRUE(encoder);
  std::vector<pf::PeerMediaPacket> packets;
  if (!encoder) return packets;
  std::array<std::int16_t, VoiceChat::samples_per_frame> tone{};
  for (std::size_t sample = 0; sample < tone.size(); ++sample)
    tone[sample] =
        static_cast<std::int16_t>(sample % 64 < 32 ? amplitude : -amplitude);
  for (std::uint16_t sequence = first; sequence < first + count; ++sequence) {
    auto frame = encoder->encode(tone);
    EXPECT_TRUE(frame);
    if (!frame) break;
    packets.push_back(pf::PeerMediaPacket{.mid = mid,
                                          .ssrc = ssrc,
                                          .payload_type = 111,
                                          .sequence = sequence,
                                          .timestamp = sequence * 960u,
                                          .payload = std::move(*frame)});
  }
  return packets;
}

constexpr std::uint64_t ps5 = 42;
constexpr std::int16_t loud = 12000;
constexpr std::int16_t soft = 2000;
constexpr int loud_peak = 7000;
using libchiaking::psn::party::DivisionType;

auto reconnect(int retry) -> std::string {
  return R"({"type":"start_reconnection","global_seq_num":0,"retry_count":)" +
         std::to_string(retry) + "}";
}

auto fallback(int retry) -> std::string {
  return R"({"type":"bridge_fallback","global_seq_num":0,"p2p_error_code":-2123513850,"retry_count":)" +
         std::to_string(retry) + "}";
}

auto exchanges_seat(FakeConnection& bridge) -> bool {
  const auto sent = exchanges(bridge);
  return !sent.empty() && sent.back().find("p-ps5") != std::string::npos;
}

auto exchanges_without_seat(FakeConnection& bridge) -> bool {
  const auto sent = exchanges(bridge);
  return !sent.empty() && sent.back().find("p-ps5") == std::string::npos;
}

auto loud_frames(const std::vector<int>& peaks, std::size_t from = 0)
    -> std::size_t {
  return static_cast<std::size_t>(std::count_if(
      peaks.begin() + static_cast<std::ptrdiff_t>(std::min(from, peaks.size())),
      peaks.end(), [](int peak) { return peak > loud_peak; }));
}

struct DirectRig {
  Rig rig;
  std::unique_ptr<VoiceChat::Core> visit;
  FakeConnection* bridge{};
  std::uint32_t pushes{};

  void start() {
    rig.enable_push();
    visit = rig.visit();
    ASSERT_TRUE(visit->start());
    ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
    bridge = rig.peers.at(0);
    ASSERT_NE(bridge, nullptr);
    ASSERT_TRUE(wait([&] { return exchanges_seat(*bridge); }));
  }

  void send(DivisionType type, const std::string& text) {
    rig.inbox.push(party_push(ps5, pushes++, type, text));
  }

  template <class Ready>
  auto wait(Ready ready) -> bool {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  }

  void pause(std::chrono::milliseconds length) {
    pf::Sleeper sleeper{rig.signed_in.threading, rig.signed_in.steady};
    static_cast<void>(sleeper.sleep_for(length));
  }

  auto sent(std::string_view fragment) -> std::size_t {
    return count_containing(signalling_sent(rig.http), fragment);
  }

  auto open_direct() -> FakeConnection* {
    const auto offers = sent(R"("type":"offer")");
    const auto before = rig.peers.count();
    send(DivisionType::topology, reconnect(0));
    if (!wait([&] { return rig.peers.count() == before + 1; })) return nullptr;
    if (!wait([&] { return sent(R"("type":"offer")") == offers + 1; }))
      return nullptr;
    auto* direct = rig.peers.at(before);
    answer_from(42);
    if (!wait([&] { return direct->answer_count() == 1; })) return nullptr;
    return direct;
  }

  void answer_from(std::uint64_t member) {
    send(DivisionType::peer_signalling,
         R"({"type":"answer","sdp":"their-answer","from":{"account_id":")" +
             std::to_string(member) + R"(","platform":5}})");
  }

  void leave() {
    visit->leave();
    EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  }
};

TEST(PartyVoiceVisit, PlaysADirectMemberOnlyOnceTheirDirectAudioArrives) {
  DirectRig direct_rig;
  direct_rig.rig.timings.recovery = std::chrono::seconds{3};
  direct_rig.start();
  auto& rig = direct_rig.rig;
  auto& bridge = *direct_rig.bridge;
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);

  const auto before = exchanges(bridge).size();
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_TRUE(exchanges_seat(bridge));
  EXPECT_GT(exchanges(bridge).size(), before);

  for (auto& packet : tone_frames(0, 7, "1", loud, 25))
    bridge.push(std::move(packet));
  ASSERT_TRUE(rig.recorder.wait_for_playback());
  const auto switched = static_cast<std::size_t>(rig.recorder.played_count());
  for (auto& packet : tone_frames(0, 5, "0", soft))
    direct->push(std::move(packet));
  ASSERT_TRUE(direct_rig.wait([&] { return exchanges_without_seat(bridge); }));
  ASSERT_TRUE(direct_rig.wait([&] {
    const auto peaks = rig.recorder.peaks_copy();
    return std::any_of(peaks.begin() + static_cast<std::ptrdiff_t>(switched),
                       peaks.end(),
                       [](int peak) { return peak > 0 && peak <= loud_peak; });
  }));
  direct_rig.pause(std::chrono::milliseconds{300});
  auto peaks = rig.recorder.peaks_copy();
  const auto first_direct = static_cast<std::size_t>(
      std::find_if(peaks.begin() + static_cast<std::ptrdiff_t>(switched),
                   peaks.end(),
                   [](int peak) { return peak > 0 && peak <= loud_peak; }) -
      peaks.begin());
  EXPECT_EQ(loud_frames(peaks, first_direct), 0U);
  EXPECT_LT(loud_frames(peaks), 20U);

  const auto heard = peaks.size();
  for (auto& packet : tone_frames(100, 7, "1", loud))
    bridge.push(std::move(packet));
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_EQ(loud_frames(rig.recorder.peaks_copy(), heard), 0U);

  std::array<std::int16_t, VoiceChat::samples_per_frame> quiet{};
  for (int block = 0; block < 4; ++block)
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
  EXPECT_TRUE(direct_rig.wait([&] { return direct->audio_sent() > 0; }));

  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::disconnected});
  ASSERT_TRUE(direct_rig.wait([&] { return exchanges_seat(bridge); }));
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  ASSERT_TRUE(direct_rig.wait([&] { return exchanges_without_seat(bridge); }));
  EXPECT_FALSE(rig.peers.closed(1));
  EXPECT_EQ(direct_rig.sent(R"("bridge_fallback")"), 0U);

  direct->push(pf::PeerStateChanged{.state = pf::PeerConnectionState::failed});
  ASSERT_TRUE(direct_rig.wait([&] { return exchanges_seat(bridge); }));
  EXPECT_TRUE(rig.peers.closed(1));
  EXPECT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("bridge_fallback")") == 1; }));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":0)"), 1U);

  direct_rig.pause(std::chrono::milliseconds{500});
  const auto fell_back = rig.recorder.peaks_copy().size();
  for (auto& packet : tone_frames(200, 7, "1", loud))
    bridge.push(std::move(packet));
  EXPECT_TRUE(direct_rig.wait(
      [&] { return loud_frames(rig.recorder.peaks_copy(), fell_back) > 0; }));
  direct_rig.leave();
}

TEST(PartyVoiceVisit,
     DropsALinkThatDoesNotRecoverAndKeepsALinelessOneOnTheBridge) {
  DirectRig direct_rig;
  direct_rig.rig.timings.recovery = std::chrono::milliseconds{300};
  direct_rig.start();
  auto& rig = direct_rig.rig;
  auto& bridge = *direct_rig.bridge;
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  for (auto& packet : tone_frames(0, 5, "0", soft))
    direct->push(std::move(packet));
  ASSERT_TRUE(direct_rig.wait([&] { return exchanges_without_seat(bridge); }));

  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::disconnected});
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.closed(1); }));
  EXPECT_TRUE(exchanges_seat(bridge));
  EXPECT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("bridge_fallback")") == 1; }));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":0)"), 1U);

  rig.peers.lineless_answers = true;
  const auto before = rig.peers.count();
  direct_rig.send(
      DivisionType::peer_signalling,
      R"({"type":"offer","sdp":"their-offer","from":{"account_id":"42","platform":5}})");
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.count() == before + 1; }));
  auto* lineless = rig.peers.at(before);
  ASSERT_NE(lineless, nullptr);
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("type":"answer")") == 1; }));
  const auto exchanged = exchanges(bridge).size();
  lineless->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  const auto played = rig.recorder.played_count();
  for (auto& packet : tone_frames(0, 6, "0", soft))
    lineless->push(std::move(packet));
  std::array<std::int16_t, VoiceChat::samples_per_frame> quiet{};
  for (int block = 0; block < 4; ++block)
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
  direct_rig.pause(std::chrono::milliseconds{400});
  EXPECT_GT(exchanges(bridge).size(), exchanged);
  EXPECT_TRUE(exchanges_seat(bridge));
  EXPECT_EQ(lineless->audio_sent(), 0U);
  EXPECT_EQ(rig.recorder.played_count(), played);
  direct_rig.leave();
}

TEST(PartyVoiceVisit, IgnoresStaleTopologyMessagesAndAdoptsNewerCounts) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& rig = direct_rig.rig;
  const auto fallbacks = [&] {
    return direct_rig.sent(R"("bridge_fallback")");
  };

  direct_rig.send(DivisionType::topology, fallback(0));
  ASSERT_TRUE(direct_rig.wait([&] { return fallbacks() == 1; }));
  direct_rig.send(DivisionType::topology, fallback(0));
  direct_rig.send(DivisionType::topology, reconnect(0));
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_EQ(fallbacks(), 1U);
  EXPECT_EQ(rig.peers.count(), 1U);

  direct_rig.send(DivisionType::topology, reconnect(3));
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.count() == 2; }));
  direct_rig.send(DivisionType::topology, fallback(3));
  ASSERT_TRUE(direct_rig.wait([&] { return fallbacks() == 2; }));
  EXPECT_TRUE(rig.peers.closed(1));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":3)"), 1U);

  direct_rig.send(DivisionType::topology, fallback(2));
  direct_rig.send(DivisionType::topology, fallback(6));
  ASSERT_TRUE(direct_rig.wait([&] { return fallbacks() == 3; }));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":2)"), 0U);
  EXPECT_EQ(direct_rig.sent(R"("retry_count":6)"), 1U);

  rig.inbox.push(party_push(777, 0, DivisionType::topology, fallback(0)));
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_EQ(fallbacks(), 3U);
  direct_rig.leave();
}

auto hex_bytes(std::string_view text) -> std::vector<std::byte> {
  std::vector<std::byte> bytes(text.size() / 2);
  EXPECT_TRUE(libchiaking::text::decode_hex(text, bytes));
  return bytes;
}

auto hex_of(std::string_view text) -> std::string {
  std::string hex;
  libchiaking::text::append_hex(hex, std::as_bytes(std::span{text}));
  return hex;
}

auto binary_hex(FakeConnection& connection, std::uint16_t stream)
    -> std::vector<std::string> {
  std::vector<std::string> sent;
  for (const auto& message : connection.messages_on(stream))
    if (message.binary) sent.push_back(hex_of(message.text));
  return sent;
}

auto texts(FakeConnection& connection, std::uint16_t stream)
    -> std::vector<std::string> {
  std::vector<std::string> sent;
  for (const auto& message : connection.messages_on(stream))
    if (!message.binary) sent.push_back(message.text);
  return sent;
}

void push_binary(FakeConnection& connection, std::uint16_t stream,
                 std::string_view hex) {
  connection.push(pf::PeerChannelMessage{
      .stream = stream, .binary = true, .data = hex_bytes(hex)});
}

void push_text(FakeConnection& connection, std::uint16_t stream,
               std::string_view text) {
  connection.push(pf::PeerChannelMessage{.stream = stream,
                                         .data = FakeConnection::bytes(text)});
}

const std::string own_peer_id = [] {
  std::string id;
  for (int index = 0; index < 32; ++index) id += "AB";
  return id;
}();

constexpr std::string_view ps5_table =
    R"({"global_seq_num":101,"peer":{"bridge_peer_id":"p-ps5","medias":[)"
    R"({"media_records":[{"media_identifier":"voice_chat","mid":""}],)"
    R"("msids":[""],"user":{"account_id":"42","platform":5}}],)"
    R"("miranda_signaling_version":2,"peer_id":"00000007000a00c0000102900020)"
    R"(0000e8bff20488cf890ee1a9eb428dabba3a","users":[{"account_id":"42",)"
    R"("platform":5}]},"type":"user_table_updated"})";

TEST(PartyVoiceVisit, GreetsAndSpeaksRudpOnABridgeMemberChannel) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  auto& bridge = *rig.peers.at(0);
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    const auto labels = bridge.labels_copy();
    return std::ranges::find(labels, "p-ps5_1") != labels.end();
  }));
  const auto labels = bridge.labels_copy();
  ASSERT_GE(labels.size(), 3U);
  EXPECT_EQ(labels[1], "p-ps5_0");
  EXPECT_EQ(labels[2], "p-ps5_1");
  constexpr std::uint16_t control = 5;
  constexpr std::uint16_t rudp = 7;
  const auto wait = [&](auto ready) {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  };

  push_binary(bridge, rudp, "010014008014000780705eab03010100010036db7ba80582");
  push_binary(bridge, rudp, "0100080080080007407054c6");
  ASSERT_TRUE(wait([&] { return binary_hex(bridge, rudp).size() == 2; }));
  EXPECT_EQ(binary_hex(bridge, rudp)[0], "01000800800800074070abac");
  EXPECT_EQ(binary_hex(bridge, rudp)[1], "01000a00800a00076070abac54c6");

  push_text(bridge, control, "hello");
  ASSERT_TRUE(wait([&] { return texts(bridge, control).size() == 2; }));
  const auto said = texts(bridge, control);
  EXPECT_EQ(said[0], "hello");
  EXPECT_NE(
      said[1].find(
          R"("peer":{"peer_id":")" + own_peer_id +
          R"(","bridge_peer_id":"p-me","miranda_signaling_version":2,)"
          R"("users":[{"account_id":"1234567890123456789","platform":100001}],)"
          R"("medias":[{"user":{"account_id":"1234567890123456789","platform":100001},)"
          R"("media_records":[{"mid":"","media_identifier":"voice_chat"}],)"
          R"("msids":[""]}]}})"),
      std::string::npos);
  EXPECT_TRUE(said[1].starts_with(R"({"type":"user_table_updated",)"));

  push_text(bridge, control, ps5_table);
  ASSERT_TRUE(wait([&] { return binary_hex(bridge, rudp).size() == 3; }));
  EXPECT_EQ(binary_hex(bridge, rudp)[2],
            "01001400801400078070abab030101000100abababab0582");

  push_binary(bridge, rudp,
              "0100160080160007a0705eababac03010100010036db7ba80582");
  ASSERT_TRUE(wait([&] { return binary_hex(bridge, rudp).size() == 4; }));
  EXPECT_EQ(binary_hex(bridge, rudp)[3], "01000a00800a00072070abac5eac");

  push_binary(bridge, rudp, "010008008008000740705eac");
  ASSERT_TRUE(wait([&] { return binary_hex(bridge, rudp).size() == 6; }));
  EXPECT_EQ(binary_hex(bridge, rudp)[4], "01000800800800074070abac");
  EXPECT_EQ(binary_hex(bridge, rudp)[5], "01000a00800a00076070abac5eac");

  push_binary(bridge, rudp,
              "0100160080160007a0705eababac03010100010036db7ba80582");
  ASSERT_TRUE(wait([&] { return binary_hex(bridge, rudp).size() == 7; }));
  EXPECT_EQ(binary_hex(bridge, rudp)[6], "01000a00800a00072070abac5eac");
  EXPECT_EQ(texts(bridge, control).size(), 2U);
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
}

TEST(PartyVoiceVisit, AnswersAMembersRudpAtOnceOnADirectLink) {
  DirectRig direct_rig;
  direct_rig.start();
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  ASSERT_FALSE(direct->labels_copy().empty());
  EXPECT_EQ(direct->labels_copy().front(), own_peer_id + "_0");
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  constexpr std::uint16_t stream = 3;

  push_binary(*direct, stream,
              "010014008014000780705f74030101000100ad7e43f00582");
  ASSERT_TRUE(
      direct_rig.wait([&] { return binary_hex(*direct, stream).size() == 2; }));
  EXPECT_EQ(binary_hex(*direct, stream)[0],
            "01001400801400078070abab030101000100abababab0582");
  EXPECT_EQ(binary_hex(*direct, stream)[1],
            "0100160080160007a070abab5f75030101000100abababab0582");

  push_binary(*direct, stream,
              "0100160080160007a0705f74abac030101000100ad7e43f00582");
  ASSERT_TRUE(
      direct_rig.wait([&] { return binary_hex(*direct, stream).size() == 3; }));
  EXPECT_EQ(binary_hex(*direct, stream)[2], "01000a00800a00072070abac5f75");

  push_binary(*direct, stream, "01000a00800a000720705f75abac");
  push_binary(*direct, stream, "01000e00800e0007c00000000003ad7e43f0");
  push_binary(*direct, stream,
              "010014008014000780705f74030101000100ad7e43f00582");
  ASSERT_TRUE(
      direct_rig.wait([&] { return binary_hex(*direct, stream).size() == 4; }));
  direct_rig.pause(std::chrono::milliseconds{200});
  const auto sent = binary_hex(*direct, stream);
  ASSERT_EQ(sent.size(), 4U);
  EXPECT_EQ(sent[3], "0100160080160007a070abab5f75030101000100abababab0582");
  direct_rig.leave();
}

TEST(PartyVoiceVisit, NamesItselfByItsDeviceIdOnceThePartyListsIt) {
  DirectRig direct_rig;
  auto& rig = direct_rig.rig;
  const auto ps5_data =
      member_data(R"(["","","1","0","6.2.0","0","0","0","b-1\np-ps5",""])");
  rig.answer(
      "GET", std::string{sessions} + "?view=v3",
      {Reply{
          200,
          R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
          R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player",)"
          R"("deviceUniqueId":"0000000700410080cdcd"},)"
          R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
              ps5_data +
              R"("}],"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})"}});
  direct_rig.start();
  ASSERT_TRUE(direct_rig.wait([&] {
    return direct_rig.sent(R"("peer_id":"0000000700410080cdcd")") >= 1;
  }));
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  ASSERT_FALSE(direct->labels_copy().empty());
  EXPECT_EQ(direct->labels_copy().front(), "0000000700410080cdcd_0");
  direct_rig.leave();
}

TEST(PartyVoiceVisit,
     ReadsThePartyOnceAndReopensChannelsWhenAMembersChannelsClose) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  auto& bridge = *rig.peers.at(0);
  const auto opened_to = [&](std::string_view label) {
    const auto labels = bridge.labels_copy();
    return std::ranges::count(labels, label);
  };
  const auto wait = [&](auto ready) {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  };
  ASSERT_TRUE(wait([&] { return opened_to("p-ps5_1") == 1; }));
  const auto reads = rig.http.count("?view=v3");
  bridge.push_all(
      {pf::PeerChannelClosed{.stream = 5}, pf::PeerChannelClosed{.stream = 7}});
  ASSERT_TRUE(wait(
      [&] { return opened_to("p-ps5_0") == 2 && opened_to("p-ps5_1") == 2; }));
  EXPECT_EQ(rig.http.count("?view=v3"), reads + 1);

  constexpr std::uint16_t reopened_rudp = 11;
  bridge.push_all(
      {pf::PeerChannelClosed{.stream = 99},
       pf::PeerChannelMessage{.stream = reopened_rudp,
                              .binary = true,
                              .data = hex_bytes("0100080080080007407054c6")}});
  ASSERT_TRUE(
      wait([&] { return binary_hex(bridge, reopened_rudp).size() == 2; }));
  EXPECT_EQ(rig.http.count("?view=v3"), reads + 1);
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
}

TEST(PartyVoiceVisit,
     AMemberLeavingClosesFourChannelsAndIsReadOnceNotReopened) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  auto& bridge = *rig.peers.at(0);
  const auto opened_to = [&](std::string_view label) {
    const auto labels = bridge.labels_copy();
    return std::ranges::count(labels, label);
  };
  const auto wait = [&](auto ready) {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  };
  ASSERT_TRUE(wait([&] { return opened_to("p-ps5_1") == 1; }));
  bridge.push_all({pf::PeerChannelOpened{.stream = 2, .label = "p-me_0"},
                   pf::PeerChannelOpened{.stream = 4, .label = "p-me_1"}});
  ASSERT_TRUE(wait([&] { return !texts(bridge, 2).empty(); }));
  const auto reads = rig.http.count("?view=v3");
  const auto exchanged = exchanges(bridge).size();
  bridge.push_all(
      {bridge_text(R"({"category":"event","type":"peerDeleted",)"
                   R"("payload":{"peer":{"peerId":"p-ps5"}}})"),
       pf::PeerChannelClosed{.stream = 2}, pf::PeerChannelClosed{.stream = 4},
       pf::PeerChannelClosed{.stream = 5}, pf::PeerChannelClosed{.stream = 7}});
  ASSERT_TRUE(wait([&] { return exchanges(bridge).size() > exchanged; }));
  EXPECT_EQ(rig.http.count("?view=v3"), reads + 1);
  EXPECT_EQ(opened_to("p-ps5_0"), 1);
  EXPECT_EQ(opened_to("p-ps5_1"), 1);
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
}

struct HeardDirectly {
  DirectRig direct_rig;
  FakeConnection* direct{};
  int reads{};

  void start() {
    direct_rig.start();
    direct = direct_rig.open_direct();
    ASSERT_NE(direct, nullptr);
    direct->push_all(
        {pf::PeerStateChanged{.state = pf::PeerConnectionState::connected},
         pf::PeerChannelOpened{.stream = 1, .label = own_peer_id + "_0"},
         pf::PeerChannelOpened{.stream = 3, .label = own_peer_id + "_1"}});
    for (auto& packet : tone_frames(0, 5, "0", soft))
      direct->push(std::move(packet));
    ASSERT_TRUE(direct_rig.wait(
        [&] { return exchanges_without_seat(*direct_rig.bridge); }));
    reads = direct_rig.rig.http.count("?view=v3");
  }

  auto read_again() -> bool {
    return direct_rig.wait(
        [&] { return direct_rig.rig.http.count("?view=v3") > reads; });
  }
};

TEST(PartyVoiceVisit, KeepsADirectLinkWhenOneChannelClosesAndReopens) {
  HeardDirectly heard;
  heard.start();
  auto& direct_rig = heard.direct_rig;
  auto& bridge = *direct_rig.bridge;
  const auto exchanged = exchanges(bridge).size();
  heard.direct->push(pf::PeerChannelClosed{.stream = 3});
  ASSERT_TRUE(heard.read_again());
  ASSERT_TRUE(
      direct_rig.wait([&] { return exchanges(bridge).size() > exchanged; }));
  EXPECT_TRUE(exchanges_without_seat(bridge));
  EXPECT_FALSE(direct_rig.rig.peers.closed(1));
  heard.direct->push_all(
      {pf::PeerChannelOpened{.stream = 3, .label = own_peer_id + "_1"},
       pf::PeerChannelMessage{.stream = 3,
                              .binary = true,
                              .data = hex_bytes("010008008008000740705f74")}});
  ASSERT_TRUE(direct_rig.wait(
      [&] { return binary_hex(*heard.direct, 3).size() == 2; }));
  EXPECT_FALSE(direct_rig.rig.peers.closed(1));
  EXPECT_EQ(direct_rig.sent(R"("bridge_fallback")"), 0U);
  direct_rig.leave();
}

TEST(PartyVoiceVisit, DropsADirectLinkWithoutAFallbackOnceAllItsChannelsClose) {
  HeardDirectly heard;
  heard.start();
  auto& direct_rig = heard.direct_rig;
  heard.direct->push_all(
      {pf::PeerChannelClosed{.stream = 1}, pf::PeerChannelClosed{.stream = 3}});
  ASSERT_TRUE(direct_rig.wait([&] { return direct_rig.rig.peers.closed(1); }));
  ASSERT_TRUE(heard.read_again());
  EXPECT_TRUE(
      direct_rig.wait([&] { return exchanges_seat(*direct_rig.bridge); }));
  EXPECT_EQ(direct_rig.sent(R"("bridge_fallback")"), 0U);
  direct_rig.leave();
}

TEST(PartyVoiceVisit,
     DropsADirectLinkWithoutAFallbackOnceThePartyLosesTheMember) {
  HeardDirectly heard;
  heard.start();
  auto& direct_rig = heard.direct_rig;
  direct_rig.rig.answer(
      "GET", std::string{sessions} + "?view=v3",
      {Reply{200,
             R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
             R"({"accountId":"1234567890123456789","platform":"MOBILE_APP",)"
             R"("onlineId":"player"}],"bridges":[{"bridgeId":"b-1",)"
             R"("bridgeToken":"tok"}]}]})"}});
  heard.direct->push(pf::PeerChannelClosed{.stream = 3});
  ASSERT_TRUE(heard.read_again());
  ASSERT_TRUE(direct_rig.wait([&] { return direct_rig.rig.peers.closed(1); }));
  EXPECT_EQ(direct_rig.sent(R"("bridge_fallback")"), 0U);
  direct_rig.leave();
}

auto table_named(std::string_view peer_id) -> std::string {
  std::string table{ps5_table};
  const std::string old_id =
      "00000007000a00c00001029000200000e8bff20488cf890ee1a9eb428dabba3a";
  table.replace(table.find(old_id), old_id.size(), peer_id);
  return table;
}

TEST(PartyVoiceVisit, KeepsItsOwnOfferWhenOffersCrossAndItsIdIsHigher) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& rig = direct_rig.rig;
  direct_rig.send(DivisionType::bridge_signalling, std::string{ps5_table});
  direct_rig.send(DivisionType::topology, reconnect(0));
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.count() == 2; }));
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("type":"offer")") == 1; }));
  direct_rig.send(
      DivisionType::peer_signalling,
      R"({"type":"offer","sdp":"their-offer","from":{"account_id":"42","platform":5}})");
  direct_rig.answer_from(42);
  auto* ours = rig.peers.at(1);
  ASSERT_TRUE(direct_rig.wait([&] { return ours->answer_count() == 1; }));
  EXPECT_EQ(rig.peers.count(), 2U);
  EXPECT_FALSE(rig.peers.closed(1));
  EXPECT_EQ(direct_rig.sent(R"("type":"answer")"), 0U);
  direct_rig.leave();
}

TEST(PartyVoiceVisit, AnswersTheMembersOfferWhenOffersCrossAndItsIdIsLower) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& rig = direct_rig.rig;
  direct_rig.send(DivisionType::bridge_signalling,
                  table_named("FFFF0007000a00c0"));
  direct_rig.send(DivisionType::topology, reconnect(0));
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.count() == 2; }));
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("type":"offer")") == 1; }));
  direct_rig.send(
      DivisionType::peer_signalling,
      R"({"type":"offer","sdp":"their-offer","from":{"account_id":"42","platform":5}})");
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.count() == 3; }));
  EXPECT_TRUE(rig.peers.closed(1));
  EXPECT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("type":"answer")") == 1; }));
  EXPECT_EQ(direct_rig.sent(R"("bridge_fallback")"), 0U);
  direct_rig.leave();
}

TEST(PartyVoiceVisit, KeepsToTheBridgeAndRefusesEveryDirectAttemptWhenAsked) {
  DirectRig direct_rig;
  auto& rig = direct_rig.rig;
  rig.options.bridge_only = true;
  rig.timings.offer_wait = std::chrono::milliseconds{50};
  direct_rig.start();
  const auto joined = rig.http.body_of("POST", "/party-1/members");
  EXPECT_NE(
      joined.find(member_data(R"(["","","1","1","6.2.0","0","0","0","",""])")),
      std::string::npos);
  const auto patched = rig.http.bodies_of("PATCH", "/party-1/members/me");
  ASSERT_GE(patched.size(), 2U);
  EXPECT_EQ(
      patched[1],
      R"({"customData4":")" +
          member_data(R"(["","","1","1","6.2.0","0","0","0","b-1\np-me",""])") +
          R"("})");
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_EQ(rig.peers.count(), 1U);
  EXPECT_EQ(direct_rig.sent(R"("type":"offer")"), 0U);

  direct_rig.send(DivisionType::topology, reconnect(0));
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("bridge_fallback")") == 1; }));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":0)"), 1U);
  EXPECT_EQ(direct_rig.sent(R"("p2p_error_code":-2123525106)"), 1U);
  direct_rig.send(
      DivisionType::peer_signalling,
      R"({"type":"offer","sdp":"their-offer","from":{"account_id":"42","platform":5}})");
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("bridge_fallback")") == 2; }));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":1)"), 1U);
  direct_rig.send(DivisionType::topology, reconnect(2));
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("bridge_fallback")") == 3; }));
  EXPECT_EQ(direct_rig.sent(R"("retry_count":2)"), 1U);
  direct_rig.pause(std::chrono::milliseconds{200});
  EXPECT_EQ(rig.peers.count(), 1U);
  EXPECT_EQ(direct_rig.sent(R"("type":"answer")"), 0U);
  EXPECT_EQ(direct_rig.sent(R"("type":"offer")"), 0U);
  direct_rig.leave();
}

constexpr libchiaking::psn::party::PartyMember listed_ps5{.account_id = 42,
                                                          .platform = 5};
constexpr libchiaking::psn::party::PartyMember own{.account_id = account,
                                                   .platform = 100001};

auto mute_frames(const std::vector<std::string>& sent)
    -> std::vector<libchiaking::psn::party::MemberMute> {
  std::vector<libchiaking::psn::party::MemberMute> found;
  for (const auto& text : sent) {
    const auto frame =
        libchiaking::net::transport::rudp::ChannelFrameCodec::decode(
            hex_bytes(text));
    if (!frame || frame->type != 0x0070) continue;
    if (auto mute = libchiaking::psn::party::MemberMute::read(
            std::span{frame->payload}.subspan(2)))
      found.push_back(std::move(*mute));
  }
  return found;
}

auto their_mute(std::uint16_t counter, std::uint32_t sequence, bool muted)
    -> std::string {
  const auto mute = libchiaking::psn::party::MemberMute::create(
      listed_ps5, own, sequence, "party-1", muted);
  EXPECT_TRUE(mute);
  std::string text;
  if (!mute) return text;
  libchiaking::text::append_hex(
      text, libchiaking::net::transport::rudp::ChannelFrameCodec::data(
                counter, mute->bytes()));
  return text;
}

auto establish_bridge_rudp(Rig& rig, FakeConnection& bridge,
                           std::uint16_t control, std::uint16_t rudp) -> bool {
  const auto wait = [&](auto ready) {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  };
  if (!wait([&] {
        const auto labels = bridge.labels_copy();
        return std::ranges::find(labels, "p-ps5_1") != labels.end();
      }))
    return false;
  push_binary(bridge, rudp, "010014008014000780705eab03010100010036db7ba80582");
  push_text(bridge, control, "hello");
  push_text(bridge, control, ps5_table);
  if (!wait([&] { return binary_hex(bridge, rudp).size() == 1; })) return false;
  push_binary(bridge, rudp,
              "0100160080160007a0705eababac03010100010036db7ba80582");
  return wait([&] { return binary_hex(bridge, rudp).size() == 2; });
}

auto mute_hex(libchiaking::psn::party::PartyMember muter,
              libchiaking::psn::party::PartyMember member,
              std::uint16_t counter, std::uint32_t sequence, bool muted,
              std::string_view party = "party-1") -> std::string {
  const auto mute = libchiaking::psn::party::MemberMute::create(
      muter, member, sequence, party, muted);
  EXPECT_TRUE(mute);
  std::string text;
  if (!mute) return text;
  libchiaking::text::append_hex(
      text, libchiaking::net::transport::rudp::ChannelFrameCodec::data(
                counter, mute->bytes()));
  return text;
}

struct BridgeRudp {
  Rig rig;
  std::unique_ptr<VoiceChat::Core> visit;
  FakeConnection* bridge{};
  static constexpr std::uint16_t control = 5;
  static constexpr std::uint16_t rudp = 7;

  void start() {
    visit = rig.visit();
    ASSERT_TRUE(visit->start());
    ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
    bridge = rig.peers.at(0);
    ASSERT_NE(bridge, nullptr);
    ASSERT_TRUE(establish_bridge_rudp(rig, *bridge, control, rudp));
  }

  template <class Ready>
  auto wait(Ready ready) -> bool {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  }

  auto sent() -> std::vector<std::string> { return binary_hex(*bridge, rudp); }

  auto barrier() -> bool {
    const auto before = sent().size();
    push_binary(*bridge, rudp, "010008008008000740705eac");
    return wait([&] {
      const auto now = sent();
      return now.size() >= before + 2 &&
             std::ranges::any_of(
                 now.begin() + static_cast<std::ptrdiff_t>(before), now.end(),
                 [](const std::string& text) {
                   return text.starts_with("01000a00800a00076070");
                 });
    });
  }

  auto host() -> libchiaking::party::VoiceMember {
    const auto status = rig.recorder.last();
    return status.members.size() == 2 ? status.members[1]
                                      : libchiaking::party::VoiceMember{};
  }

  void leave() {
    visit->leave();
    EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
  }
};

TEST(PartyVoiceVisit, MutesAMemberForTheUserOnlyWithoutTellingThem) {
  BridgeRudp bridge_rig;
  bridge_rig.start();
  auto& rig = bridge_rig.rig;
  auto& bridge = *bridge_rig.bridge;
  pf::Sleeper sleeper{rig.signed_in.threading, rig.signed_in.steady};
  bridge_rig.visit->set_member_muted(ps5, true);
  ASSERT_TRUE(bridge_rig.wait([&] { return bridge_rig.host().muted_by_you; }));
  EXPECT_FALSE(rig.recorder.last().members[0].muted_by_you);
  for (auto& packet : tone_frames(0, 7, "1", loud, 25))
    bridge.push(std::move(packet));
  static_cast<void>(sleeper.sleep_for(std::chrono::milliseconds{600}));
  EXPECT_EQ(loud_frames(rig.recorder.peaks_copy()), 0U);
  ASSERT_TRUE(bridge_rig.barrier());
  EXPECT_TRUE(mute_frames(bridge_rig.sent()).empty());

  push_binary(bridge, BridgeRudp::rudp,
              "010014008014000780706f0103010100010036db7ba80582");
  ASSERT_TRUE(bridge_rig.barrier());
  EXPECT_TRUE(mute_frames(bridge_rig.sent()).empty());

  bridge_rig.visit->set_member_muted(ps5, false);
  ASSERT_TRUE(bridge_rig.wait([&] { return !bridge_rig.host().muted_by_you; }));
  const auto unmuted = rig.recorder.peaks_copy().size();
  for (auto& packet : tone_frames(100, 7, "1", loud, 25))
    bridge.push(std::move(packet));
  EXPECT_TRUE(bridge_rig.wait(
      [&] { return loud_frames(rig.recorder.peaks_copy(), unmuted) > 0; }));
  EXPECT_TRUE(mute_frames(bridge_rig.sent()).empty());
  bridge_rig.leave();
}

TEST(PartyVoiceVisit, ShowsAMemberWhoMutedTheUserAndAcknowledgesTheirMessage) {
  BridgeRudp bridge_rig;
  bridge_rig.start();
  auto& bridge = *bridge_rig.bridge;
  constexpr auto rudp = BridgeRudp::rudp;

  push_binary(bridge, rudp, their_mute(0x5eac, 1, true));
  ASSERT_TRUE(bridge_rig.wait([&] { return bridge_rig.sent().size() == 3; }));
  EXPECT_EQ(bridge_rig.sent()[2], "01000c00800c00072470abac5ead0000");
  ASSERT_TRUE(bridge_rig.wait([&] { return bridge_rig.host().muted_you; }));
  EXPECT_FALSE(bridge_rig.rig.recorder.last().members[0].muted_you);
  EXPECT_FALSE(bridge_rig.host().muted_by_you);

  push_binary(bridge, rudp,
              mute_hex(listed_ps5, own, 0x5ead, 2, false, "party-2"));
  constexpr libchiaking::psn::party::PartyMember stranger{.account_id = 43,
                                                          .platform = 5};
  push_binary(bridge, rudp, mute_hex(stranger, own, 0x5ead, 2, false));
  constexpr libchiaking::psn::party::PartyMember someone{.account_id = 7,
                                                         .platform = 100001};
  push_binary(bridge, rudp, mute_hex(listed_ps5, someone, 0x5ead, 2, false));
  ASSERT_TRUE(bridge_rig.barrier());
  EXPECT_TRUE(bridge_rig.host().muted_you);

  push_binary(bridge, rudp, their_mute(0x5eae, 3, false));
  ASSERT_TRUE(bridge_rig.wait([&] { return !bridge_rig.host().muted_you; }));
  EXPECT_TRUE(std::ranges::contains(bridge_rig.sent(),
                                    "01000c00800c00072470abac5eaf0000"));

  push_binary(bridge, rudp, their_mute(0x5eaf, 2, true));
  push_binary(bridge, rudp, their_mute(0x5eaf, 3, true));
  ASSERT_TRUE(bridge_rig.barrier());
  EXPECT_FALSE(bridge_rig.host().muted_you);
  push_binary(bridge, rudp, their_mute(0x5eb0, 4, true));
  EXPECT_TRUE(bridge_rig.wait([&] { return bridge_rig.host().muted_you; }));
  bridge_rig.leave();
}

TEST(PartyVoiceVisit, LogsChannelTrafficItDoesNotActOn) {
  BridgeRudp bridge_rig;
  bridge_rig.start();
  auto& bridge = *bridge_rig.bridge;
  auto& log = bridge_rig.rig.log;
  constexpr auto rudp = BridgeRudp::rudp;

  push_binary(bridge, rudp, "010008008008000750705eac");
  push_binary(bridge, rudp, mute_hex(listed_ps5, listed_ps5, 0x5eac, 1, true));
  const std::array other_message{
      std::byte{0x01}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00},
      std::byte{0x03}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}};
  std::string other;
  libchiaking::text::append_hex(
      other, libchiaking::net::transport::rudp::ChannelFrameCodec::data(
                 0x5ead, other_message));
  push_binary(bridge, rudp, other);
  ASSERT_TRUE(bridge_rig.barrier());

  EXPECT_TRUE(log.contains(
      "[PARTY] probe: frame type 0x5070 on channel 7 from member ...42, 12 "
      "bytes: 01 00 08 00 80 08 00 07 50 70 5e ac"));
  EXPECT_TRUE(log.contains(
      "[PARTY] probe: mute message from member ...42 by member ...42 about "
      "member ...42, muted, sequence 1"));
  EXPECT_TRUE(
      log.contains("[PARTY] probe: data message from member ...42 "
                   "that is no mute ("));
  EXPECT_TRUE(log.contains(", 8 bytes: 01 00 00 00 03 00 00 00"));
  EXPECT_FALSE(bridge_rig.host().muted_you);
  bridge_rig.leave();
}

TEST(PartyVoiceVisit, LogsWhichPublishedPropertiesAMemberChanged) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") >= 2; }));
  const auto reads = rig.http.count("?view=v3");
  rig.answer(
      "GET", std::string{sessions} + "?view=v3",
      {Reply{
          200,
          R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"
          R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
          R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
              member_data(
                  R"(["","","1","0","6.2.0","1","0","0","b-1\np-ps5",""])") +
              R"("}],"bridges":[{"bridgeId":"b-1","bridgeToken":"tok"}]}]})"}});
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:updated"));
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.log.contains(
        "[PARTY] probe: member ...42 changed customData4: microphone_muted "
        "(now 1)");
  }));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.log.contains(
        "[PARTY] probe: push psn:sessionManager:sys:v2:ps:members:updated, ");
  }));
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:other:updated"));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.log.contains(
        "[PARTY] probe: push psn:sessionManager:sys:v2:other:updated, ");
  }));
  EXPECT_TRUE(rig.log.contains(" bytes, not acted on"));
  visit->leave();
  EXPECT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::left));
}

TEST(PartyVoiceVisit, KeepsAMutedMemberMutedOnANewDirectLinkWithoutTellingThem) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& rig = direct_rig.rig;
  auto& bridge = *direct_rig.bridge;
  direct_rig.visit->set_member_muted(ps5, true);
  ASSERT_TRUE(direct_rig.wait([&] {
    const auto status = rig.recorder.last();
    return status.members.size() == 2 && status.members[1].muted_by_you;
  }));
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  constexpr std::uint16_t stream = 3;
  push_binary(*direct, stream,
              "010014008014000780705f74030101000100ad7e43f00582");
  ASSERT_TRUE(
      direct_rig.wait([&] { return binary_hex(*direct, stream).size() == 2; }));
  push_binary(*direct, stream,
              "0100160080160007a0705f74abac030101000100ad7e43f00582");
  ASSERT_TRUE(
      direct_rig.wait([&] { return binary_hex(*direct, stream).size() == 3; }));
  EXPECT_EQ(binary_hex(*direct, stream)[2], "01000a00800a00072070abac5f75");

  std::array<std::int16_t, VoiceChat::samples_per_frame> quiet{};
  EXPECT_TRUE(direct_rig.wait([&] {
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
    return direct->audio_sent() > 0;
  }));
  for (auto& packet : tone_frames(0, 5, "0", loud, 25))
    direct->push(std::move(packet));
  for (auto& packet : tone_frames(0, 7, "1", loud, 25))
    bridge.push(std::move(packet));
  direct_rig.pause(std::chrono::milliseconds{600});
  EXPECT_EQ(loud_frames(rig.recorder.peaks_copy()), 0U);
  EXPECT_TRUE(mute_frames(binary_hex(*direct, stream)).empty());

  direct_rig.visit->set_member_muted(ps5, false);
  const auto unmuted = rig.recorder.peaks_copy().size();
  ASSERT_TRUE(direct_rig.wait([&] {
    for (auto& packet : tone_frames(100, 5, "0", loud, 25))
      direct->push(std::move(packet));
    return loud_frames(rig.recorder.peaks_copy(), unmuted) > 0;
  }));
  EXPECT_TRUE(mute_frames(binary_hex(*direct, stream)).empty());
  direct_rig.leave();
}

TEST(PartyVoiceVisit, AMutedMicrophoneSendsNothingOnTheBridgeOrDirectly) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& bridge = *direct_rig.bridge;
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  std::array<std::int16_t, VoiceChat::samples_per_frame> quiet{};
  ASSERT_TRUE(direct_rig.wait([&] {
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
    return direct->audio_sent() > 0 && bridge.audio_sent() > 0;
  }));
  direct_rig.visit->set_microphone_muted(true);
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.rig.recorder.last().microphone_muted; }));
  direct_rig.pause(std::chrono::milliseconds{100});
  const auto direct_sent = direct->audio_sent();
  const auto bridge_sent = bridge.audio_sent();
  for (int block = 0; block < 8; ++block)
    EXPECT_FALSE(direct_rig.visit->send_microphone(quiet));
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_EQ(direct->audio_sent(), direct_sent);
  EXPECT_EQ(bridge.audio_sent(), bridge_sent);
  direct_rig.leave();
}

TEST(PartyVoiceVisit, ShowsAMemberHeardOnlyDirectlyAsConnectedAndTalking) {
  DirectRig direct_rig;
  auto& rig = direct_rig.rig;
  const auto host = [&] {
    const auto status = rig.recorder.last();
    return status.members.size() == 2 ? status.members[1]
                                      : libchiaking::party::VoiceMember{};
  };
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {Reply{200, party_read(unseated_ps5)}});
  rig.enable_push();
  direct_rig.visit = rig.visit();
  ASSERT_TRUE(direct_rig.visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_FALSE(host().heard);
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  ASSERT_TRUE(direct_rig.wait([&] { return host().heard; }));
  EXPECT_FALSE(host().talking);
  for (auto& packet : tone_frames(0, 5, "0", loud, 25))
    direct->push(std::move(packet));
  ASSERT_TRUE(direct_rig.wait([&] { return host().talking; }));
  EXPECT_TRUE(direct_rig.wait([&] { return !host().talking; }));
  direct_rig.leave();
}

TEST(PartyVoiceVisit, SendsTheMicrophoneOnADirectLinkThatComesBackAfterAFallback) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& rig = direct_rig.rig;
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  direct->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  for (auto& packet : tone_frames(0, 5, "0", soft))
    direct->push(std::move(packet));
  std::array<std::int16_t, VoiceChat::samples_per_frame> quiet{};
  ASSERT_TRUE(direct_rig.wait([&] {
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
    return direct->audio_sent() > 0;
  }));

  direct->push(pf::PeerStateChanged{.state = pf::PeerConnectionState::failed});
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("bridge_fallback")") == 1; }));
  const auto offers = direct_rig.sent(R"("type":"offer")");
  const auto before = rig.peers.count();
  direct_rig.send(DivisionType::topology, reconnect(1));
  ASSERT_TRUE(direct_rig.wait([&] { return rig.peers.count() == before + 1; }));
  ASSERT_TRUE(direct_rig.wait(
      [&] { return direct_rig.sent(R"("type":"offer")") == offers + 1; }));
  auto* again = rig.peers.at(before);
  ASSERT_NE(again, nullptr);
  direct_rig.answer_from(42);
  ASSERT_TRUE(direct_rig.wait([&] { return again->answer_count() == 1; }));
  again->push(
      pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  EXPECT_TRUE(direct_rig.wait([&] {
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
    return again->audio_sent() > 0;
  }));
  for (auto& packet : tone_frames(100, 5, "0", loud, 25))
    again->push(std::move(packet));
  const auto heard = rig.recorder.peaks_copy().size();
  EXPECT_TRUE(direct_rig.wait(
      [&] { return loud_frames(rig.recorder.peaks_copy(), heard) > 0; }));
  direct_rig.leave();
}

}  // namespace
}  // namespace party_test

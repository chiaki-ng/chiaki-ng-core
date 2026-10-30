#include "tests/unit/core/party/voice_rig.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <array>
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
    return rig.peers.at(before);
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
  direct->push(pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  direct_rig.pause(std::chrono::milliseconds{300});
  EXPECT_TRUE(exchanges_seat(bridge));
  EXPECT_GT(exchanges(bridge).size(), before);

  for (auto& packet : tone_frames(0, 7, "1", loud, 25))
    bridge.push(std::move(packet));
  ASSERT_TRUE(rig.recorder.wait_for_playback());
  const auto switched = static_cast<std::size_t>(rig.recorder.played_count());
  for (auto& packet : tone_frames(0, 5, "0", soft)) direct->push(std::move(packet));
  ASSERT_TRUE(direct_rig.wait([&] { return exchanges_without_seat(bridge); }));
  ASSERT_TRUE(direct_rig.wait([&] {
    const auto peaks = rig.recorder.peaks_copy();
    return std::any_of(peaks.begin() + static_cast<std::ptrdiff_t>(switched),
                       peaks.end(), [](int peak) {
                         return peak > 0 && peak <= loud_peak;
                       });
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
  direct->push(pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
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
  EXPECT_TRUE(direct_rig.wait([&] {
    return loud_frames(rig.recorder.peaks_copy(), fell_back) > 0;
  }));
  direct_rig.leave();
}

TEST(PartyVoiceVisit, DropsALinkThatDoesNotRecoverAndKeepsALinelessOneOnTheBridge) {
  DirectRig direct_rig;
  direct_rig.rig.timings.recovery = std::chrono::milliseconds{300};
  direct_rig.start();
  auto& rig = direct_rig.rig;
  auto& bridge = *direct_rig.bridge;
  auto* direct = direct_rig.open_direct();
  ASSERT_NE(direct, nullptr);
  direct->push(pf::PeerStateChanged{.state = pf::PeerConnectionState::connected});
  for (auto& packet : tone_frames(0, 5, "0", soft)) direct->push(std::move(packet));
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
  for (auto& packet : tone_frames(0, 6, "0", soft))
    lineless->push(std::move(packet));
  std::array<std::int16_t, VoiceChat::samples_per_frame> quiet{};
  for (int block = 0; block < 4; ++block)
    static_cast<void>(direct_rig.visit->send_microphone(quiet));
  direct_rig.pause(std::chrono::milliseconds{400});
  EXPECT_GT(exchanges(bridge).size(), exchanged);
  EXPECT_TRUE(exchanges_seat(bridge));
  EXPECT_EQ(lineless->audio_sent(), 0U);
  direct_rig.leave();
}

TEST(PartyVoiceVisit, IgnoresStaleTopologyMessagesAndAdoptsNewerCounts) {
  DirectRig direct_rig;
  direct_rig.start();
  auto& rig = direct_rig.rig;
  const auto fallbacks = [&] { return direct_rig.sent(R"("bridge_fallback")"); };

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

}  // namespace
}  // namespace party_test

#include "tests/unit/core/party/voice_rig.hpp"

#include "src/core/users/adapters/push_channel.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <string_view>

namespace party_test {
namespace {

using libchiaking::users::PushChannel;

constexpr std::string_view server_address =
    "https://mobile-pushcl.np.communication.playstation.net/np/"
    "serveraddr?version=2.1&fields=keepAliveStatus&keepAliveStatusType=3";

class OtherListener final : public PushChannel::Listener {
 public:
  void on_push(const libchiaking::psn::rest::Notification&) override {
    ++pushes;
  }

  void on_news(const PushChannel::News& news) override {
    if (news.kind == PushChannel::News::Kind::opened) opened = true;
  }

  std::atomic<bool> opened{};
  std::atomic<int> pushes{};
};

const std::string members_url = std::string{sessions} + "/party-1/members";

auto party_reply(bool with_me, std::string_view bridge = "b-1") -> Reply {
  const auto ps5_data =
      member_data(R"(["","","1","0","6.2.0","0","0","0","b-1\np-ps5",""])");
  return Reply{
      200,
      std::string{R"({"v2PartySessions":[{"sessionId":"party-1","members":[)"} +
          (with_me
               ? R"({"accountId":"1234567890123456789","platform":"MOBILE_APP","onlineId":"player"},)"
               : "") +
          R"({"accountId":"42","platform":"PS5","onlineId":"host","customData4":")" +
          ps5_data + R"("}],"bridges":[{"bridgeId":")" + std::string{bridge} +
          R"(","bridgeToken":"tok"}]}]})"};
}

auto removed_then_listed(Rig& rig) -> void {
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {party_reply(false), party_reply(true)});
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:deleted"));
}

TEST(PartyVoicePush, JoinsAtOnceOnAPushConnectionAlreadyOpenWithoutAnother) {
  Rig rig;
  rig.push_wait = std::chrono::hours{1};
  OtherListener alerts;
  auto listening = PushChannel::subscribe(*rig.user, rig.push, alerts);
  ASSERT_TRUE(listening);
  ASSERT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return alerts.opened.load(); }));
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.push.connects, 1);
  EXPECT_EQ(rig.http.requests_to(server_address), 1);

  const auto reads = rig.http.count("?view=v3");
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:created"));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return alerts.pushes.load() == 1; }));
  visit.reset();
  EXPECT_EQ(alerts.pushes, 1);
  EXPECT_EQ(rig.push.connects, 1);
}

TEST(PartyVoicePush, WaitsForThePushConnectionToOpenAfterAFailedAttempt) {
  Rig rig;
  rig.push_wait = std::chrono::hours{1};
  rig.push.enabled = false;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.push.connects.load() >= 2; }));
  EXPECT_EQ(rig.http.requests_to(members_url), 0);
  rig.push.enabled = true;
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.http.requests_to(members_url), 1);
}

TEST(PartyVoicePush, JoinsWithoutPushesAfterTheWaitAndReadsAgainOnceItOpens) {
  Rig rig;
  rig.push_wait = std::chrono::milliseconds{200};
  rig.push.enabled = false;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.http.requests_to(members_url), 1);
  const auto reads = rig.http.count("?view=v3");
  rig.push.enabled = true;
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
}

TEST(PartyVoicePush, JoinsAgainWhenThePartyNoLongerListsTheUser) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  const auto patches =
      rig.http.bodies_of("PATCH", "/party-1/members/me").size();
  removed_then_listed(rig);
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.http.requests_to(members_url) >= 2 &&
           rig.http.bodies_of("PATCH", "/party-1/members/me").size() >=
               patches + 2;
  }));
  const auto patched = rig.http.bodies_of("PATCH", "/party-1/members/me");
  EXPECT_EQ(patched[patches],
            R"({"customData3":")" +
                member_data("party-1\n001234567890123456789\n") + R"("})");
  EXPECT_EQ(
      patched[patches + 1],
      R"({"customData4":")" +
          member_data(R"(["","","1","0","6.2.0","0","0","0","b-1\np-me",""])") +
          R"("})");
  const auto rejoined = rig.http.bodies_of("POST", "/party-1/members");
  ASSERT_EQ(rejoined.size(), 2U);
  EXPECT_EQ(rejoined[1].find("b-1"), std::string::npos);
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
  EXPECT_EQ(rig.http.count("/v1/bridges/b-1/peers?"), 1);
  EXPECT_TRUE(rig.http.bodies_of("DELETE", "").empty());
}

TEST(PartyVoicePush, EndsAsRemovedWhenJoiningAgainIsRefused) {
  Rig rig;
  rig.answer("POST", std::string{sessions} + "/party-1/members",
             {Reply{200, "{}"}, Reply{409, "{}"}});
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  removed_then_listed(rig);
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::failed));
  EXPECT_EQ(rig.recorder.last().problem,
            libchiaking::party::VoiceChatProblem::removed);
  EXPECT_EQ(rig.http.requests_to(std::string{sessions} +
                                 "/party-1/members/1234567890123456789"),
            0);
  EXPECT_EQ(rig.http.bodies_of("DELETE", "/v1/bridges/b-1/peers/p-me").size(),
            1U);
}

TEST(PartyVoicePush, JoinsAgainWhenPsnRefusesToReadThePartyForTheUser) {
  Rig rig;
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {Reply{404, "{}"}, party_reply(true)});
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:deleted"));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.http.requests_to(members_url) >= 2;
  }));
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
}

TEST(PartyVoicePush,
     TakesANewSeatWhenThePartyHasAnotherBridgeAfterJoiningAgain) {
  Rig rig;
  rig.fake.on(
      "POST",
      std::string{bridge_base} +
          "/v1/bridges/b-2/peers?allow_duid_duplication=true&g=2",
      {Reply{
          200,
          R"({"peer":{"peerId":"p-me2","offer":{"sdp":"offer-sdp","mids":[)"
          R"({"mid":"0","peerId":"p-me2"},{"mid":"1","peerId":"p-ps5"}]}}})"}});
  rig.fake.on("POST",
              std::string{bridge_base} + "/v1/bridges/b-2/peers/p-me2/answer",
              {Reply{204, ""}});
  rig.fake.on("DELETE",
              std::string{bridge_base} + "/v1/bridges/b-2/peers/p-me2",
              {Reply{204, ""}});
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {party_reply(false), party_reply(true, "b-2")});
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:deleted"));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady, [&] {
    return rig.http.count("/v1/bridges/b-2/peers/p-me2/answer") == 1;
  }));
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.peers.count(), 2U);
  EXPECT_TRUE(rig.peers.closed(0));
  EXPECT_EQ(rig.http.bodies_of("DELETE", "/v1/bridges/b-1/peers/p-me").size(),
            1U);
  const auto patched = rig.http.bodies_of("PATCH", "/party-1/members/me");
  EXPECT_EQ(patched.back(),
            R"({"customData4":")" +
                member_data(
                    R"(["","","1","0","6.2.0","0","0","0","b-2\np-me2",""])") +
                R"("})");
}

TEST(PartyVoicePush, JoinsOnlyOnceThePushConnectionHasOpened) {
  Rig rig;
  int joins_before_push = -1;
  rig.enable_push_with([&] {
    pf::Sleeper sleeper{rig.signed_in.threading, rig.signed_in.steady};
    static_cast<void>(sleeper.sleep_for(std::chrono::milliseconds{200}));
    joins_before_push = rig.fake.count("/party-1/members");
  });
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(joins_before_push, 0);
  EXPECT_EQ(rig.push.connects, 1);
}

TEST(PartyVoicePush, TwoVisitsShareOnePushConnection) {
  Rig rig;
  rig.enable_push();
  Recorder second{rig.signed_in.threading, rig.signed_in.steady};
  auto first_visit = rig.visit();
  ASSERT_TRUE(first_visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  auto second_visit =
      std::make_unique<VoiceChat::Core>(rig.ports(), "party-1", second);
  ASSERT_TRUE(second_visit->start());
  ASSERT_TRUE(second.wait_for_stage(VoiceChatStage::live));
  EXPECT_EQ(rig.push.connects, 1);

  first_visit.reset();
  const auto reads = rig.http.count("?view=v3");
  rig.inbox.push(party_event("psn:sessionManager:sys:v2:ps:members:created"));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_EQ(second.last().stage, VoiceChatStage::live);
  EXPECT_EQ(rig.push.connects, 1);
}

TEST(PartyVoicePush, ReadsThePartyAgainWhenThePushConnectionOpensAgain) {
  Rig rig;
  rig.enable_push();
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  const auto reads = rig.http.count("?view=v3");
  rig.inbox.drop();
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.push.connects.load() == 2; }));
  EXPECT_TRUE(eventually(rig.signed_in.threading, rig.signed_in.steady,
                         [&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
  EXPECT_TRUE(rig.http.bodies_of("DELETE", "").empty());
}

TEST(PartyVoicePush, JoinsAgainOnlyOnceADroppedPushConnectionHasOpenedAgain) {
  Rig rig;
  rig.push_wait = std::chrono::hours{1};
  auto visit = rig.visit();
  ASSERT_TRUE(visit->start());
  ASSERT_TRUE(rig.recorder.wait_for_stage(VoiceChatStage::live));
  auto& bridge = *rig.peers.at(0);
  const auto wait = [&](auto ready) {
    return eventually(rig.signed_in.threading, rig.signed_in.steady, ready);
  };
  ASSERT_TRUE(wait([&] {
    const auto labels = bridge.labels_copy();
    return std::ranges::count(labels, "p-ps5_1") == 1;
  }));
  rig.push.enabled = false;
  rig.inbox.drop();
  ASSERT_TRUE(wait([&] { return rig.push.connects.load() >= 2; }));
  rig.answer("GET", std::string{sessions} + "?view=v3",
             {Reply{404, "{}"}, party_reply(true)});
  const auto reads = rig.http.count("?view=v3");
  bridge.push_all({pf::PeerChannelClosed{.stream = 5}});
  ASSERT_TRUE(wait([&] { return rig.http.count("?view=v3") > reads; }));
  EXPECT_FALSE(wait([&] { return rig.http.requests_to(members_url) >= 2; }));
  rig.push.enabled = true;
  EXPECT_TRUE(wait([&] { return rig.http.requests_to(members_url) >= 2; }));
  EXPECT_EQ(rig.recorder.last().stage, VoiceChatStage::live);
}

}  // namespace
}  // namespace party_test

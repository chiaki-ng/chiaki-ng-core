#include "tests/unit/core/consoles/usecases/invitations_rig.hpp"

#include "src/core/consoles/usecases/push_alerts.hpp"
#include "src/core/users/adapters/push_channel.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace consoles_test {
namespace {

using libchiaking::consoles::MessageAlert;
using libchiaking::consoles::PartyInvitationAlert;
using Reply = InvitationsRig::Reply;
using Rig = InvitationsRig;
using Sessions = InvitationsRig::Sessions;

class InvitationAlerts : public ::testing::Test {
 protected:
  Rig rig;
};

TEST_F(InvitationAlerts, AnnounceTheNewInvitationOnAPush) {
  rig.lists(
      {{200, Rig::notifications({Rig::notification("NUC3", Rig::session_a)})},
       {200, Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                                 Rig::notification("NUC3", Rig::session_b)})}});
  PushServer server{
      {R"({"dataType":"np:service:gamingLoungeGroups"})",
       R"({"dataType":"psn:sessionManager:sys:v2:ps:invitations:created"})"}};
  EXPECT_EQ(rig.watched(server), Sessions{std::string{Rig::session_b}});
  EXPECT_EQ(server.url, "wss://push.example.com/np/pushNotification");
  EXPECT_EQ(server.header("Authorization"),
            "Bearer " + std::string{Rig::token});
  EXPECT_EQ(server.header("X-PSN-APP-TYPE"), "MOBILE_APP.PSAPP");
  EXPECT_EQ(rig.account.http.count("userNotificationManager"), 2);
  EXPECT_EQ(rig.account.http.count("serveraddr"), 1);
}

class VoiceChatEar final : public libchiaking::users::PushChannel::Listener {
 public:
  void on_push(const libchiaking::psn::rest::Notification&) override {}

  void on_news(const libchiaking::users::PushChannel::News& news) override {
    if (news.kind == libchiaking::users::PushChannel::News::Kind::opened)
      opened = true;
  }

  std::atomic<bool> opened{};
};

TEST_F(InvitationAlerts, KeepOnlyTheirOwnPushesWhilePartySignallingFloods) {
  Reply slow{200,
             Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                                 Rig::notification("NUC3", Rig::session_b)})};
  slow.during = [] {
    test_support::LiveProviders::nap(std::chrono::milliseconds{300});
  };
  rig.lists(
      {{200, Rig::notifications({Rig::notification("NUC3", Rig::session_a)})},
       slow});
  std::vector<std::string> pushed{
      R"({"dataType":"psn:sessionManager:sys:v2:ps:invitations:created"})",
      R"({"dataType":"np:service:gamingLoungeGroups","from":{"onlineId":"Friend"},)"
      R"("body":{"extendedData":{"data":{"value":{"pushEventId":"101",)"
      R"("groupId":"group-2","threadId":"thread-2","messageUid":"m-2"}}}}})"};
  for (int signal = 0;
       signal < 3 * static_cast<int>(
                        libchiaking::consoles::usecases::PushAlerts::most_held);
       ++signal)
    pushed.emplace_back(
        R"({"dataType":"psn:sessionManager:sys:v2:ps:customMessage:created",)"
        R"("body":{"data":{"sessionId":"party-1"}}})");
  PushServer server{std::move(pushed)};
  Arrivals arrivals;
  rig.watch(server, arrivals, [&] {
    return !arrivals.seen().empty() && !arrivals.heard().empty();
  });
  EXPECT_EQ(arrivals.seen(), Sessions{std::string{Rig::session_b}});
  ASSERT_EQ(arrivals.heard().size(), 1U);
  EXPECT_EQ(arrivals.heard()[0].sender, "Friend");
}

TEST_F(InvitationAlerts, ListAgainAfterMoreMessagesArriveThanAreHeld) {
  Reply slow{200,
             Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                                 Rig::notification("NUC3", Rig::session_b)})};
  slow.during = [] {
    test_support::LiveProviders::nap(std::chrono::milliseconds{300});
  };
  rig.lists(
      {{200, Rig::notifications({Rig::notification("NUC3", Rig::session_a)})},
       slow,
       {200, Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                                 Rig::notification("NUC3", Rig::session_b),
                                 Rig::notification("NUC3", Rig::session_c)})}});
  std::vector<std::string> pushed{
      R"({"dataType":"psn:sessionManager:sys:v2:ps:invitations:created"})"};
  for (int message = 0;
       message < 2 * static_cast<int>(
                         libchiaking::consoles::usecases::PushAlerts::most_held);
       ++message)
    pushed.emplace_back(
        R"({"dataType":"np:service:gamingLoungeGroups","from":{"onlineId":"Friend"},)"
        R"("body":{"extendedData":{"data":{"value":{"pushEventId":"101",)"
        R"("groupId":"group-2","threadId":"thread-2","messageUid":"m-2"}}}}})");
  PushServer server{std::move(pushed)};
  Arrivals arrivals;
  rig.watch(server, arrivals, [&] {
    return arrivals.seen().size() == 2 &&
           arrivals.heard().size() ==
               libchiaking::consoles::usecases::PushAlerts::most_held;
  });
  EXPECT_EQ(arrivals.seen(), (Sessions{std::string{Rig::session_b},
                                       std::string{Rig::session_c}}));
  EXPECT_EQ(arrivals.heard().size(),
            libchiaking::consoles::usecases::PushAlerts::most_held);
  EXPECT_EQ(rig.account.http.count("userNotificationManager"), 3);
}

TEST_F(InvitationAlerts,
       ShareTheirPushChannelWithAVoiceChatWithoutReconnecting) {
  rig.lists(
      {{200, Rig::notifications({Rig::notification("NUC3", Rig::session_a)})},
       {200, Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                                 Rig::notification("NUC3", Rig::session_b)})}});
  PushServer server{
      {R"({"dataType":"psn:sessionManager:sys:v2:ps:invitations:created"})"}};
  Arrivals arrivals;
  VoiceChatEar voice;
  std::optional<libchiaking::users::PushChannel::Subscription> joined;
  rig.watch(server, arrivals, [&] {
    if (!arrivals.anything()) return false;
    auto subscribed =
        libchiaking::users::PushChannel::subscribe(*rig.user, server, voice);
    EXPECT_TRUE(subscribed);
    if (subscribed) joined.emplace(std::move(subscribed).value());
    return true;
  });
  EXPECT_TRUE(voice.opened);
  EXPECT_EQ(arrivals.seen(), Sessions{std::string{Rig::session_b}});
  EXPECT_EQ(server.connects, 1);
  joined.reset();
  EXPECT_EQ(rig.account.http.count("serveraddr"), 1);
}

TEST_F(InvitationAlerts, ReadAListThatLagsBehindThePushAgain) {
  const auto first =
      Rig::notifications({Rig::notification("NUC309", Rig::session_a)});
  rig.lists({{200, first},
             {200, first},
             {200, Rig::notifications(
                       {Rig::notification("NUC309", Rig::session_a),
                        Rig::notification("NUC309", Rig::session_b)})}});
  PushServer server{
      {R"({"dataType":"psn:sessionManager:sys:v2:ps:invitations:created"})"}};
  EXPECT_EQ(rig.watched(server), Sessions{std::string{Rig::session_b}});
  EXPECT_EQ(rig.account.http.count("userNotificationManager"), 3);
}

TEST_F(InvitationAlerts, PassOnAMessageFromSomeoneElse) {
  rig.lists(
      {{200, Rig::notifications({Rig::notification("NUC3", Rig::session_a)})}});
  PushServer server{
      {R"({"dataType":"np:service:gamingLoungeGroups","to":{"onlineId":"player"},)"
       R"("body":{"extendedData":{"data":{"value":{"pushEventId":"1001",)"
       R"("groupId":"group-1","accountId":"222"}}}}})",
       R"({"dataType":"np:service:gamingLoungeGroups","from":{"onlineId":"player"},)"
       R"("body":{"extendedData":{"data":{"value":{"pushEventId":"101",)"
       R"("groupId":"group-1","threadId":"thread-1","messageUid":"m-1"}}}}})",
       R"({"dataType":"np:service:gamingLoungeGroups","from":{"onlineId":"Friend"},)"
       R"("body":{"extendedData":{"data":{"value":{"pushEventId":"101",)"
       R"("groupId":"group-2","threadId":"thread-2","messageUid":"m-2"}}}}})"}};
  Arrivals arrivals;
  rig.watch(server, arrivals, [&] { return arrivals.anything(); });
  EXPECT_EQ(arrivals.heard(), (std::vector<MessageAlert>{MessageAlert{
                                  "Friend", "group-2", "thread-2"}}));
  EXPECT_TRUE(arrivals.seen().empty());
  EXPECT_EQ(rig.account.http.count("userNotificationManager"), 1);
}

TEST_F(InvitationAlerts, AnnounceAPushedPartyInvitationOnce) {
  const auto before =
      Rig::notifications({Rig::notification("NUC3", Rig::session_a)});
  std::vector<Reply> replies(3, Reply{200, before});
  replies.push_back(
      {200, Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                                Rig::notification("NUC3", Rig::session_b)})});
  rig.lists(std::move(replies));
  PushServer server{{Rig::invitation_push("party-1"),
                     Rig::invitation_push("party-1"),
                     Rig::invitation_push(Rig::session_a)}};
  Arrivals arrivals;
  rig.watch(server, arrivals, [&] { return !arrivals.seen().empty(); });
  EXPECT_EQ(arrivals.invited(), (std::vector<PartyInvitationAlert>{
                                    PartyInvitationAlert{"Host", "party-1"}}));
  EXPECT_EQ(arrivals.seen(), Sessions{std::string{Rig::session_b}});
  EXPECT_EQ(rig.account.http.count("userNotificationManager"), 4);
}

TEST_F(InvitationAlerts, AnnounceAListedPartyInvitationAsAParty) {
  rig.lists(
      {{200, Rig::notifications({Rig::notification("NUC3", Rig::session_a)})},
       {200,
        Rig::notifications({Rig::notification("NUC3", Rig::session_a),
                            Rig::notification("NUC527", Rig::session_b)})}});
  PushServer server{
      {R"({"dataType":"psn:sessionManager:sys:v2:ps:invitations:created"})"}};
  Arrivals arrivals;
  rig.watch(server, arrivals, [&] { return !arrivals.invited().empty(); });
  EXPECT_EQ(arrivals.invited(),
            (std::vector<PartyInvitationAlert>{
                PartyInvitationAlert{"Friend", std::string{Rig::session_b}}}));
  EXPECT_TRUE(arrivals.seen().empty());
}

TEST_F(InvitationAlerts, StillAlertForAPartyListedBeforeTheWatch) {
  const auto listed =
      Rig::notifications({Rig::notification("NUC527", Rig::session_b, "Read")});
  rig.lists({{200, listed}, {200, listed}});
  PushServer server{{Rig::invitation_push(Rig::session_b),
                     Rig::invitation_push(Rig::session_b)}};
  Arrivals arrivals;
  rig.watch(server, arrivals, [&] {
    return !arrivals.invited().empty() &&
           rig.account.http.count("userNotificationManager") >= 3;
  });
  EXPECT_EQ(arrivals.invited(),
            (std::vector<PartyInvitationAlert>{
                PartyInvitationAlert{"Host", std::string{Rig::session_b}}}));
  EXPECT_TRUE(arrivals.seen().empty());
}

}  // namespace
}  // namespace consoles_test

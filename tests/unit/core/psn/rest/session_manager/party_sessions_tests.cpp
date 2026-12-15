#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/rest/session_manager/party_sessions.hpp"
#include "tests/support/enum_printing.hpp"
#include "tests/unit/core/psn/rest/rig.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace psn_test {
namespace {

using libchiaking::psn::party::PartyMember;
using libchiaking::psn::party::SessionMessage;
using libchiaking::psn::rest::BridgePublication;
using libchiaking::psn::rest::PartySessionBridge;
using libchiaking::psn::rest::PartySessions;
using Reply = RestRig::Reply;

class PartySessionsRest : public ::testing::Test {
 protected:
  static constexpr std::string_view base =
      "https://m.np.playstation.com/api/sessionManager/v2/partySessions";
  static constexpr std::string_view party = "party-1";
  static constexpr PartyMember me{
      .account_id = 1234567890123456789ULL,
      .platform = libchiaking::psn::party::party_platform_mobile_app};
  static constexpr PartyMember console{
      .account_id = 42,
      .platform = libchiaking::psn::party::party_platform_ps5};

  static auto bytes_of(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> result(text.size());
    std::memcpy(result.data(), text.data(), text.size());
    return result;
  }

  RestRig rig;
  PartySessions sessions{rig.http, RestRig::bearer()};
};

TEST_F(PartySessionsRest, JoinsWithVoiceAndMemberData) {
  rig.fake.on("POST", std::string{base} + "/party-1/members",
              {Reply{200, "{}"}});
  EXPECT_TRUE(sessions.join(party, "ctx-uuid", "WyIiXQ==", "en-GB"));
  ASSERT_EQ(rig.fake.seen.size(), 1U);
  const auto& sent = rig.fake.seen.at(0);
  EXPECT_EQ(
      sent.body,
      R"({"members":[{"accountId":"me","platform":"me","voiceChatActivated":true,)"
      R"("pushContexts":[{"contextId":"ctx-uuid"}],"customData4":"WyIiXQ=="}]})");
  EXPECT_EQ(sent.header("Authorization"),
            "Bearer " + std::string{RestRig::token});
  EXPECT_FALSE(sessions.join("bad/id", "ctx", "x", "en-GB"));
}

TEST_F(PartySessionsRest, StartsAnInviteOnlyPartyWithVoice) {
  rig.fake.on(
      "POST", std::string{base},
      {Reply{
           201,
           R"({"v2PartySessions":[{"sessionId":"new-party","createdTimestamp":"1",)"
           R"("members":[{"accountId":"1234567890123456789","onlineId":"player",)"
           R"("platform":"MOBILE_APP","deviceUniqueId":"d","joinOrder":1}],)"
           R"("bottiEnabled":false}]})"},
       Reply{201, R"({"v2PartySessions":[{"sessionId":"bad/id"}]})"},
       Reply{403, R"({"error":{"code":2281}})"}});
  const auto created = sessions.create("ctx-uuid", "WyIiXQ==", "en-US");
  ASSERT_TRUE(created);
  EXPECT_EQ(created->party_id, "new-party");
  ASSERT_EQ(rig.fake.seen.size(), 1U);
  const auto& sent = rig.fake.seen.at(0);
  EXPECT_EQ(sent.method, "POST");
  EXPECT_EQ(
      sent.body,
      R"({"v2PartySessions":[{"joinableUserType":"INVITE_ONLY","maxMembers":16,)"
      R"("members":[{"accountId":"me","customData4":"WyIiXQ==","platform":"me",)"
      R"("pushContexts":[{"contextId":"ctx-uuid"}],"voiceChatActivated":true}],)"
      R"("sessionName":"","sessionType":"ROOM","visibilityType":"INVITE_ONLY"}]})");
  EXPECT_EQ(sent.header("Content-Type"), "application/json; charset=utf-8");
  EXPECT_EQ(
      sent.header("X-PSN-SESSION-MANAGER-SET-PROFANITY-FILTER-LANGUAGE-CODE"),
      "en-US");
  EXPECT_EQ(sent.header("Authorization"),
            "Bearer " + std::string{RestRig::token});
  EXPECT_FALSE(sessions.create("ctx-uuid", "WyIiXQ==", "en-US"));
  EXPECT_FALSE(sessions.create("ctx-uuid", "WyIiXQ==", "en-US"));
  EXPECT_FALSE(sessions.create("", "WyIiXQ==", "en-US"));
  EXPECT_EQ(rig.fake.seen.size(), 3U);
}

TEST_F(PartySessionsRest, ReadsMembersAndBridge) {
  rig.fake.on("GET", std::string{base} + "?view=v3",
              {Reply{200, R"({"v2PartySessions":[
                {"sessionId":"other","members":[]},
                {"sessionId":"party-1","members":[
                  {"accountId":"42","platform":"PS5","onlineId":"host","voiceChatActivated":true,"customData4":"abc"},
                  {"accountId":1234567890123456789,"platform":"MOBILE_APP"},
                  {"accountId":"x","platform":"PS5"}],
                 "bridges":[{"bridgeId":"b-1","bridgeToken":"t-1"}]}]})"}});
  const auto snapshot = sessions.read(party, "en-GB");
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->members.size(), 2U);
  EXPECT_TRUE(snapshot->members[0].member == console);
  EXPECT_EQ(snapshot->members[0].online_id, "host");
  EXPECT_TRUE(snapshot->members[0].voice_chat);
  EXPECT_EQ(snapshot->members[0].custom_data4, "abc");
  EXPECT_TRUE(snapshot->members[1].member == me);
  EXPECT_FALSE(snapshot->members[1].voice_chat);
  ASSERT_TRUE(snapshot->bridge);
  EXPECT_EQ(snapshot->bridge->bridge_id, "b-1");
  EXPECT_EQ(snapshot->bridge->bridge_token, "t-1");
  EXPECT_EQ(rig.fake.seen.at(0).header("X-PSN-SESSION-MANAGER-SESSION-IDS"),
            "party-1");
}

TEST_F(PartySessionsRest, ReadsTheBridgeFromTheOlderView) {
  rig.fake.on("GET", std::string{base} + "?view=v3",
              {Reply{200, R"({"v2PartySessions":[{"sessionId":"party-1",
                "members":[{"accountId":"42","platform":"PS5"}],"bridges":[]}]})"}});
  rig.fake.on("GET", std::string{base} + "?view=v2",
              {Reply{200, R"({"v2PartySessions":[{"sessionId":"party-1",
                "bridges":[{"bridgeId":"b-1","bridgeToken":"t-1"}]}]})"}});
  const auto snapshot = sessions.read(party, "en-GB");
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->members.size(), 1U);
  EXPECT_TRUE(snapshot->members[0].member == console);
  ASSERT_TRUE(snapshot->bridge);
  EXPECT_EQ(snapshot->bridge->bridge_id, "b-1");
}

TEST_F(PartySessionsRest, ReadsNothingWhenThePartyIsGone) {
  rig.fake.on("GET", std::string{base} + "?view=v3",
              {Reply{200, R"({"v2PartySessions":[]})"}});
  EXPECT_FALSE(sessions.read(party, "en-GB"));
}

TEST_F(PartySessionsRest, PublishesBridgesAndNoticesARival) {
  rig.fake.on("POST", std::string{base} + "/party-1/bridges",
              {Reply{201, "{}"}, Reply{409, "{}"}, Reply{500, "{}"}});
  const PartySessionBridge bridge{.bridge_id = "b-2", .bridge_token = "t-2"};
  EXPECT_EQ(sessions.publish_bridge(party, bridge, "en-GB"),
            BridgePublication::published);
  EXPECT_EQ(rig.fake.seen.at(0).body,
            R"({"bridges":[{"bridgeId":"b-2","bridgeToken":"t-2"}]})");
  EXPECT_EQ(sessions.publish_bridge(party, bridge, "en-GB"),
            BridgePublication::taken);
  EXPECT_FALSE(sessions.publish_bridge(party, bridge, "en-GB"));
}

TEST_F(PartySessionsRest, TakesABridgeOffThePartyEvenWhenItIsAlreadyOff) {
  rig.fake.on("DELETE", std::string{base} + "/party-1/bridges/b-2",
              {Reply{204, ""}, Reply{404, "{}"}, Reply{500, "{}"}});
  EXPECT_TRUE(sessions.remove_bridge(party, "b-2", "en-GB"));
  ASSERT_EQ(rig.fake.seen.size(), 1U);
  EXPECT_TRUE(rig.fake.seen.at(0).body.empty());
  EXPECT_TRUE(sessions.remove_bridge(party, "b-2", "en-GB"));
  EXPECT_FALSE(sessions.remove_bridge(party, "b-2", "en-GB"));
  EXPECT_FALSE(sessions.remove_bridge(party, "bad/id", "en-GB"));
  EXPECT_FALSE(sessions.remove_bridge("bad/id", "b-2", "en-GB"));
  EXPECT_EQ(rig.fake.seen.size(), 3U);
}

TEST_F(PartySessionsRest, SendsAndReadsPackets) {
  rig.fake.on("POST", std::string{base} + "/party-1/customMessage",
              {Reply{204, ""}});
  const auto packet = SessionMessage::create(
      me, 3, SessionMessage::signalling_data_type, bytes_of("2/1/1\n{}"));
  ASSERT_TRUE(packet);
  const std::vector<PartyMember> to{console};
  EXPECT_TRUE(sessions.send_packet(party, to, *packet, "en-GB"));
  ASSERT_EQ(rig.fake.seen.size(), 1U);
  const auto& body = rig.fake.seen.at(0).body;
  EXPECT_TRUE(body.starts_with(
      R"({"channel":"miranda:12","payload":"ver=1.0, type=binary, body=)"));
  EXPECT_TRUE(body.ends_with(
      R"(","to":[{"accountId":"42","platform":"PS5"}],"withoutSequenceNumber":true})"));
  const auto start = body.find("ver=");
  const auto end = body.find('"', start);
  const auto payload = body.substr(start, end - start);
  const auto read = PartySessions::packet_of("miranda:12", payload);
  ASSERT_TRUE(read);
  EXPECT_TRUE(read->sender() == me);
  EXPECT_EQ(read->sequence(), 3U);
  EXPECT_FALSE(PartySessions::packet_of("other:12", payload));
  EXPECT_TRUE(PartySessions::packet_of("", payload));
  EXPECT_FALSE(
      PartySessions::packet_of("miranda:12", "ver=1.0, type=text, body=AA=="));
  EXPECT_FALSE(PartySessions::packet_of("miranda:12", "ver=1.0, type=binary"));
  EXPECT_FALSE(PartySessions::packet_of("miranda:12",
                                        "ver=1.0, type=binary, body=!!, x"));
  const std::vector<PartyMember> unknown{{.account_id = 1, .platform = 9}};
  EXPECT_FALSE(sessions.send_packet(party, unknown, *packet, "en-GB"));
  EXPECT_FALSE(sessions.send_packet(party, {}, *packet, "en-GB"));
}

TEST_F(PartySessionsRest, UpdatesAndLeaves) {
  rig.fake.on("PATCH", std::string{base} + "/party-1/members/me",
              {Reply{204, ""}});
  rig.fake.on("DELETE",
              std::string{base} + "/party-1/members/1234567890123456789",
              {Reply{204, ""}, Reply{404, "{}"}, Reply{500, "{}"}});
  EXPECT_TRUE(sessions.update_member(party, "Zm9v", "en-GB"));
  EXPECT_EQ(rig.fake.seen.at(0).body, R"({"customData4":"Zm9v"})");
  EXPECT_TRUE(sessions.leave(party, me.account_id, "en-GB"));
  EXPECT_TRUE(sessions.leave(party, me.account_id, "en-GB"));
  EXPECT_FALSE(sessions.leave(party, me.account_id, "en-GB"));
  EXPECT_FALSE(sessions.leave(party, 0, "en-GB"));
}

}  // namespace
}  // namespace psn_test

#include "src/core/psn/party/bridge_control.hpp"
#include "src/core/psn/party/division.hpp"
#include "src/core/psn/party/member_data.hpp"
#include "src/core/psn/party/session_message.hpp"
#include "src/core/psn/party/signalling.hpp"
#include "src/core/utils/text/base64.hpp"
#include "tests/support/enum_printing.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace psn_test {
namespace {

using namespace libchiaking::psn::party;
namespace base64 = libchiaking::text::base64;

class PartyCodecs : public ::testing::Test {
 protected:
  static constexpr PartyMember mobile{.account_id = 1234567890123456789ULL,
                                      .platform = party_platform_mobile_app};

  static auto bytes_of(std::string_view text) -> std::vector<std::byte> {
    std::vector<std::byte> result(text.size());
    std::memcpy(result.data(), text.data(), text.size());
    return result;
  }
};

TEST_F(PartyCodecs, WritesTheWorkedExample) {
  const std::string_view piece =
      "3/1/1\n{\"type\":\"start_reconnection\",\"retry_count\":0}";
  const auto message = SessionMessage::create(
      mobile, 0, SessionMessage::signalling_data_type, bytes_of(piece));
  ASSERT_TRUE(message);
  const auto written = message->bytes();
  EXPECT_EQ(written.size(), 95U);
  EXPECT_EQ(
      base64::encode(written, base64::Alphabet::standard),
      "AQAAAAAAAAABAAAAAAAAABWB6X30ECIRoYYBAAAAAAAAAAAAAAAAADMAAAAzLzEvMQp7In"
      "R5cGUiOiJzdGFydF9yZWNvbm5lY3Rpb24iLCJyZXRyeV9jb3VudCI6MH0=");
  const auto read = SessionMessage::read(written);
  ASSERT_TRUE(read);
  EXPECT_TRUE(read->sender() == mobile);
  EXPECT_EQ(read->sequence(), 0U);
  EXPECT_EQ(read->data_type(), SessionMessage::signalling_data_type);
  EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(read->data().data()),
                             read->data().size()),
            piece);
}

TEST_F(PartyCodecs, RefusesMalformedPackets) {
  const auto good =
      SessionMessage::create(mobile, 7, 1, bytes_of("1/1/1\n{}"))->bytes();
  EXPECT_EQ(SessionMessage::read(std::span{good}.first(10)).error(),
            SessionMessageRefusal::truncated);
  auto longer = good;
  longer.push_back(std::byte{0});
  EXPECT_EQ(SessionMessage::read(longer).error(),
            SessionMessageRefusal::truncated);
  auto channel = good;
  channel[0] = std::byte{2};
  EXPECT_EQ(SessionMessage::read(channel).error(),
            SessionMessageRefusal::channel_type);
  auto type = good;
  type[8] = std::byte{18};
  EXPECT_EQ(SessionMessage::read(type).error(),
            SessionMessageRefusal::data_type);
  auto sender = good;
  std::memset(sender.data() + 0x10, 0, 8);
  EXPECT_EQ(SessionMessage::read(sender).error(),
            SessionMessageRefusal::sender);
  EXPECT_EQ(SessionMessage::create(mobile, 0, 1, {}).error(),
            SessionMessageRefusal::data_size);
  const std::vector<std::byte> huge(SessionMessage::most_data + 1);
  EXPECT_EQ(SessionMessage::create(mobile, 0, 1, huge).error(),
            SessionMessageRefusal::data_size);
  EXPECT_EQ(SessionMessage::create({}, 0, 1, bytes_of("x")).error(),
            SessionMessageRefusal::sender);
}

TEST_F(PartyCodecs, SplitsAndJoinsMessages) {
  const auto single = Division::split(DivisionType::topology, "{}");
  ASSERT_TRUE(single);
  ASSERT_EQ(single->size(), 1U);
  EXPECT_EQ(single->front(), "3/1/1\n{}");
  const std::string long_text(9000, 'a');
  const auto pieces =
      Division::split(DivisionType::bridge_signalling, long_text);
  ASSERT_TRUE(pieces);
  ASSERT_EQ(pieces->size(), 3U);
  for (const auto& piece : *pieces) {
    EXPECT_LE(piece.size(), Division::most_piece_bytes);
    EXPECT_TRUE(piece.starts_with("2/"));
  }
  Division division;
  EXPECT_FALSE(division.join((*pieces)[2]));
  EXPECT_FALSE(division.join((*pieces)[0]));
  const auto whole = division.join((*pieces)[1]);
  ASSERT_TRUE(whole);
  EXPECT_EQ(whole->type, DivisionType::bridge_signalling);
  EXPECT_EQ(whole->text, long_text);
  EXPECT_FALSE(Division::split(DivisionType::topology, ""));
  EXPECT_FALSE(division.join("4/1/1\n{}"));
  EXPECT_FALSE(division.join("1/0/1\n{}"));
  EXPECT_FALSE(division.join("1/2/1\n{}"));
  EXPECT_FALSE(division.join("1/1/1{}"));
  EXPECT_FALSE(division.join("1/x/1\n{}"));
  const auto again = division.join("1/1/1\n{\"type\":\"offer\"}");
  ASSERT_TRUE(again);
  EXPECT_EQ(again->type, DivisionType::peer_signalling);
}

TEST_F(PartyCodecs, EncodesMemberData) {
  const MemberData joining{};
  const auto encoded = joining.encoded();
  ASSERT_TRUE(encoded);
  std::vector<std::byte> decoded(256);
  const auto size =
      base64::decode_into(*encoded, decoded, base64::Alphabet::standard);
  ASSERT_TRUE(size);
  EXPECT_EQ(
      std::string_view(reinterpret_cast<const char*>(decoded.data()), *size),
      R"(["","","1","0","6.2.0","0","0","0","",""])");
  EXPECT_TRUE(MemberData::read(*encoded) == joining);

  MemberData seated{
      .microphone_muted = true,
      .bridge_seat = BridgeSeat{.bridge_id = "b-1", .peer_id = "p-2"}};
  const auto reread = MemberData::read(*seated.encoded());
  ASSERT_TRUE(reread);
  EXPECT_TRUE(*reread == seated);
}

TEST_F(PartyCodecs, ReadsOtherMembers) {
  const auto ps5 = MemberData::read(base64::encode(
      bytes_of(R"(["","","1","0","6.1.4","1","0","0","bridge\npeer",""])"),
      base64::Alphabet::standard));
  ASSERT_TRUE(ps5);
  EXPECT_TRUE(ps5->talking);
  EXPECT_FALSE(ps5->bridge_only);
  EXPECT_TRUE(ps5->microphone_muted);
  EXPECT_TRUE((ps5->version == PartyVersion{6, 1, 4}));
  ASSERT_TRUE(ps5->bridge_seat);
  EXPECT_TRUE((*ps5->bridge_seat ==
               BridgeSeat{.bridge_id = "bridge", .peer_id = "peer"}));
  const auto short_array = MemberData::read(
      base64::encode(bytes_of(R"(["","","0"])"), base64::Alphabet::standard));
  ASSERT_TRUE(short_array);
  EXPECT_FALSE(short_array->talking);
  EXPECT_FALSE(short_array->version);
  const auto odd = MemberData::read(
      base64::encode(bytes_of(R"(["","","1","1","six","0","0","0","only",""])"),
                     base64::Alphabet::standard));
  ASSERT_TRUE(odd);
  EXPECT_FALSE(odd->version);
  EXPECT_FALSE(odd->bridge_seat);
  EXPECT_EQ(MemberData::read("not base64!").error(),
            MemberDataRefusal::encoding);
  EXPECT_EQ(MemberData::read(base64::encode(bytes_of(R"({"a":1})"),
                                            base64::Alphabet::standard))
                .error(),
            MemberDataRefusal::shape);
}

TEST_F(PartyCodecs, WritesBridgeRequests) {
  BridgeControl control;
  const auto floor = control.floor_control();
  EXPECT_EQ(floor.id, 1);
  EXPECT_EQ(
      floor.text,
      R"({"category":"request","type":"setFloorControlParameters","id":1,)"
      R"("payload":{"algorithm":"sieVadAudioLevelBased01","parameters":{"maxAudioStreams":8}}})");
  const auto capability = control.receiving_capability();
  EXPECT_EQ(capability.id, 2);
  EXPECT_NE(
      capability.text.find(
          R"("receivingCapability":{"audio":{"opus":[{"codec":"CELT","bitrate":40}]}})"),
      std::string::npos);
  EXPECT_TRUE(
      control.all_muted(false).text.ends_with(R"("payload":{"muted":false}})"));
  const std::vector<std::string> peers{"p-1", "p-2"};
  const auto exchange = control.exchange_with(peers);
  EXPECT_EQ(exchange.id, 4);
  EXPECT_TRUE(exchange.text.ends_with(
      R"("payload":{"mediaSubscriptionPeers":["p-1","p-2"],"mediaPublishmentPeers":["p-1","p-2"]}})"));
}

TEST_F(PartyCodecs, ReadsBridgeMessages) {
  const auto ok = BridgeControl::read(
      R"({"category":"response","type":"setReceivingCapability","id":2,"payload":{}})");
  ASSERT_TRUE(ok);
  EXPECT_EQ(std::get<BridgeReply>(*ok).id, 2);
  EXPECT_TRUE(std::get<BridgeReply>(*ok).accepted);
  const auto refused = BridgeControl::read(
      R"({"category":"response","error":{"id":3,"code":"x1","message":"no"}})");
  ASSERT_TRUE(refused);
  EXPECT_FALSE(std::get<BridgeReply>(*refused).accepted);
  EXPECT_EQ(std::get<BridgeReply>(*refused).id, 3);
  EXPECT_EQ(std::get<BridgeReply>(*refused).code, "x1");
  const auto event = BridgeControl::read(
      R"({"category":"event","type":"peerCreated","payload":{"peerId":"p"}})");
  ASSERT_TRUE(event);
  EXPECT_EQ(std::get<BridgeEvent>(*event).type, "peerCreated");
  const auto deleted = BridgeControl::read(
      R"({"category":"event","type":"peerDeleted","payload":{"peer":{"peerId":"p-ps5"}}})");
  ASSERT_TRUE(deleted);
  EXPECT_EQ(std::get<BridgeEvent>(*deleted).peer_id, "p-ps5");
  const auto channel_gone = BridgeControl::read(
      R"({"category":"event","type":"dataChannelDeleted","payload":{"peer":)"
      R"({"peerId":"p-ps5","dataChannelLabels":["p-me_0"]}}})");
  ASSERT_TRUE(channel_gone);
  EXPECT_EQ(std::get<BridgeEvent>(*channel_gone).peer_id, "p-ps5");
  EXPECT_TRUE(std::get<BridgeEvent>(*event).peer_id.empty());
  EXPECT_FALSE(BridgeControl::read("hello"));
  EXPECT_FALSE(
      BridgeControl::read(R"({"category":"request","type":"x","id":1})"));
  const auto bare =
      BridgeControl::read(R"({"type":"offerUpdated","payload":{}})");
  ASSERT_TRUE(bare);
  EXPECT_EQ(std::get<BridgeEvent>(*bare).type, "offerUpdated");
  EXPECT_FALSE(std::get<BridgeEvent>(*bare).offer);
  const auto updated = BridgeControl::read(
      R"({"type":"offerUpdated","payload":{"offer":{"sdp":"v=0","mids":[{"mid":"4","peerId":"p"}]}}})");
  ASSERT_TRUE(updated);
  ASSERT_TRUE(std::get<BridgeEvent>(*updated).offer);
  const auto& offer = *std::get<BridgeEvent>(*updated).offer;
  EXPECT_EQ(offer.sdp, "v=0");
  ASSERT_EQ(offer.lines.size(), 1U);
  EXPECT_EQ(offer.lines[0].peer_id, "p");
}

TEST_F(PartyCodecs, WritesAndReadsSignalling) {
  std::array<std::byte, Signalling::peer_id_bytes> random{};
  random[0] = std::byte{0xAB};
  const auto peer = Signalling::peer_id(random);
  EXPECT_EQ(peer.size(), 64U);
  EXPECT_TRUE(peer.starts_with("AB00"));
  Signalling signalling;
  const auto table = signalling.user_table(
      peer, "bp-1", mobile,
      MediaRecord{.mid = "0", .media_identifier = "t_CELT/40"});
  EXPECT_EQ(
      table,
      R"({"type":"user_table_updated","global_seq_num":1,"peer":{"peer_id":")" +
          peer +
          R"(","bridge_peer_id":"bp-1","miranda_signaling_version":2,)"
          R"("users":[{"account_id":"1234567890123456789","platform":100001}],)"
          R"("medias":[{"user":{"account_id":"1234567890123456789","platform":100001},)"
          R"("media_records":[{"mid":"0","media_identifier":"t_CELT/40"}],)"
          R"("msids":[")" +
          peer + R"("]}]}})");
  const auto bare = signalling.user_table(peer, "", mobile, std::nullopt);
  EXPECT_EQ(bare.find("bridge_peer_id"), std::string::npos);
  EXPECT_EQ(bare.find("medias"), std::string::npos);
  EXPECT_NE(bare.find(R"("global_seq_num":2)"), std::string::npos);
  EXPECT_EQ(
      signalling.bridge_fallback(3),
      R"({"type":"bridge_fallback","global_seq_num":3,"retry_count":3,"p2p_error_code":-2123525106})");

  const auto read = Signalling::read(table);
  ASSERT_TRUE(read);
  const auto& user_table = std::get<UserTable>(*read);
  EXPECT_EQ(user_table.peer_id, peer);
  EXPECT_EQ(user_table.bridge_peer_id, "bp-1");
  EXPECT_EQ(user_table.signalling_version, 2);
  ASSERT_EQ(user_table.users.size(), 1U);
  EXPECT_TRUE(user_table.users[0] == mobile);
  const auto fallback = Signalling::read(
      R"({"type":"bridge_fallback","global_seq_num":9,"retry_count":2,"p2p_error_code":-1})");
  ASSERT_TRUE(fallback);
  EXPECT_EQ(std::get<BridgeFallback>(*fallback).retry_count, 2);
  const auto again =
      Signalling::read(R"({"type":"start_reconnection","retry_count":1})");
  ASSERT_TRUE(again);
  EXPECT_EQ(std::get<StartReconnection>(*again).retry_count, 1);
  EXPECT_FALSE(Signalling::read(R"({"type":"offer","sdp":"x"})"));
  EXPECT_FALSE(Signalling::read(R"({"type":"user_table_updated","peer":{}})"));
  EXPECT_FALSE(Signalling::read("not json"));
}

TEST_F(PartyCodecs, WritesAndReadsDirectOffers) {
  Signalling signalling;
  const PartyMember other{.account_id = 42,
                          .platform = party_platform_mobile_app};
  const auto offer =
      signalling.sdp_exchange(SdpKind::offer, mobile, other, "v=0\r\ns=-\r\n");
  EXPECT_EQ(
      offer,
      R"({"from":{"account_id":"1234567890123456789","platform":100001},)"
      R"("global_seq_num":1,)"
      R"("medias":[{"user":{"account_id":"1234567890123456789","platform":100001},)"
      R"("media_records":[{"mid":"0","media_identifier":"voice_chat"}],"msids":["0"]}],)"
      R"("sdp":"v=0\r\ns=-\r\n","sdp_sequence_number":"1",)"
      R"("to":{"account_id":"42","platform":100001},"type":"offer",)"
      R"("users":[{"account_id":"1234567890123456789","platform":100001}]})");
  const auto read = Signalling::read(offer);
  ASSERT_TRUE(read);
  const auto& exchange = std::get<SdpExchange>(*read);
  EXPECT_EQ(exchange.kind, SdpKind::offer);
  EXPECT_EQ(exchange.sdp, "v=0\r\ns=-\r\n");
  EXPECT_TRUE(exchange.from == mobile);
  const auto answer = Signalling::read(
      signalling.sdp_exchange(SdpKind::answer, other, mobile, "v=0\r\n"));
  ASSERT_TRUE(answer);
  EXPECT_EQ(std::get<SdpExchange>(*answer).kind, SdpKind::answer);
  EXPECT_NE(signalling.bridge_fallback(0, Signalling::unanswered_offer_code)
                .find(R"("p2p_error_code":-2123525363)"),
            std::string::npos);
}

}  // namespace
}  // namespace psn_test

#include "src/core/psn/party/member_channels.hpp"
#include "src/core/psn/party/signalling.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <variant>

namespace psn_test {
namespace {

using namespace libchiaking::psn::party;

TEST(MemberChannels, NamesEachLaneAfterItsOwner) {
  EXPECT_EQ(MemberChannels::label("p-ps5", ChannelLane::greeting), "p-ps5_0");
  EXPECT_EQ(MemberChannels::label("0000000700410080cdcd", ChannelLane::rudp),
            "0000000700410080cdcd_1");
  EXPECT_EQ(MemberChannels::lane_of("p-ps5_0"), ChannelLane::greeting);
  EXPECT_EQ(MemberChannels::lane_of("0000000700410080cdcd_1"),
            ChannelLane::rudp);
  EXPECT_FALSE(MemberChannels::lane_of(MemberChannels::control_label));
  EXPECT_FALSE(MemberChannels::lane_of("bridge"));
  EXPECT_EQ(MemberChannels::hello, "hello");
}

TEST(MemberChannels, PairsAnAnnouncedChannelWithTheMembersSeat) {
  const auto paired = MemberChannels::paired(
      BridgeDataChannel{.peer_id = "p-ps5",
                        .stream = 4,
                        .label = "p-me_1",
                        .channel_type = MemberChannels::rudp_type},
      "p-me");
  ASSERT_TRUE(paired);
  EXPECT_EQ(*paired, "p-ps5_1");
  EXPECT_FALSE(MemberChannels::paired(
      BridgeDataChannel{.peer_id = "p-ps5", .label = "p-other_1"}, "p-me"));
  EXPECT_FALSE(MemberChannels::paired(
      BridgeDataChannel{.peer_id = "p-ps5", .label = "p-me0"}, "p-me"));
}

TEST(MemberChannels, DeliversAsTheChannelTypeAsks) {
  EXPECT_EQ(MemberChannels::delivery(MemberChannels::greeting_type, 0),
            (ChannelDelivery{.ordered = true, .retransmits = 0}));
  EXPECT_EQ(MemberChannels::delivery(MemberChannels::rudp_type, 0),
            (ChannelDelivery{.ordered = false, .retransmits = 0}));
  EXPECT_EQ(MemberChannels::delivery(0x00, 7), ChannelDelivery{});
  EXPECT_EQ(MemberChannels::delivery(0x82, 250),
            (ChannelDelivery{.ordered = false}));
}

constexpr std::string_view answer_sdp =
    "v=0\r\n"
    "o=- 5421527421518806826 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=group:BUNDLE 0 1\r\n"
    "a=extmap-allow-mixed\r\n"
    "a=msid-semantic: WMS\r\n"
    "m=audio 65069 UDP/TLS/RTP/SAVPF 96 63 106 105 13 110 113\r\n"
    "c=IN IP4 203.0.113.7\r\n"
    "a=rtcp:9 IN IP4 0.0.0.0\r\n"
    "a=candidate:2805279752 1 udp 2122260223 192.0.2.14 65069 typ host "
    "generation 0 network-id 1 network-cost 10\r\n"
    "a=candidate:2609076330 1 udp 2122197247 2001:db8::1 64565 typ host "
    "generation 0 network-id 2 network-cost 50\r\n"
    "a=candidate:142593334 1 udp 1686052607 203.0.113.7 65069 typ srflx raddr "
    "192.0.2.14 rport 65069 generation 0 network-id 1 network-cost 10\r\n"
    "a=ice-ufrag:NHQ1\r\n"
    "a=ice-pwd:synthetic-password-2222\r\n"
    "a=ice-options:trickle\r\n"
    "a=fingerprint:sha-256 C1:E7:2A:07:4F:4A:48:35:76:C0:30:FF:B2:76:0F:A0:98:"
    "D3:C3:79:EA:80:DA:AA:6F:EB:DC:13:AC:EC:01:4A\r\n"
    "a=setup:active\r\n"
    "a=mid:0\r\n"
    "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level\r\n"
    "a=sendrecv\r\n"
    "a=msid:- A9286F00-1190-4CBA-9007-2F5CC7C92881_1_CELT/40\r\n"
    "a=rtcp-mux\r\n"
    "a=rtpmap:96 opus/16000/2\r\n"
    "a=fmtp:96 minptime=10;stereo=0;useinbandfec=1\r\n"
    "a=ptime:40\r\n"
    "a=ssrc:2306843161 cname:7bnAZl32GkUho8vu\r\n"
    "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=setup:active\r\n"
    "a=mid:1\r\n"
    "a=sctp-port:5000\r\n"
    "a=max-message-size:262144\r\n";

auto json_escaped(std::string_view text) -> std::string {
  std::string escaped;
  for (const char c : text) {
    if (c == '\r') {
      escaped += "\\r";
    } else if (c == '\n') {
      escaped += "\\n";
    } else {
      escaped += c;
    }
  }
  return escaped;
}

TEST(PartySignalling, ReadsAMembersDirectAnswer) {
  const auto message =
      R"({"from":{"account_id":"2222222222222222222","platform":100001},)"
      R"("global_seq_num":87,"medias":[{"media_records":[{"media_identifier":)"
      R"("voice_chat","mid":"0"}],"msids":["0"],"user":{"account_id":)"
      R"("2222222222222222222","platform":100001}}],"sdp":")" +
      json_escaped(answer_sdp) +
      R"(","sdp_sequence_number":"1","to":{"account_id":"1111111111111111111",)"
      R"("platform":100001},"type":"answer","users":[{"account_id":)"
      R"("2222222222222222222","platform":100001}]})";
  const auto read = Signalling::read(message);
  ASSERT_TRUE(read);
  const auto* answer = std::get_if<SdpExchange>(&*read);
  ASSERT_NE(answer, nullptr);
  EXPECT_EQ(answer->kind, SdpKind::answer);
  EXPECT_EQ(answer->sdp, answer_sdp);
  EXPECT_TRUE((answer->from == PartyMember{.account_id = 2222222222222222222ULL,
                                           .platform = 100001}));
}

}  // namespace
}  // namespace psn_test

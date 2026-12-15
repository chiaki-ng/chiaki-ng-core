#include "src/core/psn/party/party_sdp.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace psn_test {
namespace {

using libchiaking::psn::party::PartySdp;

constexpr std::string_view fingerprint =
    "a=fingerprint:sha-256 "
    "EE:18:46:61:06:06:86:48:B8:5C:6C:5B:01:BE:E9:65:2A:28:B7:98:2A:D5:72:D9:"
    "1B:C0:0F:20:87:E8:40:CA";

auto joined(std::initializer_list<std::string_view> lines) -> std::string {
  std::string text;
  for (const auto line : lines) {
    text += line;
    text += "\r\n";
  }
  return text;
}

TEST(PartySdp, LaysOutABridgeAnswerTheWayTheBridgeReadsIt) {
  const std::string fingerprint_line{fingerprint};
  const auto answer = joined(
      {"v=0",
       "o=rtc 382147106 0 IN IP4 127.0.0.1",
       "s=-",
       "t=0 0",
       "a=group:BUNDLE 0 1 2",
       "a=group:LS 0 2",
       "a=msid-semantic:WMS *",
       "a=ice-options:ice2 trickle",
       fingerprint_line,
       "m=audio 56569 UDP/TLS/RTP/SAVPF 111",
       "c=IN IP4 203.0.113.7",
       "a=mid:0",
       "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level",
       "a=extmap:2 "
       "urn:uuid:84a86fab-a84f-4d61-b376-2ee79d2b67d2#sie:rtp-hdrext:"
       "rtp-payload-signature",
       "a=sendonly",
       "a=ptime:40",
       "a=ssrc:3703535312 cname:C2DF",
       "a=ssrc:3703535312 msid:C2DF C2DF_1234567890123456789_CELT/40",
       "a=msid:C2DF C2DF_1234567890123456789_CELT/40",
       "a=rtcp-mux",
       "a=rtpmap:111 opus/16000/2",
       "a=rtcp-fb:111 nack",
       "a=fmtp:111 minptime=10;stereo=0;useinbandfec=1",
       "a=setup:active",
       "a=ice-ufrag:3en8",
       "a=ice-pwd:synthetic-password-0000",
       "a=candidate:1 1 UDP 2122317823 192.0.2.20 56569 typ host",
       "a=candidate:2 1 UDP 1686109951 203.0.113.7 56569 typ srflx raddr "
       "0.0.0.0 rport 0",
       "a=end-of-candidates",
       "m=application 9 DTLS/SCTP 5000",
       "c=IN IP4 203.0.113.7",
       "a=mid:1",
       "a=sendrecv",
       "a=sctpmap:5000 webrtc-datachannel 1024",
       "a=setup:active",
       "a=ice-ufrag:3en8",
       "a=ice-pwd:synthetic-password-0000",
       "m=audio 56569 UDP/TLS/RTP/SAVPF 111",
       "c=IN IP4 203.0.113.7",
       "a=mid:2",
       "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level",
       "a=recvonly",
       "a=ptime:40",
       "a=rtcp-mux",
       "a=rtpmap:111 opus/16000/2",
       "a=fmtp:111 minptime=10;stereo=0;useinbandfec=1",
       "a=setup:active",
       "a=ice-ufrag:3en8",
       "a=ice-pwd:synthetic-password-0000"});
  EXPECT_EQ(
      PartySdp::laid_out(answer),
      joined({"v=0",
              "o=rtc 382147106 0 IN IP4 127.0.0.1",
              "s=-",
              "t=0 0",
              "a=group:BUNDLE 0 1 2",
              "a=extmap-allow-mixed",
              "a=msid-semantic: WMS",
              "m=audio 56569 UDP/TLS/RTP/SAVPF 111",
              "c=IN IP4 203.0.113.7",
              "a=rtcp:9 IN IP4 0.0.0.0",
              "a=candidate:1 1 UDP 2122317823 192.0.2.20 56569 typ host",
              "a=candidate:2 1 UDP 1686109951 203.0.113.7 56569 typ srflx "
              "raddr 192.0.2.20 rport 56569",
              "a=ice-ufrag:3en8",
              "a=ice-pwd:synthetic-password-0000",
              "a=ice-options:trickle",
              fingerprint_line,
              "a=setup:active",
              "a=mid:0",
              "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level",
              "a=extmap:2 urn:uuid:84a86fab-a84f-4d61-b376-2ee79d2b67d2#sie:"
              "rtp-hdrext:rtp-payload-signature",
              "a=sendonly",
              "a=ptime:40",
              "a=ssrc:3703535312 cname:C2DF",
              "a=msid:C2DF C2DF_1234567890123456789_CELT/40",
              "a=rtcp-mux",
              "a=rtpmap:111 opus/16000/2",
              "a=fmtp:111 minptime=10;stereo=0;useinbandfec=1",
              "m=application 9 DTLS/SCTP 5000",
              "c=IN IP4 0.0.0.0",
              "a=ice-ufrag:3en8",
              "a=ice-pwd:synthetic-password-0000",
              "a=ice-options:trickle",
              fingerprint_line,
              "a=setup:active",
              "a=mid:1",
              "a=sctpmap:5000 webrtc-datachannel 1024",
              "m=audio 9 UDP/TLS/RTP/SAVPF 111",
              "c=IN IP4 0.0.0.0",
              "a=rtcp:9 IN IP4 0.0.0.0",
              "a=ice-ufrag:3en8",
              "a=ice-pwd:synthetic-password-0000",
              "a=ice-options:trickle",
              fingerprint_line,
              "a=setup:active",
              "a=mid:2",
              "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level",
              "a=recvonly",
              "a=ptime:40",
              "a=rtcp-mux",
              "a=rtpmap:111 opus/16000/2",
              "a=fmtp:111 minptime=10;stereo=0;useinbandfec=1"}));
}

TEST(PartySdp, LaysOutADirectOfferWithItsCandidatesOnTheFirstSection) {
  const std::string fingerprint_line{fingerprint};
  const std::string offer =
      "v=0\n"
      "o=rtc 99 0 IN IP4 127.0.0.1\n"
      "s=-\n"
      "t=0 0\n"
      "a=group:BUNDLE 0 1\n"
      "a=group:LS 0\n"
      "a=msid-semantic:WMS *\n"
      "a=ice-options:ice2 trickle\n" +
      fingerprint_line +
      "\n"
      "m=audio 9 UDP/TLS/RTP/SAVPF 96\n"
      "c=IN IP4 0.0.0.0\n"
      "a=mid:0\n"
      "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level\n"
      "a=sendrecv\n"
      "a=ssrc:77 cname:ABAB\n"
      "a=ssrc:77 msid:ABAB ABAB_1_CELT/40\n"
      "a=msid:ABAB ABAB_1_CELT/40\n"
      "a=rtcp-mux\n"
      "a=rtpmap:96 opus/16000/2\n"
      "a=fmtp:96 minptime=10;stereo=0;useinbandfec=1\n"
      "a=setup:actpass\n"
      "a=ice-ufrag:Ab12\n"
      "a=ice-pwd:synthetic-password-1111\n"
      "a=candidate:1 1 UDP 2122317823 fd00::20 50000 typ host\n"
      "a=candidate:2 1 UDP 2122317567 192.0.2.20 50001 typ host\n"
      "a=candidate:2 1 UDP 2122317567 192.0.2.20 50001 typ host\n"
      "a=end-of-candidates\n"
      "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\n"
      "c=IN IP4 0.0.0.0\n"
      "a=mid:1\n"
      "a=sendrecv\n"
      "a=sctp-port:5000\n"
      "a=max-message-size:262144\n"
      "a=setup:actpass\n"
      "a=ice-ufrag:Ab12\n"
      "a=ice-pwd:synthetic-password-1111\n";
  EXPECT_EQ(PartySdp::laid_out(offer),
            joined({"v=0",
                    "o=rtc 99 0 IN IP4 127.0.0.1",
                    "s=-",
                    "t=0 0",
                    "a=group:BUNDLE 0 1",
                    "a=extmap-allow-mixed",
                    "a=msid-semantic: WMS",
                    "m=audio 50001 UDP/TLS/RTP/SAVPF 96",
                    "c=IN IP4 192.0.2.20",
                    "a=rtcp:9 IN IP4 0.0.0.0",
                    "a=candidate:1 1 UDP 2122317823 fd00::20 50000 typ host",
                    "a=candidate:2 1 UDP 2122317567 192.0.2.20 50001 typ host",
                    "a=ice-ufrag:Ab12",
                    "a=ice-pwd:synthetic-password-1111",
                    "a=ice-options:trickle",
                    fingerprint_line,
                    "a=setup:actpass",
                    "a=mid:0",
                    "a=extmap:1 urn:ietf:params:rtp-hdrext:ssrc-audio-level",
                    "a=sendrecv",
                    "a=ssrc:77 cname:ABAB",
                    "a=msid:ABAB ABAB_1_CELT/40",
                    "a=rtcp-mux",
                    "a=rtpmap:96 opus/16000/2",
                    "a=fmtp:96 minptime=10;stereo=0;useinbandfec=1",
                    "m=application 9 UDP/DTLS/SCTP webrtc-datachannel",
                    "c=IN IP4 0.0.0.0",
                    "a=ice-ufrag:Ab12",
                    "a=ice-pwd:synthetic-password-1111",
                    "a=ice-options:trickle",
                    fingerprint_line,
                    "a=setup:actpass",
                    "a=mid:1",
                    "a=sctp-port:5000",
                    "a=max-message-size:262144"}));
}

TEST(PartySdp, KeepsADescriptionWithoutCandidatesOnTheDiscardAddress) {
  EXPECT_EQ(
      PartySdp::laid_out("v=0\r\nm=audio 9 RTP/AVP 0\r\na=mid:0\r\n"),
      joined({"v=0", "m=audio 9 RTP/AVP 0", "c=IN IP4 0.0.0.0",
              "a=rtcp:9 IN IP4 0.0.0.0", "a=ice-options:trickle", "a=mid:0"}));
  EXPECT_EQ(PartySdp::laid_out("v=0\r\nm=x\r\na=mid:0\r\n"),
            joined({"v=0", "m=x", "a=mid:0"}));
}

TEST(PartySdp, HoldsBackABridgeOffersCandidates) {
  const auto held = PartySdp::held(
      "v=0\r\n"
      "m=audio 10000 UDP/TLS/RTP/SAVPF 111\r\n"
      "a=candidate:1 1 udp 2130706431 198.51.100.4 10000 typ host\r\n"
      "a=candidate:1 1 udp 2130706431 198.51.100.4 10000 typ host\n"
      "a=candidate:2 1 tcp 1694498815 198.51.100.4 443 typ host\r\n"
      "a=end-of-candidates\r\n"
      "a=mid:0\n"
      "a=rtcp-mux");
  EXPECT_EQ(held.sdp,
            "v=0\r\n"
            "m=audio 10000 UDP/TLS/RTP/SAVPF 111\r\n"
            "a=mid:0\n"
            "a=rtcp-mux");
  ASSERT_EQ(held.candidates.size(), 2U);
  EXPECT_EQ(held.candidates[0],
            "a=candidate:1 1 udp 2130706431 198.51.100.4 10000 typ host");
  EXPECT_EQ(held.candidates[1],
            "a=candidate:2 1 tcp 1694498815 198.51.100.4 443 typ host");
}

}  // namespace
}  // namespace psn_test

#include "src/core/psn/rest/rtc_bridge/rtc_bridge.hpp"
#include "tests/support/enum_printing.hpp"
#include "tests/unit/core/psn/rest/rig.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace psn_test {
namespace {

using libchiaking::psn::rest::CreatedBridge;
using libchiaking::psn::rest::RtcBridge;
using Reply = RestRig::Reply;

class RtcBridgeRest : public ::testing::Test {
 protected:
  static constexpr std::string_view asm_url =
      "https://asm.np.community.playstation.net/asm/v1/apps/me/baseUrls/"
      "rtcBridge";
  static constexpr std::string_view base =
      "https://rtc.example.playstation.net/api/rtcBridge";

  const CreatedBridge bridge{.bridge_id = "b-1",
                             .bridge_token = "secret-bridge"};
  RestRig rig;
  RtcBridge rtc{rig.http, RestRig::bearer()};
};

TEST_F(RtcBridgeRest, FindsTheBaseUrl) {
  rig.fake.on(
      "GET", std::string{asm_url},
      {Reply{200,
             R"({"url":"https://rtc.example.playstation.net/api/rtcBridge/"})"},
       Reply{200, R"({"url":"http://plain"})"}, Reply{200, "{}"}});
  const auto found = rtc.base_url();
  ASSERT_TRUE(found);
  EXPECT_EQ(*found, base);
  EXPECT_FALSE(rtc.base_url());
  EXPECT_FALSE(rtc.base_url());
}

TEST_F(RtcBridgeRest, CreatesABridge) {
  rig.fake.on(
      "POST", std::string{base} + "/v1/bridges",
      {Reply{
           201,
           R"({"bridge":{"bridgeId":"b-9","bridgeToken":"tok","bridgeHostingType":"x"}})"},
       Reply{201, R"({"bridge":{}})"}});
  const auto created = rtc.create(base);
  ASSERT_TRUE(created);
  EXPECT_EQ(created->bridge_id, "b-9");
  EXPECT_EQ(created->bridge_token, "tok");
  const auto& sent = rig.fake.seen.at(0);
  EXPECT_EQ(sent.body, "{}");
  EXPECT_EQ(sent.header("X-PSN-RTC-TITLE-ID"), "METROPOL_IOS");
  EXPECT_EQ(sent.header("charsets"), "UTF-8");
  EXPECT_TRUE(sent.header("X-PSN-BRIDGE-TOKEN").empty());
  EXPECT_FALSE(rtc.create(base));
}

TEST_F(RtcBridgeRest, TakesASeatAndRenewsItsOffer) {
  rig.fake.on(
      "POST",
      std::string{base} +
          "/v1/bridges/b-1/peers?allow_duid_duplication=true&g=2",
      {Reply{
           200,
           R"({"peer":{"peerId":"p-2","bridgeHostingType":"x","offer":{"sdp":"v=0\r\n",)"
           R"("mids":[{"mid":"0","peerId":"p-2","upstream":{"audio":{}}},{"mid":"1","peerId":"p-9"}]}}})"},
       Reply{200, R"({"peer":{"peerId":"p-3","offer":"v=0"}})"}});
  const auto seat = rtc.take_seat(base, bridge);
  ASSERT_TRUE(seat);
  EXPECT_EQ(seat->peer_id, "p-2");
  EXPECT_EQ(seat->offer.sdp, "v=0\r\n");
  ASSERT_EQ(seat->offer.lines.size(), 2U);
  EXPECT_EQ(seat->offer.lines[1].mid, "1");
  EXPECT_EQ(seat->offer.lines[1].peer_id, "p-9");
  const auto& sent = rig.fake.seen.at(0);
  EXPECT_EQ(sent.header("X-PSN-BRIDGE-TOKEN"), "secret-bridge");
  EXPECT_NE(sent.body.find(R"("codec":"CELT","bitrate":40,"channels":1)"),
            std::string::npos);
  EXPECT_FALSE(rtc.take_seat(base, bridge));
  EXPECT_FALSE(rtc.take_seat(base, CreatedBridge{.bridge_id = "a/b"}));

  rig.fake.on(
      "POST", std::string{base} + "/v1/bridges/b-1/peers/p-2/offer",
      {Reply{200,
             R"({"offer":{"sdp":"v=1","mids":[{"mid":"3","peerId":"p-4"}]}})"},
       Reply{200, "{}"}});
  const auto renewed = rtc.renew_offer(base, bridge, "p-2");
  ASSERT_TRUE(renewed);
  EXPECT_EQ(renewed->sdp, "v=1");
  EXPECT_EQ(renewed->lines.size(), 1U);
  EXPECT_TRUE(rig.fake.seen.back().header("X-PSN-BRIDGE-TOKEN").empty());
  EXPECT_FALSE(rtc.renew_offer(base, bridge, "p-2"));
}

TEST_F(RtcBridgeRest, AnswersAndLeaves) {
  const auto peer = std::string{base} + "/v1/bridges/b-1/peers/p-1";
  rig.fake.on("POST", peer + "/answer", {Reply{204, ""}});
  rig.fake.on("DELETE", peer,
              {Reply{204, ""}, Reply{404, "{}"}, Reply{500, "{}"}});
  EXPECT_TRUE(rtc.answer(base, bridge, "p-1", "v=0\r\na=x\r\n"));
  EXPECT_EQ(rig.fake.seen.at(0).body, R"({"answer":{"sdp":"v=0\r\na=x\r\n"}})");
  EXPECT_TRUE(rig.fake.seen.at(0).header("X-PSN-BRIDGE-TOKEN").empty());
  EXPECT_TRUE(rtc.leave_seat(base, bridge, "p-1"));
  EXPECT_TRUE(rtc.leave_seat(base, bridge, "p-1"));
  EXPECT_FALSE(rtc.leave_seat(base, bridge, "p-1"));
  EXPECT_FALSE(rtc.answer(base, bridge, "p-1", ""));
}

}  // namespace
}  // namespace psn_test

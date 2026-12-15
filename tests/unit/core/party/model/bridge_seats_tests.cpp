#include "src/core/party/model/bridge_seats.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace party_test {
namespace {

using libchiaking::party::BridgeSeats;
using libchiaking::party::SeatedMember;

TEST(BridgeSeats, ExchangesWithEveryMemberOnTheBridgeNotHeardDirectly) {
  const std::vector<SeatedMember> members{
      {.bridge_id = "b-1", .seat = "p-ps5"},
      {.bridge_id = "b-1", .seat = "p-phone", .heard_directly = true},
      {.bridge_id = "b-1", .seat = "p-tablet"}};
  const auto seats = BridgeSeats::of(members, "b-1");
  EXPECT_EQ(seats.all,
            (std::vector<std::string>{"p-ps5", "p-phone", "p-tablet"}));
  EXPECT_EQ(seats.exchanged, (std::vector<std::string>{"p-ps5", "p-tablet"}));
}

TEST(BridgeSeats, LeavesOutMembersWithoutASeatOnTheUsersBridge) {
  const std::vector<SeatedMember> members{
      {.bridge_id = std::nullopt, .seat = ""},
      {.bridge_id = "b-old", .seat = "p-gone"},
      {.bridge_id = "b-1", .seat = "p-ps5"}};
  EXPECT_EQ(BridgeSeats::of(members, "b-1"),
            (BridgeSeats{.all = {"p-ps5"}, .exchanged = {"p-ps5"}}));
  EXPECT_EQ(BridgeSeats::of(members, ""), BridgeSeats{});
}

}  // namespace
}  // namespace party_test

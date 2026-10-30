#include "src/core/party/model/own_peer.hpp"

#include <gtest/gtest.h>

namespace party_test {
namespace {

using libchiaking::party::OwnPeer;

TEST(OwnPeer, GoesByItsRandomIdUntilThePartyListsItsDevice) {
  OwnPeer peer{"ABAB"};
  EXPECT_EQ(peer.table_id(), "ABAB");
  EXPECT_EQ(peer.media_name(), "ABAB");
  EXPECT_FALSE(peer.listed_as(""));
  EXPECT_EQ(peer.table_id(), "ABAB");
  EXPECT_TRUE(peer.listed_as("0000000700410080cdcd"));
  EXPECT_EQ(peer.table_id(), "0000000700410080cdcd");
  EXPECT_EQ(peer.media_name(), "ABAB");
  EXPECT_FALSE(peer.listed_as("0000000700410080cdcd"));
  EXPECT_FALSE(peer.listed_as(""));
  EXPECT_EQ(peer.table_id(), "0000000700410080cdcd");
}

TEST(OwnPeer, NamesItsTrackByTheRandomIdAndAccount) {
  const OwnPeer peer{"ABAB"};
  EXPECT_EQ(peer.track_name(1234567890123456789ULL),
            "ABAB_1234567890123456789_CELT/40");
}

}  // namespace
}  // namespace party_test

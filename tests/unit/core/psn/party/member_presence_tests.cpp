#include "src/core/psn/party/member_presence.hpp"

#include <gtest/gtest.h>

namespace psn_test {
namespace {

using libchiaking::psn::party::MemberPresence;

TEST(MemberPresence, WritesThePartyAndThePaddedAccountId) {
  EXPECT_EQ(MemberPresence::encoded("party-1", 1234567890123456789ULL),
            "cGFydHktMQowMDEyMzQ1Njc4OTAxMjM0NTY3ODkK");
  EXPECT_EQ(MemberPresence::encoded("p", 42),
            "cAowMDAwMDAwMDAwMDAwMDAwMDAwNDIK");
}

}  // namespace
}  // namespace psn_test

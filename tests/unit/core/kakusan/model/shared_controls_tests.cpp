#include "src/core/kakusan/model/shared_controls.hpp"

#include <gtest/gtest.h>

namespace kakusan_test {
namespace {

using libchiaking::controllers::ControllerState;
using libchiaking::kakusan::GuestId;
using libchiaking::kakusan::SharedControls;

class SharedControlsTest : public ::testing::Test {
 protected:
  static auto guest(std::uint8_t tag) -> GuestId {
    GuestId::Bytes bytes{};
    bytes.front() = std::byte{tag};
    return GuestId{bytes};
  }

  static auto pressing(std::uint32_t buttons, std::int16_t left_x)
      -> ControllerState {
    ControllerState state;
    state.buttons = buttons;
    state.left_x = left_x;
    return state;
  }

  SharedControls controls;
};

TEST_F(SharedControlsTest, HaveNothingToAddWithoutGuests) {
  controls.update(guest(1), pressing(1, 0));
  EXPECT_FALSE(controls.merged());
  EXPECT_FALSE(controls.release(guest(1)));
}

TEST_F(SharedControlsTest, CombineEveryGuest) {
  controls.admit(guest(1));
  controls.admit(guest(2));
  controls.update(guest(1), pressing(1, 500));
  controls.update(guest(2), pressing(2, -9000));
  const auto combined = controls.merged();
  ASSERT_TRUE(combined);
  EXPECT_EQ(combined->buttons, 3U);
  EXPECT_EQ(combined->left_x, -9000);
}

TEST_F(SharedControlsTest, ForgetTheInputOfAGuestWhoStops) {
  controls.admit(guest(1));
  controls.update(guest(1), pressing(1, 500));
  controls.admit(guest(1));
  EXPECT_EQ(controls.merged()->buttons, 1U);
  EXPECT_TRUE(controls.release(guest(1)));
  EXPECT_FALSE(controls.holds(guest(1)));
  controls.admit(guest(1));
  EXPECT_EQ(controls.merged()->buttons, 0U);
}

}  // namespace
}  // namespace kakusan_test

#include "tests/support/enum_printing.hpp"
#include "tests/unit/core/kakusan/pair_rig.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace kakusan_test {
namespace {

class SharedVisitControls : public PairStageTest {
 protected:
  using GuestSeating = libchiaking::kakusan::GuestSeating;
  using ControllerKind = libchiaking::controllers::ControllerKind;

  static auto controls() -> GuestSeating {
    return {ControllerKind::console_default, std::nullopt, SeatNumber::first()};
  }

  static auto own(SeatNumber wanted) -> GuestSeating {
    return {ControllerKind::dualsense,
            libchiaking::AccountId{PairStage::guest_account}, wanted};
  }

  auto summary() const -> libchiaking::kakusan::PlayerSummary {
    const auto players = stage.share->players();
    return players.empty() ? libchiaking::kakusan::PlayerSummary{}
                           : players.front();
  }

  auto both_playing() const -> bool {
    return summary().progress == Progress::playing &&
           stage.guest->reached(Progress::playing);
  }

  auto shared_buttons() const -> std::uint32_t {
    const auto state = stage.share->shared_controller_state();
    return state ? state->buttons : 0;
  }

  void sharing() {
    ASSERT_NO_FATAL_FAILURE(stage.verified());
    ASSERT_TRUE(stage.share->give_seat(stage.guest_id, controls()));
    ASSERT_NO_FATAL_FAILURE(stage.until([&] { return both_playing(); }));
  }

  void asked_for(SeatNumber wanted) {
    const auto joins = stage.link.count("seat_join");
    ASSERT_TRUE(stage.share->reseat(stage.guest_id, own(wanted)));
    ASSERT_NO_FATAL_FAILURE(stage.until(
        [&] { return stage.link.count("seat_join") == joins + 1; }));
  }

  void presses_reach_the_controls() {
    ASSERT_TRUE(stage.visit->send(PairStage::pressed()));
    ASSERT_NO_FATAL_FAILURE(stage.until(
        [&] { return shared_buttons() == PairStage::pressed().buttons; }));
  }

  void presses_reach(SeatNumber wanted) {
    const auto before = stage.link.controller_samples(wanted).size();
    ASSERT_TRUE(stage.visit->send(PairStage::pressed()));
    ASSERT_NO_FATAL_FAILURE(stage.until([&] {
      const auto samples = stage.link.controller_samples(wanted);
      return samples.size() > before && samples.back().buttons != 0;
    }));
  }
};

TEST_F(SharedVisitControls, AreGivenWithoutAskingTheConsole) {
  ASSERT_NO_FATAL_FAILURE(stage.verified());
  EXPECT_FALSE(stage.share->shared_controller_state());
  ASSERT_TRUE(stage.share->give_seat(stage.guest_id, controls()));
  ASSERT_NO_FATAL_FAILURE(stage.until([&] { return both_playing(); }));
  EXPECT_EQ(stage.link.count("seat_join"), 0U);
  const auto* seated = stage.host.seen.last<SharedSession::PlayerSeated>();
  ASSERT_NE(seated, nullptr);
  EXPECT_EQ(seated->seat, SeatNumber::first());
  EXPECT_EQ(summary().console_seat, SeatNumber::first());
  EXPECT_FALSE(summary().reserved_seat);
  ASSERT_NO_FATAL_FAILURE(presses_reach_the_controls());
}

TEST_F(SharedVisitControls, TakeInAGuestFromTheirSeat) {
  ASSERT_NO_FATAL_FAILURE(stage.verified());
  ASSERT_NO_FATAL_FAILURE(stage.sit(seat(1)));
  ASSERT_TRUE(stage.share->reseat(stage.guest_id, controls()));
  ASSERT_NO_FATAL_FAILURE(stage.until([&] {
    return stage.host.seen.count<SharedSession::PlayerSeated>() == 2;
  }));
  EXPECT_EQ(stage.host.seen.last<SharedSession::PlayerUnseated>()->seat,
            seat(1));
  EXPECT_EQ(stage.host.seen.last<SharedSession::PlayerSeated>()->seat,
            SeatNumber::first());
  EXPECT_FALSE(stage.session->seats().seat(seat(1)).is_held_by_guest());
  ASSERT_NO_FATAL_FAILURE(presses_reach_the_controls());
  stage.quiet(3000);
  EXPECT_TRUE(both_playing());
  EXPECT_TRUE(stage.share->reseat(stage.guest_id, controls()));
  stage.quiet(200);
  EXPECT_EQ(stage.host.seen.count<SharedSession::PlayerSeated>(), 2U);
}

TEST_F(SharedVisitControls, AreKeptUntilTheConsoleGivesTheGuestASeat) {
  ASSERT_NO_FATAL_FAILURE(sharing());
  ASSERT_NO_FATAL_FAILURE(asked_for(seat(1)));
  EXPECT_EQ(summary().console_seat, SeatNumber::first());
  EXPECT_EQ(summary().reserved_seat, seat(1));
  ASSERT_NO_FATAL_FAILURE(presses_reach_the_controls());

  stage.link.join(seat(1), {0, 0, 255});
  ASSERT_NO_FATAL_FAILURE(stage.until([&] {
    return stage.host.seen.count<SharedSession::PlayerSeated>() == 2;
  }));
  EXPECT_EQ(stage.host.seen.last<SharedSession::PlayerUnseated>()->seat,
            SeatNumber::first());
  EXPECT_EQ(stage.host.seen.last<SharedSession::PlayerSeated>()->seat, seat(1));
  EXPECT_EQ(summary().console_seat, seat(1));
  EXPECT_FALSE(summary().reserved_seat);
  EXPECT_FALSE(stage.share->shared_controller_state());
  ASSERT_NO_FATAL_FAILURE(presses_reach(seat(1)));
  stage.quiet(3000);
  EXPECT_TRUE(both_playing());
}

TEST_F(SharedVisitControls, AreKeptWhenTheConsoleRefusesASeat) {
  ASSERT_NO_FATAL_FAILURE(sharing());
  ASSERT_NO_FATAL_FAILURE(asked_for(seat(1)));
  stage.link.refuse(libchiaking::play::SeatRefusal::by_console(seat(1), 3));
  ASSERT_NO_FATAL_FAILURE(stage.until([&] {
    return stage.host.seen.count<SharedSession::PlayerMoveRefused>() == 1;
  }));
  const auto* refused =
      stage.host.seen.last<SharedSession::PlayerMoveRefused>();
  EXPECT_EQ(refused->guest, stage.guest_id);
  EXPECT_EQ(refused->refusal, Refusal::Kind::console_refused_seat);
  EXPECT_EQ(summary().console_seat, SeatNumber::first());
  EXPECT_FALSE(summary().reserved_seat);
  ASSERT_NO_FATAL_FAILURE(presses_reach_the_controls());
  stage.quiet(3000);
  EXPECT_TRUE(both_playing());

  ASSERT_NO_FATAL_FAILURE(asked_for(seat(2)));
  stage.link.join(seat(2), {0, 0, 255});
  ASSERT_NO_FATAL_FAILURE(presses_reach(seat(2)));
}

TEST_F(SharedVisitControls, AreKeptWhenTheMoveIsCalledOff) {
  ASSERT_NO_FATAL_FAILURE(sharing());
  EXPECT_TRUE(stage.share->reseat(stage.guest_id, own(seat(1))));
  EXPECT_TRUE(stage.share->reseat(stage.guest_id, controls()));
  stage.quiet(500);
  EXPECT_EQ(stage.link.count("seat_join"), 0U);

  ASSERT_NO_FATAL_FAILURE(asked_for(seat(1)));
  EXPECT_TRUE(stage.share->reseat(stage.guest_id, controls()));
  stage.link.join(seat(1), {0, 0, 255});
  stage.quiet(3000);
  EXPECT_TRUE(both_playing());
  EXPECT_FALSE(summary().reserved_seat);
  EXPECT_EQ(stage.host.seen.count<SharedSession::PlayerSeated>(), 1U);
  EXPECT_FALSE(stage.session->seats().seat(seat(1)).is_held_by_guest());
  ASSERT_NO_FATAL_FAILURE(presses_reach_the_controls());
}

TEST_F(SharedVisitControls, LetGoOfAGuestWhoIsRemoved) {
  ASSERT_NO_FATAL_FAILURE(sharing());
  ASSERT_NO_FATAL_FAILURE(presses_reach_the_controls());
  ASSERT_NO_FATAL_FAILURE(asked_for(seat(1)));
  EXPECT_TRUE(stage.share->take_back_seat(stage.guest_id));
  ASSERT_NO_FATAL_FAILURE(stage.until([&] {
    return stage.host.reached(Progress::gone) &&
           stage.host.seen.count<SharedSession::PlayerUnseated>() == 1;
  }));
  EXPECT_EQ(stage.host.seen.last<SharedSession::PlayerUnseated>()->seat,
            SeatNumber::first());
  EXPECT_FALSE(stage.share->shared_controller_state());
  EXPECT_FALSE(stage.session->seats().seat(seat(1)).is_held_by_guest());
}

TEST_F(SharedVisitControls, AreOnlyExchangedByASeatedGuest) {
  ASSERT_NO_FATAL_FAILURE(stage.verified());
  EXPECT_TRUE(
      PairStage::refused(stage.share->reseat(stage.guest_id, controls()),
                         Refusal::Kind::internal));
  EXPECT_TRUE(PairStage::refused(
      stage.share->reseat(libchiaking::kakusan::GuestId{}, controls()),
      Refusal::Kind::internal));
  ASSERT_NO_FATAL_FAILURE(stage.sit(seat(1)));
  EXPECT_TRUE(
      PairStage::refused(stage.share->reseat(stage.guest_id, own(seat(2))),
                         Refusal::Kind::invalid_argument));
  EXPECT_TRUE(both_playing());
  stage.share->stop_sharing();
  EXPECT_TRUE(
      PairStage::refused(stage.share->reseat(stage.guest_id, controls()),
                         Refusal::Kind::not_sharing));
}

}  // namespace
}  // namespace kakusan_test

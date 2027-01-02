/// @file
/// @brief Declares SharedControls, the guests who play on the host's own
/// controller seat and what their controllers add to it.
#pragma once

#include "libchiaking/detail/controllers/controller_state.hpp"
#include "libchiaking/detail/kakusan/values.hpp"

#include <optional>
#include <vector>

namespace libchiaking::kakusan {

/// @brief The guests sharing the first console seat with the host.
///
/// They hold no console seat of their own, so their input is kept here until
/// the host collects it with merged() and sends it along with their own. Not
/// synchronised; SharedSession::Hosting guards it with its lock.
class SharedControls {
 public:
  /// @brief Lets a guest share the controls, starting at rest. Does nothing
  /// when they already do.
  /// @param guest The guest.
  void admit(const GuestId& guest);
  /// @brief Stops a guest sharing the controls and forgets their input.
  /// @param guest The guest.
  /// @return Whether they were sharing.
  auto release(const GuestId& guest) -> bool;
  /// @brief Tells whether a guest shares the controls.
  /// @param guest The guest.
  /// @return True from admit() to release().
  auto holds(const GuestId& guest) const -> bool;
  /// @brief Replaces a guest's input; ignored when they do not share the
  /// controls.
  /// @param guest The guest.
  /// @param state Their controller's complete current state.
  void update(const GuestId& guest, const controllers::ControllerState& state);
  /// @brief Combines the input of every guest sharing the controls, as
  /// controllers::ControllerInput::merged does.
  /// @return The combined state, or nothing when no guest shares the controls.
  auto merged() const -> std::optional<controllers::ControllerState>;

 private:
  /// @brief One guest and the input they last sent.
  struct Sharer {
    /// @brief The guest.
    GuestId guest;
    /// @brief Their input.
    controllers::ControllerInput input;
  };

  /// @brief The guests, in the order they were admitted.
  std::vector<Sharer> sharers_;
};

}  // namespace libchiaking::kakusan

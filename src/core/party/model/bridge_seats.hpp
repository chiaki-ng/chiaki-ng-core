/// @file
/// @brief Declares BridgeSeats, which members' seats the user's bridge
/// connection opens channels to and which it exchanges audio with.
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking::party {

/// @brief What the rule needs to know of one member. Plain data.
struct SeatedMember {
  /// @brief The bridge the member sits on and their seat on it, when they
  /// published one.
  std::optional<std::string> bridge_id;
  /// @brief The member's seat on that bridge.
  std::string seat;
  /// @brief Whether the member is heard over a direct connection only.
  bool heard_directly{};
};

/// @brief The members' seats on the user's bridge. A value.
///
/// Only members seated on the same bridge as the user count. Every one of
/// them gets member channels; the bridge exchanges audio only with those
/// not heard directly, so nobody is heard twice.
struct BridgeSeats {
  /// @brief Every seat on the user's bridge, in the members' order.
  std::vector<std::string> all;
  /// @brief The seats to exchange audio with, in the members' order.
  std::vector<std::string> exchanged;

  /// @brief Works the seats out.
  ///
  /// @param members The other members, in a stable order.
  /// @param bridge_id The user's bridge; empty when the user has none, which
  ///     leaves both lists empty.
  /// @return The seats.
  [[nodiscard]] static auto of(std::span<const SeatedMember> members,
                               std::string_view bridge_id) -> BridgeSeats;

  /// @brief Compares two results field by field.
  friend auto operator==(const BridgeSeats&, const BridgeSeats&)
      -> bool = default;
};

}  // namespace libchiaking::party

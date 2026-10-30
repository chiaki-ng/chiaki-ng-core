/// @file
/// @brief Declares OwnPeer, the names the user goes by towards other party
/// members.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace libchiaking::party {

/// @brief The user's names in a party. A value.
///
/// The user's connections and audio track are named by a random peer id
/// chosen for the visit. User tables and direct channel labels name the
/// user by the device id the party lists for the user's membership, once a
/// read of the party has shown it, because members match a user table to
/// a membership by it; until then they use the random id too.
class OwnPeer {
 public:
  /// @brief Names the user by a random id until the party lists a device
  /// id.
  ///
  /// @param random_id The visit's random peer id.
  explicit OwnPeer(std::string random_id) : random_id_(std::move(random_id)) {}

  /// @brief Takes the device id a party read lists for the user.
  ///
  /// @param device_id The listed id; an empty one is ignored.
  /// @return True when the name members know the user by changed.
  auto listed_as(std::string_view device_id) -> bool;

  /// @brief The id the user's connections and media are named by.
  ///
  /// @return The random id.
  [[nodiscard]] auto media_name() const noexcept -> const std::string& {
    return random_id_;
  }
  /// @brief The id user tables and direct channel labels name the user by.
  ///
  /// @return The listed device id, or the random id before one is listed.
  [[nodiscard]] auto table_id() const noexcept -> const std::string& {
    return device_id_.empty() ? random_id_ : device_id_;
  }
  /// @brief The id the user's audio track is sent and announced with.
  ///
  /// @param account_id The user's account id.
  /// @return `<random id>_<account id>_CELT/40`.
  [[nodiscard]] auto track_name(std::uint64_t account_id) const -> std::string;

 private:
  /// @brief The visit's random peer id.
  std::string random_id_;
  /// @brief The device id the party lists; empty until a read shows one.
  std::string device_id_;
};

}  // namespace libchiaking::party

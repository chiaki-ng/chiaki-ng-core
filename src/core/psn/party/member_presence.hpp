/// @file
/// @brief Declares MemberPresence, the value a party member publishes in its
/// session manager `customData3` after it first reads the party.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace libchiaking::psn::party {

/// @brief Writes a member's `customData3`.
///
/// On the wire it is base64 of `<party id>\n<account id>\n`, the account id
/// zero-padded to 21 digits. Stateless.
class MemberPresence {
 public:
  /// @brief The digits the account id is padded to.
  static constexpr int account_digits = 21;

  /// @brief Writes the value.
  ///
  /// @param party_id The party.
  /// @param account_id The member's account id.
  /// @return The base64 text.
  [[nodiscard]] static auto encoded(std::string_view party_id,
                                    std::uint64_t account_id) -> std::string;
};

}  // namespace libchiaking::psn::party

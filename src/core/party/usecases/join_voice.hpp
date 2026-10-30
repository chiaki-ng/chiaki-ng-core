/// @file
/// @brief Declares usecases::JoinVoice, the use case of joining a party's
/// voice chat.
#pragma once

#include "libchiaking/detail/expected.hpp"
#include "libchiaking/detail/party/voice_chat.hpp"
#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"

#include <cstddef>
#include <memory>
#include <string_view>

namespace libchiaking::party::usecases {

/// @brief Joins a party's voice chat: checks that the user and the party can
/// take part, then starts a visit.
///
/// Stateless; PartyVoice::join wraps the started visit in a VoiceChat.
class JoinVoice {
 public:
  /// @brief The longest party id the session manager accepts in a path.
  static constexpr std::size_t longest_party_id = 64;

  /// @brief Starts a visit to the party's voice chat, as PartyVoice::join
  /// does.
  ///
  /// Returns at once; the visit joins on its own threads and reports to the
  /// listener.
  ///
  /// @param ports The host's providers; every reference must outlive the
  ///     visit.
  /// @param party_id The party's session id.
  /// @param listener Receives the visit's status; must outlive the visit.
  /// @return The running visit.
  /// @retval VoiceJoinRefusal::signed_out The user's sign-in has expired.
  /// @retval VoiceJoinRefusal::invalid_party The party id is empty or longer
  ///     than longest_party_id.
  /// @retval VoiceJoinRefusal::internal The visit's thread could not start,
  ///     or the account's push channel refused the visit.
  [[nodiscard]] static auto open(VoiceChat::Core::Ports ports,
                                 std::string_view party_id,
                                 VoiceChatListener& listener)
      -> Expected<std::unique_ptr<VoiceChat::Core>, VoiceJoinRefusal>;
};

}  // namespace libchiaking::party::usecases

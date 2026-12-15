/// @file
/// @brief Declares usecases::StartParty, the use case of starting a new party
/// and joining its voice chat as its first member.
#pragma once

#include "libchiaking/detail/expected.hpp"
#include "libchiaking/detail/party/voice_chat.hpp"
#include "src/core/party/adapters/voice_visit/voice_visit_core.hpp"

#include <memory>

namespace libchiaking::party::usecases {

/// @brief Starts a new party with the user as its first member: checks that
/// the user can take part, then starts a visit that creates the party and
/// goes on into its voice chat.
///
/// Stateless; PartyVoice::start_party wraps the started visit in a
/// VoiceChat.
class StartParty {
 public:
  /// @brief Starts a visit that creates a new party, as
  /// PartyVoice::start_party does.
  ///
  /// Returns at once; the visit creates the party on its own threads and
  /// reports to the listener, with the party's id once PSN gave one.
  ///
  /// @param ports The host's providers; every reference must outlive the
  ///     visit.
  /// @param listener Receives the visit's status; must outlive the visit.
  /// @return The running visit.
  /// @retval VoiceJoinRefusal::signed_out The user's sign-in has expired.
  /// @retval VoiceJoinRefusal::internal The visit's thread could not start,
  ///     or the account's push channel refused the visit.
  [[nodiscard]] static auto open(VoiceChat::Core::Ports ports,
                                 VoiceChatListener& listener)
      -> Expected<std::unique_ptr<VoiceChat::Core>, VoiceJoinRefusal>;
};

}  // namespace libchiaking::party::usecases

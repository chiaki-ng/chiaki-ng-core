#include "src/core/party/usecases/join_voice.hpp"

#include <string>
#include <utility>

namespace libchiaking::party::usecases {

auto JoinVoice::open(VoiceChat::Core::Ports ports, std::string_view party_id,
                     VoiceChatListener& listener)
    -> Expected<std::unique_ptr<VoiceChat::Core>, VoiceJoinRefusal> {
  if (ports.user.sign_in_state() == users::SignInState::expired)
    return unexpected(VoiceJoinRefusal::signed_out);
  if (party_id.empty() || party_id.size() > longest_party_id)
    return unexpected(VoiceJoinRefusal::invalid_party);
  auto core = std::make_unique<VoiceChat::Core>(ports, std::string{party_id},
                                                listener);
  if (!core->start()) return unexpected(VoiceJoinRefusal::internal);
  return core;
}

}  // namespace libchiaking::party::usecases

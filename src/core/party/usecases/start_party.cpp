#include "src/core/party/usecases/start_party.hpp"

#include <utility>

namespace libchiaking::party::usecases {

auto StartParty::open(VoiceChat::Core::Ports ports, VoiceChatListener& listener)
    -> Expected<std::unique_ptr<VoiceChat::Core>, VoiceJoinRefusal> {
  if (ports.user.sign_in_state() == users::SignInState::expired)
    return unexpected(VoiceJoinRefusal::signed_out);
  auto core = std::make_unique<VoiceChat::Core>(ports, listener);
  if (!core->start()) return unexpected(VoiceJoinRefusal::internal);
  return core;
}

}  // namespace libchiaking::party::usecases

#include <libchiaking/detail/party/voice_chat.hpp>

#include <libchiaking/platform/factory.hpp>

#if LIBCHIAKING_HAS_PARTY_VOICE
#include "src/core/party/usecases/join_voice.hpp"
#include "src/core/party/usecases/start_party.hpp"
#endif

#include <utility>

namespace libchiaking::party {

#if LIBCHIAKING_HAS_PARTY_VOICE
VoiceChat::VoiceChat(std::unique_ptr<Core> core) noexcept
    : core_(std::move(core)) {}

VoiceChat::~VoiceChat() = default;

void VoiceChat::leave() { core_->leave(); }

void VoiceChat::set_microphone_muted(bool muted) {
  core_->set_microphone_muted(muted);
}

void VoiceChat::set_member_muted(std::uint64_t account_id, bool muted) {
  core_->set_member_muted(account_id, muted);
}

auto VoiceChat::send_microphone(
    std::span<const std::int16_t, samples_per_frame> samples) -> bool {
  return core_->send_microphone(samples);
}

auto VoiceChat::status() const -> VoiceChatStatus { return core_->status(); }
#endif

PartyVoice::PartyVoice(platform::PlatformFactory& platform) noexcept
    : platform_(platform) {}

auto PartyVoice::available() const noexcept -> bool {
#if LIBCHIAKING_HAS_PARTY_VOICE
  return platform_.supplies(platform::PlatformCapability::peer_connection |
                            platform::PlatformCapability::websocket |
                            platform::PlatformCapability::http);
#else
  return false;
#endif
}

auto PartyVoice::join(users::PsUser& user, std::string_view party_id,
                      VoiceChatListener& listener, VoiceChatOptions options)
    -> Expected<std::unique_ptr<VoiceChat>, VoiceJoinRefusal> {
#if LIBCHIAKING_HAS_PARTY_VOICE
  if (!available()) return unexpected(VoiceJoinRefusal::unavailable);
  auto core = usecases::JoinVoice::open(
      VoiceChat::Core::Ports{
          .user = user,
          .http = platform_.http(),
          .websocket = platform_.websocket(),
          .peers = platform_.peer_connection(),
          .threading = platform_.threading(),
          .clock = platform_.clock(),
          .random = platform_.random(),
          .log = platform_.supplies(platform::PlatformCapability::diagnostics)
                     ? &platform_.diagnostics()
                     : nullptr,
          .options = options},
      party_id, listener);
  if (!core) return unexpected(core.error());
  return std::unique_ptr<VoiceChat>{new VoiceChat{std::move(core).value()}};
#else
  static_cast<void>(user);
  static_cast<void>(party_id);
  static_cast<void>(listener);
  static_cast<void>(options);
  return unexpected(VoiceJoinRefusal::unavailable);
#endif
}

auto PartyVoice::start_party(users::PsUser& user, VoiceChatListener& listener,
                             VoiceChatOptions options)
    -> Expected<std::unique_ptr<VoiceChat>, VoiceJoinRefusal> {
#if LIBCHIAKING_HAS_PARTY_VOICE
  if (!available()) return unexpected(VoiceJoinRefusal::unavailable);
  auto core = usecases::StartParty::open(
      VoiceChat::Core::Ports{
          .user = user,
          .http = platform_.http(),
          .websocket = platform_.websocket(),
          .peers = platform_.peer_connection(),
          .threading = platform_.threading(),
          .clock = platform_.clock(),
          .random = platform_.random(),
          .log = platform_.supplies(platform::PlatformCapability::diagnostics)
                     ? &platform_.diagnostics()
                     : nullptr,
          .options = options},
      listener);
  if (!core) return unexpected(core.error());
  return std::unique_ptr<VoiceChat>{new VoiceChat{std::move(core).value()}};
#else
  static_cast<void>(user);
  static_cast<void>(listener);
  static_cast<void>(options);
  return unexpected(VoiceJoinRefusal::unavailable);
#endif
}

}  // namespace libchiaking::party

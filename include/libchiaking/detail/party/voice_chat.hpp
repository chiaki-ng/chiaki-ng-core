/// @file
/// @brief Declares VoiceChat, one visit to a PSN party's voice chat, and
/// PartyVoice, the service that starts visits.
#pragma once

#include "libchiaking/detail/expected.hpp"
#include "libchiaking/detail/users/ps_user.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking {
class ChiakiNg;
}  // namespace libchiaking

namespace libchiaking::platform {
class PlatformFactory;
}  // namespace libchiaking::platform

namespace libchiaking::party {

/// @brief How far a visit to a party's voice chat has got.
enum class VoiceChatStage : std::uint8_t {
  /// @brief Joining the party, or starting a new one, and finding its voice
  /// bridge.
  joining,
  /// @brief Connecting to the voice bridge.
  connecting,
  /// @brief In the voice chat: the user hears the party and can talk.
  live,
  /// @brief Leaving the party.
  leaving,
  /// @brief Left, as the user asked.
  left,
  /// @brief Ended by a VoiceChatProblem.
  failed,
};

/// @brief Why a visit ended without the user asking.
enum class VoiceChatProblem : std::uint8_t {
  /// @brief PSN refused to let the user join, or the party is gone.
  join_refused,
  /// @brief PSN refused to start a new party.
  start_refused,
  /// @brief The party could not be read.
  party_unreadable,
  /// @brief PSN's voice bridge refused the user a seat.
  bridge_refused,
  /// @brief The connection to the voice bridge could not be set up.
  connection_failed,
  /// @brief The connection to the voice bridge was lost.
  connection_lost,
  /// @brief A step did not finish in time.
  timeout,
  /// @brief The party ended.
  party_ended,
  /// @brief PSN stopped listing the user in the party, and joining it
  /// again was refused or kept being undone.
  removed,
  /// @brief Leaving did not complete; PSN may list the user in the party
  /// for a while.
  leave_incomplete,
};

/// @brief One member of the party as the visit sees them. Plain data.
struct VoiceMember {
  /// @brief The member's PSN account id.
  std::uint64_t account_id{};
  /// @brief The member's online id; empty when PSN named none.
  std::string online_id;
  /// @brief True for the signed-in user.
  bool you{};
  /// @brief Whether the member's audio reaches the user.
  bool heard{};
  /// @brief Whether the member is speaking now.
  bool talking{};
  /// @brief Whether the member muted their microphone.
  bool muted{};
  /// @brief Whether the user muted this member with
  /// VoiceChat::set_member_muted, so their audio is not played. Always false
  /// for the user.
  bool muted_by_you{};
  /// @brief Whether this member said they muted the user, so the user's
  /// audio may not be played on their side. Always false for the user.
  bool muted_you{};

  /// @brief Compares two members field by field.
  friend auto operator==(const VoiceMember&, const VoiceMember&)
      -> bool = default;
};

/// @brief A visit's state at one moment. Plain data.
struct VoiceChatStatus {
  /// @brief How far the visit has got.
  VoiceChatStage stage{VoiceChatStage::joining};
  /// @brief The party's session id: the one PartyVoice::join was given, or
  /// the one PSN gave a party PartyVoice::start_party started, which is
  /// empty until PSN has created it. Friends are invited to it, and joining
  /// it again with PartyVoice::join rejoins the same party.
  std::string party_id;
  /// @brief Why it ended, when stage is VoiceChatStage::failed.
  std::optional<VoiceChatProblem> problem;
  /// @brief The party's members, the user first.
  std::vector<VoiceMember> members;
  /// @brief Whether the user's microphone is muted.
  bool microphone_muted{};

  /// @brief Compares two statuses field by field.
  friend auto operator==(const VoiceChatStatus&, const VoiceChatStatus&)
      -> bool = default;
};

/// @brief What the user chose for one visit. Plain data.
struct VoiceChatOptions {
  /// @brief Whether to connect through PSN's voice bridge only, never
  /// directly to other members, so no member learns the user's network
  /// addresses. The user's member data says so, and each member's request to
  /// connect directly is refused. Off by default: members connect directly
  /// when they can.
  bool bridge_only{false};

  /// @brief Compares two choices field by field.
  friend auto operator==(const VoiceChatOptions&, const VoiceChatOptions&)
      -> bool = default;
};

/// @brief Where a visit reports to. Implemented by the frontend.
///
/// on_status comes from the visit's own thread and on_playback from its audio
/// thread, so the two may overlap; both must return quickly.
class VoiceChatListener {
 public:
  /// @brief Destroys the listener.
  virtual ~VoiceChatListener() = default;
  /// @brief The visit's status changed.
  ///
  /// @param status The new status; copy what is kept.
  virtual void on_status(const VoiceChatStatus& status) = 0;
  /// @brief Twenty milliseconds of the party's voices, mixed, are ready to
  /// play.
  ///
  /// Delivered at the pace the bridge sends, once the visit is live. The
  /// microphone sent by the user is not in it.
  ///
  /// @param samples VoiceChat::samples_per_frame signed 16-bit mono samples
  ///     at VoiceChat::sample_rate; valid for the duration of the call.
  virtual void on_playback(std::span<const std::int16_t> samples) = 0;
};

/// @brief One visit to a party's voice chat, through PSN's voice bridge.
///
/// The visit runs on its own thread from the moment PartyVoice::join or
/// PartyVoice::start_party returns it and reports through its
/// VoiceChatListener. Calls only queue work and never block on the network,
/// except the destructor, which leaves the party and waits up to a few seconds
/// for that. Safe to call from any thread.
class VoiceChat {
 public:
  /// @brief Sample rate of microphone and playback audio, in hertz.
  static constexpr std::uint32_t sample_rate = 48000;
  /// @brief Samples in one block of microphone or playback audio (20 ms).
  static constexpr std::size_t samples_per_frame = 960;

  /// @brief Leaves the party, if not left already, and waits for the visit
  /// to end.
  ~VoiceChat();
  /// @brief Not copyable; a visit is one membership.
  VoiceChat(const VoiceChat&) = delete;
  /// @brief Not copy-assignable; a visit is one membership.
  auto operator=(const VoiceChat&) -> VoiceChat& = delete;

  /// @brief Asks the visit to leave the party. VoiceChatListener::on_status
  /// reports VoiceChatStage::left when it has.
  void leave();
  /// @brief Mutes or unmutes the user's microphone. Muted audio is not sent,
  /// and the other members see the user as muted.
  ///
  /// @param muted Whether to mute.
  void set_microphone_muted(bool muted);
  /// @brief Mutes or unmutes one member for the user only: the member's
  /// audio is no longer played, through the bridge or directly, while the
  /// other members still hear them. The member is not told: a member told
  /// they were muted stops playing the user's audio and shows the user's
  /// microphone as off, so the mute would cut both ways.
  ///
  /// Only queues the change; VoiceChatListener::on_status reports it in
  /// VoiceMember::muted_by_you. The choice lasts for the rest of the visit,
  /// whichever way the member's audio comes. The user's own account is
  /// ignored.
  ///
  /// @param account_id The member's PSN account id.
  /// @param muted Whether to mute them.
  void set_member_muted(std::uint64_t account_id, bool muted);
  /// @brief Hands the visit one block of captured microphone audio.
  ///
  /// @param samples samples_per_frame signed 16-bit mono samples at
  ///     sample_rate; copied.
  /// @return True when the block was queued to be sent; false while the
  ///     visit is not live, while muted, or when the queue is full.
  auto send_microphone(std::span<const std::int16_t, samples_per_frame> samples)
      -> bool;
  /// @brief Reads the visit's status.
  ///
  /// @return A copy consistent at the moment of the call.
  auto status() const -> VoiceChatStatus;

  /// @brief The visit's machinery, defined inside the library.
  class Core;

 private:
  friend class PartyVoice;

  /// @brief Takes ownership of a running visit.
  ///
  /// @param core The visit.
  explicit VoiceChat(std::unique_ptr<Core> core) noexcept;

  /// @brief The visit.
  std::unique_ptr<Core> core_;
};

/// @brief Why a visit could not be started.
enum class VoiceJoinRefusal : std::uint8_t {
  /// @brief The library was built without a peer connection or Opus, or
  /// the host gave no peer connection provider.
  unavailable,
  /// @brief The user is not signed in to PSN.
  signed_out,
  /// @brief The party id is empty or malformed. Only PartyVoice::join gives
  /// this.
  invalid_party,
  /// @brief The visit's thread could not be started, or the account's push
  /// channel could not take the visit.
  internal,
};

/// @brief Starts visits to parties' voice chats. Get it from
/// ChiakiNg::party_voice.
///
/// Holds references only; may be used from several threads at once.
class PartyVoice {
 public:
  /// @brief Not copyable.
  PartyVoice(const PartyVoice&) = delete;
  /// @brief Not copy-assignable.
  auto operator=(const PartyVoice&) -> PartyVoice& = delete;

  /// @brief Tells whether visits can be started at all.
  ///
  /// @return False when join() would refuse with
  ///     VoiceJoinRefusal::unavailable.
  auto available() const noexcept -> bool;
  /// @brief Starts a visit to a party's voice chat.
  ///
  /// The user joins the party as a member, so the other members see them
  /// in it. The visit listens on the account's one PSN push channel, shared
  /// with the alerts watch (KnownConsoles::watch_alerts) and any other
  /// visit, and joins only once that channel is open or its attempt failed;
  /// a channel already open is used as it is. Returns at once; the listener
  /// reports progress.
  ///
  /// @param user The signed-in user; must outlive the visit.
  /// @param party_id The party's session id, such as from a party
  ///     invitation.
  /// @param listener Receives status and audio; must outlive the visit.
  /// @param options What the user chose for the visit.
  /// @return The running visit.
  /// @retval VoiceJoinRefusal The reason it could not start.
  [[nodiscard]] auto join(users::PsUser& user, std::string_view party_id,
                          VoiceChatListener& listener,
                          VoiceChatOptions options = {})
      -> Expected<std::unique_ptr<VoiceChat>, VoiceJoinRefusal>;
  /// @brief Starts a new invite-only party with the user as its first member
  /// and a visit to its voice chat.
  ///
  /// Returns at once; the listener reports progress. PSN creates the party
  /// as the visit begins, and VoiceChatStatus::party_id then names it, so
  /// friends can be invited to it. A refusal ends the visit with
  /// VoiceChatProblem::start_refused. Leaving the visit leaves the party,
  /// which lives on while other members are in it; ownership passes to them
  /// without the party being started again.
  ///
  /// @param user The signed-in user; must outlive the visit.
  /// @param listener Receives status and audio; must outlive the visit.
  /// @param options What the user chose for the visit.
  /// @return The running visit.
  /// @retval VoiceJoinRefusal The reason it could not start; never
  ///     VoiceJoinRefusal::invalid_party.
  [[nodiscard]] auto start_party(users::PsUser& user,
                                 VoiceChatListener& listener,
                                 VoiceChatOptions options = {})
      -> Expected<std::unique_ptr<VoiceChat>, VoiceJoinRefusal>;

 private:
  friend class libchiaking::ChiakiNg;

  /// @brief Builds the service.
  ///
  /// @param platform The host's providers; must outlive the service and
  ///     every visit.
  explicit PartyVoice(platform::PlatformFactory& platform) noexcept;

  /// @brief The host's providers.
  platform::PlatformFactory& platform_;
};

}  // namespace libchiaking::party

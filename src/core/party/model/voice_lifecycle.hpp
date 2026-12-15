/// @file
/// @brief Declares the state machine of one visit to a party's voice chat
/// through PSN's bridge: join the party, or start a new one, find or create
/// its bridge, take a seat on it, answer its offer, open the control channel,
/// configure, talk, leave.
///
/// The machine only decides; it performs nothing. Each transition queues
/// effects in a LifecycleContext, and the voice session's runner carries them
/// out and feeds back what PSN, the bridge and the peer connection did as
/// events. Every event names the visit it belongs to, so a reply to an
/// abandoned visit cannot revive it.
#ifndef LIBCHIAKING_PARTY_VOICE_LIFECYCLE_HPP
#define LIBCHIAKING_PARTY_VOICE_LIFECYCLE_HPP

#include <boost/sml.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <variant>

namespace libchiaking::party::voice_lifecycle {
/// @brief Boost.SML, which the machine is written in.
namespace sml = boost::sml;

/// @brief Where a visit stands, as the voice session reports it.
enum class Step : std::uint8_t {
  /// @brief Not started yet.
  idle,
  /// @brief Starting a new party with the user as its first member.
  creating_party,
  /// @brief Joining the party as a member.
  joining,
  /// @brief Reading the party's members and bridge.
  reading,
  /// @brief The party has no bridge, or its bridge is gone; creating one and
  /// publishing it.
  creating_bridge,
  /// @brief Asking the bridge for a seat, which comes with its offer.
  seating,
  /// @brief Answering the bridge's offer.
  answering,
  /// @brief Waiting for the connection and its control channel to open.
  connecting,
  /// @brief Telling the bridge what to send and publishing the seat.
  configuring,
  /// @brief In the voice chat.
  live,
  /// @brief In the voice chat, but PSN no longer lists the user, so the
  /// user joins the party again.
  rejoining,
  /// @brief Giving the seat and the membership back.
  leaving,
  /// @brief Left as asked.
  left,
  /// @brief Ended by a failure.
  failed,
};

/// @brief Why a visit failed.
enum class Error : std::uint8_t {
  /// @brief PSN refused to start a new party.
  create_refused,
  /// @brief PSN refused to let the user join the party, or the party is
  /// gone.
  join_refused,
  /// @brief The party could not be read, or its reply did not make sense.
  party_unreadable,
  /// @brief The bridge could not be created, published or asked for a seat.
  bridge_refused,
  /// @brief The bridge's offer could not be answered.
  offer_unusable,
  /// @brief The connection to the bridge failed or closed.
  connection_lost,
  /// @brief The bridge refused the configuration.
  configuration_refused,
  /// @brief A step did not finish in time.
  timeout,
  /// @brief The party ended while the user was in it.
  party_ended,
  /// @brief PSN stopped listing the user in the party and joining again
  /// failed, or it kept happening.
  removed,
  /// @brief Only giving the seat or membership back failed.
  cleanup_failure,
};

/// @brief Machine state behind Step::idle.
struct IdleState {};
/// @brief Machine state behind Step::creating_party.
struct CreatingPartyState {};
/// @brief Machine state behind Step::joining.
struct JoiningState {};
/// @brief Machine state behind Step::reading.
struct ReadingState {};
/// @brief Machine state behind Step::creating_bridge while the bridge is
/// created.
struct CreatingBridgeState {};
/// @brief Machine state behind Step::creating_bridge while the new bridge
/// is published on the party.
struct PublishingBridgeState {};
/// @brief Machine state behind Step::creating_bridge while a listed bridge
/// that is gone is taken off the party, before a new one is created.
struct RemovingBridgeState {};
/// @brief Machine state behind Step::seating.
struct SeatingState {};
/// @brief Machine state behind Step::answering.
struct AnsweringState {};
/// @brief Machine state behind Step::connecting.
struct ConnectingState {};
/// @brief Machine state behind Step::configuring.
struct ConfiguringState {};
/// @brief Machine state behind Step::live.
struct LiveState {};
/// @brief Machine state behind Step::rejoining.
struct RejoiningState {};
/// @brief Machine state behind Step::leaving.
struct LeavingState {};
/// @brief Machine state behind Step::left; final.
struct LeftState {};
/// @brief Machine state behind Step::failed; final.
struct FailedState {};

/// @brief Event: begin a visit.
struct Start {
  /// @brief The visit being started; must not be zero.
  std::uint64_t attempt_id{};
};
/// @brief Event: begin a visit by starting a new party.
struct Create {
  /// @brief The visit being started; must not be zero.
  std::uint64_t attempt_id{};
};
/// @brief Event: PSN started the new party with the user in it.
struct PartyCreated {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: PSN added the user to the party.
struct Joined {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the party was read.
struct PartyRead {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
  /// @brief Whether the party already has a bridge.
  bool has_bridge{};
};
/// @brief Event: a new bridge was created.
struct BridgeCreated {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the new bridge is now the party's.
struct BridgePublished {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: another member published a bridge first; the new one was
/// dropped and the party must be read again.
struct BridgeTaken {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the party's bridge no longer exists, so it gave no seat.
struct SeatGone {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the bridge that was gone is off the party.
struct BridgeRemoved {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the bridge gave the user a seat and its offer.
struct SeatOffered {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the answer reached the bridge.
struct Answered {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the bridge's control channel opened, so the connection is
/// up.
struct ControlOpened {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the bridge accepted the configuration and the seat is
/// published.
struct Configured {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the party's members or their seats changed.
struct MembersChanged {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: a read of the party no longer lists the user, or PSN
/// refused the read as if the user were not a member.
struct Removed {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the user is a member of the party again.
struct Rejoined {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
  /// @brief Whether the user's bridge seat is still theirs, so the visit
  /// goes on with it; otherwise the party is read and a new seat taken.
  bool seated{};
};
/// @brief Event: the user asked to leave.
struct Leave {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: something failed.
struct Failed {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
  /// @brief What failed.
  Error error{Error::connection_lost};
};
/// @brief Event: everything acquired was given back.
struct Closed {
  /// @brief The visit the event belongs to.
  std::uint64_t attempt_id{};
  /// @brief Whether every release succeeded.
  bool success{true};
};

/// @brief Effect: start a new party with the user as its first member,
/// voice chat on.
struct CreateParty {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: join the party as a member with voice chat on.
struct JoinParty {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: read the party's members and bridge.
struct ReadParty {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: create a bridge.
struct CreateBridge {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: publish the new bridge on the party.
struct PublishBridge {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: take the party's bridge, which is gone, off the party.
struct RemoveBridge {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: ask the party's bridge for a seat.
struct TakeSeat {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: answer the seat's offer and open the control channel.
struct AnswerOffer {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: configure the bridge and publish the seat.
struct Configure {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: tell every member where the user sits and subscribe to
/// the members whose seats are known.
struct SyncMembers {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: join the party again with the same member properties,
/// write the presence and the member data again, and report Rejoined.
struct Rejoin {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: start the microphone and play the party.
struct StartAudio {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: give back the seat and the membership, close the
/// connection and stop the audio, then report Closed.
struct Cleanup {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: the visit ended as asked.
struct PublishLeft {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: the visit ended by a failure.
struct PublishFailed {
  /// @brief The visit the effect belongs to.
  std::uint64_t attempt_id{};
  /// @brief Why: the first failure reported, or Error::cleanup_failure when
  /// only leaving failed.
  Error error{Error::connection_lost};
};

/// @brief Any effect the machine can queue.
using LifecycleEffect =
    std::variant<CreateParty, JoinParty, ReadParty, CreateBridge, PublishBridge,
                 RemoveBridge, TakeSeat, AnswerOffer, Configure, SyncMembers,
                 Rejoin, StartAudio, Cleanup, PublishLeft, PublishFailed>;

/// @brief How the visit is to end once leaving finishes.
enum class DesiredOutcome : std::uint8_t {
  /// @brief End left; set by Start and by Leave.
  left,
  /// @brief End failed; set by Failed or by a failed release.
  failed,
};

/// @brief What the machine shares with its runner: the queued effects, the
/// current visit and how it should end, plus counts of refused events.
///
/// Owned by the runner, which drains #effects after each event it
/// processes. Not safe to share between threads.
struct LifecycleContext {
  /// @brief How many times one visit may join again after PSN stopped
  /// listing the user, before it ends with Error::removed.
  static constexpr std::size_t most_rejoins = 3;

  /// @brief Effects queued by transitions and not yet carried out, oldest
  /// first.
  std::deque<LifecycleEffect> effects;
  /// @brief The visit in progress; set by Start and cleared once its outcome
  /// is published.
  std::optional<std::uint64_t> active_attempt_id{};
  /// @brief How the visit is to end once leaving finishes.
  DesiredOutcome desired{DesiredOutcome::left};
  /// @brief The first failure of the visit; empty while none happened.
  std::optional<Error> error{};
  /// @brief How many times this visit joined again after being removed.
  std::size_t rejoins{};
  /// @brief Whether this visit already replaced a listed bridge that was
  /// gone; a second one that is gone fails the visit.
  bool bridge_replaced{};
  /// @brief Events refused because they named another visit.
  std::size_t stale_events{};
  /// @brief Events refused because the current state does not accept them,
  /// and Start events refused because a visit was active or the id was
  /// zero.
  std::size_t unexpected_events{};

  /// @brief Whether an event belongs to the visit in progress.
  ///
  /// @param attempt_id The visit the event names.
  /// @return True when a visit is in progress and it is `attempt_id`.
  bool is_current(std::uint64_t attempt_id) const noexcept {
    return active_attempt_id && *active_attempt_id == attempt_id;
  }
};

/// @brief The transition table of a visit.
///
/// From idle, Start joins and Create starts a new party; Joined and
/// PartyCreated read the party. PartyRead seats the user
/// on an existing bridge or creates one; a created bridge is published, and
/// BridgeTaken reads the party again to use the bridge that won. SeatGone,
/// once per visit, takes the gone bridge off the party and creates a new one;
/// a second fails with Error::bridge_refused. SeatOffered
/// answers, Answered waits for the control channel, ControlOpened configures
/// and Configured goes live, starting the audio and syncing members.
/// MembersChanged syncs again while live. Removed while live joins again,
/// up to LifecycleContext::most_rejoins times and then fails with
/// Error::removed; Rejoined goes back to live with its seat, or reads the
/// party to take a new one. Leave and Failed in
/// any active step queue a Cleanup and move to leaving, where Closed ends
/// the visit as left or failed. A failed release always ends it failed. The
/// final states accept nothing, so a machine serves one visit.
struct LifecycleFsm {
  /// @brief Builds the transition table.
  ///
  /// @return The Boost.SML table described above.
  auto operator()() const noexcept {
    using namespace sml;

    const auto join = [](const Start& event, LifecycleContext& context) {
      context.active_attempt_id = event.attempt_id;
      context.desired = DesiredOutcome::left;
      context.error.reset();
      context.effects.emplace_back(JoinParty{event.attempt_id});
    };
    const auto create_party = [](const Create& event,
                                 LifecycleContext& context) {
      context.active_attempt_id = event.attempt_id;
      context.desired = DesiredOutcome::left;
      context.error.reset();
      context.effects.emplace_back(CreateParty{event.attempt_id});
    };
    const auto read = [](const auto& event, LifecycleContext& context) {
      context.effects.emplace_back(ReadParty{event.attempt_id});
    };
    const auto seat = [](const auto& event, LifecycleContext& context) {
      context.effects.emplace_back(TakeSeat{event.attempt_id});
    };
    const auto create = [](const auto& event, LifecycleContext& context) {
      context.effects.emplace_back(CreateBridge{event.attempt_id});
    };
    const auto remove_gone = [](const SeatGone& event,
                                LifecycleContext& context) {
      context.bridge_replaced = true;
      context.effects.emplace_back(RemoveBridge{event.attempt_id});
    };
    const auto refuse_gone = [](const SeatGone& event,
                                LifecycleContext& context) {
      context.desired = DesiredOutcome::failed;
      context.error = Error::bridge_refused;
      context.effects.emplace_back(Cleanup{event.attempt_id});
    };
    const auto publish = [](const BridgeCreated& event,
                            LifecycleContext& context) {
      context.effects.emplace_back(PublishBridge{event.attempt_id});
    };
    const auto answer = [](const SeatOffered& event,
                           LifecycleContext& context) {
      context.effects.emplace_back(AnswerOffer{event.attempt_id});
    };
    const auto configure = [](const ControlOpened& event,
                              LifecycleContext& context) {
      context.effects.emplace_back(Configure{event.attempt_id});
    };
    const auto go_live = [](const Configured& event,
                            LifecycleContext& context) {
      context.effects.emplace_back(StartAudio{event.attempt_id});
      context.effects.emplace_back(SyncMembers{event.attempt_id});
    };
    const auto sync = [](const MembersChanged& event,
                         LifecycleContext& context) {
      context.effects.emplace_back(SyncMembers{event.attempt_id});
    };
    const auto rejoin = [](const Removed& event, LifecycleContext& context) {
      ++context.rejoins;
      context.effects.emplace_back(Rejoin{event.attempt_id});
    };
    const auto give_up = [](const Removed& event, LifecycleContext& context) {
      context.desired = DesiredOutcome::failed;
      context.error = Error::removed;
      context.effects.emplace_back(Cleanup{event.attempt_id});
    };
    const auto resume = [](const Rejoined& event, LifecycleContext& context) {
      context.effects.emplace_back(SyncMembers{event.attempt_id});
    };
    const auto reseat = [](const Rejoined& event, LifecycleContext& context) {
      context.effects.emplace_back(ReadParty{event.attempt_id});
    };
    const auto leave = [](const Leave& event, LifecycleContext& context) {
      context.desired = DesiredOutcome::left;
      context.effects.emplace_back(Cleanup{event.attempt_id});
    };
    const auto fail = [](const Failed& event, LifecycleContext& context) {
      context.desired = DesiredOutcome::failed;
      context.error = event.error;
      context.effects.emplace_back(Cleanup{event.attempt_id});
    };
    const auto absorb = [] {};
    const auto record_leaving_failure = [](const Failed& event,
                                           LifecycleContext& context) {
      context.desired = DesiredOutcome::failed;
      if (!context.error) context.error = event.error;
    };
    const auto publish_terminal = [](const Closed& event,
                                     LifecycleContext& context) {
      if (event.success && context.desired == DesiredOutcome::left) {
        context.effects.emplace_back(PublishLeft{event.attempt_id});
      } else {
        context.desired = DesiredOutcome::failed;
        if (!context.error) context.error = Error::cleanup_failure;
        context.effects.emplace_back(
            PublishFailed{event.attempt_id, *context.error});
      }
      context.active_attempt_id.reset();
    };

    const auto bridged = [](const PartyRead& event) {
      return event.has_bridge;
    };
    const auto unbridged = [](const PartyRead& event) {
      return !event.has_bridge;
    };
    const auto may_replace = [](const LifecycleContext& context) {
      return !context.bridge_replaced;
    };
    const auto may_rejoin = [](const LifecycleContext& context) {
      return context.rejoins < LifecycleContext::most_rejoins;
    };
    const auto still_seated = [](const Rejoined& event) {
      return event.seated;
    };
    const auto ended_left = [](const Closed& event,
                               const LifecycleContext& context) {
      return event.success && context.desired == DesiredOutcome::left;
    };
    const auto ended_failed = [](const Closed& event,
                                 const LifecycleContext& context) {
      return !event.success || context.desired == DesiredOutcome::failed;
    };

    return make_transition_table(
        *state<IdleState> + event<Start> / join = state<JoiningState>,
        state<IdleState> + event<Create> / create_party =
            state<CreatingPartyState>,
        state<CreatingPartyState> + event<PartyCreated> / read =
            state<ReadingState>,
        state<JoiningState> + event<Joined> / read = state<ReadingState>,
        state<ReadingState> + event<PartyRead>[bridged] / seat =
            state<SeatingState>,
        state<ReadingState> + event<PartyRead>[unbridged] / create =
            state<CreatingBridgeState>,
        state<CreatingBridgeState> + event<BridgeCreated> / publish =
            state<PublishingBridgeState>,
        state<PublishingBridgeState> + event<BridgePublished> / seat =
            state<SeatingState>,
        state<PublishingBridgeState> + event<BridgeTaken> / read =
            state<ReadingState>,
        state<SeatingState> + event<SeatGone>[may_replace] / remove_gone =
            state<RemovingBridgeState>,
        state<SeatingState> + event<SeatGone> / refuse_gone =
            state<LeavingState>,
        state<RemovingBridgeState> + event<BridgeRemoved> / create =
            state<CreatingBridgeState>,
        state<SeatingState> + event<SeatOffered> / answer =
            state<AnsweringState>,
        state<AnsweringState> + event<Answered> = state<ConnectingState>,
        state<ConnectingState> + event<ControlOpened> / configure =
            state<ConfiguringState>,
        state<ConfiguringState> + event<Configured> / go_live =
            state<LiveState>,
        state<ConfiguringState> + event<MembersChanged> / absorb,
        state<LiveState> + event<MembersChanged> / sync,
        state<LiveState> + event<Removed>[may_rejoin] / rejoin =
            state<RejoiningState>,
        state<LiveState> + event<Removed> / give_up = state<LeavingState>,
        state<RejoiningState> + event<Rejoined>[still_seated] / resume =
            state<LiveState>,
        state<RejoiningState> + event<Rejoined> / reseat = state<ReadingState>,
        state<RejoiningState> + event<MembersChanged> / absorb,
        state<RejoiningState> + event<Removed> / absorb,
        state<CreatingPartyState> + event<MembersChanged> / absorb,
        state<JoiningState> + event<MembersChanged> / absorb,
        state<ReadingState> + event<MembersChanged> / absorb,
        state<CreatingBridgeState> + event<MembersChanged> / absorb,
        state<PublishingBridgeState> + event<MembersChanged> / absorb,
        state<RemovingBridgeState> + event<MembersChanged> / absorb,
        state<SeatingState> + event<MembersChanged> / absorb,
        state<AnsweringState> + event<MembersChanged> / absorb,
        state<ConnectingState> + event<MembersChanged> / absorb,

        state<CreatingPartyState> + event<Leave> / leave = state<LeavingState>,
        state<JoiningState> + event<Leave> / leave = state<LeavingState>,
        state<ReadingState> + event<Leave> / leave = state<LeavingState>,
        state<CreatingBridgeState> + event<Leave> / leave = state<LeavingState>,
        state<PublishingBridgeState> + event<Leave> / leave =
            state<LeavingState>,
        state<RemovingBridgeState> + event<Leave> / leave =
            state<LeavingState>,
        state<SeatingState> + event<Leave> / leave = state<LeavingState>,
        state<AnsweringState> + event<Leave> / leave = state<LeavingState>,
        state<ConnectingState> + event<Leave> / leave = state<LeavingState>,
        state<ConfiguringState> + event<Leave> / leave = state<LeavingState>,
        state<LiveState> + event<Leave> / leave = state<LeavingState>,
        state<RejoiningState> + event<Leave> / leave = state<LeavingState>,

        state<CreatingPartyState> + event<Failed> / fail = state<LeavingState>,
        state<JoiningState> + event<Failed> / fail = state<LeavingState>,
        state<ReadingState> + event<Failed> / fail = state<LeavingState>,
        state<CreatingBridgeState> + event<Failed> / fail = state<LeavingState>,
        state<PublishingBridgeState> + event<Failed> / fail =
            state<LeavingState>,
        state<RemovingBridgeState> + event<Failed> / fail =
            state<LeavingState>,
        state<SeatingState> + event<Failed> / fail = state<LeavingState>,
        state<AnsweringState> + event<Failed> / fail = state<LeavingState>,
        state<ConnectingState> + event<Failed> / fail = state<LeavingState>,
        state<ConfiguringState> + event<Failed> / fail = state<LeavingState>,
        state<LiveState> + event<Failed> / fail = state<LeavingState>,
        state<RejoiningState> + event<Failed> / fail = state<LeavingState>,

        state<LeavingState> + event<Failed> / record_leaving_failure,
        state<LeavingState> + event<Leave> / absorb,
        state<LeavingState> + event<MembersChanged> / absorb,
        state<LeavingState> + event<Removed> / absorb,
        state<LeavingState> + event<Closed>[ended_left] / publish_terminal =
            state<LeftState>,
        state<LeavingState> + event<Closed>[ended_failed] / publish_terminal =
            state<FailedState>);
  }
};

/// @brief The machine with its event filter: events are processed only for
/// the visit in progress, and refused events are counted in the context.
///
/// Holds a reference to its context, which must outlive it. Not safe to
/// share between threads.
class Lifecycle {
 public:
  /// @brief Makes an idle machine.
  ///
  /// @param context Where effects are queued; must outlive this object.
  explicit Lifecycle(LifecycleContext& context)
      : context_(context), machine_(context) {}

  /// @brief Starts a visit.
  ///
  /// @param event The start event.
  /// @return True when the visit started and JoinParty was queued; false
  ///     when the id is zero, a visit is active, or the machine is not idle.
  [[nodiscard]] bool process(const Start& event) {
    if (event.attempt_id == 0 || context_.active_attempt_id) {
      ++context_.unexpected_events;
      return false;
    }
    return process_current(event);
  }

  /// @brief Starts a visit that begins by starting a new party.
  ///
  /// @param event The create event.
  /// @return True when the visit started and CreateParty was queued; false
  ///     when the id is zero, a visit is active, or the machine is not idle.
  [[nodiscard]] bool process(const Create& event) {
    if (event.attempt_id == 0 || context_.active_attempt_id) {
      ++context_.unexpected_events;
      return false;
    }
    return process_current(event);
  }

  /// @brief Feeds an event of the visit in progress to the machine.
  ///
  /// @tparam Event One of the event types above other than Start and
  ///     Create.
  /// @param event The event.
  /// @return True when a transition took it; false when it names another
  ///     visit (counted as stale) or the current state does not accept it
  ///     (counted as unexpected).
  template <class Event>
  [[nodiscard]] bool process(const Event& event) {
    if (!context_.is_current(event.attempt_id)) {
      ++context_.stale_events;
      return false;
    }
    return process_current(event);
  }

  /// @brief Where the visit stands.
  ///
  /// @return The step of the current machine state.
  Step state() const noexcept {
    if (machine_.is(sml::state<IdleState>)) return Step::idle;
    if (machine_.is(sml::state<CreatingPartyState>))
      return Step::creating_party;
    if (machine_.is(sml::state<JoiningState>)) return Step::joining;
    if (machine_.is(sml::state<ReadingState>)) return Step::reading;
    if (machine_.is(sml::state<RemovingBridgeState>) ||
        machine_.is(sml::state<CreatingBridgeState>) ||
        machine_.is(sml::state<PublishingBridgeState>))
      return Step::creating_bridge;
    if (machine_.is(sml::state<SeatingState>)) return Step::seating;
    if (machine_.is(sml::state<AnsweringState>)) return Step::answering;
    if (machine_.is(sml::state<ConnectingState>)) return Step::connecting;
    if (machine_.is(sml::state<ConfiguringState>)) return Step::configuring;
    if (machine_.is(sml::state<LiveState>)) return Step::live;
    if (machine_.is(sml::state<RejoiningState>)) return Step::rejoining;
    if (machine_.is(sml::state<LeavingState>)) return Step::leaving;
    if (machine_.is(sml::state<LeftState>)) return Step::left;
    return Step::failed;
  }

 private:
  /// @brief Feeds an event to the machine, counting it as unexpected when no
  /// transition takes it.
  ///
  /// @tparam Event Any event type above.
  /// @param event The event.
  /// @return True when a transition took it.
  template <class Event>
  [[nodiscard]] bool process_current(const Event& event) {
    if (!machine_.process_event(event)) {
      ++context_.unexpected_events;
      return false;
    }
    return true;
  }

  /// @brief Where effects are queued and refused events counted.
  LifecycleContext& context_;
  /// @brief The Boost.SML machine running LifecycleFsm on #context_.
  sml::sm<LifecycleFsm> machine_;
};

}  // namespace libchiaking::party::voice_lifecycle

#endif

/// @file
/// @brief Declares the state machine of the direct path to one party
/// member, beside the voice bridge: when to offer, how far the connection
/// got, when the member is heard directly rather than through the bridge,
/// and when to go back to the bridge.
///
/// The machine only decides; it performs nothing. Each transition queues
/// effects in a Context, and the visit opens, closes and signals as they
/// say and feeds back what the connection and the member did. Every event
/// about a connection names the attempt that opened it, and an attempt ends
/// when its connection is closed, so an event from a replaced or closed
/// connection cannot move the path.
#pragma once

#include <boost/sml.hpp>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <variant>

namespace libchiaking::party::direct_link {
/// @brief Boost.SML, which the machine is written in.
namespace sml = boost::sml;

/// @brief Where the direct path to a member stands.
enum class Stage : std::uint8_t {
  /// @brief Never tried; an offer goes out once the member has been in the
  /// party for Timings::offer_wait without offering first.
  untried,
  /// @brief Offering or answering; the member is heard through the bridge.
  connecting,
  /// @brief Connected; the member is still heard through the bridge until
  /// their audio arrives on a connection with a line of the user's.
  connected,
  /// @brief Connected and the member's audio arrived on it: the member is
  /// heard directly only and left out of the bridge exchange.
  heard,
  /// @brief The connection lost its path after connecting; the member is
  /// heard through the bridge until it recovers or Timings::recovery runs
  /// out.
  interrupted,
  /// @brief The connection was dropped or the member chose the bridge; no
  /// offer goes out until the member asks to reconnect.
  bridged,
};

/// @brief Which side of the connection the user is.
enum class Role : std::uint8_t {
  /// @brief The user offered.
  offering,
  /// @brief The user answered the member's offer.
  answering,
};

/// @brief Why the user tells a member to use the bridge.
enum class FallbackReason : std::uint8_t {
  /// @brief The attempt ended before it connected: the offer went
  /// unanswered, its answer was refused, the user could not answer the
  /// member's offer, or the connection failed early.
  not_connected,
  /// @brief The connection was lost after it connected, or the member asked
  /// to use the bridge.
  using_bridge,
  /// @brief The user keeps to the bridge, so their addresses reach no member:
  /// the member's offer or reconnect request is refused.
  bridge_only,
};

/// @brief Whether the user's side may connect to members directly.
enum class Reach : std::uint8_t {
  /// @brief Offers and answers direct connections.
  direct,
  /// @brief Keeps to the bridge: never offers or answers, and refuses each
  /// offer and reconnect request with FallbackReason::bridge_only.
  bridge_only,
};

/// @brief How long the direct path waits at each step.
struct Timings {
  /// @brief How long a member may be in the party without offering before
  /// the user offers to them.
  std::chrono::microseconds offer_wait{std::chrono::seconds{5}};
  /// @brief How long an attempt may take to connect.
  std::chrono::microseconds connect{std::chrono::seconds{18}};
  /// @brief How long an interrupted connection may take to recover.
  std::chrono::microseconds recovery{std::chrono::seconds{5}};
};

/// @brief Machine state behind Stage::untried.
struct UntriedState {};
/// @brief Machine state behind Stage::connecting while the user's offer
/// waits for its answer.
struct OfferedState {};
/// @brief Machine state behind Stage::connecting once the offer is answered,
/// or while the user answers, before any audio arrived.
struct ConnectingState {};
/// @brief Machine state behind Stage::connecting once audio arrived on a
/// connection with a line of the user's.
struct ConnectingHeardState {};
/// @brief Machine state behind Stage::connected.
struct ConnectedState {};
/// @brief Machine state behind Stage::heard.
struct HeardState {};
/// @brief Machine state behind Stage::interrupted when the member was not
/// heard directly.
struct InterruptedState {};
/// @brief Machine state behind Stage::interrupted when the member was heard
/// directly before.
struct InterruptedHeardState {};
/// @brief Machine state behind Stage::bridged.
struct BridgedState {};

/// @brief Event: time passed.
struct Tick {
  /// @brief The current time.
  std::chrono::microseconds now{};
  /// @brief Whether the user may offer to the member now: the user is in
  /// the party and the member does not keep to the bridge.
  bool may_offer{};
};
/// @brief Event: the member asked to connect again from scratch.
struct ReconnectAsked {
  /// @brief The current time.
  std::chrono::microseconds now{};
  /// @brief The member's attempt count.
  std::int32_t retry_count{};
};
/// @brief Event: the member asked to use the bridge.
struct FallbackAsked {
  /// @brief The member's attempt count.
  std::int32_t retry_count{};
};
/// @brief Event: the member offered a connection.
struct OfferArrived {
  /// @brief The current time.
  std::chrono::microseconds now{};
  /// @brief The member's description.
  std::string sdp;
  /// @brief Whether the user's own offer wins when the two offers cross:
  /// true when the user's peer id compares higher than the member's, case
  /// ignored. Read only while the user's offer waits for its answer.
  bool keep_ours{};
};
/// @brief Event: the member answered.
struct AnswerArrived {
  /// @brief The member's description.
  std::string sdp;
};
/// @brief Event: the connection could not be opened, or the offer or answer
/// could not be made.
struct OpenFailed {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the user's offer or answer could not be sent.
struct Unsent {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the connection refused the member's answer.
struct AnswerRefused {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the connection connected, or recovered.
struct Connected {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the connection lost its path, perhaps for a while.
struct Disconnected {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
  /// @brief The current time.
  std::chrono::microseconds now{};
};
/// @brief Event: the connection failed or closed.
struct Lost {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the member's audio arrived on the connection.
struct Heard {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
  /// @brief Whether the connection has a line the user's audio goes out on.
  bool has_line{};
};
/// @brief Event: one of the connection's channels closed, which may mean
/// the member left the party.
struct ChannelClosed {
  /// @brief The attempt the event belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Event: the member left: the party no longer lists them, or every
/// channel of the connection closed.
struct Departed {};
/// @brief Event: the user is leaving the party.
struct Leave {};

/// @brief Effect: open a connection and offer it to the member.
struct OpenOffer {
  /// @brief The attempt the connection belongs to.
  std::uint64_t attempt_id{};
};
/// @brief Effect: open a connection and answer the member's offer.
struct OpenAnswer {
  /// @brief The attempt the connection belongs to.
  std::uint64_t attempt_id{};
  /// @brief The member's offer.
  std::string sdp;
};
/// @brief Effect: give the member's answer to the connection.
struct AcceptAnswer {
  /// @brief The attempt the connection belongs to.
  std::uint64_t attempt_id{};
  /// @brief The member's answer.
  std::string sdp;
};
/// @brief Effect: close the connection and forget it.
struct Close {};
/// @brief Effect: hand the audio thread the direct lines and the seats they
/// replace, and send the bridge the seats to exchange audio with.
struct ResendExchange {};
/// @brief Effect: hand the audio thread the direct lines and the seats they
/// replace.
struct RefreshSenders {};
/// @brief Effect: tell the member to use the bridge.
struct SendFallback {
  /// @brief The attempt count to send.
  std::int32_t retry_count{};
  /// @brief Why.
  FallbackReason reason{FallbackReason::using_bridge};
};
/// @brief Effect: read the party again, to learn whether the member left.
struct ReadParty {};

/// @brief Any effect the machine can queue.
using Effect =
    std::variant<OpenOffer, OpenAnswer, AcceptAnswer, Close, ResendExchange,
                 RefreshSenders, SendFallback, ReadParty>;

/// @brief What the machine shares with its owner: the queued effects, the
/// current attempt and its times, and counts of refused events.
struct Context {
  /// @brief How long each step may take.
  Timings timings;
  /// @brief Whether the user may connect directly; fixed for the path's life.
  Reach reach{Reach::direct};
  /// @brief When the member was first seen without a path.
  std::chrono::microseconds first_seen{};
  /// @brief The attempt count both sides repeat in topology messages: the
  /// current attempt's while one runs, the next one's after falling back.
  /// A topology message with a lower count is stale and ignored; a higher
  /// one is adopted.
  std::int32_t retry_count{};
  /// @brief The current connection's attempt. It moves on when a
  /// connection opens and again when one closes or fails to open, so events
  /// of a connection that is gone name no current attempt.
  std::uint64_t attempt_id{};
  /// @brief Which side of the latest connection the user is.
  Role role{Role::offering};
  /// @brief When the latest attempt started.
  std::chrono::microseconds started{};
  /// @brief When the connection was interrupted, while it is.
  std::chrono::microseconds interrupted_at{};
  /// @brief Effects queued and not yet carried out, oldest first.
  std::deque<Effect> effects;
  /// @brief Events refused because they named an attempt that ended,
  /// answers that came after the attempt's answer, and topology messages
  /// refused because their count was stale.
  std::size_t stale_events{};
  /// @brief Events the current state does not take.
  std::size_t unexpected_events{};
};

/// @brief The transition table of one member's direct path.
///
/// An untried path offers once Timings::offer_wait has passed and offering
/// is allowed; peer ids never decide whether to offer. The user's offer
/// takes one answer; any later answer is stale. When the member's offer
/// crosses the user's unanswered one, the user keeps its own if
/// OfferArrived::keep_ours, and otherwise drops it and answers; in every
/// other state the member's offer is answered, closing a connection the
/// user holds. A reconnect request starts a new offer when its count is
/// higher than the path's, or no lower when the path is untried or bridged.
/// A connecting path connects, or falls back with
/// FallbackReason::not_connected when it fails, its answer is refused, the
/// user cannot answer the member's offer or Timings::connect runs out. A
/// connected path is heard once the member's audio arrives with a line of
/// the user's; losing the path interrupts it, and it falls back with
/// FallbackReason::using_bridge when it fails or does not recover within
/// Timings::recovery. The member asking to use the bridge closes any
/// connection and is answered in kind. A channel closing reads the party;
/// the member departing closes the connection with no fallback. A path
/// whose member was heard directly resends the bridge exchange whenever
/// that changes. At Reach::bridge_only the path never leaves untried or
/// bridged: it never offers, and refuses the member's offer, and a fresh
/// reconnect request after adopting its count, with
/// FallbackReason::bridge_only, moving the count on as any fallback does.
struct Fsm {
  /// @brief Builds the transition table.
  ///
  /// @return The Boost.SML table described above.
  auto operator()() const noexcept {
    using namespace sml;

    const auto offer_due = [](const Tick& event, const Context& context) {
      return context.reach == Reach::direct && event.may_offer &&
             event.now - context.first_seen > context.timings.offer_wait;
    };
    const auto bridge_only = [](const Context& context) {
      return context.reach == Reach::bridge_only;
    };
    const auto fresh_for_bridge_only = [](const ReconnectAsked& event,
                                          const Context& context) {
      return context.reach == Reach::bridge_only &&
             event.retry_count >= context.retry_count;
    };
    const auto connect_overdue = [](const Tick& event, const Context& context) {
      return event.now - context.started > context.timings.connect;
    };
    const auto recovery_overdue = [](const Tick& event,
                                     const Context& context) {
      return event.now - context.interrupted_at > context.timings.recovery;
    };
    const auto fresh = [](const auto& event, const Context& context) {
      return event.retry_count >= context.retry_count;
    };
    const auto newer = [](const ReconnectAsked& event, const Context& context) {
      return event.retry_count > context.retry_count;
    };
    const auto offering = [](const Context& context) {
      return context.role == Role::offering;
    };
    const auto answering = [](const Context& context) {
      return context.role == Role::answering;
    };
    const auto keep_ours = [](const OfferArrived& event) {
      return event.keep_ours;
    };
    const auto with_line = [](const Heard& event) { return event.has_line; };

    const auto offer = [](const auto& event, Context& context) {
      ++context.attempt_id;
      context.role = Role::offering;
      context.started = event.now;
      context.effects.emplace_back(OpenOffer{context.attempt_id});
    };
    const auto adopt_and_offer = [offer](const ReconnectAsked& event,
                                         Context& context) {
      context.retry_count = event.retry_count;
      offer(event, context);
    };
    const auto answer = [](const OfferArrived& event, Context& context) {
      ++context.attempt_id;
      context.role = Role::answering;
      context.started = event.now;
      context.effects.emplace_back(OpenAnswer{context.attempt_id, event.sdp});
    };
    const auto close = [](Context& context) {
      ++context.attempt_id;
      context.effects.emplace_back(Close{});
      context.effects.emplace_back(RefreshSenders{});
    };
    const auto close_heard = [](Context& context) {
      ++context.attempt_id;
      context.effects.emplace_back(Close{});
      context.effects.emplace_back(ResendExchange{});
    };
    const auto fall_back = [](FallbackReason reason) {
      return [reason](Context& context) {
        context.effects.emplace_back(SendFallback{context.retry_count, reason});
        ++context.retry_count;
      };
    };
    const auto answer_fallback = [fall_back](const FallbackAsked& event,
                                             Context& context) {
      context.retry_count = event.retry_count;
      fall_back(FallbackReason::using_bridge)(context);
    };
    const auto accept = [](const AnswerArrived& event, Context& context) {
      context.effects.emplace_back(AcceptAnswer{context.attempt_id, event.sdp});
    };
    const auto read = [](Context& context) {
      context.effects.emplace_back(ReadParty{});
    };
    const auto resend = [](Context& context) {
      context.effects.emplace_back(ResendExchange{});
    };
    const auto interrupt = [](const Disconnected& event, Context& context) {
      context.interrupted_at = event.now;
      context.effects.emplace_back(ResendExchange{});
    };
    const auto stale = [](Context& context) { ++context.stale_events; };
    const auto absorb = [] {};

    const auto not_connected = fall_back(FallbackReason::not_connected);
    const auto using_bridge = fall_back(FallbackReason::using_bridge);
    const auto refuse = fall_back(FallbackReason::bridge_only);
    const auto refuse_reconnect = [refuse](const ReconnectAsked& event,
                                           Context& context) {
      context.retry_count = event.retry_count;
      refuse(context);
    };
    const auto unopened = [](Context& context) { ++context.attempt_id; };
    const auto unanswerable = [not_connected](Context& context) {
      ++context.attempt_id;
      not_connected(context);
    };
    const auto drop_early = [close, not_connected](Context& context) {
      close(context);
      not_connected(context);
    };
    const auto drop = [close, using_bridge](Context& context) {
      close(context);
      using_bridge(context);
    };
    const auto drop_heard = [close_heard, using_bridge](Context& context) {
      close_heard(context);
      using_bridge(context);
    };
    const auto reoffer = [close, adopt_and_offer](const ReconnectAsked& event,
                                                  Context& context) {
      close(context);
      adopt_and_offer(event, context);
    };
    const auto reoffer_heard = [close_heard, adopt_and_offer](
                                   const ReconnectAsked& event,
                                   Context& context) {
      close_heard(context);
      adopt_and_offer(event, context);
    };
    const auto reanswer = [close, answer](const OfferArrived& event,
                                          Context& context) {
      close(context);
      answer(event, context);
    };
    const auto reanswer_heard = [close_heard, answer](const OfferArrived& event,
                                                      Context& context) {
      close_heard(context);
      answer(event, context);
    };
    const auto give_way = [close, answer_fallback](const FallbackAsked& event,
                                                   Context& context) {
      close(context);
      answer_fallback(event, context);
    };
    const auto give_way_heard = [close_heard, answer_fallback](
                                    const FallbackAsked& event,
                                    Context& context) {
      close_heard(context);
      answer_fallback(event, context);
    };

    return make_transition_table(
        *state<UntriedState> + event<Tick>[offer_due] / offer =
            state<OfferedState>,
        state<UntriedState> + event<Tick> / absorb,
        state<UntriedState> + event<ReconnectAsked>[fresh_for_bridge_only] /
                                  refuse_reconnect = state<BridgedState>,
        state<UntriedState> + event<ReconnectAsked>[fresh] / adopt_and_offer =
            state<OfferedState>,
        state<UntriedState> + event<ReconnectAsked> / stale,
        state<UntriedState> + event<FallbackAsked>[fresh] / answer_fallback =
            state<BridgedState>,
        state<UntriedState> + event<FallbackAsked> / stale,
        state<UntriedState> + event<OfferArrived>[bridge_only] / refuse =
            state<BridgedState>,
        state<UntriedState> + event<OfferArrived> / answer =
            state<ConnectingState>,
        state<UntriedState> + event<Departed> / absorb,
        state<UntriedState> + event<Leave> / absorb,

        state<OfferedState> + event<Tick>[connect_overdue] / drop_early =
            state<BridgedState>,
        state<OfferedState> + event<Tick> / absorb,
        state<OfferedState> + event<ReconnectAsked>[newer] / reoffer =
            state<OfferedState>,
        state<OfferedState> + event<ReconnectAsked> / stale,
        state<OfferedState> + event<FallbackAsked>[fresh] / give_way =
            state<BridgedState>,
        state<OfferedState> + event<FallbackAsked> / stale,
        state<OfferedState> + event<OfferArrived>[keep_ours] / absorb,
        state<OfferedState> + event<OfferArrived> / reanswer =
            state<ConnectingState>,
        state<OfferedState> + event<AnswerArrived> / accept =
            state<ConnectingState>,
        state<OfferedState> + event<OpenFailed> / unopened =
            state<BridgedState>,
        state<OfferedState> + event<Unsent> / close = state<BridgedState>,
        state<OfferedState> + event<Disconnected> / absorb,
        state<OfferedState> + event<Lost> / drop_early = state<BridgedState>,
        state<OfferedState> + event<ChannelClosed> / read,
        state<OfferedState> + event<Departed> / close = state<BridgedState>,
        state<OfferedState> + event<Leave> / close = state<BridgedState>,

        state<ConnectingState> + event<Tick>[connect_overdue] / drop_early =
            state<BridgedState>,
        state<ConnectingState> + event<Tick> / absorb,
        state<ConnectingState> + event<ReconnectAsked>[newer] / reoffer =
            state<OfferedState>,
        state<ConnectingState> + event<ReconnectAsked> / stale,
        state<ConnectingState> + event<FallbackAsked>[fresh] / give_way =
            state<BridgedState>,
        state<ConnectingState> + event<FallbackAsked> / stale,
        state<ConnectingState> + event<OfferArrived> / reanswer =
            state<ConnectingState>,
        state<ConnectingState> + event<AnswerArrived>[offering] / stale,
        state<ConnectingState> + event<OpenFailed>[answering] / unanswerable =
            state<BridgedState>,
        state<ConnectingState> + event<Unsent> / close = state<BridgedState>,
        state<ConnectingState> + event<AnswerRefused> / drop_early =
            state<BridgedState>,
        state<ConnectingState> + event<Connected> / resend =
            state<ConnectedState>,
        state<ConnectingState> + event<Disconnected> / absorb,
        state<ConnectingState> + event<Lost> / drop_early = state<BridgedState>,
        state<ConnectingState> + event<Heard>[with_line] =
            state<ConnectingHeardState>,
        state<ConnectingState> + event<Heard> / absorb,
        state<ConnectingState> + event<ChannelClosed> / read,
        state<ConnectingState> + event<Departed> / close = state<BridgedState>,
        state<ConnectingState> + event<Leave> / close = state<BridgedState>,

        state<ConnectingHeardState> +
            event<Tick>[connect_overdue] / drop_early = state<BridgedState>,
        state<ConnectingHeardState> + event<Tick> / absorb,
        state<ConnectingHeardState> + event<ReconnectAsked>[newer] / reoffer =
            state<OfferedState>,
        state<ConnectingHeardState> + event<ReconnectAsked> / stale,
        state<ConnectingHeardState> + event<FallbackAsked>[fresh] / give_way =
            state<BridgedState>,
        state<ConnectingHeardState> + event<FallbackAsked> / stale,
        state<ConnectingHeardState> + event<OfferArrived> / reanswer =
            state<ConnectingState>,
        state<ConnectingHeardState> + event<AnswerArrived>[offering] / stale,
        state<ConnectingHeardState> + event<Unsent> / close =
            state<BridgedState>,
        state<ConnectingHeardState> + event<Connected> / resend =
            state<HeardState>,
        state<ConnectingHeardState> + event<Disconnected> / absorb,
        state<ConnectingHeardState> + event<Lost> / drop_early =
            state<BridgedState>,
        state<ConnectingHeardState> + event<Heard> / absorb,
        state<ConnectingHeardState> + event<ChannelClosed> / read,
        state<ConnectingHeardState> + event<Departed> / close =
            state<BridgedState>,
        state<ConnectingHeardState> + event<Leave> / close =
            state<BridgedState>,

        state<ConnectedState> + event<Tick> / absorb,
        state<ConnectedState> + event<ReconnectAsked>[newer] / reoffer =
            state<OfferedState>,
        state<ConnectedState> + event<ReconnectAsked> / stale,
        state<ConnectedState> + event<FallbackAsked>[fresh] / give_way =
            state<BridgedState>,
        state<ConnectedState> + event<FallbackAsked> / stale,
        state<ConnectedState> + event<OfferArrived> / reanswer =
            state<ConnectingState>,
        state<ConnectedState> + event<AnswerArrived>[offering] / stale,
        state<ConnectedState> + event<Unsent> / close = state<BridgedState>,
        state<ConnectedState> + event<Connected> / absorb,
        state<ConnectedState> + event<Disconnected> / interrupt =
            state<InterruptedState>,
        state<ConnectedState> + event<Lost> / drop = state<BridgedState>,
        state<ConnectedState> + event<Heard>[with_line] / resend =
            state<HeardState>,
        state<ConnectedState> + event<Heard> / absorb,
        state<ConnectedState> + event<ChannelClosed> / read,
        state<ConnectedState> + event<Departed> / close = state<BridgedState>,
        state<ConnectedState> + event<Leave> / close = state<BridgedState>,

        state<HeardState> + event<Tick> / absorb,
        state<HeardState> + event<ReconnectAsked>[newer] / reoffer_heard =
            state<OfferedState>,
        state<HeardState> + event<ReconnectAsked> / stale,
        state<HeardState> + event<FallbackAsked>[fresh] / give_way_heard =
            state<BridgedState>,
        state<HeardState> + event<FallbackAsked> / stale,
        state<HeardState> + event<OfferArrived> / reanswer_heard =
            state<ConnectingState>,
        state<HeardState> + event<AnswerArrived>[offering] / stale,
        state<HeardState> + event<Unsent> / close_heard = state<BridgedState>,
        state<HeardState> + event<Connected> / absorb,
        state<HeardState> + event<Disconnected> / interrupt =
            state<InterruptedHeardState>,
        state<HeardState> + event<Lost> / drop_heard = state<BridgedState>,
        state<HeardState> + event<Heard> / absorb,
        state<HeardState> + event<ChannelClosed> / read,
        state<HeardState> + event<Departed> / close_heard = state<BridgedState>,
        state<HeardState> + event<Leave> / close_heard = state<BridgedState>,

        state<InterruptedState> + event<Tick>[recovery_overdue] / drop =
            state<BridgedState>,
        state<InterruptedState> + event<Tick> / absorb,
        state<InterruptedState> + event<ReconnectAsked>[newer] / reoffer =
            state<OfferedState>,
        state<InterruptedState> + event<ReconnectAsked> / stale,
        state<InterruptedState> + event<FallbackAsked>[fresh] / give_way =
            state<BridgedState>,
        state<InterruptedState> + event<FallbackAsked> / stale,
        state<InterruptedState> + event<OfferArrived> / reanswer =
            state<ConnectingState>,
        state<InterruptedState> + event<AnswerArrived>[offering] / stale,
        state<InterruptedState> + event<Unsent> / close = state<BridgedState>,
        state<InterruptedState> + event<Connected> / resend =
            state<ConnectedState>,
        state<InterruptedState> + event<Disconnected> / absorb,
        state<InterruptedState> + event<Lost> / drop = state<BridgedState>,
        state<InterruptedState> + event<Heard>[with_line] =
            state<InterruptedHeardState>,
        state<InterruptedState> + event<Heard> / absorb,
        state<InterruptedState> + event<ChannelClosed> / read,
        state<InterruptedState> + event<Departed> / close = state<BridgedState>,
        state<InterruptedState> + event<Leave> / close = state<BridgedState>,

        state<InterruptedHeardState> + event<Tick>[recovery_overdue] / drop =
            state<BridgedState>,
        state<InterruptedHeardState> + event<Tick> / absorb,
        state<InterruptedHeardState> + event<ReconnectAsked>[newer] / reoffer =
            state<OfferedState>,
        state<InterruptedHeardState> + event<ReconnectAsked> / stale,
        state<InterruptedHeardState> + event<FallbackAsked>[fresh] / give_way =
            state<BridgedState>,
        state<InterruptedHeardState> + event<FallbackAsked> / stale,
        state<InterruptedHeardState> + event<OfferArrived> / reanswer =
            state<ConnectingState>,
        state<InterruptedHeardState> + event<AnswerArrived>[offering] / stale,
        state<InterruptedHeardState> + event<Unsent> / close =
            state<BridgedState>,
        state<InterruptedHeardState> + event<Connected> / resend =
            state<HeardState>,
        state<InterruptedHeardState> + event<Disconnected> / absorb,
        state<InterruptedHeardState> + event<Lost> / drop = state<BridgedState>,
        state<InterruptedHeardState> + event<Heard> / absorb,
        state<InterruptedHeardState> + event<ChannelClosed> / read,
        state<InterruptedHeardState> + event<Departed> / close =
            state<BridgedState>,
        state<InterruptedHeardState> + event<Leave> / close =
            state<BridgedState>,

        state<BridgedState> + event<Tick> / absorb,
        state<BridgedState> +
            event<ReconnectAsked>[fresh_for_bridge_only] / refuse_reconnect,
        state<BridgedState> + event<ReconnectAsked>[fresh] / adopt_and_offer =
            state<OfferedState>,
        state<BridgedState> + event<ReconnectAsked> / stale,
        state<BridgedState> + event<FallbackAsked>[fresh] / answer_fallback,
        state<BridgedState> + event<FallbackAsked> / stale,
        state<BridgedState> + event<OfferArrived>[bridge_only] / refuse,
        state<BridgedState> + event<OfferArrived> / answer =
            state<ConnectingState>,
        state<BridgedState> + event<AnswerArrived>[offering] / stale,
        state<BridgedState> + event<Departed> / absorb,
        state<BridgedState> + event<Leave> / absorb);
  }
};

/// @brief An event that names the attempt it belongs to.
template <class Event>
concept AttemptEvent = requires(const Event& event) {
  { event.attempt_id } -> std::convertible_to<std::uint64_t>;
};

/// @brief The direct path to one member: the machine with its context and
/// an event filter that drops events of attempts that ended.
///
/// Not copyable or movable: the machine refers to the context by address.
/// Used by one thread at a time.
class DirectLink {
 public:
  /// @brief Starts untried.
  ///
  /// @param timings How long each step may take.
  /// @param first_seen When the member was first seen without a path.
  /// @param reach Whether the user may connect directly.
  DirectLink(Timings timings, std::chrono::microseconds first_seen,
             Reach reach = Reach::direct)
      : context_{.timings = timings, .reach = reach, .first_seen = first_seen},
        machine_(context_) {}
  /// @brief Not copyable: the machine holds the context's address.
  DirectLink(const DirectLink&) = delete;
  /// @brief Not copyable: the machine holds the context's address.
  ///
  /// @return Never returns.
  auto operator=(const DirectLink&) -> DirectLink& = delete;

  /// @brief Feeds an event.
  ///
  /// @tparam Event One of the event types above.
  /// @param event The event.
  /// @return True when a transition took it; false when it names an attempt
  ///     that ended (counted as stale) or the current state has no
  ///     transition for it (counted as unexpected).
  template <class Event>
  [[nodiscard]] auto process(const Event& event) -> bool {
    if constexpr (AttemptEvent<Event>) {
      if (event.attempt_id != context_.attempt_id) {
        ++context_.stale_events;
        return false;
      }
    }
    if (machine_.process_event(event)) return true;
    ++context_.unexpected_events;
    return false;
  }

  /// @brief Takes the effects queued so far.
  ///
  /// @return The effects, oldest first.
  auto take_effects() -> std::deque<Effect> {
    std::deque<Effect> taken;
    taken.swap(context_.effects);
    return taken;
  }

  /// @brief Where the path stands.
  ///
  /// @return The stage of the current machine state.
  auto stage() const noexcept -> Stage {
    if (machine_.is(sml::state<UntriedState>)) return Stage::untried;
    if (machine_.is(sml::state<OfferedState>) ||
        machine_.is(sml::state<ConnectingState>) ||
        machine_.is(sml::state<ConnectingHeardState>))
      return Stage::connecting;
    if (machine_.is(sml::state<ConnectedState>)) return Stage::connected;
    if (machine_.is(sml::state<HeardState>)) return Stage::heard;
    if (machine_.is(sml::state<InterruptedState>) ||
        machine_.is(sml::state<InterruptedHeardState>))
      return Stage::interrupted;
    return Stage::bridged;
  }

  /// @brief Whether the member is heard directly only, so the bridge is not
  /// to carry them.
  ///
  /// @return True at Stage::heard.
  auto carries() const noexcept -> bool { return stage() == Stage::heard; }

  /// @brief Whether the user's audio goes out on the connection, when it
  /// has a line for it.
  ///
  /// @return True at Stage::connected and Stage::heard.
  auto sends() const noexcept -> bool {
    return stage() == Stage::connected || stage() == Stage::heard;
  }

  /// @brief The path's data.
  ///
  /// @return The context; valid while the path lives.
  auto context() const noexcept -> const Context& { return context_; }

 private:
  /// @brief The path's data.
  Context context_;
  /// @brief The machine, bound to `context_`.
  sml::sm<Fsm> machine_;
};

}  // namespace libchiaking::party::direct_link

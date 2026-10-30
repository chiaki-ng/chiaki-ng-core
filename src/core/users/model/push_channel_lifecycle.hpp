/// @file
/// @brief Declares the state machine of an account's PSN push channel: when
/// it connects, when it rests after a failed attempt or a drop, and when it
/// closes.
///
/// One channel serves everyone listening for the account, so a connection is
/// made only at the start, after a failed attempt and after the open
/// connection dropped, and never while one is open: a connection that comes
/// up beside a party membership can cost the user that membership. The
/// machine only decides; its owner connects, waits, closes and tells the
/// listeners.
#pragma once

#include "libchiaking/detail/users/ps_user.hpp"

#include <boost/sml.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <variant>

namespace libchiaking::users::push_channel {
/// @brief Boost.SML, which the machine is written in.
namespace sml = boost::sml;

/// @brief Where the channel stands.
enum class Stage : std::uint8_t {
  /// @brief A connection is being made.
  connecting,
  /// @brief The connection is open and pushes arrive.
  open,
  /// @brief An attempt failed or the connection dropped; the channel waits
  /// before it connects again.
  resting,
  /// @brief Nobody listens any more; the connection is being closed.
  closing,
  /// @brief The channel holds nothing and makes no more connections.
  closed,
};

/// @brief What the listeners are told.
enum class News : std::uint8_t {
  /// @brief The connection is open.
  opened,
  /// @brief An attempt to connect failed.
  open_failed,
  /// @brief The open connection dropped.
  dropped,
};

/// @brief How long the channel rests before connecting again. Plain data.
struct Timings {
  /// @brief The rest after the first failure in a row: a failed attempt, or
  /// a drop of a connection that stayed up less than #steady_after.
  std::chrono::milliseconds first_pause{std::chrono::seconds{3}};
  /// @brief The longest rest: each further failure in a row doubles the
  /// rest up to this.
  std::chrono::milliseconds longest_pause{std::chrono::seconds{60}};
  /// @brief How long a connection must stay up for its drop to start a new
  /// row of failures rather than add to the current one.
  std::chrono::milliseconds steady_after{std::chrono::seconds{60}};
};

/// @brief Machine state before Begin; never projected.
struct NewState {};
/// @brief Machine state behind Stage::connecting.
struct ConnectingState {};
/// @brief Machine state behind Stage::open.
struct OpenState {};
/// @brief Machine state behind Stage::resting.
struct RestingState {};
/// @brief Machine state behind Stage::closing.
struct ClosingState {};
/// @brief Machine state behind Stage::closed.
struct ClosedState {};

/// @brief Event: someone started listening, so the channel starts; fed once,
/// by PushChannelLifecycle's constructor.
struct Begin {};
/// @brief Event: the attempt's connection is open.
struct Opened {
  /// @brief The attempt.
  std::uint64_t attempt{};
};
/// @brief Event: the attempt could not connect.
struct OpenFailed {
  /// @brief The attempt.
  std::uint64_t attempt{};
  /// @brief Why.
  Unanswered why{};
};
/// @brief Event: the attempt's open connection dropped.
struct Dropped {
  /// @brief The attempt.
  std::uint64_t attempt{};
  /// @brief How long the connection had been open.
  std::chrono::milliseconds up_for{};
};
/// @brief Event: the rest after the attempt is over.
struct RestOver {
  /// @brief The attempt.
  std::uint64_t attempt{};
};
/// @brief Event: someone else started listening while the channel rests.
struct Wanted {};
/// @brief Event: nobody listens any more.
struct Unwanted {};
/// @brief Event: the attempt's connection, if it had one, is closed.
struct Closed {
  /// @brief The attempt.
  std::uint64_t attempt{};
};

/// @brief Effect: connect.
struct Connect {
  /// @brief The attempt the connection belongs to.
  std::uint64_t attempt{};
};
/// @brief Effect: tell every listener.
struct Announce {
  /// @brief What happened.
  News news{News::opened};
  /// @brief Why the attempt failed, for News::open_failed.
  std::optional<Unanswered> why;
};
/// @brief Effect: wait, then feed RestOver, or Wanted or Unwanted when one
/// comes first.
struct Rest {
  /// @brief The attempt the rest follows.
  std::uint64_t attempt{};
  /// @brief How long.
  std::chrono::milliseconds pause{};
};
/// @brief Effect: close the attempt's connection, if it has one, then feed
/// Closed.
struct Close {
  /// @brief The attempt.
  std::uint64_t attempt{};
};

/// @brief Any effect the machine can queue.
using Effect = std::variant<Connect, Announce, Rest, Close>;

/// @brief The machine's data.
struct Context {
  /// @brief How long each rest lasts.
  Timings timings;
  /// @brief The current attempt; 0 before the first.
  std::uint64_t attempt{};
  /// @brief Failures in a row: failed attempts, and drops of connections
  /// that did not stay up for Timings::steady_after.
  std::size_t failures{};
  /// @brief Whether a new listener already cut a rest short since the
  /// connection last opened.
  bool cut_short{};
  /// @brief Effects queued and not yet carried out, oldest first.
  std::deque<Effect> effects;
  /// @brief Events that named an earlier attempt.
  std::size_t stale_events{};
  /// @brief Events the current state does not take.
  std::size_t unexpected_events{};

  /// @brief The rest after the latest failure.
  ///
  /// @return Timings::first_pause doubled for each failure in a row after
  ///     the first, at most Timings::longest_pause.
  auto failure_pause() const noexcept -> std::chrono::milliseconds {
    auto pause = timings.first_pause;
    for (std::size_t doubled = 1;
         doubled < failures && pause < timings.longest_pause; ++doubled)
      pause *= 2;
    return pause < timings.longest_pause ? pause : timings.longest_pause;
  }
};

/// @brief The transition table of a push channel.
///
/// Connecting: an open connection is announced; a failure is announced and
/// rested after for longer each time in a row. Open: a drop is announced and
/// rested after; it counts as one more failure in the row unless the
/// connection stayed up for Timings::steady_after, which starts a new row;
/// nobody listening closes. Resting: the rest ending connects; a new
/// listener connects at once the first time only until the connection opens
/// again, so listeners coming and going cannot undo the backoff; nobody
/// listening ends the channel, which holds nothing then. Closing ends once
/// closed. A new listener changes nothing while connecting or open.
struct Fsm {
  /// @brief Builds the transition table.
  ///
  /// @return The Boost.SML table described above.
  auto operator()() const noexcept {
    using namespace sml;

    const auto connect = [](Context& context) {
      ++context.attempt;
      context.effects.emplace_back(Connect{context.attempt});
    };
    const auto opened = [](Context& context) {
      context.cut_short = false;
      context.effects.emplace_back(Announce{News::opened, std::nullopt});
    };
    const auto failed = [](const OpenFailed& event, Context& context) {
      ++context.failures;
      context.effects.emplace_back(Announce{News::open_failed, event.why});
      context.effects.emplace_back(
          Rest{context.attempt, context.failure_pause()});
    };
    const auto dropped = [](const Dropped& event, Context& context) {
      if (event.up_for >= context.timings.steady_after) context.failures = 0;
      ++context.failures;
      context.effects.emplace_back(Announce{News::dropped, std::nullopt});
      context.effects.emplace_back(
          Rest{context.attempt, context.failure_pause()});
    };
    const auto cut_short = [](Context& context) {
      context.cut_short = true;
      ++context.attempt;
      context.effects.emplace_back(Connect{context.attempt});
    };
    const auto may_cut_short = [](const Context& context) {
      return !context.cut_short;
    };
    const auto close = [](Context& context) {
      context.effects.emplace_back(Close{context.attempt});
    };
    const auto absorb = [] {};

    return make_transition_table(
        *state<NewState> + event<Begin> / connect = state<ConnectingState>,
        state<ConnectingState> + event<Opened> / opened = state<OpenState>,
        state<ConnectingState> + event<OpenFailed> / failed =
            state<RestingState>,
        state<ConnectingState> + event<Wanted> / absorb,
        state<ConnectingState> + event<Unwanted> / close = state<ClosingState>,
        state<OpenState> + event<Dropped> / dropped = state<RestingState>,
        state<OpenState> + event<Wanted> / absorb,
        state<OpenState> + event<Unwanted> / close = state<ClosingState>,
        state<RestingState> + event<RestOver> / connect =
            state<ConnectingState>,
        state<RestingState> + event<Wanted>[may_cut_short] / cut_short =
            state<ConnectingState>,
        state<RestingState> + event<Wanted> / absorb,
        state<RestingState> + event<Unwanted> = state<ClosedState>,
        state<ClosingState> + event<Closed> = state<ClosedState>,
        state<ClosingState> + event<Wanted> / absorb,
        state<ClosingState> + event<Unwanted> / absorb,
        state<ClosedState> + event<Wanted> / absorb,
        state<ClosedState> + event<Unwanted> / absorb);
  }
};

/// @brief A push channel's machine with its context.
///
/// Not copyable or movable: the machine refers to the context by address.
/// Used by one thread, the channel's.
class PushChannelLifecycle {
 public:
  /// @brief Starts a channel: queues the first Connect.
  ///
  /// @param timings How long each rest lasts.
  explicit PushChannelLifecycle(Timings timings)
      : context_{.timings = timings}, machine_(context_) {
    static_cast<void>(machine_.process_event(Begin{}));
  }
  /// @brief Not copyable: the machine holds the context's address.
  PushChannelLifecycle(const PushChannelLifecycle&) = delete;
  /// @brief Not copyable: the machine holds the context's address.
  ///
  /// @return Never returns.
  auto operator=(const PushChannelLifecycle&) -> PushChannelLifecycle& = delete;

  /// @brief Feeds an event.
  ///
  /// @tparam Event One of the event types above other than Begin.
  /// @param event The event.
  /// @return Whether the current state took it; false counts it in
  ///     Context::stale_events when it names an earlier attempt, otherwise
  ///     in Context::unexpected_events.
  template <class Event>
  [[nodiscard]] auto process(const Event& event) -> bool {
    if constexpr (requires { event.attempt; }) {
      if (event.attempt != context_.attempt) {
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

  /// @brief Where the channel stands.
  ///
  /// @return The stage of the current machine state.
  auto stage() const noexcept -> Stage {
    if (machine_.is(sml::state<ConnectingState>)) return Stage::connecting;
    if (machine_.is(sml::state<OpenState>)) return Stage::open;
    if (machine_.is(sml::state<RestingState>)) return Stage::resting;
    if (machine_.is(sml::state<ClosingState>)) return Stage::closing;
    return Stage::closed;
  }

  /// @brief Reads the machine's data, for its counts.
  ///
  /// @return The context.
  auto context() const noexcept -> const Context& { return context_; }

 private:
  /// @brief The channel's data.
  Context context_;
  /// @brief The machine, bound to `context_`.
  sml::sm<Fsm> machine_;
};

}  // namespace libchiaking::users::push_channel

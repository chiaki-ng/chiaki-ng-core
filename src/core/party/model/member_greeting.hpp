/// @file
/// @brief Declares the state machine of one member greeting channel: who
/// says hello, and when the user's table goes out.
///
/// The side that opened a greeting channel greets as soon as it opens. The
/// other side says hello every MemberGreeting::hello_interval until
/// anything arrives. Each side sends its user table once, with its first
/// answer. The machine only decides; the owner sends what it asks for.
#pragma once

#include <boost/sml.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <variant>

namespace libchiaking::party::member_greeting {
/// @brief Boost.SML, which the machine is written in.
namespace sml = boost::sml;

/// @brief Where a greeting stands.
enum class Stage : std::uint8_t {
  /// @brief The user opened the channel and waits for it to open or for
  /// the member to speak.
  answering,
  /// @brief The member opened the channel; the user says hello until they
  /// answer.
  calling,
  /// @brief Both sides spoke; the user's table went out.
  greeted,
};

/// @brief Which side opened the channel.
enum class Opener : std::uint8_t {
  /// @brief The user.
  user,
  /// @brief The member.
  member,
};

/// @brief Machine state before Begin; never projected.
struct NewState {};
/// @brief Machine state behind Stage::answering.
struct AnsweringState {};
/// @brief Machine state behind Stage::calling.
struct CallingState {};
/// @brief Machine state behind Stage::greeted.
struct GreetedState {};

/// @brief Event: the greeting starts; fed once, by MemberGreeting's
/// constructor.
struct Begin {
  /// @brief Which side opened the channel.
  Opener opener{Opener::user};
};
/// @brief Event: the channel the user opened is open.
struct Opened {};
/// @brief Event: a message arrived.
struct Arrived {
  /// @brief Whether it is the hello.
  bool hello{};
};
/// @brief Event: time passed.
struct Tick {
  /// @brief The current time.
  std::chrono::microseconds now{};
};

/// @brief Effect: say hello.
struct SayHello {};
/// @brief Effect: send the user's table.
struct SendTable {};

/// @brief Any effect the machine can queue.
using Effect = std::variant<SayHello, SendTable>;

/// @brief The machine's data.
struct Context {
  /// @brief How often the calling side says hello.
  std::chrono::microseconds hello_interval{};
  /// @brief When the user last said hello while calling.
  std::optional<std::chrono::microseconds> said_hello;
  /// @brief Effects queued and not yet carried out, oldest first.
  std::deque<Effect> effects;
  /// @brief Events the current state does not take.
  std::size_t unexpected_events{};
};

/// @brief The transition table of one greeting channel.
///
/// Answering: the channel opening, or a hello, is answered with hello and
/// the table; any other first message with the table alone. Calling: a
/// tick says hello when none was said within the interval; the first
/// message is answered with the table. Greeted takes everything without
/// answering.
struct Fsm {
  /// @brief Builds the transition table.
  ///
  /// @return The Boost.SML table described above.
  auto operator()() const noexcept {
    using namespace sml;

    const auto by_member = [](const Begin& event) {
      return event.opener == Opener::member;
    };
    const auto is_hello = [](const Arrived& event) { return event.hello; };
    const auto hello_due = [](const Tick& event, const Context& context) {
      return !context.said_hello ||
             event.now - *context.said_hello >= context.hello_interval;
    };
    const auto greet = [](Context& context) {
      context.effects.emplace_back(SayHello{});
      context.effects.emplace_back(SendTable{});
    };
    const auto table = [](Context& context) {
      context.effects.emplace_back(SendTable{});
    };
    const auto call = [](const Tick& event, Context& context) {
      context.said_hello = event.now;
      context.effects.emplace_back(SayHello{});
    };
    const auto absorb = [] {};

    return make_transition_table(
        *state<NewState> + event<Begin>[by_member] = state<CallingState>,
        state<NewState> + event<Begin> = state<AnsweringState>,
        state<AnsweringState> + event<Opened> / greet = state<GreetedState>,
        state<AnsweringState> + event<Arrived>[is_hello] / greet =
            state<GreetedState>,
        state<AnsweringState> + event<Arrived> / table = state<GreetedState>,
        state<AnsweringState> + event<Tick> / absorb,
        state<CallingState> + event<Tick>[hello_due] / call,
        state<CallingState> + event<Tick> / absorb,
        state<CallingState> + event<Arrived> / table = state<GreetedState>,
        state<CallingState> + event<Opened> / absorb,
        state<GreetedState> + event<Opened> / absorb,
        state<GreetedState> + event<Arrived> / absorb,
        state<GreetedState> + event<Tick> / absorb);
  }
};

/// @brief One greeting channel's machine with its context.
///
/// Not copyable or movable: the machine refers to the context by address.
/// Used by one thread at a time.
class MemberGreeting {
 public:
  /// @brief How often the calling side says hello.
  static constexpr std::chrono::seconds hello_interval{3};

  /// @brief Starts a greeting.
  ///
  /// @param opener Which side opened the channel: the user's channel
  ///     answers, the member's calls.
  explicit MemberGreeting(Opener opener)
      : context_{.hello_interval = hello_interval}, machine_(context_) {
    static_cast<void>(machine_.process_event(Begin{opener}));
  }
  /// @brief Not copyable: the machine holds the context's address.
  MemberGreeting(const MemberGreeting&) = delete;
  /// @brief Not copyable: the machine holds the context's address.
  ///
  /// @return Never returns.
  auto operator=(const MemberGreeting&) -> MemberGreeting& = delete;

  /// @brief Feeds an event.
  ///
  /// @tparam Event One of the event types above.
  /// @param event The event.
  /// @return Whether the current state took it; false counts it in
  ///     Context::unexpected_events.
  template <class Event>
  [[nodiscard]] auto process(const Event& event) -> bool {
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

  /// @brief Where the greeting stands.
  ///
  /// @return The stage of the current machine state.
  auto stage() const noexcept -> Stage {
    if (machine_.is(sml::state<AnsweringState>)) return Stage::answering;
    if (machine_.is(sml::state<CallingState>)) return Stage::calling;
    return Stage::greeted;
  }

 private:
  /// @brief The greeting's data.
  Context context_;
  /// @brief The machine, bound to `context_`.
  sml::sm<Fsm> machine_;
};

}  // namespace libchiaking::party::member_greeting

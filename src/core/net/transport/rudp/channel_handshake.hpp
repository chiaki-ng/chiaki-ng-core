/// @file
/// @brief Declares the state machine of one data channel's RUDP handshake
/// between two party members, in both the ordered case, where one side
/// sends its init after the other's arrived, and the simultaneous case,
/// where both inits cross.
///
/// The machine only decides. Each event queues the frames to send in its
/// context; the owner encodes them with ChannelFrameCodec and sends them.
/// The channel may lose frames, so a repeated init or init reply is
/// answered again every time it arrives. Once established, the exchange
/// also carries data frames both ways; each one this side sends moves its
/// counter on by one, and each one the other side sends is acknowledged.
/// This side's latest data frame is sent again with every keepalive until
/// the other side acknowledges it.
#pragma once

#include "src/core/net/transport/rudp/channel_frame_codec.hpp"

#include <boost/sml.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <variant>
#include <vector>

namespace libchiaking::net::transport::rudp::channel_handshake {
/// @brief Boost.SML, which the machine is written in.
namespace sml = boost::sml;

/// @brief Where a channel's handshake stands.
enum class Stage : std::uint8_t {
  /// @brief Nothing sent or received.
  idle,
  /// @brief The other side's init arrived; this side may not send its own
  /// yet.
  held,
  /// @brief This side's init is out; the other side's has not arrived.
  offered,
  /// @brief Both inits are out; this side answered the other's by sending
  /// its own, and waits for the other side's reply.
  crossed,
  /// @brief Both inits are out and this side replied to the other's.
  replied,
  /// @brief The other side replied to or acknowledged this side's init.
  established,
};

/// @brief When this side sends its own init.
enum class Pace : std::uint8_t {
  /// @brief Once the owner says it may: an init that arrives first is held
  /// until then and then answered with this side's init alone.
  when_ready,
  /// @brief As soon as the other side's init arrives, followed at once by
  /// the reply to it.
  at_once,
};

/// @brief Machine state behind Stage::idle.
struct IdleState {};
/// @brief Machine state behind Stage::held.
struct HeldState {};
/// @brief Machine state behind Stage::offered.
struct OfferedState {};
/// @brief Machine state behind Stage::crossed.
struct CrossedState {};
/// @brief Machine state behind Stage::replied.
struct RepliedState {};
/// @brief Machine state behind Stage::established.
struct EstablishedState {};

/// @brief Event: this side may send its init now.
struct Greet {};
/// @brief Event: this side may answer an init it holds with its own.
struct Ready {};
/// @brief Event: the other side's init arrived.
struct TheirInit {
  /// @brief The init's counter.
  std::uint16_t counter{};
  /// @brief Whether this side may send its own init now; read only at
  /// Pace::when_ready.
  bool ready{};
};
/// @brief Event: the other side replied to an init.
struct TheirReply {
  /// @brief The reply's counter.
  std::uint16_t counter{};
};
/// @brief Event: the other side acknowledged this side's reply.
struct TheirAck {};
/// @brief Event: the other side's keepalive arrived.
struct TheirKeepalive {
  /// @brief The keepalive's counter.
  std::uint16_t counter{};
};
/// @brief Event: the other side's data frame arrived.
struct TheirData {
  /// @brief The data frame's counter.
  std::uint16_t counter{};
};
/// @brief Event: this side has a message to send in a data frame; taken
/// only once the exchange is established. It replaces a data frame not yet
/// acknowledged.
struct OwnData {
  /// @brief The message.
  std::vector<std::byte> message;
};
/// @brief Event: the other side acknowledged a data frame.
struct TheirDataAck {
  /// @brief The acknowledged data frame's counter plus one.
  std::uint16_t acknowledged{};
};

/// @brief Effect: send this side's init.
struct SendInit {
  /// @brief This side's counter.
  std::uint16_t counter{};
};
/// @brief Effect: reply to the other side's init.
struct SendInitReply {
  /// @brief This side's counter.
  std::uint16_t counter{};
  /// @brief The init's counter plus one.
  std::uint16_t acknowledged{};
};
/// @brief Effect: acknowledge the other side's reply.
struct SendAck {
  /// @brief This side's counter plus one.
  std::uint16_t counter{};
  /// @brief The reply's counter plus one.
  std::uint16_t acknowledged{};
};
/// @brief Effect: send a keepalive.
struct SendKeepalive {
  /// @brief This side's next counter: its counter plus one and the data
  /// frames it sent.
  std::uint16_t counter{};
};
/// @brief Effect: answer the other side's keepalive.
struct SendKeepaliveAck {
  /// @brief This side's next counter, as in SendKeepalive.
  std::uint16_t counter{};
  /// @brief The keepalive's counter.
  std::uint16_t acknowledged{};
};
/// @brief Effect: send a data frame.
struct SendData {
  /// @brief This side's next counter before the frame, which the frame
  /// carries.
  std::uint16_t counter{};
  /// @brief The message.
  std::vector<std::byte> message;
};
/// @brief Effect: acknowledge the other side's data frame at once.
struct SendDataAck {
  /// @brief This side's next counter, as in SendKeepalive.
  std::uint16_t counter{};
  /// @brief The data frame's counter plus one.
  std::uint16_t acknowledged{};
};

/// @brief Any frame the machine can ask for.
using Effect = std::variant<SendInit, SendInitReply, SendAck, SendKeepalive,
                            SendKeepaliveAck, SendData, SendDataAck>;

/// @brief The machine's data: this side's counter and pace, the frames
/// asked for and the events refused.
struct Context {
  /// @brief This side's counter; it does not change during an exchange.
  std::uint16_t counter{};
  /// @brief Data frames this side sent; its next counter is counter plus
  /// one plus this.
  std::uint16_t sent{};
  /// @brief This side's latest data frame, until the other side
  /// acknowledges it.
  std::optional<SendData> unacked;
  /// @brief When this side sends its init.
  Pace pace{Pace::when_ready};
  /// @brief Frames asked for and not yet taken, oldest first.
  std::deque<Effect> effects;
  /// @brief Events the current state does not take.
  std::size_t unexpected_events{};
};

/// @brief The transition table of one channel's handshake.
///
/// An init from the other side is answered with this side's init and a
/// reply at Pace::at_once, or, at Pace::when_ready, held until Greet or
/// Ready and then answered with this side's init alone; once this side's
/// init is out, every init is answered with a reply. A reply is
/// acknowledged every time it arrives, and establishes the exchange once
/// this side's init is out; an acknowledgement establishes it too. Every
/// keepalive gets a keepalive and a keepalive acknowledgement back, and
/// every data frame an acknowledgement, in every state. This side sends a
/// data frame only once established, and sends its unacknowledged one again
/// after each keepalive. Once data frames went out, replies and
/// acknowledgements carry this side's next counter. An init arriving once
/// established starts the exchange over on the other side: it is replied
/// to, and the unacknowledged data frame is dropped.
struct Fsm {
  /// @brief Builds the transition table.
  ///
  /// @return The Boost.SML table described above.
  auto operator()() const noexcept {
    using namespace sml;

    const auto at_once = [](const Context& context) {
      return context.pace == Pace::at_once;
    };
    const auto ready = [](const TheirInit& event) { return event.ready; };
    const auto send_init = [](Context& context) {
      context.effects.emplace_back(SendInit{context.counter});
    };
    const auto hold = [](const TheirInit&, Context&) {};
    const auto next = [](const Context& context) {
      return static_cast<std::uint16_t>(context.counter + 1U + context.sent);
    };
    const auto reply_counter = [next](const Context& context) {
      return context.sent == 0 ? context.counter : next(context);
    };
    const auto send_reply = [reply_counter](const TheirInit& event,
                                            Context& context) {
      context.effects.emplace_back(
          SendInitReply{reply_counter(context),
                        static_cast<std::uint16_t>(event.counter + 1U)});
    };
    const auto restart = [send_reply](const TheirInit& event,
                                      Context& context) {
      context.unacked.reset();
      send_reply(event, context);
    };
    const auto send_init_and_reply = [](const TheirInit& event,
                                        Context& context) {
      context.effects.emplace_back(SendInit{context.counter});
      context.effects.emplace_back(SendInitReply{
          context.counter, static_cast<std::uint16_t>(event.counter + 1U)});
    };
    const auto send_ack = [next](const TheirReply& event, Context& context) {
      context.effects.emplace_back(SendAck{
          next(context), static_cast<std::uint16_t>(event.counter + 1U)});
    };
    const auto keep_alive = [next](const TheirKeepalive& event,
                                   Context& context) {
      const auto own = next(context);
      context.effects.emplace_back(SendKeepalive{own});
      context.effects.emplace_back(SendKeepaliveAck{own, event.counter});
      if (context.unacked) context.effects.emplace_back(*context.unacked);
    };
    const auto acknowledged = [](const TheirDataAck& event, Context& context) {
      if (context.unacked &&
          event.acknowledged ==
              static_cast<std::uint16_t>(context.unacked->counter + 1U))
        context.unacked.reset();
    };
    const auto acknowledge = [next](const TheirData& event, Context& context) {
      context.effects.emplace_back(SendDataAck{
          next(context), static_cast<std::uint16_t>(event.counter + 1U)});
    };
    const auto send_data = [next](const OwnData& event, Context& context) {
      context.unacked = SendData{next(context), event.message};
      context.effects.emplace_back(*context.unacked);
      ++context.sent;
    };
    const auto absorb = [] {};

    return make_transition_table(
        *state<IdleState> + event<TheirInit>[at_once] / send_init_and_reply =
            state<RepliedState>,
        state<IdleState> + event<TheirInit>[ready] / send_init =
            state<CrossedState>,
        state<IdleState> + event<TheirInit> / hold = state<HeldState>,
        state<IdleState> + event<Greet> / send_init = state<OfferedState>,
        state<IdleState> + event<Ready> / absorb,
        state<IdleState> + event<TheirReply> / send_ack,
        state<IdleState> + event<TheirKeepalive> / keep_alive,
        state<IdleState> + event<TheirData> / acknowledge,

        state<HeldState> + event<TheirInit>[ready] / send_init =
            state<CrossedState>,
        state<HeldState> + event<TheirInit> / hold,
        state<HeldState> + event<Greet> / send_init = state<CrossedState>,
        state<HeldState> + event<Ready> / send_init = state<CrossedState>,
        state<HeldState> + event<TheirReply> / send_ack,
        state<HeldState> + event<TheirKeepalive> / keep_alive,
        state<HeldState> + event<TheirData> / acknowledge,

        state<OfferedState> + event<TheirInit> / send_reply =
            state<RepliedState>,
        state<OfferedState> + event<Greet> / absorb,
        state<OfferedState> + event<Ready> / absorb,
        state<OfferedState> + event<TheirReply> / send_ack =
            state<EstablishedState>,
        state<OfferedState> + event<TheirAck> = state<EstablishedState>,
        state<OfferedState> + event<TheirKeepalive> / keep_alive,
        state<OfferedState> + event<TheirData> / acknowledge,

        state<CrossedState> + event<TheirInit> / send_reply =
            state<RepliedState>,
        state<CrossedState> + event<Greet> / absorb,
        state<CrossedState> + event<Ready> / absorb,
        state<CrossedState> + event<TheirReply> / send_ack =
            state<EstablishedState>,
        state<CrossedState> + event<TheirAck> = state<EstablishedState>,
        state<CrossedState> + event<TheirKeepalive> / keep_alive,
        state<CrossedState> + event<TheirData> / acknowledge,

        state<RepliedState> + event<TheirInit> / send_reply,
        state<RepliedState> + event<Greet> / absorb,
        state<RepliedState> + event<Ready> / absorb,
        state<RepliedState> + event<TheirReply> / send_ack =
            state<EstablishedState>,
        state<RepliedState> + event<TheirAck> = state<EstablishedState>,
        state<RepliedState> + event<TheirKeepalive> / keep_alive,
        state<RepliedState> + event<TheirData> / acknowledge,

        state<EstablishedState> + event<TheirInit> / restart,
        state<EstablishedState> + event<Greet> / absorb,
        state<EstablishedState> + event<Ready> / absorb,
        state<EstablishedState> + event<TheirReply> / send_ack,
        state<EstablishedState> + event<TheirAck> / absorb,
        state<EstablishedState> + event<TheirKeepalive> / keep_alive,
        state<EstablishedState> + event<TheirData> / acknowledge,
        state<EstablishedState> + event<OwnData> / send_data,
        state<EstablishedState> + event<TheirDataAck> / acknowledged);
  }
};

/// @brief One channel's handshake machine with its context.
///
/// Not copyable: the machine refers to the context by address. Used by one
/// thread at a time.
class ChannelHandshake {
 public:
  /// @brief Starts idle.
  ///
  /// @param counter This side's counter for the exchange.
  /// @param pace When this side sends its init.
  ChannelHandshake(std::uint16_t counter, Pace pace)
      : context_{.counter = counter, .pace = pace}, machine_(context_) {}
  /// @brief Not copyable: the machine holds the context's address.
  ChannelHandshake(const ChannelHandshake&) = delete;
  /// @brief Not copyable: the machine holds the context's address.
  ///
  /// @return Never returns.
  auto operator=(const ChannelHandshake&) -> ChannelHandshake& = delete;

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

  /// @brief Takes the frames asked for so far.
  ///
  /// @return The frames, oldest first.
  auto take_effects() -> std::deque<Effect> {
    std::deque<Effect> taken;
    taken.swap(context_.effects);
    return taken;
  }

  /// @brief Where the handshake stands.
  ///
  /// @return The stage of the current machine state.
  auto stage() const noexcept -> Stage {
    if (machine_.is(sml::state<IdleState>)) return Stage::idle;
    if (machine_.is(sml::state<HeldState>)) return Stage::held;
    if (machine_.is(sml::state<OfferedState>)) return Stage::offered;
    if (machine_.is(sml::state<CrossedState>)) return Stage::crossed;
    if (machine_.is(sml::state<RepliedState>)) return Stage::replied;
    return Stage::established;
  }

  /// @brief The handshake's data.
  ///
  /// @return The context; valid while the handshake lives.
  auto context() const noexcept -> const Context& { return context_; }

 private:
  /// @brief The handshake's data.
  Context context_;
  /// @brief The machine, bound to `context_`.
  sml::sm<Fsm> machine_;
};

}  // namespace libchiaking::net::transport::rudp::channel_handshake

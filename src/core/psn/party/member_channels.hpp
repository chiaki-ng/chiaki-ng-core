/// @file
/// @brief Declares MemberChannels, how party members name the data channels
/// they greet each other and run RUDP on, and the delivery each one asks
/// for.
#pragma once

#include "src/core/psn/party/bridge_control.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace libchiaking::psn::party {

/// @brief What a member data channel carries, from its label's suffix.
enum class ChannelLane : std::uint8_t {
  /// @brief `_0`: the hello and the user tables, as text.
  greeting = 0,
  /// @brief `_1`: RUDP frames, as binary.
  rudp = 1,
};

/// @brief How a data channel delivers. Plain data.
struct ChannelDelivery {
  /// @brief Whether messages arrive in order.
  bool ordered{true};
  /// @brief How often a message is sent again; reliable when empty.
  std::optional<std::uint32_t> retransmits;

  /// @brief Compares two deliveries field by field.
  friend auto operator==(const ChannelDelivery&, const ChannelDelivery&)
      -> bool = default;
};

/// @brief Names and delivers member data channels.
///
/// Through the bridge, each side opens `<other seat>_0` and
/// `<other seat>_1` itself and the bridge pairs them by seat; a member's
/// channel towards the user is announced labelled with the user's seat. On
/// a direct connection the side that offers opens `<its own peer id>_0`,
/// and an answering member opens `control` and `<the user's peer id>_1`.
/// Stateless.
class MemberChannels {
 public:
  /// @brief What both sides of a greeting channel say first.
  static constexpr std::string_view hello = "hello";
  /// @brief The label of the channel an answering member opens first on a
  /// direct connection.
  static constexpr std::string_view control_label = "control";
  /// @brief The channel type of a greeting channel: ordered, limited
  /// retransmits.
  static constexpr std::uint8_t greeting_type = 0x01;
  /// @brief The channel type of an RUDP channel: unordered, limited
  /// retransmits.
  static constexpr std::uint8_t rudp_type = 0x81;

  /// @brief Names a channel.
  ///
  /// @param owner The seat or peer id the label starts with.
  /// @param lane What the channel carries.
  /// @return `<owner>_<lane>`.
  [[nodiscard]] static auto label(std::string_view owner, ChannelLane lane)
      -> std::string;
  /// @brief Reads what a channel carries from its label.
  ///
  /// @param channel_label The label.
  /// @return The lane, or nothing for a label without `_0` or `_1` at its
  ///     end.
  [[nodiscard]] static auto lane_of(std::string_view channel_label)
      -> std::optional<ChannelLane>;
  /// @brief Names the channel the user opens to pair with one a member
  /// announced through the bridge.
  ///
  /// @param announced The channel the bridge announced.
  /// @param own_seat The user's seat.
  /// @return `<their seat>_<suffix>`, or nothing when the announced label
  ///     does not start with the user's seat and `_`.
  [[nodiscard]] static auto paired(const BridgeDataChannel& announced,
                                   std::string_view own_seat)
      -> std::optional<std::string>;
  /// @brief The delivery a channel type asks for.
  ///
  /// @param channel_type The type, as a data channel open message numbers
  ///     it.
  /// @param reliability The retransmit count a limited-retransmit type
  ///     names.
  /// @return Ordered unless bit 0x80 is set; limited to `reliability`
  ///     retransmits for low bits 1, otherwise reliable.
  [[nodiscard]] static auto delivery(std::uint8_t channel_type,
                                     std::uint32_t reliability)
      -> ChannelDelivery;

 private:
  /// @brief The channel-type bit of unordered delivery.
  static constexpr std::uint8_t unordered = 0x80;
  /// @brief The channel-type value of limited retransmits.
  static constexpr std::uint8_t limited_retransmits = 0x01;
};

}  // namespace libchiaking::psn::party

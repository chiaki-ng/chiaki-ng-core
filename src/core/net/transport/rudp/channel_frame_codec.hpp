/// @file
/// @brief Declares ChannelFrameCodec, the encoder and decoder of the RUDP
/// packets party members exchange on a data channel.
///
/// A data-channel packet is a 4-byte header and one frame:
///
/// | Offset | Size | Field |
/// | ------ | ---- | ----- |
/// | 0 | 2 | 01 00 |
/// | 2 | 2 | the frame's length, little-endian |
/// | 4 | 2 | 0x8000 OR the frame's length, big-endian |
/// | 6 | 2 | 00 07 |
/// | 8 | 2 | the frame type, big-endian |
/// | 10 | n | the payload |
///
/// The frame's length counts from offset 4. Every payload starts with the
/// sender's 16-bit counter, big-endian.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace libchiaking::net::transport::rudp {

/// @brief The frame types of a data-channel RUDP exchange.
enum class ChannelFrameType : std::uint16_t {
  /// @brief Opens the exchange: the sender's counter, then its handshake.
  init = 0x8070,
  /// @brief Answers an init: the sender's counter, the init's counter plus
  /// one, then the sender's handshake.
  init_reply = 0xA070,
  /// @brief Acknowledges an init reply: the sender's counter plus one, then
  /// the reply's counter plus one.
  ack = 0x2070,
  /// @brief Keeps the exchange alive: the sender's counter.
  keepalive = 0x4070,
  /// @brief Answers a keepalive: the sender's counter, then the keepalive's.
  keepalive_ack = 0x6070,
  /// @brief Carries a message between the members: the sender's next
  /// counter, then the message. Each one moves the sender's counter on by
  /// one.
  data = 0x0070,
  /// @brief Acknowledges a data frame: the sender's counter, the data
  /// frame's counter plus one, then how long the sender held the
  /// acknowledgement, in milliseconds, big-endian 16-bit.
  data_ack = 0x2470,
};

/// @brief The 4 bytes a member names its side of an exchange with, chosen at
/// random.
using ChannelHandshakeId = std::array<std::byte, 4>;

/// @brief One frame read from a data channel. Plain data.
struct ChannelFrame {
  /// @brief The frame type; may be one ChannelFrameType does not name.
  std::uint16_t type{};
  /// @brief The sender's counter, the payload's first two bytes.
  std::uint16_t counter{};
  /// @brief The whole payload, counter included, as far as the frame's
  /// length and the packet reach.
  std::vector<std::byte> payload;
};

/// @brief Encodes and decodes the RUDP packets of a member data channel.
///
/// Stateless: every member is static. Decoding is lenient: it checks only
/// the leading `01 00` and that the counter is there, so a frame of a type
/// this library does not answer is still read.
class ChannelFrameCodec {
 public:
  /// @brief Bytes before a frame's payload, from the packet's start.
  static constexpr std::size_t header_bytes = 10;
  /// @brief The handshake's bytes: 03 01 01 00 01 00, the id, 05 82.
  static constexpr std::size_t handshake_bytes = 12;

  /// @brief Reads a packet's frame.
  ///
  /// @param packet The data-channel message.
  /// @return The frame, or nothing when the packet is shorter than a header
  ///     and a counter or does not start with `01 00`.
  [[nodiscard]] static auto decode(std::span<const std::byte> packet)
      -> std::optional<ChannelFrame>;
  /// @brief Tells whether ChannelFrameType names a frame type.
  ///
  /// @param type A decoded frame's type.
  /// @return True for the types ChannelFrameType lists.
  [[nodiscard]] static auto known(std::uint16_t type) noexcept -> bool;

  /// @brief Writes an init.
  ///
  /// @param counter This side's counter.
  /// @param id This side's handshake id.
  /// @return The packet.
  [[nodiscard]] static auto init(std::uint16_t counter,
                                 const ChannelHandshakeId& id)
      -> std::vector<std::byte>;
  /// @brief Writes an init reply.
  ///
  /// @param counter This side's counter.
  /// @param acknowledged The init's counter plus one.
  /// @param id This side's handshake id.
  /// @return The packet.
  [[nodiscard]] static auto init_reply(std::uint16_t counter,
                                       std::uint16_t acknowledged,
                                       const ChannelHandshakeId& id)
      -> std::vector<std::byte>;
  /// @brief Writes an acknowledgement of an init reply.
  ///
  /// @param counter This side's counter plus one.
  /// @param acknowledged The reply's counter plus one.
  /// @return The packet.
  [[nodiscard]] static auto ack(std::uint16_t counter,
                                std::uint16_t acknowledged)
      -> std::vector<std::byte>;
  /// @brief Writes a keepalive.
  ///
  /// @param counter The counter to send.
  /// @return The packet.
  [[nodiscard]] static auto keepalive(std::uint16_t counter)
      -> std::vector<std::byte>;
  /// @brief Writes the answer to a keepalive.
  ///
  /// @param counter The counter to send.
  /// @param acknowledged The keepalive's counter.
  /// @return The packet.
  [[nodiscard]] static auto keepalive_ack(std::uint16_t counter,
                                          std::uint16_t acknowledged)
      -> std::vector<std::byte>;
  /// @brief Writes a data frame.
  ///
  /// @param counter The counter to send: this side's counter plus one and
  ///     the data frames it sent before.
  /// @param message The message the frame carries.
  /// @return The packet.
  [[nodiscard]] static auto data(std::uint16_t counter,
                                 std::span<const std::byte> message)
      -> std::vector<std::byte>;
  /// @brief Writes the acknowledgement of a data frame.
  ///
  /// @param counter The counter to send, as in a keepalive.
  /// @param acknowledged The data frame's counter plus one.
  /// @param held_for How long the acknowledgement waited after the data frame
  ///     arrived, in milliseconds.
  /// @return The packet.
  [[nodiscard]] static auto data_ack(std::uint16_t counter,
                                     std::uint16_t acknowledged,
                                     std::uint16_t held_for)
      -> std::vector<std::byte>;

 private:
  /// @brief The packet's first two bytes.
  static constexpr std::array<std::byte, 2> prefix{std::byte{0x01},
                                                   std::byte{0x00}};
  /// @brief The bit set above the frame's length.
  static constexpr std::uint16_t length_flag = 0x8000;
  /// @brief The two bytes between the frame's length and its type.
  static constexpr std::uint16_t frame_marker = 0x0007;
  /// @brief Every type ChannelFrameType names.
  static constexpr std::array known_types{
      ChannelFrameType::init,          ChannelFrameType::init_reply,
      ChannelFrameType::ack,           ChannelFrameType::keepalive,
      ChannelFrameType::keepalive_ack, ChannelFrameType::data,
      ChannelFrameType::data_ack,
  };

  /// @brief Writes one frame in a packet.
  ///
  /// @param type The frame type.
  /// @param payload The payload.
  /// @return The packet.
  [[nodiscard]] static auto packet(ChannelFrameType type,
                                   std::span<const std::byte> payload)
      -> std::vector<std::byte>;
  /// @brief Writes a handshake.
  ///
  /// @param id The side's handshake id.
  /// @return The 12 bytes.
  [[nodiscard]] static auto handshake(const ChannelHandshakeId& id)
      -> std::array<std::byte, handshake_bytes>;
};

}  // namespace libchiaking::net::transport::rudp

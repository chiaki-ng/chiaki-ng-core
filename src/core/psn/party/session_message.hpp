/// @file
/// @brief Declares SessionMessage, the binary packet a party member sends
/// another through the session manager's custom messages.
#pragma once

#include <libchiaking/detail/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace libchiaking::psn::party {

/// @brief A party member as the party core names one: an account on a
/// platform. Plain data.
struct PartyMember {
  /// @brief The PSN account id.
  std::uint64_t account_id{};
  /// @brief The platform number: party_platform_ps5 or
  /// party_platform_mobile_app for the members this library talks to.
  std::int32_t platform{};

  /// @brief Compares two members by account and platform.
  friend auto operator==(const PartyMember&, const PartyMember&)
      -> bool = default;
};

/// @brief The platform number of a PS5.
inline constexpr std::int32_t party_platform_ps5 = 5;
/// @brief The platform number of a mobile member, which this library joins
/// as.
inline constexpr std::int32_t party_platform_mobile_app = 100001;

/// @brief Why bytes are not a session message, or a message cannot be built.
enum class SessionMessageRefusal : std::uint8_t {
  /// @brief Shorter than the header, or the size field disagrees with the
  /// bytes.
  truncated,
  /// @brief The data is empty or longer than SessionMessage::most_data.
  data_size,
  /// @brief The channel type is not the party core's.
  channel_type,
  /// @brief The data type is outside 1 to 17.
  data_type,
  /// @brief The sender's account or platform is zero.
  sender,
};

/// @brief One packet between party members on the session message route.
///
/// Laid out little-endian with no magic or version: channel type, sequence
/// number, data type, four zero bytes, the sender's account id and platform,
/// twelve zero bytes, the data size and the data. A value; valid from
/// construction.
class SessionMessage {
 public:
  /// @brief The only channel type the party core accepts.
  static constexpr std::uint32_t party_channel_type = 1;
  /// @brief The data type of party signalling.
  static constexpr std::uint32_t signalling_data_type = 1;
  /// @brief The highest data type a receiver accepts.
  static constexpr std::uint32_t last_data_type = 17;
  /// @brief The size of the header before the data, in bytes.
  static constexpr std::size_t header_size = 0x2C;
  /// @brief The most data one packet carries, in bytes.
  static constexpr std::size_t most_data = 3840;

  /// @brief Builds a packet to send.
  ///
  /// @param sender The member sending it.
  /// @param sequence The sender's count of packets already sent to this
  ///     receiver.
  /// @param data_type What the data is, such as signalling_data_type.
  /// @param data The data; 1 to most_data bytes, copied.
  /// @return The packet.
  /// @retval SessionMessageRefusal::data_size The data is empty or too long.
  /// @retval SessionMessageRefusal::data_type The data type is out of range.
  /// @retval SessionMessageRefusal::sender The sender has a zero account or
  ///     platform.
  [[nodiscard]] static auto create(PartyMember sender, std::uint32_t sequence,
                                   std::uint32_t data_type,
                                   std::span<const std::byte> data)
      -> Expected<SessionMessage, SessionMessageRefusal>;
  /// @brief Reads a received packet with the checks the party core makes.
  ///
  /// @param bytes The decoded body of a custom message.
  /// @return The packet.
  /// @retval SessionMessageRefusal The first check the bytes fail.
  [[nodiscard]] static auto read(std::span<const std::byte> bytes)
      -> Expected<SessionMessage, SessionMessageRefusal>;

  /// @brief Writes the packet.
  ///
  /// @return header_size plus the data's size, in bytes.
  [[nodiscard]] auto bytes() const -> std::vector<std::byte>;
  /// @brief The member that sent the packet.
  ///
  /// @return The sender.
  auto sender() const noexcept -> PartyMember { return sender_; }
  /// @brief The sender's sequence number. Receivers only log gaps.
  ///
  /// @return The number.
  auto sequence() const noexcept -> std::uint32_t { return sequence_; }
  /// @brief What the data is.
  ///
  /// @return The data type.
  auto data_type() const noexcept -> std::uint32_t { return data_type_; }
  /// @brief The data.
  ///
  /// @return A view valid while this packet lives.
  auto data() const noexcept -> std::span<const std::byte> { return data_; }

 private:
  /// @brief Stores checked fields.
  ///
  /// @param sender The sender.
  /// @param sequence The sequence number.
  /// @param data_type The data type.
  /// @param data The data.
  SessionMessage(PartyMember sender, std::uint32_t sequence,
                 std::uint32_t data_type, std::vector<std::byte> data) noexcept;

  /// @brief Checks the fields both directions share.
  ///
  /// @param sender The sender.
  /// @param data_type The data type.
  /// @param size The data's size.
  /// @return Nothing when they are acceptable.
  /// @retval SessionMessageRefusal The first that is not.
  [[nodiscard]] static auto checked(PartyMember sender, std::uint32_t data_type,
                                    std::size_t size)
      -> Expected<void, SessionMessageRefusal>;

  /// @brief The sender.
  PartyMember sender_;
  /// @brief The sequence number.
  std::uint32_t sequence_;
  /// @brief The data type.
  std::uint32_t data_type_;
  /// @brief The data.
  std::vector<std::byte> data_;
};

}  // namespace libchiaking::psn::party

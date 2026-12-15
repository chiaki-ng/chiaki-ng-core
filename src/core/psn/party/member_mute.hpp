/// @file
/// @brief Declares MemberMute, the message one party member sends another in
/// a data frame on their RUDP channel to say it muted or unmuted them.
///
/// Every integer is little-endian. Offsets count from the message's start,
/// right after the data frame's counter:
///
/// | Offset | Size | Field |
/// | ------ | ---- | ----- |
/// | 0x00 | 4 | channel type, 1 |
/// | 0x04 | 4 | data type, 2 |
/// | 0x08 | 8 | the sender's account id |
/// | 0x10 | 4 | the sender's platform |
/// | 0x14 | 12 | zero |
/// | 0x20 | 4 | destinations, 1 |
/// | 0x24 | 4 | zero |
/// | 0x28 | 128 | four destinations of 32 bytes; only the first is used |
/// | 0xA8 | 4 | the data's size, 0x68 |
/// | 0xAC | 104 | the data |
///
/// A destination is the sequence number, 4 zero bytes, the account id, the
/// platform and 12 zero bytes. The data is:
///
/// | Offset | Size | Field |
/// | ------ | ---- | ----- |
/// | 0x00 | 40 | the party's session id, padded with zero bytes |
/// | 0x28 | 4 | 4; unconfirmed |
/// | 0x2C | 4 | 1; unconfirmed |
/// | 0x30 | 24 | the muting member: account id, platform, 12 zero bytes |
/// | 0x48 | 24 | the muted member, laid out the same |
/// | 0x60 | 1 | 1 when muted, 0 when unmuted |
/// | 0x61 | 1 | 1; unconfirmed |
/// | 0x62 | 6 | zero; unconfirmed |
///
/// Unconfirmed fields are written as received from a member whose message
/// was taken as a mute, and ignored when read: 0x28 has always read 4; 0x2C
/// has read 1 from one sender and 0x00400000 from another; 0x61 has always
/// read 1; 0x62 has read zero from one sender and `ad eb` from another. The
/// sequence number counts the messages the sender sent that member, from 1;
/// a receiver is not known to check it.
#pragma once

#include "src/core/psn/party/session_message.hpp"

#include <libchiaking/detail/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking::psn::party {

/// @brief Why bytes are not a mute message, or one cannot be built.
enum class MemberMuteRefusal : std::uint8_t {
  /// @brief Shorter than MemberMute::message_bytes.
  truncated,
  /// @brief The channel type is not SessionMessage::party_channel_type.
  channel_type,
  /// @brief The data type is not MemberMute::mute_data_type.
  data_type,
  /// @brief The data's size is not MemberMute::data_bytes.
  data_size,
  /// @brief The party id is empty or longer than MemberMute::longest_party_id.
  party_id,
  /// @brief A member has a zero account or platform.
  member,
  /// @brief The message has other than one destination, or its sender or
  /// destination is not the muting or the muted member.
  addressing,
};

/// @brief One member telling another it muted or unmuted them. A value;
/// valid from construction.
class MemberMute {
 public:
  /// @brief The data type of a mute message.
  static constexpr std::uint32_t mute_data_type = 2;
  /// @brief The size of the data after the header, in bytes.
  static constexpr std::size_t data_bytes = 0x68;
  /// @brief The size of the whole message, in bytes.
  static constexpr std::size_t message_bytes = 0xAC + data_bytes;
  /// @brief The longest party id the message holds, leaving one zero byte.
  static constexpr std::size_t longest_party_id = 39;

  /// @brief Builds a message to send.
  ///
  /// @param muter The member sending it, who muted or unmuted.
  /// @param member The member it is about and sent to.
  /// @param sequence The messages already sent to that member plus one.
  /// @param party_id The party's session id.
  /// @param muted Whether the member is now muted.
  /// @return The message.
  /// @retval MemberMuteRefusal::party_id The party id is empty or too long.
  /// @retval MemberMuteRefusal::member A member has a zero account or
  ///     platform.
  [[nodiscard]] static auto create(PartyMember muter, PartyMember member,
                                   std::uint32_t sequence,
                                   std::string_view party_id, bool muted)
      -> Expected<MemberMute, MemberMuteRefusal>;
  /// @brief Reads a received message.
  ///
  /// The unconfirmed fields are not checked. The header's sender must be the
  /// muting member and its one destination the muted member.
  ///
  /// @param bytes A data frame's payload after its counter.
  /// @return The message.
  /// @retval MemberMuteRefusal The first check the bytes fail.
  [[nodiscard]] static auto read(std::span<const std::byte> bytes)
      -> Expected<MemberMute, MemberMuteRefusal>;

  /// @brief Writes the message.
  ///
  /// @return message_bytes bytes.
  [[nodiscard]] auto bytes() const -> std::vector<std::byte>;
  /// @brief The member that muted or unmuted.
  ///
  /// @return The muter.
  auto muter() const noexcept -> PartyMember { return muter_; }
  /// @brief The member muted or unmuted.
  ///
  /// @return The member.
  auto member() const noexcept -> PartyMember { return member_; }
  /// @brief The sender's sequence number.
  ///
  /// @return The number.
  auto sequence() const noexcept -> std::uint32_t { return sequence_; }
  /// @brief The party's session id.
  ///
  /// @return The id.
  auto party_id() const noexcept -> std::string_view { return party_id_; }
  /// @brief Whether the member is now muted.
  ///
  /// @return True when muted, false when unmuted.
  auto muted() const noexcept -> bool { return muted_; }

 private:
  /// @brief The size of the party id field, in bytes.
  static constexpr std::size_t party_id_bytes = 40;
  /// @brief The number of destination slots.
  static constexpr std::size_t destination_slots = 4;
  /// @brief The size of one destination slot, in bytes.
  static constexpr std::size_t destination_bytes = 32;
  /// @brief The zero bytes after a member's account id and platform.
  static constexpr std::size_t address_padding = 12;
  /// @brief The unconfirmed value written after the party id.
  static constexpr std::uint32_t first_unconfirmed = 4;
  /// @brief The unconfirmed value written after first_unconfirmed.
  static constexpr std::uint32_t second_unconfirmed = 1;
  /// @brief The unconfirmed byte written after the muted flag.
  static constexpr std::uint8_t flag_unconfirmed = 1;
  /// @brief The zero bytes that end the data.
  static constexpr std::size_t tail_padding = 6;

  /// @brief Stores checked fields.
  ///
  /// @param muter The muter.
  /// @param member The member.
  /// @param sequence The sequence number.
  /// @param party_id The party id.
  /// @param muted Whether muted.
  MemberMute(PartyMember muter, PartyMember member, std::uint32_t sequence,
             std::string party_id, bool muted) noexcept;

  /// @brief The member that muted or unmuted.
  PartyMember muter_;
  /// @brief The member muted or unmuted.
  PartyMember member_;
  /// @brief The sequence number.
  std::uint32_t sequence_;
  /// @brief The party's session id.
  std::string party_id_;
  /// @brief Whether muted.
  bool muted_;
};

}  // namespace libchiaking::psn::party

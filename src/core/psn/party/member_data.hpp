/// @file
/// @brief Declares MemberData, the party properties a member publishes in its
/// session manager `customData4`, encoded as the other members read them.
#pragma once

#include <libchiaking/detail/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace libchiaking::psn::party {

/// @brief A party core version, `major.minor.patch`. Plain data.
struct PartyVersion {
  /// @brief The major number, which peers compare as the daemon version.
  std::uint32_t major{};
  /// @brief The minor number.
  std::uint32_t minor{};
  /// @brief The patch number.
  std::uint32_t patch{};

  /// @brief Compares two versions field by field.
  friend auto operator==(const PartyVersion&, const PartyVersion&)
      -> bool = default;
};

/// @brief The party version this library reports, one that consoles accept
/// from a mobile member.
inline constexpr PartyVersion mobile_party_version{6, 2, 0};

/// @brief Where a member's audio reaches the bridge: the bridge and the peer
/// the member holds on it. Plain data.
struct BridgeSeat {
  /// @brief The bridge's id.
  std::string bridge_id;
  /// @brief The member's peer id on that bridge.
  std::string peer_id;

  /// @brief Compares two seats field by field.
  friend auto operator==(const BridgeSeat&, const BridgeSeat&)
      -> bool = default;
};

/// @brief Why a `customData4` value could not be read.
enum class MemberDataRefusal : std::uint8_t {
  /// @brief Not base64, or longer than MemberData::most_text.
  encoding,
  /// @brief The decoded text is not a JSON array of strings.
  shape,
};

/// @brief One member's party properties.
///
/// On the wire `customData4` is base64 of a JSON array of ten strings:
/// index 2 the voice chat flag, 3 peer-to-peer refused, 4 the version, 5
/// microphone muted, 6 channel muted, 7 transcription, 8 the bridge seat as
/// `bridge\npeer`; the rest are empty. Flags are `"1"` and `"0"`. A value.
struct MemberData {
  /// @brief The longest decoded text accepted or written, in characters.
  static constexpr std::size_t most_text = 1024;

  /// @brief The voice chat flag as another member published it; read as
  /// whether the member takes part in the voice chat. Its meaning is
  /// unconfirmed: members set it from the moment they join, so encoded()
  /// always writes voice_chat_flag, whatever this holds.
  bool talking{true};
  /// @brief Whether the member connects only through the bridge. A party
  /// with such a member uses the bridge for everyone.
  bool bridge_only{false};
  /// @brief The member's party core version, when it published one.
  std::optional<PartyVersion> version{mobile_party_version};
  /// @brief Whether the member muted its microphone.
  bool microphone_muted{};
  /// @brief Whether the member muted the whole channel.
  bool channel_muted{};
  /// @brief Whether the member turned chat transcription on.
  bool transcription{};
  /// @brief Where the member sits on the bridge, once it has joined one.
  std::optional<BridgeSeat> bridge_seat;

  /// @brief Writes the value of `customData4`.
  ///
  /// @return Base64 of the JSON array, or nothing when the array would be
  ///     longer than most_text.
  [[nodiscard]] auto encoded() const -> std::optional<std::string>;
  /// @brief Reads another member's `customData4`.
  ///
  /// Missing entries read as empty, so a shorter array is accepted. A
  /// version that does not parse reads as none, and a bridge seat without
  /// both parts reads as none.
  ///
  /// @param encoded The field's value.
  /// @return The properties.
  /// @retval MemberDataRefusal::encoding The value is not base64 or too
  ///     long.
  /// @retval MemberDataRefusal::shape The text is not an array of strings.
  [[nodiscard]] static auto read(std::string_view encoded)
      -> Expected<MemberData, MemberDataRefusal>;

  /// @brief Compares two members' properties field by field.
  friend auto operator==(const MemberData&, const MemberData&)
      -> bool = default;

 private:
  /// @brief The number of entries in the array.
  static constexpr std::size_t slot_count = 10;
  /// @brief The entry of the voice chat flag, whose meaning is
  /// unconfirmed; read into talking.
  static constexpr std::size_t voice_chat_slot = 2;
  /// @brief What this library writes in voice_chat_slot: set, as members
  /// write it from the moment they join.
  static constexpr bool voice_chat_flag = true;
  /// @brief The entry of bridge_only.
  static constexpr std::size_t bridge_only_slot = 3;
  /// @brief The entry of version.
  static constexpr std::size_t version_slot = 4;
  /// @brief The entry of microphone_muted.
  static constexpr std::size_t microphone_slot = 5;
  /// @brief The entry of channel_muted.
  static constexpr std::size_t channel_slot = 6;
  /// @brief The entry of transcription.
  static constexpr std::size_t transcription_slot = 7;
  /// @brief The entry of bridge_seat.
  static constexpr std::size_t bridge_slot = 8;
};

}  // namespace libchiaking::psn::party

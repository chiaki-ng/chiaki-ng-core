/// @file
/// @brief Declares Signalling, the JSON messages a party member
/// exchanges with other members to connect through the voice bridge.
#pragma once

#include "src/core/psn/party/session_message.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace libchiaking::psn::party {

/// @brief One audio line a member sends on, as a user table names it. Plain
/// data.
struct MediaRecord {
  /// @brief The line's media identifier in the member's connection.
  std::string mid;
  /// @brief The member's track identifier on it.
  std::string media_identifier;
};

/// @brief A member's announcement of where its connection is. Plain data.
struct UserTable {
  /// @brief The member's party core peer id.
  std::string peer_id;
  /// @brief The member's seat on the bridge; empty when it has none.
  std::string bridge_peer_id;
  /// @brief The member's signalling version; 0 when it sent none.
  std::uint32_t signalling_version{};
  /// @brief The users the connection carries.
  std::vector<PartyMember> users;
};

/// @brief A member asking to stop connecting directly and use the bridge.
/// Plain data.
struct BridgeFallback {
  /// @brief The sender's attempt count, which a reply must repeat.
  std::int32_t retry_count{};
};

/// @brief A member asking to reconnect from scratch. Plain data.
struct StartReconnection {
  /// @brief The sender's attempt count.
  std::int32_t retry_count{};
};

/// @brief Which half of a direct connection's negotiation an SDP message is.
enum class SdpKind : std::uint8_t {
  /// @brief The side that starts the connection.
  offer,
  /// @brief The reply to an offer.
  answer,
};

/// @brief A member's offer or answer for a direct connection. Plain data.
struct SdpExchange {
  /// @brief Offer or answer.
  SdpKind kind{SdpKind::offer};
  /// @brief The session description, with every candidate in it.
  std::string sdp;
  /// @brief The sender.
  PartyMember from;
};

/// @brief Any signalling message read from another member.
using SignallingMessage =
    std::variant<UserTable, BridgeFallback, StartReconnection, SdpExchange>;

/// @brief Writes this member's signalling messages and reads other members'.
///
/// Each message written carries the next `global_seq_num`, from 1; readers
/// ignore it. Not for concurrent use.
class Signalling {
 public:
  /// @brief The signalling version this library reports.
  static constexpr std::uint32_t signalling_version = 2;
  /// @brief The size of a peer id's random part, in bytes.
  static constexpr std::size_t peer_id_bytes = 32;
  /// @brief The P2P failure code reported when falling back to the bridge.
  static constexpr std::int32_t bridge_fallback_code =
      static_cast<std::int32_t>(0x816d940eU);
  /// @brief The P2P failure code reported when an offer went unanswered.
  static constexpr std::int32_t unanswered_offer_code =
      static_cast<std::int32_t>(0x816d930dU);

  /// @brief Spells a peer id as the party core does.
  ///
  /// @param random peer_id_bytes random bytes.
  /// @return 64 upper-case hex digits.
  [[nodiscard]] static auto peer_id(
      std::span<const std::byte, peer_id_bytes> random) -> std::string;

  /// @brief Writes this member's user table for the bridge.
  ///
  /// @param peer_id This member's peer id.
  /// @param bridge_peer_id This member's seat on the bridge.
  /// @param user The user the connection carries.
  /// @param media The audio line the user sends on, if any.
  /// @return The JSON text.
  [[nodiscard]] auto user_table(std::string_view peer_id,
                                std::string_view bridge_peer_id,
                                PartyMember user,
                                std::optional<MediaRecord> media)
      -> std::string;
  /// @brief Writes an agreement to use the bridge.
  ///
  /// @param retry_count The other member's attempt count, repeated.
  /// @param code The failure code: bridge_fallback_code, or
  ///     unanswered_offer_code when an offer went unanswered.
  /// @return The JSON text.
  [[nodiscard]] auto bridge_fallback(
      std::int32_t retry_count, std::int32_t code = bridge_fallback_code)
      -> std::string;

  /// @brief Writes an offer or answer for a direct connection.
  ///
  /// The sender's voice is named `voice_chat` on line `0` with stream id
  /// `0`, as the description's single audio line.
  ///
  /// @param kind Offer or answer.
  /// @param from This member.
  /// @param to The member it is for.
  /// @param sdp The session description.
  /// @return The JSON text.
  [[nodiscard]] auto sdp_exchange(SdpKind kind, PartyMember from,
                                  PartyMember to, std::string_view sdp)
      -> std::string;

  /// @brief Reads another member's message.
  ///
  /// @param text The JSON text.
  /// @return The message, or nothing for an unknown type or a malformed
  ///     message.
  [[nodiscard]] static auto read(std::string_view text)
      -> std::optional<SignallingMessage>;

 private:
  /// @brief A user as a user table names it.
  struct User;
  /// @brief A media entry of a user table.
  struct Media;
  /// @brief The peer object of a user table.
  struct Peer;
  /// @brief A whole user table as written.
  struct Table;
  /// @brief A bridge fallback as written.
  struct Fallback;
  /// @brief An offer or answer as written.
  struct Sdp;
  /// @brief The fields every message is read for.
  struct Incoming;

  /// @brief The `global_seq_num` of the last message written.
  std::int64_t sequence_{};
};

}  // namespace libchiaking::psn::party

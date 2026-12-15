/// @file
/// @brief Declares Division, the text header a party member puts on
/// each piece of a signalling message so one too long for a packet arrives
/// whole.
#pragma once

#include <libchiaking/detail/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace libchiaking::psn::party {

/// @brief What a divided message carries, from its header's first number.
enum class DivisionType : std::uint8_t {
  /// @brief Peer-to-peer signalling: user tables, offers and answers.
  peer_signalling = 1,
  /// @brief A user table for a connection through the bridge.
  bridge_signalling = 2,
  /// @brief Topology management: falling back to the bridge, reconnecting.
  topology = 3,
};

/// @brief A whole message once every piece has arrived. Plain data.
struct DividedMessage {
  /// @brief What it carries.
  DivisionType type{DivisionType::peer_signalling};
  /// @brief The text, the pieces joined in order.
  std::string text;
};

/// @brief Splits outgoing messages into pieces and joins the pieces of
/// incoming ones from one sender.
///
/// Each piece is `"<type>/<index>/<count>\n"` and a chunk of the text, with a
/// 1-based index. One instance follows one sender; a piece of a different
/// message replaces a message still being joined. Not for concurrent use.
class Division {
 public:
  /// @brief The most bytes one piece may have, header included, so that it
  /// fits one SessionMessage.
  static constexpr std::size_t most_piece_bytes = 3840;
  /// @brief The most pieces one message may be split into.
  static constexpr std::size_t most_pieces = 64;

  /// @brief Splits a message.
  ///
  /// @param type What the message carries.
  /// @param text The message; must not be empty.
  /// @return The pieces in order, or nothing when the text is empty or needs
  ///     more than most_pieces pieces.
  [[nodiscard]] static auto split(DivisionType type, std::string_view text)
      -> std::optional<std::vector<std::string>>;

  /// @brief Takes one received piece.
  ///
  /// @param piece The piece as received.
  /// @return The whole message when this was its last missing piece,
  ///     otherwise nothing. A piece that does not parse is dropped.
  [[nodiscard]] auto join(std::string_view piece)
      -> std::optional<DividedMessage>;

 private:
  /// @brief A parsed piece header and its chunk.
  struct Piece {
    /// @brief The message type number.
    std::uint32_t type{};
    /// @brief The 1-based index.
    std::size_t index{};
    /// @brief The number of pieces.
    std::size_t count{};
    /// @brief The chunk after the header.
    std::string_view chunk;
  };

  /// @brief Reads a piece's header.
  ///
  /// @param piece The piece.
  /// @return The header and chunk, or nothing when the header is malformed,
  ///     the type unknown, the index zero or past the count, or the count
  ///     above most_pieces.
  [[nodiscard]] static auto parsed(std::string_view piece)
      -> std::optional<Piece>;

  /// @brief The type of the message being joined.
  std::uint32_t type_{};
  /// @brief The chunks received so far, by index.
  std::vector<std::optional<std::string>> chunks_;
};

}  // namespace libchiaking::psn::party
